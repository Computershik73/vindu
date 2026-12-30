// Windows' services that an app cannot do without, run in the app's own process: a small services.exe and svchost.exe.
// Whoever opens a service here and starts it has its DLL loaded and its ServiceMain called on a thread of this process.
#include "../vindu.h"
#include <winsvc.h>

struct Service {
    Service *next;
    WCHAR name[64];
    SERVICE_STATUS status;
    LPHANDLER_FUNCTION_EX handler;
    void *context;
    bool started;
};
static Service *g_services;
static SRWLOCK g_lock = SRWLOCK_INIT;
static const SC_HANDLE MANAGER = reinterpret_cast<SC_HANDLE>(0x5C40);

static Service *find(LPCWSTR name) {
    AcquireSRWLockExclusive(&g_lock);
    Service *s = g_services;
    while (s && CompareStringOrdinal(s->name, -1, name, -1, TRUE) != CSTR_EQUAL) s = s->next;
    if (!s) {
        s = static_cast<Service *>(HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof *s));
        lstrcpynW(s->name, name, ARRAYSIZE(s->name));
        s->status.dwServiceType = SERVICE_WIN32_SHARE_PROCESS;
        s->status.dwCurrentState = SERVICE_STOPPED;
        s->next = g_services;
        g_services = s;
    }
    ReleaseSRWLockExclusive(&g_lock);
    return s;
}

static bool parameter(LPCWSTR service, LPCWSTR value, WCHAR *out, DWORD chars) {
    WCHAR key[200];
    HKEY k;
    DWORD n = chars * sizeof(WCHAR);
    lstrcpyW(key, L"SYSTEM\\CurrentControlSet\\Services\\");
    lstrcatW(key, service);
    lstrcatW(key, L"\\Parameters");
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, key, 0, KEY_READ, &k)) return false;
    LONG e = RegGetValueW(k, nullptr, value, RRF_RT_REG_SZ | RRF_RT_REG_EXPAND_SZ, nullptr, out, &n);
    RegCloseKey(k);
    return !e;
}

extern "C" void startAndWait(LPCWSTR name);

static LONG WINAPI nothing() { return 0; }

// A service asks whether its process serves RPC already and, if not, begins to. In Windows it is alone in doing so; here several start at once
// in one process, and who comes second between the question and the act would take that for a failure.
static LONG (WINAPI *g_listen)(UINT least, UINT most, UINT dontWait);
static LONG WINAPI listenToo(UINT least, UINT most, UINT dontWait) {
    LONG e = g_listen(least, most, dontWait);
    return e == RPC_S_ALREADY_LISTENING ? 0 : e;
}
static void shareListening(HMODULE m) {
    BYTE *b = reinterpret_cast<BYTE *>(m);
    auto nt = reinterpret_cast<IMAGE_NT_HEADERS *>(b + reinterpret_cast<IMAGE_DOS_HEADER *>(b)->e_lfanew);
    DWORD at = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT].VirtualAddress;
    if (!at) return;
    for (auto d = reinterpret_cast<IMAGE_IMPORT_DESCRIPTOR *>(b + at); d->Name; d++) {
        if (lstrcmpiA(reinterpret_cast<char *>(b + d->Name), "rpcrt4.dll") || !d->OriginalFirstThunk) continue;
        auto names = reinterpret_cast<IMAGE_THUNK_DATA *>(b + d->OriginalFirstThunk), given = reinterpret_cast<IMAGE_THUNK_DATA *>(b + d->FirstThunk);
        for (; names->u1.AddressOfData; names++, given++) {
            if (IMAGE_SNAP_BY_ORDINAL(names->u1.Ordinal) || lstrcmpA(reinterpret_cast<IMAGE_IMPORT_BY_NAME *>(b + names->u1.AddressOfData)->Name, "RpcServerListen")) continue;
            DWORD was;
            if (reinterpret_cast<void *>(given->u1.Function) == reinterpret_cast<void *>(listenToo)) return;
            if (!VirtualProtect(given, sizeof *given, PAGE_READWRITE, &was)) return;
            g_listen = reinterpret_cast<decltype(g_listen)>(given->u1.Function);
            given->u1.Function = reinterpret_cast<DWORD>(listenToo);
            VirtualProtect(given, sizeof *given, was, &was);
        }
    }
}

// Services whose work is done elsewhere here (guest/mmdevapi mixes the sound): they run, and that is all.
static bool hollow(LPCWSTR name) {
    static const LPCWSTR all[] = {L"AudioSrv", L"AudioEndpointBuilder", L"PhoneAudioSvc", L"MediaService"};
    for (LPCWSTR n : all) if (CompareStringOrdinal(name, -1, n, -1, TRUE) == CSTR_EQUAL) return true;
    return false;
}

void soundService();  // sound.cpp

static DWORD WINAPI host(void *p) {
    Service *s = static_cast<Service *>(p);
    WCHAR dll[MAX_PATH], entry[64];
    char main[64] = "ServiceMain";
    if (!parameter(s->name, L"ServiceDll", dll, ARRAYSIZE(dll))) {
        vlog("vindurt: the service %S has no DLL in the registry", s->name);
        s->status.dwCurrentState = SERVICE_STOPPED;
        return 1;
    }
    if (parameter(s->name, L"ServiceMain", entry, ARRAYSIZE(entry))) WideCharToMultiByte(CP_ACP, 0, entry, -1, main, sizeof main, nullptr, nullptr);
    auto is = [&](LPCWSTR name) { return CompareStringOrdinal(s->name, -1, name, -1, TRUE) == CSTR_EQUAL; };
    if (is(L"DcomLaunch")) lstrcpyW(dll, L"C:\\Windows\\System32\\dcomlaunch.dll");  // another image of rpcss.dll (core/nt/files.cpp)
    WCHAR needs[400];
    DWORD n = sizeof needs;
    HKEY k;
    lstrcpyW(entry, L"");
    WCHAR key[200] = L"SYSTEM\\CurrentControlSet\\Services\\";
    lstrcatW(key, s->name);
    if (!RegOpenKeyExW(HKEY_LOCAL_MACHINE, key, 0, KEY_READ, &k)) {
        if (!RegGetValueW(k, nullptr, L"DependOnService", RRF_RT_REG_MULTI_SZ, nullptr, needs, &n))
            for (WCHAR *d = needs; *d; d += lstrlenW(d) + 1) startAndWait(d);
        RegCloseKey(k);
    }
    if (!is(L"RpcEptMapper") && !is(L"DcomLaunch")) startAndWait(L"RpcEptMapper");  // whoever serves RPC says its endpoints there
    HMODULE m = LoadLibraryExW(dll, nullptr, 0);
    if (m) shareListening(m);
    auto push = m ? reinterpret_cast<void(WINAPI *)(void *)>(GetProcAddress(m, "SvchostPushServiceGlobals")) : nullptr;
    auto start = m ? reinterpret_cast<LPSERVICE_MAIN_FUNCTIONW>(GetProcAddress(m, main)) : nullptr;
    vlog("vindurt: the service %S from %S: %s", s->name, dll, start ? "started" : "cannot be loaded");
    if (!start) {
        s->status.dwCurrentState = SERVICE_STOPPED;
        return 1;
    }
    if (push) {  // SVCHOST_GLOBAL_DATA: eighteen SIDs, then svchost's helpers, which all have nothing to do here
        static void *globals[128];
        static BYTE world[] = {1, 1, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0};
        for (int i = 0; i < 128; i++) globals[i] = i < 18 ? static_cast<void *>(world) : reinterpret_cast<void *>(nothing);
        push(globals);
    }
    if (is(L"DcomLaunch")) soundService();  // (it starts in every app, before there is anything to play)
    LPWSTR args[] = {s->name, nullptr};
    start(1, args);
    vlog("vindurt: ServiceMain of %S came back, state %u, error %u", s->name, s->status.dwCurrentState, s->status.dwWin32ExitCode);
    return 0;
}

extern "C" {
SC_HANDLE WINAPI OpenSCManagerW(LPCWSTR, LPCWSTR, DWORD) { return MANAGER; }
SC_HANDLE WINAPI OpenServiceW(SC_HANDLE, LPCWSTR name, DWORD) {
    WCHAR dll[MAX_PATH];
    if (!parameter(name, L"ServiceDll", dll, ARRAYSIZE(dll))) {
        vlog("vindurt: no service %S", name);
        SetLastError(ERROR_SERVICE_DOES_NOT_EXIST);
        return nullptr;
    }
    Service *s = find(name);
    if (hollow(name)) s->started = true, s->status.dwCurrentState = SERVICE_RUNNING;  // (as at every start of a phone)
    return reinterpret_cast<SC_HANDLE>(s);
}
BOOL WINAPI CloseServiceHandle(SC_HANDLE) { return TRUE; }
BOOL WINAPI StartServiceW(SC_HANDLE h, DWORD, LPCWSTR *) {
    Service *s = reinterpret_cast<Service *>(h);
    AcquireSRWLockExclusive(&g_lock);
    bool was = s->started;
    s->started = true;
    if (!was) s->status.dwCurrentState = hollow(s->name) ? SERVICE_RUNNING : SERVICE_START_PENDING;
    static HANDLE all;  // "the services that start by themselves have started", which some wait for
    if (!all) all = CreateEventW(nullptr, TRUE, TRUE, L"Global\\SC_AutoStartComplete");
    ReleaseSRWLockExclusive(&g_lock);
    if (was) {
        SetLastError(ERROR_SERVICE_ALREADY_RUNNING);
        return FALSE;
    }
    if (hollow(s->name)) return TRUE;
    CloseHandle(CreateThread(nullptr, 0, host, s, 0, nullptr));
    return TRUE;
}
BOOL WINAPI QueryServiceStatus(SC_HANDLE h, LPSERVICE_STATUS o) {
    *o = reinterpret_cast<Service *>(h)->status;
    return TRUE;
}
BOOL WINAPI QueryServiceStatusEx(SC_HANDLE h, SC_STATUS_TYPE, LPBYTE o, DWORD n, LPDWORD need) {
    *need = sizeof(SERVICE_STATUS_PROCESS);
    if (n < sizeof(SERVICE_STATUS_PROCESS)) { SetLastError(ERROR_INSUFFICIENT_BUFFER); return FALSE; }
    SERVICE_STATUS_PROCESS *p = reinterpret_cast<SERVICE_STATUS_PROCESS *>(o);
    memcpy(p, &reinterpret_cast<Service *>(h)->status, sizeof(SERVICE_STATUS));
    p->dwProcessId = GetCurrentProcessId();
    p->dwServiceFlags = 0;
    return TRUE;
}
DWORD WINAPI WaitServiceState(SC_HANDLE h, DWORD states, DWORD ms, HANDLE cancel) {  // until it is in one of them: which
    Service *s = reinterpret_cast<Service *>(h);
    for (DWORD t = 0; ms == INFINITE || t < ms; t += 10) {
        if (states >> (s->status.dwCurrentState - 1) & 1) break;
        if (s->started && s->status.dwCurrentState == SERVICE_STOPPED) break;  // it is not here, or did not start: nothing more will come
        if (cancel ? WaitForSingleObject(cancel, 10) == WAIT_OBJECT_0 : (Sleep(10), false)) break;
    }
    return s->status.dwCurrentState;
}
void startAndWait(LPCWSTR name) {
    SC_HANDLE h = OpenServiceW(MANAGER, name, 0);
    if (!h) return;
    StartServiceW(h, 0, nullptr);
    for (int i = 0; i < 12; i++) {  // (a phone may be slow)
        DWORD now = WaitServiceState(h, SERVICE_NOTIFY_RUNNING | SERVICE_NOTIFY_STOPPED, 5000, nullptr);
        if (now == SERVICE_RUNNING || now == SERVICE_STOPPED) return;
        vlog("vindurt: the service %S is still in state %u", name, now);
    }
}
DWORD WINAPI SubscribeServiceChangeNotifications(SC_HANDLE, SC_EVENT_TYPE, PSC_NOTIFICATION_CALLBACK, PVOID, PSC_NOTIFICATION_REGISTRATION *r) {
    *r = reinterpret_cast<PSC_NOTIFICATION_REGISTRATION>(1);  // (none of them ever stops)
    return ERROR_SUCCESS;
}
VOID WINAPI UnsubscribeServiceChangeNotifications(PSC_NOTIFICATION_REGISTRATION) {}
SERVICE_STATUS_HANDLE WINAPI RegisterServiceCtrlHandlerExW(LPCWSTR name, LPHANDLER_FUNCTION_EX f, LPVOID c) {
    Service *s = find(name);
    s->handler = f;
    s->context = c;
    return reinterpret_cast<SERVICE_STATUS_HANDLE>(s);
}
BOOL WINAPI SetServiceStatus(SERVICE_STATUS_HANDLE h, LPSERVICE_STATUS n) {
    Service *s = reinterpret_cast<Service *>(h);
    if (s->status.dwCurrentState != n->dwCurrentState) vlog("vindurt: the service %S is in state %u, error %u (%x)", s->name, n->dwCurrentState, n->dwWin32ExitCode, n->dwServiceSpecificExitCode);
    s->status = *n;
    return TRUE;
}
}
