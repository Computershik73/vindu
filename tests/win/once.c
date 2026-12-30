/* Four threads begin the same thing at once (InitOnce, which lets the late ones wait at a keyed event). The exit code: 4 is right, 100 more for every time it was begun beyond the first. */
#include <windows.h>
static INIT_ONCE g_once = INIT_ONCE_STATIC_INIT;
static LONG g_begun, g_through, g_ready;
static BOOL CALLBACK begin(PINIT_ONCE o, PVOID p, PVOID *c) { InterlockedIncrement(&g_begun); Sleep(300); g_ready = 1; return TRUE; }
static DWORD WINAPI one(PVOID p) {
    if (InitOnceExecuteOnce(&g_once, begin, NULL, NULL) && g_ready) InterlockedIncrement(&g_through);
    return 0;
}
void start(void) {
    HANDLE h[4];
    for (int i = 0; i < 4; i++) h[i] = CreateThread(NULL, 0, one, NULL, 0, NULL);
    WaitForMultipleObjects(4, h, TRUE, 10000);
    ExitProcess(g_through + 100 * (g_begun - 1));
}
