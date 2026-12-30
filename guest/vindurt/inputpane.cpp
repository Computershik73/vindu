// Windows.UI.ViewManagement.InputPane: the keyboard on the screen. The system's lives by the phone's own keyboard; this one is Android's:
// it is asked for over the line (NtVinduTell 5) and says by VinduKeyboard how much of the window it covers.
#include "rt.h"
#include <windows.ui.viewmanagement.h>
#include <inputpaneinterop.h>

namespace UV = ABI::Windows::UI::ViewManagement;
namespace WF = ABI::Windows::Foundation;
typedef __FITypedEventHandler_2_Windows__CUI__CViewManagement__CInputPane_Windows__CUI__CViewManagement__CInputPaneVisibilityEventArgs PaneHandler;

static float g_covered;  // height, of the bottom of the window, in the app's points
static WF::Rect covered() {
    VINDU_SCREEN s;
    NtVinduScreen(&s);
    WF::Rect r = {0, 0, 0, 0};
    if (g_covered <= 0) return r;
    r.Width = s.width * 96.0f / s.dpi;
    r.Height = g_covered;
    r.Y = s.height * 96.0f / s.dpi - g_covered;
    return r;
}

class PaneArgs final : public UV::IInputPaneVisibilityEventArgs {
    LONG refs = 1;
    WF::Rect rect;
    boolean ensured = false;
public:
    explicit PaneArgs(const WF::Rect &r) : rect(r) {}
    INSPECTABLE(L"Windows.UI.ViewManagement.InputPaneVisibilityEventArgs")
    STDMETHODIMP QueryInterface(REFIID i, void **o) override {
        *o = nullptr;
        if (i != __uuidof(UV::IInputPaneVisibilityEventArgs) && i != __uuidof(IInspectable) && i != __uuidof(IUnknown) && i != __uuidof(IAgileObject)) return refuse("PaneArgs", i);
        *o = static_cast<UV::IInputPaneVisibilityEventArgs *>(this);
        AddRef();
        return S_OK;
    }
    STDMETHODIMP get_OccludedRect(WF::Rect *r) override { *r = rect; return S_OK; }
    STDMETHODIMP put_EnsuredFocusedElementInView(boolean v) override { ensured = v; return S_OK; }
    STDMETHODIMP get_EnsuredFocusedElementInView(boolean *v) override { *v = ensured; return S_OK; }
};

class InputPane final : public UV::IInputPane, public UV::IInputPane2, public UV::IInputPaneControl {
    LONG refs = 1;
    struct { PaneHandler *h; LONGLONG token; bool showing; } handlers[32] = {};
    LONGLONG tokens = 0;
    SRWLOCK lock = SRWLOCK_INIT;
    HRESULT add(PaneHandler *h, bool showing, EventRegistrationToken *t) {
        HRESULT hr = h ? E_OUTOFMEMORY : E_INVALIDARG;
        AcquireSRWLockExclusive(&lock);
        for (auto &x : handlers)
            if (h && !x.h) {
                h->AddRef();
                x.h = h, x.showing = showing;
                t->value = x.token = ++tokens;
                hr = S_OK;
                break;
            }
        ReleaseSRWLockExclusive(&lock);
        return hr;
    }
    HRESULT remove(EventRegistrationToken t) {
        PaneHandler *old = nullptr;
        AcquireSRWLockExclusive(&lock);
        for (auto &x : handlers)
            if (x.h && x.token == t.value) old = x.h, x.h = nullptr;
        ReleaseSRWLockExclusive(&lock);
        if (old) old->Release();
        return S_OK;
    }
public:
    INSPECTABLE(L"Windows.UI.ViewManagement.InputPane")
    STDMETHODIMP QueryInterface(REFIID i, void **o) override {
        *o = nullptr;
        if (i == __uuidof(UV::IInputPane2)) *o = static_cast<UV::IInputPane2 *>(this);
        else if (i == __uuidof(UV::IInputPaneControl)) *o = static_cast<UV::IInputPaneControl *>(this);
        else if (i == __uuidof(UV::IInputPane) || i == __uuidof(IInspectable) || i == __uuidof(IUnknown) || i == __uuidof(IAgileObject)) *o = static_cast<UV::IInputPane *>(this);
        else return refuse("InputPane", i);
        AddRef();
        return S_OK;
    }
    STDMETHODIMP add_Showing(PaneHandler *h, EventRegistrationToken *t) override { return add(h, true, t); }
    STDMETHODIMP remove_Showing(EventRegistrationToken t) override { return remove(t); }
    STDMETHODIMP add_Hiding(PaneHandler *h, EventRegistrationToken *t) override { return add(h, false, t); }
    STDMETHODIMP remove_Hiding(EventRegistrationToken t) override { return remove(t); }
    STDMETHODIMP get_OccludedRect(WF::Rect *r) override { *r = covered(); return S_OK; }
    STDMETHODIMP TryShow(boolean *done) override { NtVinduTell(5, 1, 0); *done = true; return S_OK; }
    STDMETHODIMP TryHide(boolean *done) override { NtVinduTell(5, 0, 0); *done = true; return S_OK; }
    STDMETHODIMP get_Visible(boolean *v) override { *v = g_covered > 0; return S_OK; }
    STDMETHODIMP put_Visible(boolean v) override { NtVinduTell(5, v != 0, 0); return S_OK; }

    void changed(bool shown) {
        PaneArgs *a = new PaneArgs(covered());
        for (int i = 0; i < ARRAYSIZE(handlers); i++) {
            PaneHandler *h = nullptr;
            AcquireSRWLockShared(&lock);
            if (handlers[i].h && handlers[i].showing == shown) (h = handlers[i].h)->AddRef();
            ReleaseSRWLockShared(&lock);
            if (h) h->Invoke(this, a), h->Release();
        }
        a->Release();
    }
};
static InputPane *g_pane;  // one view, one pane
static InputPane *pane() {
    if (!g_pane) g_pane = new InputPane;
    return g_pane;
}

class InputPaneFactory final : public IActivationFactory, public UV::IInputPaneStatics, public UV::IInputPaneStatics2, public IInputPaneInterop {
    LONG refs = 1;
public:
    INSPECTABLE(L"Windows.UI.ViewManagement.InputPane")
    STDMETHODIMP QueryInterface(REFIID i, void **o) override {
        *o = nullptr;
        if (i == __uuidof(UV::IInputPaneStatics)) *o = static_cast<UV::IInputPaneStatics *>(this);
        else if (i == __uuidof(UV::IInputPaneStatics2)) *o = static_cast<UV::IInputPaneStatics2 *>(this);
        else if (i == __uuidof(IInputPaneInterop)) *o = static_cast<IInputPaneInterop *>(this);
        else if (i == __uuidof(IActivationFactory) || i == __uuidof(IInspectable) || i == __uuidof(IUnknown) || i == __uuidof(IAgileObject)) *o = static_cast<IActivationFactory *>(this);
        else return refuse("InputPaneFactory", i);
        AddRef();
        return S_OK;
    }
    STDMETHODIMP ActivateInstance(IInspectable **o) override { *o = nullptr; return E_NOTIMPL; }
    STDMETHODIMP GetForCurrentView(UV::IInputPane **p) override {
        *p = pane();
        (*p)->AddRef();
        return S_OK;
    }
    STDMETHODIMP GetForUIContext(ABI::Windows::UI::IUIContext *, UV::IInputPane **p) override { return GetForCurrentView(p); }
    STDMETHODIMP GetForWindow(HWND, REFIID i, void **p) override { return pane()->QueryInterface(i, p); }
};
IActivationFactory *newInputPaneFactory() { return new InputPaneFactory; }

// minuser, on the window's thread: Android's keyboard covers so many pixels of the window's height now.
extern "C" void WINAPI VinduKeyboard(int pixels) {
    VINDU_SCREEN s;
    NtVinduScreen(&s);
    float now = pixels * 96.0f / s.dpi, was = g_covered;
    if (now == was) return;
    g_covered = now;
    if (g_pane) g_pane->changed(now > 0);
}
