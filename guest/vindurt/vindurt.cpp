// vindurt.dll: what the service that starts apps (RPCSS and the shell's activation manager) is to a Windows app.
//
// An app says to combase "these are my classes" and waits to be told to show itself; a phone's shell then calls
// IActivatableApplication::ActivateApplication on the factory it registered. Here both sides are in one process: the
// registration comes to this DLL (core/nt points the API sets of combase here) and a thread of it makes the call.
#include "rt.h"
#include <roapi.h>
#include <roregistrationapi.h>
#include <winstring.h>
#include <windows.applicationmodel.activation.h>
#include <windows.system.h>
#include <windows.ui.core.h>
#include <windows.ui.core.corewindowfactory.h>
#include <corewindow.h>
#include <intrin.h>

using namespace ABI::Windows::ApplicationModel::Activation;
namespace WS = ABI::Windows::System;

void *__cdecl operator new(size_t n) { return HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, n); }
void __cdecl operator delete(void *p) noexcept { HeapFree(GetProcessHeap(), 0, p); }
void __cdecl operator delete(void *p, size_t) noexcept { HeapFree(GetProcessHeap(), 0, p); }
extern "C" int __cdecl _purecall() { return 0; }

extern "C" LPVOID __stdcall missing(const char *n) { vlog("vindurt: %s is asked for, and is not there yet", n); return nullptr; }

static HRESULT copy(HSTRING h, HSTRING *o) { return WindowsDuplicateString(h, o); }

class Splash final : public ISplashScreen {
    LONG refs = 1;
public:
    INSPECTABLE(L"Windows.ApplicationModel.Activation.SplashScreen")
    STDMETHODIMP QueryInterface(REFIID i, void **o) override {
        if (i == __uuidof(ISplashScreen) || i == __uuidof(IInspectable) || i == __uuidof(IUnknown) || i == __uuidof(IAgileObject)) {
            *o = static_cast<ISplashScreen *>(this);
            AddRef();
            return S_OK;
        }
        *o = nullptr;
        return refuse("Splash", i);
    }
    STDMETHODIMP get_ImageLocation(ABI::Windows::Foundation::Rect *r) override {
        VINDU_SCREEN s;
        NtVinduScreen(&s);
        r->X = r->Y = 0;
        r->Width = s.width * 96.f / s.dpi;
        r->Height = s.height * 96.f / s.dpi;
        return S_OK;
    }
    STDMETHODIMP add_Dismissed(__FITypedEventHandler_2_Windows__CApplicationModel__CActivation__CSplashScreen_IInspectable *, EventRegistrationToken *t) override { t->value = 1; return S_OK; }
    STDMETHODIMP remove_Dismissed(EventRegistrationToken) override { return S_OK; }
};

class LaunchArgs final : public ILaunchActivatedEventArgs, public ILaunchActivatedEventArgs2, public IActivatedEventArgs,
                         public IPrelaunchActivatedEventArgs, public IApplicationViewActivatedEventArgs {
    LONG refs = 1;
    HSTRING tile = nullptr;
    IUnknown *free = nullptr;
public:
    explicit LaunchArgs(HSTRING t) {
        WindowsDuplicateString(t, &tile);
        CoCreateFreeThreadedMarshaler(static_cast<ILaunchActivatedEventArgs *>(this), &free);
    }
    ~LaunchArgs() {
        WindowsDeleteString(tile);
        if (free) free->Release();
    }
    INSPECTABLE(L"Windows.ApplicationModel.Activation.LaunchActivatedEventArgs")
    STDMETHODIMP QueryInterface(REFIID i, void **o) override {
        *o = nullptr;
        if (i == __uuidof(ILaunchActivatedEventArgs) || i == __uuidof(IInspectable) || i == __uuidof(IUnknown) || i == __uuidof(IAgileObject)) *o = static_cast<ILaunchActivatedEventArgs *>(this);
        else if (i == __uuidof(ILaunchActivatedEventArgs2)) *o = static_cast<ILaunchActivatedEventArgs2 *>(this);
        else if (i == __uuidof(IActivatedEventArgs)) *o = static_cast<IActivatedEventArgs *>(this);
        else if (i == __uuidof(IPrelaunchActivatedEventArgs)) *o = static_cast<IPrelaunchActivatedEventArgs *>(this);
        else if (i == __uuidof(IApplicationViewActivatedEventArgs)) *o = static_cast<IApplicationViewActivatedEventArgs *>(this);
        else {
            if (i == __uuidof(IMarshal) && free) return free->QueryInterface(i, o);
            if (i != __uuidof(IMarshal)) vlog("vindurt: launch arguments: no interface %08x-%04x-%04x", i.Data1, i.Data2, i.Data3);
            return E_NOINTERFACE;
        }
        AddRef();
        return S_OK;
    }
    STDMETHODIMP get_Arguments(HSTRING *s) override { *s = nullptr; return S_OK; }
    STDMETHODIMP get_TileId(HSTRING *s) override { return copy(tile, s); }
    STDMETHODIMP get_TileActivatedInfo(ITileActivatedInfo **i) override { *i = nullptr; return S_OK; }
    STDMETHODIMP get_Kind(ActivationKind *k) override { *k = ActivationKind_Launch; return S_OK; }
    STDMETHODIMP get_PreviousExecutionState(ApplicationExecutionState *s) override { *s = ApplicationExecutionState_NotRunning; return S_OK; }
    STDMETHODIMP get_SplashScreen(ISplashScreen **s) override { *s = new Splash; return S_OK; }
    STDMETHODIMP get_PrelaunchActivated(boolean *b) override { *b = false; return S_OK; }
    STDMETHODIMP get_CurrentlyShownApplicationViewId(INT32 *i) override { *i = 0; return S_OK; }
};

// What the shell of a phone keeps for a window besides the window itself. The system's own is in CoreUIComponents and lives by the shell's
// server; there is no shell here, so nothing ever happens to it: events that do not come, requests that are heard and forgotten.
MIDL_INTERFACE("5c07ce95-02bc-4e04-be29-07977aed5186")
IPhoneWindow : public IUnknown {
    virtual HRESULT STDMETHODCALLTYPE add1(IUnknown *handler, EventRegistrationToken *t) = 0;
    virtual HRESULT STDMETHODCALLTYPE remove1(EventRegistrationToken t) = 0;
    virtual HRESULT STDMETHODCALLTYPE add2(IUnknown *handler, EventRegistrationToken *t) = 0;
    virtual HRESULT STDMETHODCALLTYPE remove2(EventRegistrationToken t) = 0;
    virtual HRESULT STDMETHODCALLTYPE add3(IUnknown *handler, EventRegistrationToken *t) = 0;
    virtual HRESULT STDMETHODCALLTYPE remove3(EventRegistrationToken t) = 0;
    virtual HRESULT STDMETHODCALLTYPE add4(IUnknown *handler, EventRegistrationToken *t) = 0;
    virtual HRESULT STDMETHODCALLTYPE remove4(EventRegistrationToken t) = 0;
    virtual HRESULT STDMETHODCALLTYPE client(IUnknown **client) = 0;
    virtual HRESULT STDMETHODCALLTYPE call12(ULONG_PTR a, ULONG_PTR b, ULONG_PTR c) = 0;
    virtual HRESULT STDMETHODCALLTYPE orientations(ULONG allowed) = 0;
    virtual HRESULT STDMETHODCALLTYPE call14(ULONG_PTR a, ULONG_PTR b, ULONG_PTR c) = 0;
    virtual HRESULT STDMETHODCALLTYPE call15(ULONG_PTR a, ULONG_PTR b, ULONG_PTR c) = 0;
    virtual HRESULT STDMETHODCALLTYPE call16(ULONG_PTR a, ULONG_PTR b) = 0;
    virtual HRESULT STDMETHODCALLTYPE name(HSTRING *name) = 0;
};
// The shell's end of a phone's window, which XAML (xamlpalwp.dll) tells about its text boxes and bars. Heard and answered with success.
class ShellClient {
    void *const *table;  // must be the first
    LONG refs = 1;
    static HRESULT STDMETHODCALLTYPE query(ShellClient *c, REFIID i, void **o) {
        *o = nullptr;
        if (i != __uuidof(IUnknown) && i != __uuidof(IAgileObject)) return refuse("ShellClient", i);
        *o = c;
        InterlockedIncrement(&c->refs);
        return S_OK;
    }
    static ULONG STDMETHODCALLTYPE add(ShellClient *c) { return InterlockedIncrement(&c->refs); }
    static ULONG STDMETHODCALLTYPE drop(ShellClient *c) { return InterlockedDecrement(&c->refs); }  // there is one, for ever
    static HRESULT STDMETHODCALLTYPE textBox(ShellClient *, const DWORD *t) {
        static bool shown;
        bool wanted = t[0] != 0;  // 0: none has the focus. On a phone it is the shell that brings the keyboard then
        if (wanted || shown) NtVinduTell(5, wanted, 0);
        shown = wanted;
        return S_OK;
    }
    template <int N> static __declspec(noinline) HRESULT STDMETHODCALLTYPE call(ShellClient *, ULONG_PTR a, ULONG_PTR b, ULONG_PTR c) {
        vlog("vindurt: the shell's client, method %d (%x, %x, %x)", N, a, b, c);
        return S_OK;
    }
#define S1(n) reinterpret_cast<void *>(&ShellClient::call<n>)
#define S8(n) S1(n), S1(n + 1), S1(n + 2), S1(n + 3), S1(n + 4), S1(n + 5), S1(n + 6), S1(n + 7)
    static void *const *methods() {
        static void *const t[] = {reinterpret_cast<void *>(&query), reinterpret_cast<void *>(&add), reinterpret_cast<void *>(&drop), S1(3), S1(4), S1(5), S1(6), S1(7),
                                  S1(8), S1(9), S1(10), reinterpret_cast<void *>(&textBox), S1(12), S1(13), S1(14), S1(15), S8(16), S8(24), S8(32), S8(40), S8(48), S8(56)};
        return t;
    }
#undef S8
#undef S1
public:
    ShellClient() : table(methods()) {}
    static IUnknown *get() {
        static ShellClient *one;
        if (!one) one = new ShellClient;
        InterlockedIncrement(&one->refs);
        return reinterpret_cast<IUnknown *>(one);
    }
};
// What ApplicationView tells of itself: its title, which a phone shows nowhere, and one word more.
MIDL_INTERFACE("2a3627ce-7cd2-4044-a368-e5aded9117e1")
IPhoneWindowTitle : public IUnknown {
    virtual HRESULT STDMETHODCALLTYPE put_Title(HSTRING title) = 0;
    virtual HRESULT STDMETHODCALLTYPE call4(ULONG_PTR a) = 0;
};
// Its main face, {ebbfa3db-...}, has 75 methods, most of them pairs of get and put for the looks of a title bar that a phone has not. They are
// a table here: what a getter gives is zeros of the right size, the rest is heard.
class PhoneWindow {
    void *const *table;  // must be the first
    class Shell final : public IPhoneWindow {
    public:
        PhoneWindow *w;
        HRESULT add(int n, EventRegistrationToken *t) { vlog("vindurt: the phone's window, event %d", n); if (t) t->value = n; return S_OK; }
        HRESULT heard(int n, ULONG_PTR a, ULONG_PTR b, ULONG_PTR c) { vlog("vindurt: the phone's window, call %d (%x, %x, %x)", n, a, b, c); return S_OK; }
        STDMETHODIMP QueryInterface(REFIID i, void **o) override { return w->query(i, o); }
        STDMETHODIMP_(ULONG) AddRef() override { return InterlockedIncrement(&w->refs); }
        STDMETHODIMP_(ULONG) Release() override { return w->release(); }
        STDMETHODIMP add1(IUnknown *, EventRegistrationToken *t) override { return add(1, t); }
        STDMETHODIMP remove1(EventRegistrationToken) override { return S_OK; }
        STDMETHODIMP add2(IUnknown *, EventRegistrationToken *t) override { return add(2, t); }
        STDMETHODIMP remove2(EventRegistrationToken) override { return S_OK; }
        STDMETHODIMP add3(IUnknown *, EventRegistrationToken *t) override { return add(3, t); }
        STDMETHODIMP remove3(EventRegistrationToken) override { return S_OK; }
        STDMETHODIMP add4(IUnknown *, EventRegistrationToken *t) override { return add(4, t); }
        STDMETHODIMP remove4(EventRegistrationToken) override { return S_OK; }
        STDMETHODIMP client(IUnknown **client) override { *client = ShellClient::get(); return S_OK; }
        STDMETHODIMP call12(ULONG_PTR a, ULONG_PTR b, ULONG_PTR c) override { return heard(12, a, b, c); }
        STDMETHODIMP orientations(ULONG allowed) override { return heard(13, allowed, 0, 0); }
        STDMETHODIMP call14(ULONG_PTR a, ULONG_PTR b, ULONG_PTR c) override { return heard(14, a, b, c); }
        STDMETHODIMP call15(ULONG_PTR a, ULONG_PTR b, ULONG_PTR c) override { return heard(15, a, b, c); }
        STDMETHODIMP call16(ULONG_PTR a, ULONG_PTR b) override { return heard(16, a, b, 0); }
        STDMETHODIMP name(HSTRING *name) override { *name = nullptr; return heard(17, 0, 0, 0); }
    } shell;
    class Title final : public IPhoneWindowTitle {
    public:
        PhoneWindow *w;
        STDMETHODIMP QueryInterface(REFIID i, void **o) override { return w->query(i, o); }
        STDMETHODIMP_(ULONG) AddRef() override { return InterlockedIncrement(&w->refs); }
        STDMETHODIMP_(ULONG) Release() override { return w->release(); }
        STDMETHODIMP put_Title(HSTRING) override { return S_OK; }
        STDMETHODIMP call4(ULONG_PTR) override { return S_OK; }
    } title;
    LONG refs = 1;

    HRESULT query(REFIID i, void **o);
    ULONG release() { LONG n = InterlockedDecrement(&refs); if (!n) delete this; return n; }
    static void asked(int n, void *a, ULONG_PTR b, ULONG_PTR c, void *from) {
        HMODULE m = nullptr;
        WCHAR name[MAX_PATH] = L"?";
        GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, static_cast<LPCWSTR>(from), &m);
        if (m) GetModuleFileNameW(m, name, MAX_PATH);
        vlog("vindurt: the phone's window, method %d (%p, %x, %x) from %S+%x", n, a, b, c, name, static_cast<char *>(from) - reinterpret_cast<char *>(m));
    }
    static int given(int n) {  // how many bytes a getter gives
        if (n >= 44 && n <= 66) return n & 1 ? 0 : 4;
        switch (n) {
        case 8: case 34: case 37: case 42: return 1;
        case 5: case 10: case 21: case 27: case 30: case 41: case 72: return 4;
        case 32: case 36: case 38: case 39: return 8;
        case 28: return 36;
        case 40: return 40;
        }
        return 0;
    }
    template <int N> static __declspec(noinline) HRESULT STDMETHODCALLTYPE call(PhoneWindow *w, void *a, ULONG_PTR b, ULONG_PTR c) {
        asked(N, a, b, c, _ReturnAddress());
        if (given(N)) memset(a, 0, given(N));
        if (N == 28) {  // where the view is: width, height, two of the server's, x, y, one more, whether it is over the whole screen, how it is scaled
            VINDU_SCREEN s;
            NtVinduScreen(&s);
            static_cast<int *>(a)[0] = s.width;
            static_cast<int *>(a)[1] = s.height;
            static_cast<int *>(a)[7] = 1;
        }
        if (N == 21 || N == 25) {  // how the screen is held, and how it was made: 1 lying, 2 upright (DisplayOrientations)
            VINDU_SCREEN s;
            NtVinduScreen(&s);
            *static_cast<int *>(a) = s.width > s.height ? 1 : 2;
        }
        return S_OK;
    }
    static HRESULT STDMETHODCALLTYPE queryInterface(PhoneWindow *w, REFIID i, void **o) { return w->query(i, o); }
    static ULONG STDMETHODCALLTYPE addRef(PhoneWindow *w) { return InterlockedIncrement(&w->refs); }
    static ULONG STDMETHODCALLTYPE releaseRef(PhoneWindow *w) { return w->release(); }
    static HRESULT STDMETHODCALLTYPE getIids(PhoneWindow *, ULONG *n, IID **i) { *n = 0; *i = nullptr; return S_OK; }
    static HRESULT STDMETHODCALLTYPE className(PhoneWindow *, HSTRING *name) { return WindowsCreateString(L"PhoneWindow", 11, name); }
    template <int N> static HRESULT STDMETHODCALLTYPE addEvent(PhoneWindow *w, IUnknown *, EventRegistrationToken *t) { return w->shell.add(N, t); }
    static HRESULT STDMETHODCALLTYPE visibleBounds(PhoneWindow *, float *r) {  // all of it
        VINDU_SCREEN s;
        NtVinduScreen(&s);
        r[0] = r[1] = 0;
        r[2] = static_cast<float>(s.width);
        r[3] = static_cast<float>(s.height);
        return S_OK;
    }
#define F(f) reinterpret_cast<void *>(&PhoneWindow::f)
#define C(n) reinterpret_cast<void *>(&PhoneWindow::call<n>)
#define C5(n) C(n), C(n + 1), C(n + 2), C(n + 3), C(n + 4)
    static void *const *methods() {
        static void *const t[] = {
            F(queryInterface), F(addRef), F(releaseRef), F(getIids), F(className), C(5), C(6), C(7), C(8), C(9), C(10), C(11), F(visibleBounds),
            F(addEvent<13>), C(14), F(addEvent<15>), C(16), F(addEvent<17>), C(18), F(addEvent<19>), C(20), C(21), C(22), C(23), C(24),
            C5(25), C5(30), C5(35), C5(40), C5(45), C5(50), C5(55), C5(60), C5(65), C5(70)};
        return t;
    }
#undef C5
#undef C
#undef F
public:
    PhoneWindow() : table(methods()) { shell.w = title.w = this; }
    IUnknown *unknown() { return reinterpret_cast<IUnknown *>(this); }
};
static const IID IID_PhoneWindowMain = {0xebbfa3db, 0x3082, 0x4346, {0x8f, 0x16, 0x55, 0xac, 0xef, 0xc0, 0x7f, 0x10}};
HRESULT PhoneWindow::query(REFIID i, void **o) {
    *o = nullptr;
    if (i == IID_PhoneWindowMain || i == __uuidof(IInspectable) || i == __uuidof(IUnknown) || i == __uuidof(IAgileObject)) *o = this;
    else if (i == __uuidof(IPhoneWindow)) *o = &shell;
    else if (i == __uuidof(IPhoneWindowTitle)) *o = &title;
    else {
        vlog("vindurt: the phone's window has no {%08x-%04x-%04x-%02x%02x-...}", i.Data1, i.Data2, i.Data3, i.Data4[0], i.Data4[1]);
        return E_NOINTERFACE;
    }
    InterlockedIncrement(&refs);
    return S_OK;
}
// The CoreWindow's side of it.
MIDL_INTERFACE("0764019b-52c1-41f9-b6f2-9cc205973692")
IInternalCoreWindowPhone : public IInspectable {
    virtual HRESULT STDMETHODCALLTYPE get_PhoneWindow(IUnknown **w) = 0;
    virtual HRESULT STDMETHODCALLTYPE put_PhoneWindow(IUnknown *w) = 0;
};

// Who activates an app makes its windows too: on a phone the shell, with a frame of its own around; here a window is the whole screen.
class WindowFactory final : public ABI::Windows::UI::Core::ICoreWindowFactory {
    LONG refs = 1;
    IUnknown *free = nullptr;  // the free-threaded marshaler: whoever calls is to run this on its own thread, for the window is that thread's
public:
    WindowFactory() { CoCreateFreeThreadedMarshaler(this, &free); }
    ~WindowFactory() { if (free) free->Release(); }
    INSPECTABLE(L"Windows.UI.Core.CoreWindowFactory")
    STDMETHODIMP QueryInterface(REFIID i, void **o) override {
        if (i == __uuidof(ABI::Windows::UI::Core::ICoreWindowFactory) || i == __uuidof(IInspectable) || i == __uuidof(IUnknown) || i == __uuidof(IAgileObject)) {
            *o = this;
            AddRef();
            return S_OK;
        }
        *o = nullptr;
        if (i == __uuidof(IMarshal) && free) return free->QueryInterface(i, o);
        return refuse("WindowFactory", i);
    }
    STDMETHODIMP CreateCoreWindow(HSTRING title, ABI::Windows::UI::Core::ICoreWindow **window) override {
        typedef HRESULT (WINAPI *MAKE)(int kind, LPCWSTR title, int x, int y, UINT width, UINT height, DWORD attributes, HWND owner, REFIID iid, void **window);
        *window = nullptr;
        HMODULE m = LoadLibraryExW(L"Windows.UI.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        MAKE make = m ? reinterpret_cast<MAKE>(GetProcAddress(m, MAKEINTRESOURCEA(1500))) : nullptr;  // CreateCoreWindow, without a name
        if (!make) return E_FAIL;
        VINDU_SCREEN s;
        NtVinduScreen(&s);
        HRESULT hr = make(0 /* the body of an immersive app */, WindowsGetStringRawBuffer(title, nullptr), 0, 0, s.width, s.height, 0, nullptr,
                          __uuidof(ABI::Windows::UI::Core::ICoreWindow), reinterpret_cast<void **>(window));
        vlog("vindurt: the app's window: %08x", hr);
        IInternalCoreWindowPhone *phone;
        if (SUCCEEDED(hr) && SUCCEEDED((*window)->QueryInterface(__uuidof(IInternalCoreWindowPhone), reinterpret_cast<void **>(&phone)))) {
            PhoneWindow *w = new PhoneWindow;
            vlog("vindurt: the phone's side of it: %08x", phone->put_PhoneWindow(w->unknown()));
            w->unknown()->Release();
            phone->Release();
        }
        ICoreWindowInterop *interop;
        if (SUCCEEDED(hr) && SUCCEEDED((*window)->QueryInterface(IID_PPV_ARGS(&interop)))) {
            HWND h = nullptr;
            interop->get_WindowHandle(&h);
            interop->Release();
            // What a phone's shell tells a window with messages of its own: how it lies on the screen (upright or not, over all of it), and
            // that it is to be seen now. Without the second XAML draws nothing.
            HMODULE user = GetModuleHandleW(L"minuser.dll");
            auto post = reinterpret_cast<decltype(&PostMessageW)>(GetProcAddress(user, "PostMessageW"));
            auto front = reinterpret_cast<decltype(&SetForegroundWindow)>(GetProcAddress(user, "SetForegroundWindow"));
            post(h, 0x271, MAKELONG(0, s.height >= s.width), MAKELONG(0, 1));
            post(h, 0x270, 0, 1);
            front(h);
        }
        return hr;
    }
    STDMETHODIMP get_WindowReuseAllowed(boolean *b) override { *b = false; return S_OK; }
};

MIDL_INTERFACE("92696c00-7578-48e1-ac1a-2ca909e2c8cf")
IActivatableApplication : public IInspectable {
    virtual HRESULT STDMETHODCALLTYPE ActivateApplication(ABI::Windows::UI::Core::ICoreWindowFactory *windows, HSTRING host, IActivatedEventArgs *args) = 0;
};

static HSTRING g_class;
static PFNGETACTIVATIONFACTORY g_callback;

extern "C" void startAndWait(LPCWSTR service);  // services.cpp

// The core has the program's first thread come here before the program itself (core/nt/cpu_arm.S, startCode).
extern "C" void WINAPI VinduStart() {
    // combase finds out once whether this is the process of RPCSS, by whether rpcss.dll is loaded, and refuses WinRT there. So before it is.
    if (SUCCEEDED(RoInitialize(RO_INIT_MULTITHREADED))) RoUninitialize();
    startAndWait(L"RpcSs");  // COM between the threads of the app: who exports what (the OXID resolver)
}

static DWORD WINAPI activator(void *) {
    HRESULT hr = RoInitialize(RO_INIT_MULTITHREADED);
    IActivationFactory *f = nullptr;
    IActivatableApplication *a = nullptr;
    Sleep(200);  // the app's first thread goes on to where it waits for this
    hr = g_callback(g_class, &f);
    vlog("vindurt: the app's factory: %08x", hr);
    if (FAILED(hr)) return hr;
    hr = f->QueryInterface(__uuidof(IActivatableApplication), reinterpret_cast<void **>(&a));
    if (FAILED(hr)) { vlog("vindurt: it cannot be activated: %08x", hr); return hr; }
    LaunchArgs *args = new LaunchArgs(g_class);
    hr = a->ActivateApplication(new WindowFactory, nullptr, args);
    vlog("vindurt: ActivateApplication: %08x", hr);
    args->Release();
    a->Release();
    f->Release();
    return hr;
}

STDAPI RoRegisterActivationFactories(HSTRING *classes, PFNGETACTIVATIONFACTORY *callbacks, UINT32 n, RO_REGISTRATION_COOKIE *cookie) {
    for (UINT32 i = 0; i < n; i++) vlog("vindurt: the app has the class \"%S\"", WindowsGetStringRawBuffer(classes[i], nullptr));
    *cookie = reinterpret_cast<RO_REGISTRATION_COOKIE>(1);
    if (n && !g_callback) {
        WindowsDuplicateString(classes[0], &g_class);
        g_callback = callbacks[0];
        CloseHandle(CreateThread(nullptr, 0, activator, nullptr, 0, nullptr));
    }
    return S_OK;
}
void STDAPICALLTYPE RoRevokeActivationFactories(RO_REGISTRATION_COOKIE) {}

STDAPI RoGetServerActivatableClasses(HSTRING server, HSTRING **classes, DWORD *n) {
    WCHAR id[128];
    vlog("vindurt: which classes has server %S", WindowsGetStringRawBuffer(server, nullptr));
    if (NtVinduAppId(id, ARRAYSIZE(id)) < 0) return REGDB_E_CLASSNOTREG;
    *classes = static_cast<HSTRING *>(CoTaskMemAlloc(sizeof(HSTRING)));
    *n = 1;
    return WindowsCreateString(id, lstrlenW(id), *classes);
}

BOOL WINAPI DllMain(HINSTANCE, DWORD, LPVOID) { return TRUE; }
