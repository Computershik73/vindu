/* emclient.dll, the app's side of the execution manager, which on a phone freezes the apps that are not in front. Here Android
   says when (NtVinduInput's kinds 9 and 10, which minuser takes): vinduPaused(TRUE) tells whoever registered. */
#include "../vindu.h"

typedef void (WINAPI *TOLD)(void *context);
static struct { TOLD f; void *context; } g_paused[8], g_resuming[8];

static HRESULT add(void *list, TOLD f, void *context) {
    struct { TOLD f; void *context; } *l = list;
    for (int i = 0; i < 8; i++)
        if (!InterlockedCompareExchangePointer((void **)&l[i].f, (void *)f, NULL)) { l[i].context = context; return S_OK; }
    return E_OUTOFMEMORY;
}
static HRESULT drop(void *list, TOLD f) {
    struct { TOLD f; void *context; } *l = list;
    for (int i = 0; i < 8; i++) if (l[i].f == f) l[i].f = NULL;
    return S_OK;
}
HRESULT WINAPI RegisterPausedHostCallback(TOLD f, void *context) { return add(g_paused, f, context); }
HRESULT WINAPI RegisterResumingHostCallback(TOLD f, void *context) { return add(g_resuming, f, context); }
HRESULT WINAPI DeregisterPausedHostCallback(TOLD f) { return drop(g_paused, f); }
HRESULT WINAPI DeregisterResumingHostCallback(TOLD f) { return drop(g_resuming, f); }
/* What the manager knows of the app: above all where its files are. Windows.Storage.ApplicationData of a phone asks for it here. */
typedef struct {
    BYTE unknown1[0x640];
    UINT major, minor;                  /* of the runtime: 6, 5 */
    BYTE unknown2[8];
    WCHAR install[260], data[260], store[260];  /* the package, its data, and the isolated store of the days of Silverlight */
    BYTE unknown3[0x14];
} HOST;
typedef LONG (WINAPI *TEXTOF)(UINT32 *n, PWSTR text);
static void make(const WCHAR *root, const WCHAR *sub) {
    WCHAR p[300];
    int i;
    lstrcpyW(p, root);
    if (sub) { lstrcatW(p, L"\\"); lstrcatW(p, sub); }
    for (i = 3; p[i]; i++) if (p[i] == '\\') { p[i] = 0; CreateDirectoryW(p, NULL); p[i] = '\\'; }
    CreateDirectoryW(p, NULL);
}
HRESULT WINAPI GetTaskHostInfo(HOST *h) {
    static const WCHAR *const folders[] = { L"LocalState", L"RoamingState", L"TempState", L"LocalCache", L"Settings", L"AC", L"SystemAppData" };
    UINT32 n = 128;
    WCHAR family[128];
    int i;
    C_ASSERT(sizeof(HOST) == 0xC7C);
    C_ASSERT(FIELD_OFFSET(HOST, data) == 0x858);
    HMODULE k = GetModuleHandleW(L"kernelbase.dll");
    TEXTOF name = (TEXTOF)GetProcAddress(k, "GetCurrentPackageFamilyName"), path = (TEXTOF)GetProcAddress(k, "GetCurrentPackagePath");
    LONG e = name(&n, family);
    if (e) { vlog("emclient: the app has no family name: %u", e); return E_FAIL; }
    memset(h, 0, sizeof *h);
    h->major = 6; h->minor = 5;
    n = 260;
    e = path(&n, h->install);
    if (e) vlog("emclient: where is the app: %u", e);
    lstrcpyW(h->data, L"C:\\Data\\Users\\DefApps\\APPDATA\\Local\\Packages\\");
    lstrcatW(h->data, family);
    for (i = 0; i < ARRAYSIZE(folders); i++) make(h->data, folders[i]);
    lstrcpyW(h->store, h->data);
    lstrcatW(h->store, L"\\LocalState");
    return S_OK;
}
HRESULT WINAPI GetHostInfo(void *info) { return E_FAIL; }
HRESULT WINAPI GetHostInfoPointer(void **info) { return E_FAIL; }
void WINAPI vinduPaused(BOOL now) {
    for (int i = 0; i < 8; i++) {
        TOLD f = now ? g_paused[i].f : g_resuming[i].f;
        if (f) f(now ? g_paused[i].context : g_resuming[i].context);
    }
}
BOOL WINAPI DllMain(HINSTANCE m, DWORD why, LPVOID r) { return TRUE; }
