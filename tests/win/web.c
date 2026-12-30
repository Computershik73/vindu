/* A name, a connection and a page, all by Winsock: "HTTP/1.1 200" of http://example.com/. 5 is right; else the step that is not. */
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
static int play(void) {
    static WSADATA d;
    static char b[4000];
    struct addrinfo h, *all = NULL, *i;
    SOCKET s = INVALID_SOCKET;
    DWORD n = 0, w;
    int k;
    if (WSAStartup(MAKEWORD(2, 2), &d)) return 1;
    ZeroMemory(&h, sizeof h);
    h.ai_socktype = SOCK_STREAM;
    k = getaddrinfo("example.com", "80", &h, &all);
    if (k) return 100 + k % 100;
    for (i = all; i; i = i->ai_next, n++)
        if (s == INVALID_SOCKET) {
            s = socket(i->ai_family, i->ai_socktype, i->ai_protocol);
            if (connect(s, i->ai_addr, (int)i->ai_addrlen)) closesocket(s), s = INVALID_SOCKET;
        }
    freeaddrinfo(all);
    if (s == INVALID_SOCKET) return 3;
    send(s, "GET / HTTP/1.1\r\nHost: example.com\r\nConnection: close\r\n\r\n", 57, 0);
    int i7;
    for (n = 0; (k = recv(s, b + n, sizeof b - 1 - n, 0)) > 0 && n < sizeof b - 1;) {  /* to the page's end: some who stand between send neither the last piece nor the connection's end */
        n += k;
        b[n] = 0;
        for (i7 = 0; i7 + 7 <= n && !(b[i7] == '<' && b[i7 + 1] == '/' && b[i7 + 2] == 'h' && b[i7 + 3] == 't' && b[i7 + 4] == 'm' && b[i7 + 5] == 'l' && b[i7 + 6] == '>'); i7++) {}
        if (i7 + 7 <= n) break;
    }
    WriteFile(GetStdHandle(STD_OUTPUT_HANDLE), b, n > 200 ? 200 : n, &w, NULL);
    closesocket(s);
    return n > 100 && b[9] == '2' && b[10] == '0' && b[11] == '0' ? 5 : 4;
}
void start(void) { ExitProcess(play()); }
