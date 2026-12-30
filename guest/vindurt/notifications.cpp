// Windows.UI.Notifications: live tiles, toasts and badges. The system's hand them to the notification platform, a service of the shell.
// Android's launcher has no tiles, so what an app puts on its own is taken and forgotten. What the app builds them of (the
// XML templates, the notification objects) stays Windows' own, wpnapps.dll.
#include "rt.h"
#include <windows.ui.notifications.h>

namespace UN = ABI::Windows::UI::Notifications;
namespace WF = ABI::Windows::Foundation;
namespace XD = ABI::Windows::Data::Xml::Dom;
typedef WF::IUriRuntimeClass Uri;
#define NAME(n) L"Windows.UI.Notifications." n

template <class V, class A, class W, class I> class Nothing final : public V, public A {  // a list without anything in it
    LONG refs = 1;
    class Walk final : public W {
        LONG refs = 1;
    public:
        INSPECTABLE(L"Windows.Foundation.Collections.IIterator`1")
        STDMETHODIMP QueryInterface(REFIID i, void **o) override {
            *o = nullptr;
            if (i != __uuidof(W) && i != __uuidof(IInspectable) && i != __uuidof(IUnknown) && i != __uuidof(IAgileObject)) return refuse("Walk", i);
            *o = static_cast<W *>(this);
            AddRef();
            return S_OK;
        }
        STDMETHODIMP get_Current(I **v) override { *v = nullptr; return E_BOUNDS; }
        STDMETHODIMP get_HasCurrent(boolean *v) override { *v = false; return S_OK; }
        STDMETHODIMP MoveNext(boolean *v) override { *v = false; return S_OK; }
        STDMETHODIMP GetMany(unsigned, I **, unsigned *n) override { *n = 0; return S_OK; }
    };
public:
    INSPECTABLE(L"Windows.Foundation.Collections.IVectorView`1")
    STDMETHODIMP QueryInterface(REFIID i, void **o) override {
        *o = nullptr;
        if (i == __uuidof(A)) *o = static_cast<A *>(this);
        else if (i == __uuidof(V) || i == __uuidof(IInspectable) || i == __uuidof(IUnknown) || i == __uuidof(IAgileObject)) *o = static_cast<V *>(this);
        else return refuse("Nothing", i);
        AddRef();
        return S_OK;
    }
    STDMETHODIMP GetAt(unsigned, I **v) override { *v = nullptr; return E_BOUNDS; }
    STDMETHODIMP get_Size(unsigned *n) override { *n = 0; return S_OK; }
    STDMETHODIMP IndexOf(I *, unsigned *n, boolean *found) override { *n = 0; *found = false; return S_OK; }
    STDMETHODIMP GetMany(unsigned, unsigned, I **, unsigned *n) override { *n = 0; return S_OK; }
    STDMETHODIMP First(W **w) override { *w = new Walk; return S_OK; }
};
#define NOTHING(X) Nothing<__FIVectorView_1_Windows__CUI__CNotifications__C##X, __FIIterable_1_Windows__CUI__CNotifications__C##X, __FIIterator_1_Windows__CUI__CNotifications__C##X, UN::I##X>

// The system's factory of the class, for the templates.
template <class S, class T> static HRESULT ofSystem(LPCWSTR name, T type, XD::IXmlDocument **x) {
    typedef HRESULT(WINAPI * GET)(HSTRING, IActivationFactory **);
    static HMODULE m;
    *x = nullptr;
    if (!m) m = LoadLibraryExW(L"wpnapps.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    GET get = m ? reinterpret_cast<GET>(GetProcAddress(m, "DllGetActivationFactory")) : nullptr;
    if (!get) return E_FAIL;
    HSTRING h;
    HSTRING_HEADER head;
    IActivationFactory *f = nullptr;
    S *s = nullptr;
    HRESULT hr = WindowsCreateStringReference(name, lstrlenW(name), &head, &h);
    if (SUCCEEDED(hr)) hr = get(h, &f);
    if (SUCCEEDED(hr)) hr = f->QueryInterface(__uuidof(S), reinterpret_cast<void **>(&s));
    if (SUCCEEDED(hr)) hr = s->GetTemplateContent(type, x);
    if (s) s->Release();
    if (f) f->Release();
    return hr;
}

#define ONE(who, I)                                                                                                        \
    STDMETHODIMP QueryInterface(REFIID i, void **o) override {                                                             \
        *o = nullptr;                                                                                                      \
        if (i != __uuidof(I) && i != __uuidof(IInspectable) && i != __uuidof(IUnknown) && i != __uuidof(IAgileObject)) return refuse(who, i); \
        *o = static_cast<I *>(this);                                                                                       \
        AddRef();                                                                                                          \
        return S_OK;                                                                                                       \
    }
#define TWO(who, I, J)                                                                                                     \
    STDMETHODIMP QueryInterface(REFIID i, void **o) override {                                                             \
        *o = nullptr;                                                                                                      \
        if (i == __uuidof(J)) *o = static_cast<J *>(this);                                                                 \
        else if (i == __uuidof(I) || i == __uuidof(IInspectable) || i == __uuidof(IUnknown) || i == __uuidof(IAgileObject)) *o = static_cast<I *>(this); \
        else return refuse(who, i);                                                                                        \
        AddRef();                                                                                                          \
        return S_OK;                                                                                                       \
    }

class TileUpdater final : public UN::ITileUpdater, public UN::ITileUpdater2 {
    LONG refs = 1;
public:
    INSPECTABLE(NAME(L"TileUpdater"))
    TWO("TileUpdater", UN::ITileUpdater, UN::ITileUpdater2)
    STDMETHODIMP Update(UN::ITileNotification *) override { return S_OK; }
    STDMETHODIMP Clear() override { return S_OK; }
    STDMETHODIMP EnableNotificationQueue(boolean) override { return S_OK; }
    STDMETHODIMP get_Setting(UN::NotificationSetting *v) override { *v = UN::NotificationSetting_Enabled; return S_OK; }
    STDMETHODIMP AddToSchedule(UN::IScheduledTileNotification *) override { return S_OK; }
    STDMETHODIMP RemoveFromSchedule(UN::IScheduledTileNotification *) override { return S_OK; }
    STDMETHODIMP GetScheduledTileNotifications(__FIVectorView_1_Windows__CUI__CNotifications__CScheduledTileNotification **v) override { *v = new NOTHING(ScheduledTileNotification); return S_OK; }
    STDMETHODIMP StartPeriodicUpdate(Uri *, UN::PeriodicUpdateRecurrence) override { return S_OK; }
    STDMETHODIMP StartPeriodicUpdateAtTime(Uri *, WF::DateTime, UN::PeriodicUpdateRecurrence) override { return S_OK; }
    STDMETHODIMP StopPeriodicUpdate() override { return S_OK; }
    STDMETHODIMP StartPeriodicUpdateBatch(__FIIterable_1_Windows__CFoundation__CUri *, UN::PeriodicUpdateRecurrence) override { return S_OK; }
    STDMETHODIMP StartPeriodicUpdateBatchAtTime(__FIIterable_1_Windows__CFoundation__CUri *, WF::DateTime, UN::PeriodicUpdateRecurrence) override { return S_OK; }
    STDMETHODIMP EnableNotificationQueueForSquare150x150(boolean) override { return S_OK; }
    STDMETHODIMP EnableNotificationQueueForWide310x150(boolean) override { return S_OK; }
    STDMETHODIMP EnableNotificationQueueForSquare310x310(boolean) override { return S_OK; }
};
class BadgeUpdater final : public UN::IBadgeUpdater {
    LONG refs = 1;
public:
    INSPECTABLE(NAME(L"BadgeUpdater"))
    ONE("BadgeUpdater", UN::IBadgeUpdater)
    STDMETHODIMP Update(UN::IBadgeNotification *) override { return S_OK; }
    STDMETHODIMP Clear() override { return S_OK; }
    STDMETHODIMP StartPeriodicUpdate(Uri *, UN::PeriodicUpdateRecurrence) override { return S_OK; }
    STDMETHODIMP StartPeriodicUpdateAtTime(Uri *, WF::DateTime, UN::PeriodicUpdateRecurrence) override { return S_OK; }
    STDMETHODIMP StopPeriodicUpdate() override { return S_OK; }
};
class Toaster final : public UN::IToastNotifier, public UN::IToastNotifier2 {
    LONG refs = 1;
public:
    INSPECTABLE(NAME(L"ToastNotifier"))
    TWO("Toaster", UN::IToastNotifier, UN::IToastNotifier2)
    STDMETHODIMP Show(UN::IToastNotification *) override { vlog("vindurt: a toast"); return S_OK; }
    STDMETHODIMP Hide(UN::IToastNotification *) override { return S_OK; }
    STDMETHODIMP get_Setting(UN::NotificationSetting *v) override { *v = UN::NotificationSetting_Enabled; return S_OK; }
    STDMETHODIMP AddToSchedule(UN::IScheduledToastNotification *) override { return S_OK; }
    STDMETHODIMP RemoveFromSchedule(UN::IScheduledToastNotification *) override { return S_OK; }
    STDMETHODIMP GetScheduledToastNotifications(__FIVectorView_1_Windows__CUI__CNotifications__CScheduledToastNotification **v) override { *v = new NOTHING(ScheduledToastNotification); return S_OK; }
    STDMETHODIMP UpdateWithTagAndGroup(UN::INotificationData *, HSTRING, HSTRING, UN::NotificationUpdateResult *r) override { *r = UN::NotificationUpdateResult_NotificationNotFound; return S_OK; }
    STDMETHODIMP UpdateWithTag(UN::INotificationData *, HSTRING, UN::NotificationUpdateResult *r) override { *r = UN::NotificationUpdateResult_NotificationNotFound; return S_OK; }
};
class History final : public UN::IToastNotificationHistory, public UN::IToastNotificationHistory2 {
    LONG refs = 1;
public:
    INSPECTABLE(NAME(L"ToastNotificationHistory"))
    TWO("History", UN::IToastNotificationHistory, UN::IToastNotificationHistory2)
    STDMETHODIMP RemoveGroup(HSTRING) override { return S_OK; }
    STDMETHODIMP RemoveGroupWithId(HSTRING, HSTRING) override { return S_OK; }
    STDMETHODIMP RemoveGroupedTagWithId(HSTRING, HSTRING, HSTRING) override { return S_OK; }
    STDMETHODIMP RemoveGroupedTag(HSTRING, HSTRING) override { return S_OK; }
    STDMETHODIMP Remove(HSTRING) override { return S_OK; }
    STDMETHODIMP Clear() override { return S_OK; }
    STDMETHODIMP ClearWithId(HSTRING) override { return S_OK; }
    STDMETHODIMP GetHistory(__FIVectorView_1_Windows__CUI__CNotifications__CToastNotification **v) override { *v = new NOTHING(ToastNotification); return S_OK; }
    STDMETHODIMP GetHistoryWithId(HSTRING, __FIVectorView_1_Windows__CUI__CNotifications__CToastNotification **v) override { return GetHistory(v); }
};

class Tiles final : public IActivationFactory, public UN::ITileUpdateManagerStatics {
    LONG refs = 1;
public:
    INSPECTABLE(NAME(L"TileUpdateManager"))
    TWO("Tiles", IActivationFactory, UN::ITileUpdateManagerStatics)
    STDMETHODIMP ActivateInstance(IInspectable **o) override { *o = nullptr; return E_NOTIMPL; }
    STDMETHODIMP CreateTileUpdaterForApplication(UN::ITileUpdater **u) override { *u = new TileUpdater; return S_OK; }
    STDMETHODIMP CreateTileUpdaterForApplicationWithId(HSTRING, UN::ITileUpdater **u) override { *u = new TileUpdater; return S_OK; }
    STDMETHODIMP CreateTileUpdaterForSecondaryTile(HSTRING, UN::ITileUpdater **u) override { *u = new TileUpdater; return S_OK; }
    STDMETHODIMP GetTemplateContent(UN::TileTemplateType t, XD::IXmlDocument **x) override { return ofSystem<UN::ITileUpdateManagerStatics>(NAME(L"TileUpdateManager"), t, x); }
};
class Badges final : public IActivationFactory, public UN::IBadgeUpdateManagerStatics {
    LONG refs = 1;
public:
    INSPECTABLE(NAME(L"BadgeUpdateManager"))
    TWO("Badges", IActivationFactory, UN::IBadgeUpdateManagerStatics)
    STDMETHODIMP ActivateInstance(IInspectable **o) override { *o = nullptr; return E_NOTIMPL; }
    STDMETHODIMP CreateBadgeUpdaterForApplication(UN::IBadgeUpdater **u) override { *u = new BadgeUpdater; return S_OK; }
    STDMETHODIMP CreateBadgeUpdaterForApplicationWithId(HSTRING, UN::IBadgeUpdater **u) override { *u = new BadgeUpdater; return S_OK; }
    STDMETHODIMP CreateBadgeUpdaterForSecondaryTile(HSTRING, UN::IBadgeUpdater **u) override { *u = new BadgeUpdater; return S_OK; }
    STDMETHODIMP GetTemplateContent(UN::BadgeTemplateType t, XD::IXmlDocument **x) override { return ofSystem<UN::IBadgeUpdateManagerStatics>(NAME(L"BadgeUpdateManager"), t, x); }
};
class Toasts final : public IActivationFactory, public UN::IToastNotificationManagerStatics, public UN::IToastNotificationManagerStatics2 {
    LONG refs = 1;
public:
    INSPECTABLE(NAME(L"ToastNotificationManager"))
    STDMETHODIMP QueryInterface(REFIID i, void **o) override {
        *o = nullptr;
        if (i == __uuidof(UN::IToastNotificationManagerStatics)) *o = static_cast<UN::IToastNotificationManagerStatics *>(this);
        else if (i == __uuidof(UN::IToastNotificationManagerStatics2)) *o = static_cast<UN::IToastNotificationManagerStatics2 *>(this);
        else if (i == __uuidof(IActivationFactory) || i == __uuidof(IInspectable) || i == __uuidof(IUnknown) || i == __uuidof(IAgileObject)) *o = static_cast<IActivationFactory *>(this);
        else return refuse("Toasts", i);
        AddRef();
        return S_OK;
    }
    STDMETHODIMP ActivateInstance(IInspectable **o) override { *o = nullptr; return E_NOTIMPL; }
    STDMETHODIMP CreateToastNotifier(UN::IToastNotifier **n) override { *n = new Toaster; return S_OK; }
    STDMETHODIMP CreateToastNotifierWithId(HSTRING, UN::IToastNotifier **n) override { *n = new Toaster; return S_OK; }
    STDMETHODIMP GetTemplateContent(UN::ToastTemplateType t, XD::IXmlDocument **x) override { return ofSystem<UN::IToastNotificationManagerStatics>(NAME(L"ToastNotificationManager"), t, x); }
    STDMETHODIMP get_History(UN::IToastNotificationHistory **h) override { *h = new History; return S_OK; }
};

IActivationFactory *newNotificationFactory(LPCWSTR n) {  // n: without the namespace
    if (!lstrcmpW(n, L"TileUpdateManager")) return new Tiles;
    if (!lstrcmpW(n, L"BadgeUpdateManager")) return new Badges;
    if (!lstrcmpW(n, L"ToastNotificationManager")) return new Toasts;
    return nullptr;
}
