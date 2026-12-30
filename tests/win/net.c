/* Winsock by itself: one end of a connection to 127.0.0.1 and the other, in every way that programs wait. 20 is right; else the number of the first step that is not. */
#include <winsock2.h>
#include <ws2tcpip.h>
#include <mswsock.h>
#include <windows.h>

static int g_step;
#define STEP(x) do { g_step++; if (!(x)) return g_step; } while (0)
static char g_big[300000], g_got[300000];

static int play(void) {
    static WSADATA d;
    struct sockaddr_in a, b;
    int n = sizeof a, i, got;
    u_long on = 1;
    SOCKET l, c, s, u, v;
    fd_set r, w;
    struct timeval t = {5, 0};
    WSABUF buf;
    WSAOVERLAPPED o;
    WSANETWORKEVENTS e;
    DWORD k, flags, key;
    OVERLAPPED *po;
    HANDLE ev, port;
    STEP(!WSAStartup(MAKEWORD(2, 2), &d));                                                               /* 1 */
    l = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    STEP(l != INVALID_SOCKET);
    a.sin_family = AF_INET, a.sin_port = 0, a.sin_addr.s_addr = 0x0100007F;
    for (i = 0; i < 8; i++) a.sin_zero[i] = 0;
    STEP(!bind(l, (struct sockaddr *)&a, sizeof a) && !getsockname(l, (struct sockaddr *)&a, &n) && a.sin_port && a.sin_addr.s_addr == 0x0100007F);
    STEP(!listen(l, 5));
    c = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    STEP(!ioctlsocket(c, FIONBIO, &on));                                                                 /* 5 */
    STEP(connect(c, (struct sockaddr *)&a, sizeof a) == 0 || WSAGetLastError() == WSAEWOULDBLOCK);
    n = sizeof b;
    s = accept(l, (struct sockaddr *)&b, &n);
    STEP(s != INVALID_SOCKET && b.sin_addr.s_addr == 0x0100007F);
    w.fd_count = 1, w.fd_array[0] = c;
    STEP(select(0, NULL, &w, NULL, &t) == 1 && w.fd_count == 1 && w.fd_array[0] == c);
    STEP(recv(c, g_got, 10, 0) == -1 && WSAGetLastError() == WSAEWOULDBLOCK);
    STEP(send(s, "hello", 5, 0) == 5);                                                                   /* 10 */
    r.fd_count = 1, r.fd_array[0] = c;
    STEP(select(0, &r, NULL, NULL, &t) == 1 && recv(c, g_got, 10, 0) == 5 && g_got[0] == 'h' && g_got[4] == 'o');
    t.tv_sec = 0, t.tv_usec = 50000, r.fd_count = 1, r.fd_array[0] = c;
    STEP(select(0, &r, NULL, NULL, &t) == 0);
    /* an event: something to read, then the end */
    ev = WSACreateEvent();
    STEP(!WSAEventSelect(c, ev, FD_READ | FD_CLOSE) && send(s, "again", 5, 0) == 5 && WSAWaitForMultipleEvents(1, &ev, FALSE, 5000, FALSE) == 0 &&
         !WSAEnumNetworkEvents(c, ev, &e) && e.lNetworkEvents == FD_READ && recv(c, g_got, 10, 0) == 5);
    /* overlapped, with an event of its own */
    ZeroMemory(&o, sizeof o);
    o.hEvent = WSACreateEvent();
    buf.buf = g_got, buf.len = 100, flags = 0;
    STEP(WSARecv(s, &buf, 1, &k, &flags, &o, NULL) == -1 && WSAGetLastError() == WSA_IO_PENDING && send(c, "async", 5, 0) == 5 &&
         WSAGetOverlappedResult(s, &o, &k, TRUE, &flags) && k == 5 && g_got[4] == 'c');
    /* by a completion port; more than a socket takes at once */
    port = CreateIoCompletionPort((HANDLE)s, NULL, 77, 0);
    STEP(port != NULL);                                                                                  /* 15 */
    for (i = 0; i < sizeof g_big; i++) g_big[i] = (char)(i * 7);
    ZeroMemory(&o, sizeof o);
    buf.buf = g_big, buf.len = sizeof g_big;
    i = WSASend(s, &buf, 1, &k, 0, &o, NULL);
    STEP(i == 0 || WSAGetLastError() == WSA_IO_PENDING);
    on = 0;
    WSAEventSelect(c, NULL, 0), ioctlsocket(c, FIONBIO, &on);
    for (got = 0; got < sizeof g_big; got += n) if ((n = recv(c, g_got + got, sizeof g_got - got, 0)) <= 0) break;
    for (i = 0; i < got && g_got[i] == g_big[i]; i++) {}
    STEP(i == sizeof g_big);
    STEP(GetQueuedCompletionStatus(port, &k, &key, &po, 5000) && k == sizeof g_big && key == 77 && po == (OVERLAPPED *)&o);
    STEP(!shutdown(s, SD_SEND) && recv(c, g_got, 10, 0) == 0 && !closesocket(s) && !closesocket(c) && !closesocket(l));
    /* messages */
    u = socket(AF_INET, SOCK_DGRAM, 0), v = socket(AF_INET, SOCK_DGRAM, 0);
    a.sin_port = 0, n = sizeof a;
    bind(u, (struct sockaddr *)&a, sizeof a), getsockname(u, (struct sockaddr *)&a, &n);
    n = sizeof b;
    STEP(sendto(v, "message", 7, 0, (struct sockaddr *)&a, sizeof a) == 7 && recvfrom(u, g_got, 100, 0, (struct sockaddr *)&b, &n) == 7 && b.sin_port && g_got[6] == 'e');
    return g_step;                                                                                       /* 20 */
}
void start(void) { ExitProcess(play()); }
