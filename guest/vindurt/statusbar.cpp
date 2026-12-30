// Windows.UI.ViewManagement.StatusBar. The system's (ShellRuntime.dll) draws in the shell, over a connection to it; here the app has the whole
// screen and what is above it is Android's affair, so the bar only remembers what it was told. It says that it is hidden: nothing of the
// window is under it.
#include "rt.h"
#include <windows.foundation.h>

namespace WF = ABI::Windows::Foundation;

// The mobile contract's interfaces are not in the desktop SDK; the order is that of the metadata.
MIDL_INTERFACE("76cb2670-a3d7-49cf-8200-4f3eedca27bb")
IStatusBarProgressIndicator : public IInspectable {
    virtual HRESULT STDMETHODCALLTYPE ShowAsync(WF::IAsyncAction **a) = 0;
    virtual HRESULT STDMETHODCALLTYPE HideAsync(WF::IAsyncAction **a) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_Text(HSTRING *s) = 0;
    virtual HRESULT STDMETHODCALLTYPE put_Text(HSTRING s) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_ProgressValue(IInspectable **v) = 0;
    virtual HRESULT STDMETHODCALLTYPE put_ProgressValue(IInspectable *v) = 0;
};
MIDL_INTERFACE("0ffcc5bf-98d0-4864-b1e8-b3f4020be8b4")
IStatusBar : public IInspectable {
    virtual HRESULT STDMETHODCALLTYPE ShowAsync(WF::IAsyncAction **a) = 0;
    virtual HRESULT STDMETHODCALLTYPE HideAsync(WF::IAsyncAction **a) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_BackgroundOpacity(double *v) = 0;
    virtual HRESULT STDMETHODCALLTYPE put_BackgroundOpacity(double v) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_ForegroundColor(IInspectable **v) = 0;
    virtual HRESULT STDMETHODCALLTYPE put_ForegroundColor(IInspectable *v) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_BackgroundColor(IInspectable **v) = 0;
    virtual HRESULT STDMETHODCALLTYPE put_BackgroundColor(IInspectable *v) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_ProgressIndicator(IStatusBarProgressIndicator **v) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_OccludedRect(WF::Rect *r) = 0;
    virtual HRESULT STDMETHODCALLTYPE add_Showing(IUnknown *h, EventRegistrationToken *t) = 0;
    virtual HRESULT STDMETHODCALLTYPE remove_Showing(EventRegistrationToken t) = 0;
    virtual HRESULT STDMETHODCALLTYPE add_Hiding(IUnknown *h, EventRegistrationToken *t) = 0;
    virtual HRESULT STDMETHODCALLTYPE remove_Hiding(EventRegistrationToken t) = 0;
};
MIDL_INTERFACE("8b463fdf-422f-4561-8806-fb1289cadfb7")
IStatusBarStatics : public IInspectable {
    virtual HRESULT STDMETHODCALLTYPE GetForCurrentView(IStatusBar **b) = 0;
};

// An action that is over before it is given.
class Done final : public WF::IAsyncAction, public IAsyncInfo {
    LONG refs = 1;
    WF::IAsyncActionCompletedHandler *handler = nullptr;
public:
    ~Done() { if (handler) handler->Release(); }
    INSPECTABLE(L"Windows.Foundation.IAsyncAction")
    STDMETHODIMP QueryInterface(REFIID i, void **o) override {
        *o = nullptr;
        if (i == __uuidof(WF::IAsyncAction) || i == __uuidof(IInspectable) || i == __uuidof(IUnknown) || i == __uuidof(IAgileObject)) *o = static_cast<WF::IAsyncAction *>(this);
        else if (i == __uuidof(IAsyncInfo)) *o = static_cast<IAsyncInfo *>(this);
        else return refuse("Done", i);
        AddRef();
        return S_OK;
    }
    STDMETHODIMP put_Completed(WF::IAsyncActionCompletedHandler *h) override {
        handler = h;
        if (h) { h->AddRef(); h->Invoke(this, AsyncStatus::Completed); }
        return S_OK;
    }
    STDMETHODIMP get_Completed(WF::IAsyncActionCompletedHandler **h) override { *h = handler; if (handler) handler->AddRef(); return S_OK; }
    STDMETHODIMP GetResults() override { return S_OK; }
    STDMETHODIMP get_Id(unsigned *id) override { *id = 1; return S_OK; }
    STDMETHODIMP get_Status(AsyncStatus *s) override { *s = AsyncStatus::Completed; return S_OK; }
    STDMETHODIMP get_ErrorCode(HRESULT *e) override { *e = S_OK; return S_OK; }
    STDMETHODIMP Cancel() override { return S_OK; }
    STDMETHODIMP Close() override { return S_OK; }
};
static HRESULT done(WF::IAsyncAction **a) { *a = new Done; return S_OK; }

#define ONLY(I)                                                                                                            \
    STDMETHODIMP QueryInterface(REFIID i, void **o) override {                                                             \
        *o = nullptr;                                                                                                      \
        if (i != __uuidof(I) && i != __uuidof(IInspectable) && i != __uuidof(IUnknown) && i != __uuidof(IAgileObject)) return refuse("Done", i); \
        *o = static_cast<I *>(this);                                                                                       \
        AddRef();                                                                                                          \
        return S_OK;                                                                                                       \
    }

struct Kept {  // a value that is only kept
    IInspectable *v = nullptr;
    HRESULT get(IInspectable **o) { *o = v; if (v) v->AddRef(); return S_OK; }
    HRESULT put(IInspectable *n) { if (n) n->AddRef(); if (v) v->Release(); v = n; return S_OK; }
    ~Kept() { put(nullptr); }
};

class Progress final : public IStatusBarProgressIndicator {
    LONG refs = 1;
    HSTRING text = nullptr;
    Kept value;
public:
    ~Progress() { WindowsDeleteString(text); }
    INSPECTABLE(L"Windows.UI.ViewManagement.StatusBarProgressIndicator")
    ONLY(IStatusBarProgressIndicator)
    STDMETHODIMP ShowAsync(WF::IAsyncAction **a) override { return done(a); }
    STDMETHODIMP HideAsync(WF::IAsyncAction **a) override { return done(a); }
    STDMETHODIMP get_Text(HSTRING *s) override { return WindowsDuplicateString(text, s); }
    STDMETHODIMP put_Text(HSTRING s) override { WindowsDeleteString(text); return WindowsDuplicateString(s, &text); }
    STDMETHODIMP get_ProgressValue(IInspectable **v) override { return value.get(v); }
    STDMETHODIMP put_ProgressValue(IInspectable *v) override { return value.put(v); }
};

class StatusBar final : public IStatusBar {
    LONG refs = 1;
    double opacity = 0;
    Kept foreground, background;
    Progress *progress = new Progress;
public:
    ~StatusBar() { progress->Release(); }
    INSPECTABLE(L"Windows.UI.ViewManagement.StatusBar")
    ONLY(IStatusBar)
    STDMETHODIMP ShowAsync(WF::IAsyncAction **a) override { return done(a); }
    STDMETHODIMP HideAsync(WF::IAsyncAction **a) override { return done(a); }
    STDMETHODIMP get_BackgroundOpacity(double *v) override { *v = opacity; return S_OK; }
    STDMETHODIMP put_BackgroundOpacity(double v) override { opacity = v; return S_OK; }
    STDMETHODIMP get_ForegroundColor(IInspectable **v) override { return foreground.get(v); }
    STDMETHODIMP put_ForegroundColor(IInspectable *v) override { return foreground.put(v); }
    STDMETHODIMP get_BackgroundColor(IInspectable **v) override { return background.get(v); }
    STDMETHODIMP put_BackgroundColor(IInspectable *v) override { return background.put(v); }
    STDMETHODIMP get_ProgressIndicator(IStatusBarProgressIndicator **v) override { *v = progress; progress->AddRef(); return S_OK; }
    STDMETHODIMP get_OccludedRect(WF::Rect *r) override { r->X = r->Y = r->Width = r->Height = 0; return S_OK; }
    STDMETHODIMP add_Showing(IUnknown *, EventRegistrationToken *t) override { t->value = 1; return S_OK; }
    STDMETHODIMP remove_Showing(EventRegistrationToken) override { return S_OK; }
    STDMETHODIMP add_Hiding(IUnknown *, EventRegistrationToken *t) override { t->value = 1; return S_OK; }
    STDMETHODIMP remove_Hiding(EventRegistrationToken) override { return S_OK; }
};

class StatusBarFactory final : public IActivationFactory, public IStatusBarStatics {
    LONG refs = 1;
public:
    INSPECTABLE(L"Windows.UI.ViewManagement.StatusBar")
    STDMETHODIMP QueryInterface(REFIID i, void **o) override {
        *o = nullptr;
        if (i == __uuidof(IStatusBarStatics)) *o = static_cast<IStatusBarStatics *>(this);
        else if (i == __uuidof(IActivationFactory) || i == __uuidof(IInspectable) || i == __uuidof(IUnknown) || i == __uuidof(IAgileObject)) *o = static_cast<IActivationFactory *>(this);
        else return refuse("StatusBarFactory", i);
        AddRef();
        return S_OK;
    }
    STDMETHODIMP ActivateInstance(IInspectable **o) override { *o = nullptr; return E_NOTIMPL; }
    STDMETHODIMP GetForCurrentView(IStatusBar **b) override {
        static StatusBar *one;  // one view, one bar
        if (!one) one = new StatusBar;
        one->AddRef();
        *b = one;
        return S_OK;
    }
};

IActivationFactory *newStatusBarFactory() { return new StatusBarFactory; }
