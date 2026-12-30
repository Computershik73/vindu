// What Vindu's own Windows DLLs (guest/) ask for: the screen, touches and keys, a picture to show.
#include <stdio.h>
#include <stdlib.h>
#include <netdb.h>
#include <netinet/in.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#include "host.h"

Host g_host;

extern wstr g_appId;
SYS(NtVinduAppId) {  // where to, characters
    if (g_appId.empty() || g_appId.size() + 1 > a[1]) return ST_NOT_FOUND;
    memcpy(G<void>(a[0]), g_appId.c_str(), g_appId.size() * 2 + 2);
    return ST_OK;
}
SYS(NtVinduLog) {
    logf("%s", G<char>(a[0]));
    if (g_markAfter) markNow(G<char>(a[0]));
    return ST_OK;
}
SYS(NtVinduScreen) {
    u32* s = G<u32>(a[0]);
    s[0] = g_host.width;
    s[1] = g_host.height;
    s[2] = g_host.dpi;
    s[3] = 60;
    return ST_OK;
}

static std::vector<HostInput> g_queue;
static pthread_mutex_t g_inputLock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_inputCv = PTHREAD_COND_INITIALIZER;

void hostInput(const HostInput& i) {
    pthread_mutex_lock(&g_inputLock);
    // a finger's moves that nobody has taken yet are one move
    if (i.kind == 2 && !g_queue.empty() && g_queue.back().kind == 2 && g_queue.back().id == i.id) g_queue.back() = i;
    else g_queue.push_back(i);
    pthread_cond_signal(&g_inputCv);
    pthread_mutex_unlock(&g_inputLock);
}
SYS(NtVinduInput) {
    pthread_mutex_lock(&g_inputLock);
    while (g_queue.empty()) pthread_cond_wait(&g_inputCv, &g_inputLock);
    HostInput i = g_queue.front();
    g_queue.erase(g_queue.begin());
    pthread_mutex_unlock(&g_inputLock);
    memcpy(G<void>(a[0]), &i, sizeof i);
    return ST_OK;
}

SYS(NtVinduPresent) {  // bits, stride, width, height
    if (g_host.present) g_host.present(G<u8>(a[0]), a[1], a[2], a[3]);
    return ST_OK;
}

SYS(NtGdiGetCurrentDpiInfo) {  // monitor, 0x60 bytes. SHCore makes of it the scale that XAML and DisplayInformation work with
    u32* o = G<u32>(a[1]);
    memset(o, 0, 0x60);
    o[2] = o[3] = g_host.dpi * 100 / 96;                               // the scale in percent, of the monitor and of the system
    o[6] = g_host.width * 254 / 10 / g_host.dpi, o[7] = g_host.height * 254 / 10 / g_host.dpi;
    o[8] = g_host.width, o[9] = g_host.height;
    o[10] = o[11] = g_host.dpi * 5 / 3;                                // of the glass itself: a phone's points are finer than 1/96"
    return ST_OK;
}
SYS(NtVinduTell) {
    linkTell(a[0], a[1], a[2]);
    return ST_OK;
}

SYS(NtVinduResolve) {  // name, 4 or 6, addresses, room for how many, *how many
    std::string name = G<char>(a[0]);
    std::vector<u8> got;
    if (!linkResolve(name.c_str(), a[1], &got)) {
        addrinfo want{}, *all = nullptr;
        want.ai_family = a[1] == 6 ? AF_INET6 : AF_INET, want.ai_socktype = SOCK_STREAM;
        if (!getaddrinfo(name.c_str(), nullptr, &want, &all))
            for (addrinfo* i = all; i; i = i->ai_next) {
                u8 b[16] = {};
                if (a[1] == 6) memcpy(b, &reinterpret_cast<sockaddr_in6*>(i->ai_addr)->sin6_addr, 16);
                else memcpy(b, &reinterpret_cast<sockaddr_in*>(i->ai_addr)->sin_addr, 4);
                got.insert(got.end(), b, b + 16);
            }
        if (all) freeaddrinfo(all);
    }
    u32 n = std::min<u32>(got.size() / 16, a[3]);
    if (g_snaps || g_trace) logf("vindu: %s has %u addresses of %u", name.c_str(), n, a[1]);
    if (n) memcpy(G<void>(a[2]), got.data(), n * 16);
    *G<u32>(a[4]) = n;
    return n ? ST_OK : ST_NOT_FOUND;
}
// The phone's own addresses: those from which it would talk to the world. (To "connect" a socket for messages sends nothing.)
NetAddresses netAddresses() {
    NetAddresses o{};
    u32& flags = o.flags;
    if (g_host.network & 4) {
        for (int six = 0; six < 2; six++) {
            int s = socket(six ? AF_INET6 : AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0);
            if (s < 0) continue;
            sockaddr_in to{};
            sockaddr_in6 to6{};
            to.sin_family = AF_INET, to.sin_port = htons(53), to.sin_addr.s_addr = htonl(0x08080808);
            to6.sin6_family = AF_INET6, to6.sin6_port = htons(53);
            const u8 far[16] = {0x20, 1, 0x48, 0x60, 0x48, 0x60, 0, 0, 0, 0, 0, 0, 0, 0, 0x88, 0x88};
            memcpy(&to6.sin6_addr, far, 16);
            sockaddr_storage me;
            socklen_t n = sizeof me;
            if (!connect(s, six ? reinterpret_cast<sockaddr*>(&to6) : reinterpret_cast<sockaddr*>(&to), six ? sizeof to6 : sizeof to) && !getsockname(s, reinterpret_cast<sockaddr*>(&me), &n)) {
                flags |= six ? 2 : 1;
                if (six) memcpy(o.six, &reinterpret_cast<sockaddr_in6*>(&me)->sin6_addr, 16);
                else memcpy(o.four, &reinterpret_cast<sockaddr_in*>(&me)->sin_addr, 4);
            }
            close(s);
        }
        flags |= (g_host.network & 3) << 2;
    }
    return o;
}
static pthread_mutex_t g_netLock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_netOther = PTHREAD_COND_INITIALIZER;
static u32 g_netCount = 1;
void networkIs(u32 state) {
    pthread_mutex_lock(&g_netLock);
    g_host.network = state, g_netCount++;
    pthread_cond_broadcast(&g_netOther);
    pthread_mutex_unlock(&g_netLock);
}
SYS(NtVinduNet) {  // *VINDU_NET, the count to wait at
    pthread_mutex_lock(&g_netLock);
    while (a[1] && a[1] == g_netCount) pthread_cond_wait(&g_netOther, &g_netLock);
    u32 count = g_netCount;
    pthread_mutex_unlock(&g_netLock);
    NetAddresses n = netAddresses();
    n.count = count;
    memcpy(G<void>(a[0]), &n, sizeof n);
    return ST_OK;
}
