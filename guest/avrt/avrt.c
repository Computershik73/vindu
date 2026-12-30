/* Vindu's own avrt.dll. In Windows a driver (\Device\MMCSS) lifts the threads that say they play sound or video; here such a thread is just given a
   higher priority of its own. */
#include "../vindu.h"

static volatile LONG g_task;
static HANDLE begin(DWORD *index, int priority) {
    if (!index) { SetLastError(ERROR_INVALID_PARAMETER); return NULL; }
    if (!*index) *index = InterlockedIncrement(&g_task);  /* threads of one task share its number */
    SetThreadPriority(GetCurrentThread(), priority);
    return (HANDLE)(ULONG_PTR)(0x4D4D0000 | (*index & 0xFFFF));
}
HANDLE WINAPI AvSetMmThreadCharacteristicsW(LPCWSTR task, LPDWORD index) { return begin(index, THREAD_PRIORITY_HIGHEST); }
HANDLE WINAPI AvSetMmThreadCharacteristicsA(LPCSTR task, LPDWORD index) { return begin(index, THREAD_PRIORITY_HIGHEST); }
HANDLE WINAPI AvSetMmMaxThreadCharacteristicsW(LPCWSTR one, LPCWSTR two, LPDWORD index) { return begin(index, THREAD_PRIORITY_HIGHEST); }
HANDLE WINAPI AvSetMmMaxThreadCharacteristicsA(LPCSTR one, LPCSTR two, LPDWORD index) { return begin(index, THREAD_PRIORITY_HIGHEST); }
BOOL WINAPI AvRevertMmThreadCharacteristics(HANDLE h) { SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_NORMAL); return TRUE; }
BOOL WINAPI AvSetMmThreadPriority(HANDLE h, int priority) { return TRUE; }
BOOL WINAPI AvQuerySystemResponsiveness(HANDLE h, PULONG n) { *n = 20; return TRUE; }
BOOL WINAPI AvSetMultimediaMode(BOOL on) { return TRUE; }
BOOL WINAPI AvTaskIndexYield(DWORD index, void *x) { return TRUE; }
BOOL WINAPI AvTaskIndexYieldCancel(DWORD index, void *x) { return TRUE; }
HANDLE WINAPI AvCreateTaskIndex(LPCWSTR task, DWORD flags, LPDWORD index) {  /* a number for threads to come; its holder closes the handle */
    *index = InterlockedIncrement(&g_task);
    return CreateEventW(NULL, TRUE, FALSE, NULL);
}
void *__stdcall missing(const char *what) { vlog("avrt: %s is asked for, and is not there yet", what); return NULL; }
BOOL WINAPI DllMain(HINSTANCE i, DWORD why, LPVOID x) { return TRUE; }
