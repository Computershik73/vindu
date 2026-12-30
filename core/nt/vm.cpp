// The guest's address space: what NtAllocateVirtualMemory and its kin see. Everything of the guest lies under 2 GB, as
// on the phone; the host's own memory in that range (its libraries, on some systems) is stepped around.
#include <map>
#include <errno.h>
#include <sys/mman.h>

#include <algorithm>

#include "nt.h"

#ifndef MAP_FIXED_NOREPLACE
#define MAP_FIXED_NOREPLACE 0x100000
#endif

static std::map<gva, Region> g_regions;
static const gva LOW = 0x00100000, TOP = 0x7FFE0000;

// The map changes under g_lock. Signals ask of it at any moment, from threads that have no lock and cannot take that one: whether
// an address is the guest's they read out of a table, and a guard page is looked up under a lock of the map's own.
static volatile u8 g_guest[0x8000];  // by 64 KB
static pthread_mutex_t g_mapLock = PTHREAD_MUTEX_INITIALIZER;
struct MapLock {
    MapLock() { pthread_mutex_lock(&g_mapLock); }
    ~MapLock() { pthread_mutex_unlock(&g_mapLock); }
};
static void noteGuest(gva from, u32 size) {  // g_mapLock held, the map being as it is to be
    for (u32 slot = from >> 16; slot <= (from + size - 1) >> 16 && slot < sizeof g_guest; slot++) {
        auto it = g_regions.lower_bound((slot + 1) << 16);
        g_guest[slot] = it != g_regions.begin() && (--it, it->first + it->second.size > slot << 16);
    }
}

static int hostProt(u32 p) {
    if (p & PG_GUARD) return PROT_NONE;
    switch (p & 0xFF) {
    case PG_R: return PROT_READ;
    case PG_RW: case PG_WC: return PROT_READ | PROT_WRITE;
    case PG_X: case PG_RX: return PROT_READ | PROT_EXEC;
    case PG_RWX: case PG_XWC: return PROT_READ | PROT_WRITE | PROT_EXEC;
    }
    return PROT_NONE;
}

static bool mapAt(gva at, u32 size, int prot) {
    void* p = mmap(G<void>(at), size, prot, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE | MAP_FIXED_NOREPLACE, -1, 0);
    if (p == MAP_FAILED) return false;
    if (p == G<void>(at)) return true;
    munmap(p, size);  // a kernel before 4.17 took the address for a wish
    return false;
}

gva vmReserve(gva want, u32 size, u32 prot, u32 type, bool commit, bool exact, gva top) {
    size = (size + 0xFFF) & ~0xFFFu;
    if (!size || size > TOP) return 0;
    int hp = commit ? hostProt(prot) : PROT_NONE;
    gva got = 0;
    if (want) {
        gva at = want & ~0xFFFFu;
        gva end = (want + size + 0xFFF) & ~0xFFFu;
        if (end <= TOP + 0x10000 && end > at) {
            auto it = g_regions.lower_bound(end);
            bool clear = it == g_regions.begin() || (--it, it->first + it->second.size <= at);
            if (clear && mapAt(at, end - at, hp)) {
                got = at;
                size = end - at;
            }
        }
        if (!got && exact) return 0;
    }
    if (!got) {
        // From the top down, in steps of what is in the way: Windows' own DLLs like it high, and low memory stays
        // whole for the images that want their preferred base.
        gva end = top ? top : TOP;
        auto it = g_regions.lower_bound(end);
        while (!got) {
            gva floor = LOW;
            gva ceiling = end;
            if (it != g_regions.begin()) {
                auto before = std::prev(it);
                floor = std::max(LOW, before->first + before->second.size);
            }
            while (ceiling > floor && ceiling - floor >= size) {
                gva at = (ceiling - size) & ~0xFFFFu;
                if (at < floor) break;
                if (mapAt(at, size, hp)) {
                    got = at;
                    break;
                }
                ceiling = at;  // the host is there
            }
            if (got || it == g_regions.begin()) break;
            it = std::prev(it);
            end = it->first;
        }
    }
    if (!got) return 0;
    MapLock hold;
    Region& r = g_regions[got];
    r.base = got;
    r.size = size;
    r.prot = prot;
    r.type = type;
    r.pages.assign(size >> 12, commit ? prot : 0);
    noteGuest(got, size);
    return got;
}

Region* vmFind(gva a) {
    auto it = g_regions.upper_bound(a);
    if (it == g_regions.begin()) return nullptr;
    --it;
    return a - it->first < it->second.size ? &it->second : nullptr;
}

gva vmNextUsed(gva a) {
    auto it = g_regions.upper_bound(a);
    return it == g_regions.end() ? 0x7FFF0000 : it->first;
}

bool vmIsGuest(gva a) { return a < 0x80000000u && g_guest[a >> 16]; }

static Region* span(gva* at, u32* size) {
    gva end = *at + *size;
    *at &= ~0xFFFu;
    end = (end + 0xFFF) & ~0xFFFu;
    *size = end - *at;
    Region* r = vmFind(*at);
    return r && *size && end - r->base <= r->size ? r : nullptr;
}

u32 vmCommit(gva at, u32 size, u32 prot) {
    Region* r = span(&at, &size);
    if (!r) return ST_CONFLICTING_ADDRESSES;
    if (mprotect(G<void>(at), size, hostProt(prot))) return ST_NO_MEMORY;
    for (u32 i = (at - r->base) >> 12, n = size >> 12; n--; i++) r->pages[i] = prot;
    return ST_OK;
}

u32 vmDecommit(gva at, u32 size) {
    Region* r = vmFind(at);
    if (r && !size) size = r->base + r->size - at;
    r = span(&at, &size);
    if (!r) return ST_NOT_MAPPED_VIEW;
    if (mmap(G<void>(at), size, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE | MAP_FIXED, -1, 0) == MAP_FAILED)
        return ST_NO_MEMORY;
    for (u32 i = (at - r->base) >> 12, n = size >> 12; n--; i++) r->pages[i] = 0;
    return ST_OK;
}

u32 vmRelease(gva base) {
    auto it = g_regions.find(base);
    if (it == g_regions.end()) return ST_NOT_MAPPED_VIEW;
    MapLock hold;
    u32 size = it->second.size;
    munmap(G<void>(base), size);
    g_regions.erase(it);
    noteGuest(base, size);
    return ST_OK;
}

// A part of a region goes and what is left on its sides becomes regions of their own: heaps are aligned so.
u32 vmReleasePart(gva at, u32 size) {
    Region* r = span(&at, &size);
    if (!r) return 0xC000009F;  // STATUS_UNABLE_TO_FREE_VM
    Region whole = *r;
    gva end = whole.base + whole.size;
    MapLock hold;
    g_regions.erase(whole.base);
    munmap(G<void>(at), size);
    auto keep = [&](gva from, gva to) {
        if (from >= to) return;
        Region& k = g_regions[from];
        k = whole;
        k.base = from;
        k.size = to - from;
        k.pages.assign(whole.pages.begin() + ((from - whole.base) >> 12), whole.pages.begin() + ((to - whole.base) >> 12));
    };
    keep(whole.base, at);
    keep(at + size, end);
    noteGuest(whole.base, whole.size);
    return ST_OK;
}

u32 vmProtect(gva at, u32 size, u32 prot, u32* old) {
    Region* r = span(&at, &size);
    if (!r) return ST_CONFLICTING_ADDRESSES;
    u32 i = (at - r->base) >> 12, n = size >> 12;
    for (u32 k = 0; k < n; k++)
        if (!r->pages[i + k]) return 0xC000002D;  // STATUS_NOT_COMMITTED
    // Written to since it was made writable, as it will have been, a page of an image is an ordinary one: iertutil.dll ends the process if it is told otherwise.
    static std::map<gva, u32> made;
    if (old) *old = r->pages[i] == PG_WC && made.count(at) ? static_cast<u32>(PG_RW) : r->pages[i];
    for (u32 k = 0; k < n; k++) {
        if (r->type == MEM_IMAGE_ && prot == PG_RW) made[at + (k << 12)] = 1;
        else if (!made.empty()) made.erase(at + (k << 12));
    }
    if (r->type == MEM_IMAGE_) {  // a page of an image is the process's own once written to
        if (prot == PG_RW) prot = PG_WC;
        if (prot == PG_RWX) prot = PG_XWC;
    }
    if (mprotect(G<void>(at), size, hostProt(prot))) return ST_ACCESS_DENIED;
    if (hostProt(prot) & PROT_EXEC) __builtin___clear_cache(G<char>(at), G<char>(at + size));
    while (n--) r->pages[i++] = prot;
    return ST_OK;
}

bool vmGuardHit(gva a) {
    if (!vmIsGuest(a)) return false;
    MapLock hold;
    Region* r = vmFind(a);
    if (!r) return false;
    u16& p = r->pages[(a - r->base) >> 12];
    if (!(p & PG_GUARD)) return false;
    p &= ~PG_GUARD;
    mprotect(G<void>(a & ~0xFFFu), 0x1000, hostProt(p));
    return true;
}
