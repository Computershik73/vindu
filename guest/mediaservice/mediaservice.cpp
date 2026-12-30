// Vindu's own MediaService.dll. On a phone it is the way to a service that knows what every app plays, for the buttons over the lock screen.
// Windows.Media.TransportControls makes one object of it for an app's SystemMediaTransportControls and keeps its properties there.
#include "../vindurt/rt.h"

void *__cdecl operator new(size_t n) { return HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, n); }
void __cdecl operator delete(void *p) noexcept { HeapFree(GetProcessHeap(), 0, p); }
void __cdecl operator delete(void *p, size_t) noexcept { HeapFree(GetProcessHeap(), 0, p); }

// Both of its interfaces are Microsoft's own. Seen in use: of the first 3 (the name of an event that says that
// a button was pressed), 8 (a property, its value to come), 9 (a property, its
// value); of the second 8 and 24, which tell of something.
struct App {
    void *const *table, *const *table2;
    LONG refs;
    int values[64];
};
static App *self(void *p, bool second) { return reinterpret_cast<App *>(static_cast<BYTE *>(p) - (second ? sizeof(void *) : 0)); }
extern void *const g_first[], *const g_second[];

static HRESULT query(App *a, REFIID i, void **o) {
    static const IID second = {0x4a783b80, 0xbed0, 0x4417, {0xb7, 0xcf, 0x7f, 0x3b, 0x3d, 0x62, 0xf0, 0x8c}};
    if (i == __uuidof(IUnknown)) *o = &a->table;
    else if (i == second) *o = &a->table2;
    else { *o = nullptr; return refuse("the app's transport controls", i); }
    InterlockedIncrement(&a->refs);
    return S_OK;
}
static ULONG release(App *a) { ULONG r = InterlockedDecrement(&a->refs); if (!r) delete a; return r; }
static HRESULT __stdcall query1(void *p, REFIID i, void **o) { return query(self(p, false), i, o); }
static HRESULT __stdcall query2(void *p, REFIID i, void **o) { return query(self(p, true), i, o); }
static ULONG __stdcall add1(void *p) { return InterlockedIncrement(&self(p, false)->refs); }
static ULONG __stdcall add2(void *p) { return InterlockedIncrement(&self(p, true)->refs); }
static ULONG __stdcall release1(void *p) { return release(self(p, false)); }
static ULONG __stdcall release2(void *p) { return release(self(p, true)); }
static HRESULT __stdcall value(void *p, UINT id, int *o) { *o = id < 64 ? self(p, false)->values[id] : 0; return S_OK; }
static HRESULT __stdcall setValue(void *p, UINT id, int v) { if (id < 64) self(p, false)->values[id] = v; return S_OK; }
static HRESULT __stdcall pressed(void *, LPCWSTR *name) {
    static const WCHAR event[] = L"VinduMediaButton";
    static HANDLE h;
    if (!h) h = CreateEventW(nullptr, FALSE, FALSE, event);
    *name = event;
    return h ? S_OK : E_FAIL;
}
template <int N> static HRESULT __stdcall other(void *, void *a, void *b) {
    vlog("mediaservice: method %d of the app's transport controls (%p, %p)", N, a, b);
    return E_NOTIMPL;
}
template <int N> static HRESULT __stdcall heard(void *, void *a, void *b) {
    vlog("mediaservice: the app's transport controls hear %d (%p, %p)", N, a, b);
    return S_OK;
}
#define F(f) reinterpret_cast<void *>(f)
#define EIGHT(f, n) F(f<n>), F(f<n + 1>), F(f<n + 2>), F(f<n + 3>), F(f<n + 4>), F(f<n + 5>), F(f<n + 6>), F(f<n + 7>)
void *const g_first[] = {F(query1), F(add1), F(release1), F(pressed), F(other<4>), F(other<5>), F(other<6>), F(other<7>), F(value), F(setValue),
                         F(other<10>), F(other<11>), F(other<12>), F(other<13>), F(other<14>), F(other<15>), EIGHT(other, 16), EIGHT(other, 24)};
void *const g_second[] = {F(query2), F(add2), F(release2), F(heard<3>), F(heard<4>), F(heard<5>), F(heard<6>), F(heard<7>), EIGHT(heard, 8), EIGHT(heard, 16), EIGHT(heard, 24)};

extern "C" HRESULT WINAPI CreateSMTCAppInstance(void **o) {
    App *a = new App;
    a->table = g_first, a->table2 = g_second, a->refs = 1;
    *o = &a->table;
    return S_OK;
}
extern "C" HRESULT WINAPI CreateMediaService(void **o) { *o = nullptr; return E_NOTIMPL; }
extern "C" HRESULT WINAPI CreateMediaSuspendControl(void **o) { *o = nullptr; return E_NOTIMPL; }
extern "C" HRESULT WINAPI CreateSMTCProviderInstance(void **o) { *o = nullptr; return E_NOTIMPL; }
extern "C" HRESULT WINAPI CreateSMTCProviderLegacyInstance(void **o) { *o = nullptr; return E_NOTIMPL; }
extern "C" HRESULT WINAPI DllGetClassObject(REFCLSID, REFIID, LPVOID *o) { *o = nullptr; return CLASS_E_CLASSNOTAVAILABLE; }
extern "C" HRESULT WINAPI DllCanUnloadNow() { return S_FALSE; }
extern "C" void *__stdcall missing(const char *what) { vlog("mediaservice: %s is asked for, and is not there yet", what); return nullptr; }
extern "C" BOOL WINAPI DllMain(HINSTANCE, DWORD, LPVOID) { return TRUE; }
