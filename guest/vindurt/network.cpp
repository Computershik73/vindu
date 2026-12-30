// Windows.Networking.Connectivity.NetworkInformation: whether there is the internet, over what, and what it costs. The system's asks three of its
// services (Wcmsvc, netprofm, dusmsvc); here the phone says it (NtVinduNet): one connection, or none.
#include "list.h"
#include <roapi.h>
#include <windows.networking.connectivity.h>
#include <windows.networking.h>

namespace NC = ABI::Windows::Networking::Connectivity;
namespace NN = ABI::Windows::Networking;
namespace WF = ABI::Windows::Foundation;
#define NAME(n) L"Windows.Networking.Connectivity." n
#define NOT_HERE(what) { vlog("vindurt: " what " is asked for, and is not here"); return E_NOTIMPL; }

static const GUID NET_ID = {0x3c9f8a52, 0x71d4, 0x4e0b, {0xa6, 0x15, 0x56, 0x49, 0x4e, 0x44, 0x55, 0x01}};  // as guest/iphlpapi has it
static VINDU_NET now() {
    VINDU_NET n;
    NtVinduNet(&n, 0);
    return n;
}

typedef LIST(HSTRING, HSTRING) Texts;
typedef LIST(Windows__CNetworking__CConnectivity__CConnectionProfile, NC::IConnectionProfile *) Profiles;
typedef LIST(Windows__CNetworking__CConnectivity__CLanIdentifier, NC::ILanIdentifier *) Lans;
typedef LIST(Windows__CNetworking__CHostName, NN::IHostName *) Hosts;
typedef LIST(Windows__CFoundation__CUri, WF::IUriRuntimeClass *) Uris;

// What is asked for with patience is there at once.
template <class O, class H, class T> class Done final : public O, public IAsyncInfo {
    LONG refs = 1;
    T result;
    H *told = nullptr;
public:
    explicit Done(T t) : result(t) {}  // takes it
    ~Done() { drop(result); drop(told); }
    INSPECTABLE(L"Windows.Foundation.IAsyncOperation`1")
    STDMETHODIMP QueryInterface(REFIID i, void **o) override {
        *o = nullptr;
        if (i == __uuidof(IAsyncInfo)) *o = static_cast<IAsyncInfo *>(this);
        else if (i == __uuidof(O) || i == __uuidof(IInspectable) || i == __uuidof(IUnknown) || i == __uuidof(IAgileObject)) *o = static_cast<O *>(this);
        else return refuse("Done", i);
        AddRef();
        return S_OK;
    }
    STDMETHODIMP put_Completed(H *h) override {
        if (told) return E_ILLEGAL_METHOD_CALL;
        told = keep(h);
        if (h) h->Invoke(this, AsyncStatus::Completed);
        return S_OK;
    }
    STDMETHODIMP get_Completed(H **h) override { *h = keep(told); return S_OK; }
    STDMETHODIMP GetResults(T *t) override { *t = keep(result); return S_OK; }
    STDMETHODIMP get_Id(unsigned *n) override { *n = 1; return S_OK; }
    STDMETHODIMP get_Status(AsyncStatus *s) override { *s = AsyncStatus::Completed; return S_OK; }
    STDMETHODIMP get_ErrorCode(HRESULT *h) override { *h = S_OK; return S_OK; }
    STDMETHODIMP Cancel() override { return S_OK; }
    STDMETHODIMP Close() override { return S_OK; }
};
#define DONE(x, T) Done<__FIAsyncOperation_1_##x, __FIAsyncOperationCompletedHandler_1_##x, T>

// ---- the connection ----

class Cost final : public NC::IConnectionCost, public NC::IConnectionCost2 {
    LONG refs = 1;
    bool dear;
public:
    explicit Cost(const VINDU_NET &n) : dear((n.flags & 4) != 0) {}
    INSPECTABLE(NAME(L"ConnectionCost"))
    STDMETHODIMP QueryInterface(REFIID i, void **o) override {
        *o = nullptr;
        if (i == __uuidof(NC::IConnectionCost2)) *o = static_cast<NC::IConnectionCost2 *>(this);
        else if (i == __uuidof(NC::IConnectionCost) || i == __uuidof(IInspectable) || i == __uuidof(IUnknown) || i == __uuidof(IAgileObject)) *o = static_cast<NC::IConnectionCost *>(this);
        else return refuse("Cost", i);
        AddRef();
        return S_OK;
    }
    STDMETHODIMP get_NetworkCostType(NC::NetworkCostType *t) override { *t = dear ? NC::NetworkCostType_Fixed : NC::NetworkCostType_Unrestricted; return S_OK; }
    STDMETHODIMP get_Roaming(boolean *v) override { *v = false; return S_OK; }
    STDMETHODIMP get_OverDataLimit(boolean *v) override { *v = false; return S_OK; }
    STDMETHODIMP get_ApproachingDataLimit(boolean *v) override { *v = false; return S_OK; }
    STDMETHODIMP get_BackgroundDataUsageRestricted(boolean *v) override { *v = false; return S_OK; }
};
class Plan final : public NC::IDataPlanStatus {  // nothing is known of it
    LONG refs = 1;
public:
    INSPECTABLE(NAME(L"DataPlanStatus"))
    PLAIN("Plan", NC::IDataPlanStatus)
    STDMETHODIMP get_DataPlanUsage(NC::IDataPlanUsage **v) override { *v = nullptr; return S_OK; }
    STDMETHODIMP get_DataLimitInMegabytes(__FIReference_1_UINT32 **v) override { *v = nullptr; return S_OK; }
    STDMETHODIMP get_InboundBitsPerSecond(__FIReference_1_UINT64 **v) override { *v = nullptr; return S_OK; }
    STDMETHODIMP get_OutboundBitsPerSecond(__FIReference_1_UINT64 **v) override { *v = nullptr; return S_OK; }
    STDMETHODIMP get_NextBillingCycle(__FIReference_1_Windows__CFoundation__CDateTime **v) override { *v = nullptr; return S_OK; }
    STDMETHODIMP get_MaxTransferSizeInMegabytes(__FIReference_1_UINT32 **v) override { *v = nullptr; return S_OK; }
};
class Security final : public NC::INetworkSecuritySettings {
    LONG refs = 1;
    bool mobile;
public:
    explicit Security(const VINDU_NET &n) : mobile((n.flags & 8) != 0) {}
    INSPECTABLE(NAME(L"NetworkSecuritySettings"))
    PLAIN("Security", NC::INetworkSecuritySettings)
    STDMETHODIMP get_NetworkAuthenticationType(NC::NetworkAuthenticationType *t) override { *t = mobile ? NC::NetworkAuthenticationType_None : NC::NetworkAuthenticationType_RsnaPsk; return S_OK; }
    STDMETHODIMP get_NetworkEncryptionType(NC::NetworkEncryptionType *t) override { *t = mobile ? NC::NetworkEncryptionType_None : NC::NetworkEncryptionType_Ccmp; return S_OK; }
};
class Item final : public NC::INetworkItem {
    LONG refs = 1;
public:
    INSPECTABLE(NAME(L"NetworkItem"))
    PLAIN("Item", NC::INetworkItem)
    STDMETHODIMP get_NetworkId(GUID *g) override { *g = NET_ID; return S_OK; }
    STDMETHODIMP GetNetworkTypes(NC::NetworkTypes *t) override { *t = NC::NetworkTypes_Internet; return S_OK; }
};
static NC::IConnectionProfile *newProfile(const VINDU_NET &n);
class Adapter final : public NC::INetworkAdapter {
    LONG refs = 1;
    VINDU_NET net;
public:
    explicit Adapter(const VINDU_NET &n) : net(n) {}
    INSPECTABLE(NAME(L"NetworkAdapter"))
    PLAIN("Adapter", NC::INetworkAdapter)
    STDMETHODIMP get_OutboundMaxBitsPerSecond(UINT64 *v) override { *v = 100000000; return S_OK; }
    STDMETHODIMP get_InboundMaxBitsPerSecond(UINT64 *v) override { *v = 100000000; return S_OK; }
    STDMETHODIMP get_IanaInterfaceType(UINT32 *v) override { *v = net.flags & 8 ? 243 : 71; return S_OK; }  // GSM's and its heirs', or 802.11's
    STDMETHODIMP get_NetworkItem(NC::INetworkItem **v) override { *v = new Item; return S_OK; }
    STDMETHODIMP get_NetworkAdapterId(GUID *g) override { *g = NET_ID; return S_OK; }
    STDMETHODIMP GetConnectedProfileAsync(__FIAsyncOperation_1_Windows__CNetworking__CConnectivity__CConnectionProfile **o) override {
        *o = new DONE(Windows__CNetworking__CConnectivity__CConnectionProfile, NC::IConnectionProfile *)(newProfile(net));
        return S_OK;
    }
};
class Wlan final : public NC::IWlanConnectionProfileDetails {
    LONG refs = 1;
public:
    INSPECTABLE(NAME(L"WlanConnectionProfileDetails"))
    PLAIN("Wlan", NC::IWlanConnectionProfileDetails)
    STDMETHODIMP GetConnectedSsid(HSTRING *s) override { return text(L"Wi-Fi", s); }  // (its name is told only to who may know where the phone is)
};
class Profile final : public NC::IConnectionProfile, public NC::IConnectionProfile2 {
    LONG refs = 1;
    VINDU_NET net;
    LPCWSTR name() { return net.flags & 8 ? L"Cellular" : L"Wi-Fi"; }
public:
    explicit Profile(const VINDU_NET &n) : net(n) {}
    INSPECTABLE(NAME(L"ConnectionProfile"))
    STDMETHODIMP QueryInterface(REFIID i, void **o) override {
        *o = nullptr;
        if (i == __uuidof(NC::IConnectionProfile2)) *o = static_cast<NC::IConnectionProfile2 *>(this);
        else if (i == __uuidof(NC::IConnectionProfile) || i == __uuidof(IInspectable) || i == __uuidof(IUnknown) || i == __uuidof(IAgileObject)) *o = static_cast<NC::IConnectionProfile *>(this);
        else return refuse("Profile", i);
        AddRef();
        return S_OK;
    }
    STDMETHODIMP get_ProfileName(HSTRING *s) override { return text(name(), s); }
    STDMETHODIMP GetNetworkConnectivityLevel(NC::NetworkConnectivityLevel *l) override {  // of now, for who keeps a profile and asks it again
        *l = now().flags & 3 ? NC::NetworkConnectivityLevel_InternetAccess : NC::NetworkConnectivityLevel_None;
        return S_OK;
    }
    STDMETHODIMP GetNetworkNames(__FIVectorView_1_HSTRING **v) override {
        HSTRING s;
        Texts *t = new Texts;
        if (SUCCEEDED(text(name(), &s))) t->add(s);
        *v = t;
        return S_OK;
    }
    STDMETHODIMP GetConnectionCost(NC::IConnectionCost **c) override { *c = new Cost(now()); return S_OK; }
    STDMETHODIMP GetDataPlanStatus(NC::IDataPlanStatus **p) override { *p = new Plan; return S_OK; }
    STDMETHODIMP get_NetworkAdapter(NC::INetworkAdapter **a) override { *a = new Adapter(net); return S_OK; }
    STDMETHODIMP GetLocalUsage(WF::DateTime, WF::DateTime, NC::IDataUsage **v) override { *v = nullptr; NOT_HERE("ConnectionProfile.GetLocalUsage") }
    STDMETHODIMP GetLocalUsagePerRoamingStates(WF::DateTime, WF::DateTime, NC::RoamingStates, NC::IDataUsage **v) override { *v = nullptr; NOT_HERE("ConnectionProfile.GetLocalUsage") }
    STDMETHODIMP get_NetworkSecuritySettings(NC::INetworkSecuritySettings **s) override { *s = new Security(net); return S_OK; }
    STDMETHODIMP get_IsWwanConnectionProfile(boolean *v) override { *v = (net.flags & 8) != 0; return S_OK; }
    STDMETHODIMP get_IsWlanConnectionProfile(boolean *v) override { *v = !(net.flags & 8); return S_OK; }
    STDMETHODIMP get_WwanConnectionProfileDetails(NC::IWwanConnectionProfileDetails **v) override { *v = nullptr; return S_OK; }
    STDMETHODIMP get_WlanConnectionProfileDetails(NC::IWlanConnectionProfileDetails **v) override { *v = net.flags & 8 ? nullptr : new Wlan; return S_OK; }
    STDMETHODIMP get_ServiceProviderGuid(__FIReference_1_GUID **v) override { *v = nullptr; return S_OK; }
    STDMETHODIMP GetSignalBars(__FIReference_1_byte **v) override { *v = nullptr; return S_OK; }
    STDMETHODIMP GetDomainConnectivityLevel(NC::DomainConnectivityLevel *l) override { *l = NC::DomainConnectivityLevel_None; return S_OK; }
    STDMETHODIMP GetNetworkUsageAsync(WF::DateTime, WF::DateTime, NC::DataUsageGranularity, NC::NetworkUsageStates,
                                      __FIAsyncOperation_1___FIVectorView_1_Windows__CNetworking__CConnectivity__CNetworkUsage **v) override { *v = nullptr; NOT_HERE("ConnectionProfile.GetNetworkUsageAsync") }
    STDMETHODIMP GetConnectivityIntervalsAsync(WF::DateTime, WF::DateTime, NC::NetworkUsageStates,
                                               __FIAsyncOperation_1___FIVectorView_1_Windows__CNetworking__CConnectivity__CConnectivityInterval **v) override { *v = nullptr; NOT_HERE("ConnectionProfile.GetConnectivityIntervalsAsync") }
};
static NC::IConnectionProfile *newProfile(const VINDU_NET &n) { return n.flags & 3 ? new Profile(n) : nullptr; }

// ---- the phone's own names and addresses ----

template <class S> static HRESULT ofSystem(LPCWSTR name, S **s) {
    HSTRING h;
    HSTRING_HEADER head;
    HRESULT hr = WindowsCreateStringReference(name, lstrlenW(name), &head, &h);
    return FAILED(hr) ? hr : RoGetActivationFactory(h, __uuidof(S), reinterpret_cast<void **>(s));
}
class Where final : public NC::IIPInformation {
    LONG refs = 1;
    VINDU_NET net;
    BYTE bits;
public:
    Where(const VINDU_NET &n, BYTE b) : net(n), bits(b) {}
    INSPECTABLE(NAME(L"IPInformation"))
    PLAIN("Where", NC::IIPInformation)
    STDMETHODIMP get_NetworkAdapter(NC::INetworkAdapter **a) override { *a = new Adapter(net); return S_OK; }
    STDMETHODIMP get_PrefixLength(__FIReference_1_byte **v) override {
        WF::IPropertyValueStatics *p;
        IInspectable *o = nullptr;
        *v = nullptr;
        HRESULT hr = ofSystem(L"Windows.Foundation.PropertyValue", &p);
        if (FAILED(hr)) return hr;
        hr = p->CreateUInt8(bits, &o);
        p->Release();
        if (SUCCEEDED(hr)) hr = o->QueryInterface(__uuidof(__FIReference_1_byte), reinterpret_cast<void **>(v)), o->Release();
        return hr;
    }
};
class Host final : public NN::IHostName {  // the system's HostName, but that it knows where it was found
    LONG refs = 1;
    NN::IHostName *real;
    VINDU_NET net;
    BYTE bits;
public:
    Host(NN::IHostName *r, const VINDU_NET &n, BYTE b) : real(r), net(n), bits(b) {}
    ~Host() { real->Release(); }
    INSPECTABLE(L"Windows.Networking.HostName")
    STDMETHODIMP QueryInterface(REFIID i, void **o) override {
        if (i != __uuidof(NN::IHostName) && i != __uuidof(IInspectable) && i != __uuidof(IUnknown)) return real->QueryInterface(i, o);
        *o = static_cast<NN::IHostName *>(this);
        AddRef();
        return S_OK;
    }
    STDMETHODIMP get_IPInformation(NC::IIPInformation **v) override { *v = new Where(net, bits); return S_OK; }
    STDMETHODIMP get_RawName(HSTRING *s) override { return real->get_RawName(s); }
    STDMETHODIMP get_DisplayName(HSTRING *s) override { return real->get_DisplayName(s); }
    STDMETHODIMP get_CanonicalName(HSTRING *s) override { return real->get_CanonicalName(s); }
    STDMETHODIMP get_Type(NN::HostNameType *t) override { return real->get_Type(t); }
    STDMETHODIMP IsEqual(NN::IHostName *h, boolean *v) override { return real->IsEqual(h, v); }
};
static NN::IHostName *newHost(LPCWSTR name) {
    NN::IHostNameFactory *f;
    NN::IHostName *h = nullptr;
    HSTRING s;
    HSTRING_HEADER head;
    if (FAILED(ofSystem(L"Windows.Networking.HostName", &f))) return nullptr;
    if (SUCCEEDED(WindowsCreateStringReference(name, lstrlenW(name), &head, &s))) f->CreateHostName(s, &h);
    f->Release();
    return h;
}
static void write(WCHAR *&p, UINT v, UINT base) {
    WCHAR d[8];
    int k = 0;
    do d[k++] = L"0123456789abcdef"[v % base], v /= base; while (v);
    while (k) *p++ = d[--k];
}
static void hosts(Hosts *l) {
    VINDU_NET n = now();
    WCHAR b[256], *p = b;
    DWORD k = ARRAYSIZE(b);
    NN::IHostName *h;
    if (GetComputerNameExW(ComputerNameDnsHostname, b, &k) && (h = newHost(b))) l->add(h);
    if (n.flags & 1) {
        for (int i = 0; i < 4; i++) { if (i) *p++ = '.'; write(p, n.four[i], 10); }
        *p = 0;
        if ((h = newHost(b))) l->add(new Host(h, n, 24));
    }
    if (n.flags & 2) {
        p = b;
        for (int i = 0; i < 8; i++) { if (i) *p++ = ':'; write(p, n.six[i * 2] << 8 | n.six[i * 2 + 1], 16); }
        *p = 0;
        if ((h = newHost(b))) l->add(new Host(h, n, 64));
    }
}
class Direct final : public NC::IProxyConfiguration {  // (Android's own proxy, if it has one, is not told yet)
    LONG refs = 1;
public:
    INSPECTABLE(NAME(L"ProxyConfiguration"))
    PLAIN("Direct", NC::IProxyConfiguration)
    STDMETHODIMP get_ProxyUris(__FIVectorView_1_Windows__CFoundation__CUri **v) override { *v = new Uris; return S_OK; }
    STDMETHODIMP get_CanConnectDirectly(boolean *v) override { *v = true; return S_OK; }
};

// ---- who wants to know when it changes ----

struct Listener { Listener *next; NC::INetworkStatusChangedEventHandler *h; INT64 id; };
static Listener *g_all;
static SRWLOCK g_lock = SRWLOCK_INIT;
static DWORD WINAPI watch(PVOID) {
    RoInitialize(RO_INIT_MULTITHREADED);
    for (VINDU_NET n = now();;) {
        NtVinduNet(&n, n.count);  // comes back when it is another
        NC::INetworkStatusChangedEventHandler *who[16];
        UINT k = 0;
        AcquireSRWLockShared(&g_lock);
        for (Listener *l = g_all; l && k < ARRAYSIZE(who); l = l->next) who[k++] = keep(l->h);
        ReleaseSRWLockShared(&g_lock);
        while (k) who[--k]->Invoke(nullptr), who[k]->Release();
    }
}
static BOOL CALLBACK begin(PINIT_ONCE, PVOID, PVOID *) {
    HANDLE t = CreateThread(nullptr, 0, watch, nullptr, 0, nullptr);
    if (t) CloseHandle(t);
    return t != nullptr;
}

class Information final : public IActivationFactory, public NC::INetworkInformationStatics, public NC::INetworkInformationStatics2 {
    LONG refs = 1;
public:
    INSPECTABLE(NAME(L"NetworkInformation"))
    STDMETHODIMP QueryInterface(REFIID i, void **o) override {
        *o = nullptr;
        if (i == __uuidof(NC::INetworkInformationStatics)) *o = static_cast<NC::INetworkInformationStatics *>(this);
        else if (i == __uuidof(NC::INetworkInformationStatics2)) *o = static_cast<NC::INetworkInformationStatics2 *>(this);
        else if (i == __uuidof(IActivationFactory) || i == __uuidof(IInspectable) || i == __uuidof(IUnknown) || i == __uuidof(IAgileObject)) *o = static_cast<IActivationFactory *>(this);
        else return refuse("NetworkInformation", i);
        AddRef();
        return S_OK;
    }
    STDMETHODIMP ActivateInstance(IInspectable **o) override { *o = nullptr; return E_NOTIMPL; }
    STDMETHODIMP GetConnectionProfiles(__FIVectorView_1_Windows__CNetworking__CConnectivity__CConnectionProfile **v) override {
        Profiles *p = new Profiles;
        p->add(newProfile(now()));
        *v = p;
        return S_OK;
    }
    STDMETHODIMP GetInternetConnectionProfile(NC::IConnectionProfile **p) override { *p = newProfile(now()); return S_OK; }
    STDMETHODIMP GetLanIdentifiers(__FIVectorView_1_Windows__CNetworking__CConnectivity__CLanIdentifier **v) override { *v = new Lans; return S_OK; }
    STDMETHODIMP GetHostNames(__FIVectorView_1_Windows__CNetworking__CHostName **v) override {
        Hosts *h = new Hosts;
        hosts(h);
        *v = h;
        return S_OK;
    }
    STDMETHODIMP GetProxyConfigurationAsync(WF::IUriRuntimeClass *, __FIAsyncOperation_1_Windows__CNetworking__CConnectivity__CProxyConfiguration **o) override {
        *o = new DONE(Windows__CNetworking__CConnectivity__CProxyConfiguration, NC::IProxyConfiguration *)(new Direct);
        return S_OK;
    }
    STDMETHODIMP GetSortedEndpointPairs(__FIIterable_1_Windows__CNetworking__CEndpointPair *, NN::HostNameSortOptions, __FIVectorView_1_Windows__CNetworking__CEndpointPair **v) override {
        *v = nullptr;
        NOT_HERE("NetworkInformation.GetSortedEndpointPairs")
    }
    STDMETHODIMP add_NetworkStatusChanged(NC::INetworkStatusChangedEventHandler *h, EventRegistrationToken *t) override {
        static INIT_ONCE once = INIT_ONCE_STATIC_INIT;
        static LONG last;
        if (!h || !InitOnceExecuteOnce(&once, begin, nullptr, nullptr)) return E_INVALIDARG;
        Listener *l = new Listener{nullptr, keep(h), InterlockedIncrement(&last)};
        AcquireSRWLockExclusive(&g_lock);
        l->next = g_all, g_all = l;
        ReleaseSRWLockExclusive(&g_lock);
        t->value = l->id;
        return S_OK;
    }
    STDMETHODIMP remove_NetworkStatusChanged(EventRegistrationToken t) override {
        Listener *gone = nullptr;
        AcquireSRWLockExclusive(&g_lock);
        for (Listener **p = &g_all; *p; p = &(*p)->next) if ((*p)->id == t.value) { gone = *p, *p = gone->next; break; }
        ReleaseSRWLockExclusive(&g_lock);
        if (gone) gone->h->Release(), delete gone;
        return S_OK;
    }
    STDMETHODIMP FindConnectionProfilesAsync(NC::IConnectionProfileFilter *, __FIAsyncOperation_1___FIVectorView_1_Windows__CNetworking__CConnectivity__CConnectionProfile **o) override {
        __FIVectorView_1_Windows__CNetworking__CConnectivity__CConnectionProfile *v;
        GetConnectionProfiles(&v);
        *o = new DONE(__FIVectorView_1_Windows__CNetworking__CConnectivity__CConnectionProfile, __FIVectorView_1_Windows__CNetworking__CConnectivity__CConnectionProfile *)(v);
        return S_OK;
    }
};
IActivationFactory *newNetworkFactory() { return new Information; }
