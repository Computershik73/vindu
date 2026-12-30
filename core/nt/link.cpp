// The line to who shows the program: a pair of sockets that keeps messages apart (SOCK_SEQPACKET). On Android its other end is the
// activity's (android/jni/show.c), in the tests a script (tools/host.py). Pictures go through shared memory.
#include <errno.h>
#include <pthread.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#include <algorithm>

#include "host.h"

namespace {
enum : u32 { SLOTS = 3 };
// To the host: 1 the memory of the pictures (width, height, bytes in a row, pictures; its descriptor comes along), 2 a picture is ready
// (which), 3 the program has ended (its code), 4 Back was pressed and is not the app's affair,
// 5 the keyboard, 6 the screen is to stay on, 7 the memory of the sound (rate, frames of its ring; its descriptor), 8 there is sound (1) or no more (0),
// 9 a name to look up (its number, the protocol 4 or 6, its length; then the name). From it: HostInput; kind 7 has the new size in x and y and the density in id, kind 100 says
// that a picture (id) was shown.
struct Message { u32 kind, a, b, c, d; };
int g_line = -1;
pthread_mutex_t g_slotLock = PTHREAD_MUTEX_INITIALIZER;
pthread_cond_t g_slotFree = PTHREAD_COND_INITIALIZER;
bool g_busy[SLOTS];
Section* g_memory;
u8* g_pictures;
u32 g_width, g_height;

void send(const Message& m, int fd = -1) {
    iovec v = {const_cast<Message*>(&m), sizeof m};
    msghdr h{};
    h.msg_iov = &v, h.msg_iovlen = 1;
    alignas(cmsghdr) char room[CMSG_SPACE(sizeof(int))] = {};
    if (fd >= 0) {
        h.msg_control = room, h.msg_controllen = sizeof room;
        cmsghdr* c = CMSG_FIRSTHDR(&h);
        c->cmsg_level = SOL_SOCKET, c->cmsg_type = SCM_RIGHTS, c->cmsg_len = CMSG_LEN(sizeof(int));
        memcpy(CMSG_DATA(c), &fd, sizeof fd);
    }
    while (sendmsg(g_line, &h, MSG_NOSIGNAL) < 0 && errno == EINTR) {}
}
void present(const u8* bgra, u32 stride, u32 width, u32 height) {
    if (!g_pictures || width != g_width || height != g_height) {
        if (g_pictures) munmap(g_pictures, g_memory->size);
        if (g_memory) unref(g_memory);
        g_pictures = nullptr;
        g_memory = new Section;
        if (!plainSection(g_memory, static_cast<u64>(width) * 4 * height * SLOTS)) return;
        void* m = mmap(nullptr, g_memory->size, PROT_READ | PROT_WRITE, MAP_SHARED, g_memory->fd, 0);
        if (m == MAP_FAILED) return;
        g_pictures = static_cast<u8*>(m);
        g_width = width, g_height = height;
        pthread_mutex_lock(&g_slotLock);
        memset(g_busy, 0, sizeof g_busy);
        pthread_mutex_unlock(&g_slotLock);
        send({1, width, height, width * 4, SLOTS}, g_memory->fd);
    }
    pthread_mutex_lock(&g_slotLock);
    u32 slot;
    for (;;) {
        for (slot = 0; slot < SLOTS && g_busy[slot]; slot++) {}
        if (slot < SLOTS) break;
        pthread_cond_wait(&g_slotFree, &g_slotLock);
    }
    g_busy[slot] = true;
    pthread_mutex_unlock(&g_slotLock);
    u8* to = g_pictures + static_cast<size_t>(width) * 4 * height * slot;
    for (u32 y = 0; y < height; y++) memcpy(to + y * width * 4, bgra + y * stride, width * 4);
    send({2, slot, 0, 0, 0});
}
// Names that are being looked up: the host knows the phone's ways to do it (its settings, a VPN).
struct Question { u32 id; bool answered; std::vector<u8> addresses; int state = 0; };
pthread_cond_t g_answer = PTHREAD_COND_INITIALIZER;
std::vector<Question*> g_questions;  // under g_slotLock

void* reader(void*) {
    HostInput i;
    alignas(8) static u8 b[65536];
    for (;;) {
        ssize_t n = recv(g_line, b, sizeof b, 0);
        memcpy(&i, b, sizeof i);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) _exit(0);  // nobody shows the program any more
        if (n < static_cast<ssize_t>(sizeof i)) continue;
        if (i.kind == 100) {
            pthread_mutex_lock(&g_slotLock);
            if (i.id < SLOTS) g_busy[i.id] = false;
            pthread_cond_signal(&g_slotFree);
            pthread_mutex_unlock(&g_slotLock);
            continue;
        }
        if (i.kind == 101) {  // {101, its number, how many addresses, ...}, then 16 bytes of each
            pthread_mutex_lock(&g_slotLock);
            for (Question* q : g_questions)
                if (q->id == i.id) q->answered = true, q->addresses.assign(b + sizeof i, b + std::min<size_t>(n, sizeof i + i.x * 16));
            pthread_cond_broadcast(&g_answer);
            pthread_mutex_unlock(&g_slotLock);
            continue;
        }
        if (i.kind == 102) {  // {102, its number, 1 done or 0 not, how many bytes, ...}, then these
            pthread_mutex_lock(&g_slotLock);
            for (Question* q : g_questions)
                if (q->id == i.id) q->answered = true, q->state = i.x, q->addresses.assign(b + sizeof i, b + std::min<size_t>(n, sizeof i + i.y));
            pthread_cond_broadcast(&g_answer);
            pthread_mutex_unlock(&g_slotLock);
            memset(b, 0, n);
            continue;
        }
        if (i.kind == 12) {  // the network is another: whether it costs money (1), is a mobile one (2), is there at all (4)
            networkIs(i.id);
            continue;
        }
        if (i.kind == 7) g_host.width = i.x, g_host.height = i.y, g_host.dpi = i.id;
        if (i.kind == 9 || i.kind == 10) {
            g_host.away = i.kind == 9;
            if (!g_host.away) composeAgain();
        }
        hostInput(i);
    }
    return nullptr;
}
}  // namespace

void linkTo(int fd) {
    g_line = fd;
    g_host.present = present;
    pthread_t t;
    pthread_create(&t, nullptr, reader, nullptr);
    pthread_detach(t);
}
void linkTell(u32 kind, u32 a, u32 b) {
    if (g_line >= 0) send({kind, a, b, 0, 0});
}
bool linkSound(int fd, u32 rate, u32 room) {
    if (g_line >= 0) send({7, rate, room, 0, 0}, fd);
    return g_line >= 0;
}
static u32 g_asked;  // under g_slotLock
bool linkResolve(const char* name, u32 family, std::vector<u8>* addresses) {  // false: there is nobody to ask, or no answer in time
    if (g_line < 0) return false;
    Question q = {0, false, {}};
    size_t k = strlen(name);
    if (k > 1000) return false;
    u8 b[sizeof(Message) + 1001];
    pthread_mutex_lock(&g_slotLock);
    q.id = ++g_asked;
    g_questions.push_back(&q);
    Message m = {9, q.id, family, static_cast<u32>(k), 0};
    memcpy(b, &m, sizeof m), memcpy(b + sizeof m, name, k + 1);
    while (::send(g_line, b, sizeof m + k + 1, MSG_NOSIGNAL) < 0 && errno == EINTR) {}
    timespec until;
    clock_gettime(CLOCK_REALTIME, &until);
    until.tv_sec += 30;
    while (!q.answered && !pthread_cond_timedwait(&g_answer, &g_slotLock, &until)) {}
    g_questions.erase(std::remove(g_questions.begin(), g_questions.end(), &q), g_questions.end());
    pthread_mutex_unlock(&g_slotLock);
    *addresses = std::move(q.addresses);
    return q.answered;
}
int linkSeal(bool seal, const std::vector<u8>& in, std::vector<u8>* out) {
    if (g_line < 0) return SEAL_NOBODY;
    Question q = {0, false, {}};
    std::vector<u8> b(sizeof(Message) + in.size());
    pthread_mutex_lock(&g_slotLock);
    q.id = ++g_asked;
    g_questions.push_back(&q);
    Message m = {10, q.id, seal ? 1u : 2u, static_cast<u32>(in.size()), 0};
    memcpy(b.data(), &m, sizeof m);
    if (!in.empty()) memcpy(b.data() + sizeof m, in.data(), in.size());
    ssize_t sent;
    while ((sent = ::send(g_line, b.data(), b.size(), MSG_NOSIGNAL)) < 0 && errno == EINTR) {}
    memset(b.data(), 0, b.size());
    timespec until;
    clock_gettime(CLOCK_REALTIME, &until);
    until.tv_sec += 20;
    while (sent > 0 && !q.answered && !pthread_cond_timedwait(&g_answer, &g_slotLock, &until)) {}
    g_questions.erase(std::remove(g_questions.begin(), g_questions.end(), &q), g_questions.end());
    pthread_mutex_unlock(&g_slotLock);
    *out = std::move(q.addresses);
    return q.answered && q.state == 1 ? SEAL_DONE : SEAL_CANNOT;
}
void linkEnded(u32 code) {
    if (g_line >= 0) send({3, code, 0, 0, 0});
}
