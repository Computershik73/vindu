// The Back button: Windows.UI.Core.SystemNavigationManager and, for apps made for phones only, Windows.Phone.UI.Input.HardwareButtons.
// The system's hear of it from the shell; here minuser calls VinduBack on the window's own thread.
#include "rt.h"
#include <windows.ui.core.h>

namespace UC = ABI::Windows::UI::Core;
namespace WF = ABI::Windows::Foundation;

MIDL_INTERFACE("f6f555ff-64ec-42a2-b93b-2fbc0c36a121")
IBackPressedEventArgs : public IInspectable {
    virtual HRESULT STDMETHODCALLTYPE get_Handled(boolean *v) = 0;
    virtual HRESULT STDMETHODCALLTYPE put_Handled(boolean v) = 0;
};
MIDL_INTERFACE("594b8780-da66-4fd8-a776-7506bd0cbfa7")
IHardwareButtonsStatics : public IInspectable {
    virtual HRESULT STDMETHODCALLTYPE add_BackPressed(IUnknown *h, EventRegistrationToken *t) = 0;
    virtual HRESULT STDMETHODCALLTYPE remove_BackPressed(EventRegistrationToken t) = 0;
};
MIDL_INTERFACE("39c6c274-993f-40dd-854c-831a8934b92e")
IHardwareButtonsStatics2 : public IInspectable {
    virtual HRESULT STDMETHODCALLTYPE add_CameraHalfPressed(IUnknown *h, EventRegistrationToken *t) = 0;
    virtual HRESULT STDMETHODCALLTYPE remove_CameraHalfPressed(EventRegistrationToken t) = 0;
    virtual HRESULT STDMETHODCALLTYPE add_CameraPressed(IUnknown *h, EventRegistrationToken *t) = 0;
    virtual HRESULT STDMETHODCALLTYPE remove_CameraPressed(EventRegistrationToken t) = 0;
    virtual HRESULT STDMETHODCALLTYPE add_CameraReleased(IUnknown *h, EventRegistrationToken *t) = 0;
    virtual HRESULT STDMETHODCALLTYPE remove_CameraReleased(EventRegistrationToken t) = 0;
};
struct Handler : public IUnknown { virtual HRESULT STDMETHODCALLTYPE Invoke(IInspectable *sender, IInspectable *args) = 0; };  // any IEventHandler<T>

static SRWLOCK g_lock = SRWLOCK_INIT;
static struct { Handler *h; LONGLONG token; bool phone; } g_handlers[16];
static LONGLONG g_tokens;
static HRESULT add(IUnknown *h, bool phone, EventRegistrationToken *t) {
    HRESULT hr = E_OUTOFMEMORY;
    AcquireSRWLockExclusive(&g_lock);
    for (auto &x : g_handlers)
        if (!x.h) {
            h->AddRef();
            x.h = static_cast<Handler *>(h);
            x.phone = phone;
            t->value = x.token = ++g_tokens;
            hr = S_OK;
            break;
        }
    ReleaseSRWLockExclusive(&g_lock);
    return hr;
}
static HRESULT removeHandler(EventRegistrationToken t) {
    Handler *old = nullptr;
    AcquireSRWLockExclusive(&g_lock);
    for (auto &x : g_handlers)
        if (x.h && x.token == t.value) old = x.h, x.h = nullptr;
    ReleaseSRWLockExclusive(&g_lock);
    if (old) old->Release();
    return S_OK;
}

class Args final : public UC::IBackRequestedEventArgs, public IBackPressedEventArgs {
    LONG refs = 1;
public:
    boolean handled = false;
    INSPECTABLE(L"Windows.UI.Core.BackRequestedEventArgs")
    STDMETHODIMP QueryInterface(REFIID i, void **o) override {
        *o = nullptr;
        if (i == __uuidof(IBackPressedEventArgs)) *o = static_cast<IBackPressedEventArgs *>(this);
        else if (i == __uuidof(UC::IBackRequestedEventArgs) || i == __uuidof(IInspectable) || i == __uuidof(IUnknown) || i == __uuidof(IAgileObject)) *o = static_cast<UC::IBackRequestedEventArgs *>(this);
        else return refuse("Args", i);
        AddRef();
        return S_OK;
    }
    STDMETHODIMP get_Handled(boolean *v) override { *v = handled; return S_OK; }
    STDMETHODIMP put_Handled(boolean v) override { handled = v; return S_OK; }
};

class Manager final : public UC::ISystemNavigationManager, public UC::ISystemNavigationManager2 {
    LONG refs = 1;
    UC::AppViewBackButtonVisibility visible = UC::AppViewBackButtonVisibility_Collapsed;
public:
    INSPECTABLE(L"Windows.UI.Core.SystemNavigationManager")
    STDMETHODIMP QueryInterface(REFIID i, void **o) override {
        *o = nullptr;
        if (i == __uuidof(UC::ISystemNavigationManager2)) *o = static_cast<UC::ISystemNavigationManager2 *>(this);
        else if (i == __uuidof(UC::ISystemNavigationManager) || i == __uuidof(IInspectable) || i == __uuidof(IUnknown) || i == __uuidof(IAgileObject)) *o = static_cast<UC::ISystemNavigationManager *>(this);
        else return refuse("Manager", i);
        AddRef();
        return S_OK;
    }
    STDMETHODIMP add_BackRequested(__FIEventHandler_1_Windows__CUI__CCore__CBackRequestedEventArgs *h, EventRegistrationToken *t) override { return h ? add(reinterpret_cast<IUnknown *>(h), false, t) : E_INVALIDARG; }
    STDMETHODIMP remove_BackRequested(EventRegistrationToken t) override { return removeHandler(t); }
    STDMETHODIMP get_AppViewBackButtonVisibility(UC::AppViewBackButtonVisibility *v) override { *v = visible; return S_OK; }
    STDMETHODIMP put_AppViewBackButtonVisibility(UC::AppViewBackButtonVisibility v) override { visible = v; return S_OK; }
};
static Manager *g_manager;  // one view, one manager

class BackFactory final : public IActivationFactory, public UC::ISystemNavigationManagerStatics, public IHardwareButtonsStatics, public IHardwareButtonsStatics2 {
    LONG refs = 1;
public:
    INSPECTABLE(L"Windows.UI.Core.SystemNavigationManager")
    STDMETHODIMP QueryInterface(REFIID i, void **o) override {
        *o = nullptr;
        if (i == __uuidof(UC::ISystemNavigationManagerStatics)) *o = static_cast<UC::ISystemNavigationManagerStatics *>(this);
        else if (i == __uuidof(IHardwareButtonsStatics)) *o = static_cast<IHardwareButtonsStatics *>(this);
        else if (i == __uuidof(IHardwareButtonsStatics2)) *o = static_cast<IHardwareButtonsStatics2 *>(this);
        else if (i == __uuidof(IActivationFactory) || i == __uuidof(IInspectable) || i == __uuidof(IUnknown) || i == __uuidof(IAgileObject)) *o = static_cast<IActivationFactory *>(this);
        else return refuse("BackFactory", i);
        AddRef();
        return S_OK;
    }
    STDMETHODIMP ActivateInstance(IInspectable **o) override { *o = nullptr; return E_NOTIMPL; }
    STDMETHODIMP GetForCurrentView(UC::ISystemNavigationManager **m) override {
        if (!g_manager) g_manager = new Manager;
        g_manager->AddRef();
        *m = g_manager;
        return S_OK;
    }
    STDMETHODIMP add_BackPressed(IUnknown *h, EventRegistrationToken *t) override { return h ? add(h, true, t) : E_INVALIDARG; }
    STDMETHODIMP remove_BackPressed(EventRegistrationToken t) override { return removeHandler(t); }
    // Android phones have no such button.
    STDMETHODIMP add_CameraHalfPressed(IUnknown *, EventRegistrationToken *t) override { t->value = 0; return S_OK; }
    STDMETHODIMP remove_CameraHalfPressed(EventRegistrationToken) override { return S_OK; }
    STDMETHODIMP add_CameraPressed(IUnknown *, EventRegistrationToken *t) override { t->value = 0; return S_OK; }
    STDMETHODIMP remove_CameraPressed(EventRegistrationToken) override { return S_OK; }
    STDMETHODIMP add_CameraReleased(IUnknown *, EventRegistrationToken *t) override { t->value = 0; return S_OK; }
    STDMETHODIMP remove_CameraReleased(EventRegistrationToken) override { return S_OK; }
};
IActivationFactory *newBackFactory() { return new BackFactory; }

// Tells the app that Back was pressed; whether it did something with it.
extern "C" BOOL WINAPI VinduBack() {
    Args *a = new Args;
    for (int i = ARRAYSIZE(g_handlers) - 1; i >= 0 && !a->handled; i--) {  // who came last is asked first
        Handler *h = nullptr;
        bool phone = false;
        AcquireSRWLockShared(&g_lock);
        if (g_handlers[i].h) (h = g_handlers[i].h)->AddRef(), phone = g_handlers[i].phone;
        ReleaseSRWLockShared(&g_lock);
        if (!h) continue;
        IInspectable *args = phone ? static_cast<IInspectable *>(static_cast<IBackPressedEventArgs *>(a)) : static_cast<UC::IBackRequestedEventArgs *>(a);
        h->Invoke(phone ? nullptr : static_cast<UC::ISystemNavigationManager *>(g_manager), args);
        h->Release();
    }
    BOOL done = a->handled;
    vlog("vindurt: Back: %s", done ? "the app took it" : "not the app's affair");
    a->Release();
    return done;
}
