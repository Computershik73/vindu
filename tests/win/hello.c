/* The first Windows program: no C runtime, only what the phone's KernelBase gives through the API sets. */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

static DWORD put(HANDLE h, const char *s) {
    DWORD n = 0, w = 0;
    while (s[n]) n++;
    WriteFile(h, s, n, &w, NULL);
    return w;
}
static void number(HANDLE h, const char *what, DWORD v) {
    char b[80];
    int i = 0, k = 0;
    char d[24];
    while (what[i]) b[i] = what[i], i++;
    do d[k++] = (char)('0' + (v % 10)), v /= 10; while (v);
    while (k) b[i++] = d[--k];
    b[i++] = '\n';
    b[i] = 0;
    put(h, b);
}
static DWORD WINAPI worker(void *p) {
    Sleep(20);
    InterlockedAdd((LONG *)p, 42);
    return 7;
}
void start(void) {
    HANDLE h = GetStdHandle(STD_OUTPUT_HANDLE);
    WCHAR path[260];
    char text[300];
    SYSTEM_INFO si;
    LONG sum = 0;
    DWORD code = 0, id;
    HANDLE t;
    void *m;
    put(h, "hello from ARM Windows code\n");
    if (GetModuleFileNameW(NULL, path, 260)) {
        WideCharToMultiByte(CP_UTF8, 0, path, -1, text, sizeof text, NULL, NULL);
        put(h, "module: "); put(h, text); put(h, "\n");
    }
    GetNativeSystemInfo(&si);
    number(h, "processor architecture: ", si.wProcessorArchitecture);
    m = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, 1000000);
    number(h, "a million bytes of heap: ", m != NULL);
    HeapFree(GetProcessHeap(), 0, m);
    t = CreateThread(NULL, 0, worker, &sum, 0, &id);
    number(h, "thread waited for: ", WaitForSingleObject(t, 5000) == WAIT_OBJECT_0);
    GetExitCodeThread(t, &code);
    number(h, "its exit code: ", code);
    number(h, "its sum: ", (DWORD)sum);
    __try {
        *(volatile int *)16 = 1;
        put(h, "no exception?\n");
    } __except (GetExceptionCode() == EXCEPTION_ACCESS_VIOLATION) {
        put(h, "access violation caught by __except\n");
    }
    ExitProcess(5);
}
