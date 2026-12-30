// The sound device: a ring of frames in shared memory, which who shows the program plays (android/jni/sound.c, in the tests tools/host.py).
// What is to be heard is mixed by guest/mmdevapi already.
#include <errno.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/resource.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>

#include <algorithm>

#include "host.h"

namespace {
enum : u32 { RATE = 48000, ROOM = 9600, AHEAD = 1920 };  // frames: of the ring, and that are written before they are due (40 ms)
struct Ring {                  // the first page; the frames begin with the second, two 16-bit numbers each
    u32 rate, room;
    volatile u32 written;      // so many frames ever since, by the program; it goes round
    volatile u32 read;         // by the player, who wakes whoever waits at it (a futex)
    volatile u32 latency;      // the player's: frames from there to the ear
    volatile u32 resting;      // the player's: it plays nothing just now, and time stands still
};
Ring* g_ring;
bool g_playing, g_alone;       // alone: nobody plays; the frames go by the clock

bool ring() {
    static Section* s;
    if (g_ring) return true;
    s = new Section;
    s->prot = PG_RW;
    if (!plainSection(s, 4096 + ROOM * 4)) return false;
    void* m = mmap(nullptr, s->size, PROT_READ | PROT_WRITE, MAP_SHARED, s->fd, 0);
    if (m == MAP_FAILED) return false;
    g_ring = static_cast<Ring*>(m);
    g_ring->rate = RATE, g_ring->room = ROOM;
    g_alone = !linkSound(s->fd, RATE, ROOM);
    setpriority(PRIO_PROCESS, 0, -16);  // the mixer's thread, which it is that asks; Android lets an app do so
    return true;
}
}  // namespace

SYS(NtVinduSound) {  // frames, how many, *how many the ear has yet to hear
    u32 n = a[1];
    if (!ring()) return ST_NO_MEMORY;
    if (!n) {
        if (g_playing) linkTell(8, 0, 0);
        g_playing = false;
        return ST_OK;
    }
    if (n > ROOM / 2) return ST_INVALID_PARAMETER;
    if (!g_playing) {
        g_playing = true;
        linkTell(8, 1, 0);
    }
    Ring* r = g_ring;
    i64 moved = now100ns();
    static i64 due;
    for (u32 last = r->read; r->written - last + n > AHEAD;) {
        if (g_alone) {
            i64 now = now100ns();
            if (due < now - 1000000) due = now;
            due += n * 10000000ll / RATE;
            if (due > now) usleep((due - now) / 10);
            last = r->read = last + n;
            continue;
        }
        timespec t = {0, 5000000};
        syscall(__NR_futex, &r->read, 0 /* FUTEX_WAIT, between processes */, last, &t, nullptr, 0);
        if (r->read != last) last = r->read, moved = now100ns();
        else if (r->resting) moved = now100ns();
        else if (now100ns() - moved > 20000000) {
            logf("vindu: nobody plays the sound");
            g_alone = true;
        }
    }
    const u8* from = G<u8>(a[0]);
    u8* to = reinterpret_cast<u8*>(r) + 4096;
    for (u32 at = r->written % ROOM, left = n; left;) {
        u32 k = std::min(left, ROOM - at);
        memcpy(to + at * 4, from, k * 4);
        from += k * 4, left -= k, at = 0;
    }
    __sync_synchronize();
    r->written += n;
    if (a[2]) *G<u32>(a[2]) = r->written - r->read + r->latency;
    return ST_OK;
}
