// What apps ask of the network they are in. The exit code: 1 there is the internet by NetworkInformation, 2 it says over what and at what cost,
// 4 the phone's own address is among its host names, with its adapter, 8 iphlpapi has the same address, 16 the change that the host makes is told; 31 is right
// (SCRIPT="20:net:5" for tools/listen.sh).
#include <winsock2.h>
#include <windows.h>
#include <iphlpapi.h>
#include <roapi.h>
#include <winstring.h>
#include <windows.networking.connectivity.h>
#include <windows.networking.h>

extern "C" int _fltused = 0;
extern "C" int __cdecl _purecall() { return 0; }
#pragma function(memset, memcmp)
extern "C" void *__cdecl memset(void *p, int c, size_t n) { for (volatile char *b = static_cast<char *>(p); n--;) *b++ = char(c); return p; }
extern "C" int __cdecl memcmp(const void *a, const void *b, size_t n) {
    for (const unsigned char *x = static_cast<const unsigned char *>(a), *y = static_cast<const unsigned char *>(b); n--; x++, y++) if (*x != *y) return *x - *y;
    return 0;
}
namespace NC = ABI::Windows::Networking::Connectivity;
static void say(const char *what, unsigned n) {
    char b[120], d[12];
    int i = 0, k = 0;
    while (*what) b[i++] = *what++;
    do d[k++] = "0123456789abcdef"[n & 15], n >>= 4; while (n);
    while (k) b[i++] = d[--k];
    b[i++] = '\n';
    DWORD w;
    WriteFile(GetStdHandle(STD_OUTPUT_HANDLE), b, i, &w, nullptr);
}
static HANDLE g_changed;
class Told final : public NC::INetworkStatusChangedEventHandler {
public:
    STDMETHODIMP QueryInterface(REFIID i, void **o) override { *o = i == __uuidof(NC::INetworkStatusChangedEventHandler) || i == __uuidof(IUnknown) || i == __uuidof(IAgileObject) ? this : nullptr; return *o ? S_OK : E_NOINTERFACE; }
    STDMETHODIMP_(ULONG) AddRef() override { return 2; }
    STDMETHODIMP_(ULONG) Release() override { return 1; }
    STDMETHODIMP Invoke(IInspectable *) override { SetEvent(g_changed); return S_OK; }
};
extern "C" void start() {
    int r = 0;
    RoInitialize(RO_INIT_MULTITHREADED);
    g_changed = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    NC::INetworkInformationStatics *s = nullptr;
    HSTRING_HEADER h;
    HSTRING n;
    static const WCHAR name[] = L"Windows.Networking.Connectivity.NetworkInformation";
    WindowsCreateStringReference(name, ARRAYSIZE(name) - 1, &h, &n);
    HRESULT e = RoGetActivationFactory(n, __uuidof(NC::INetworkInformationStatics), reinterpret_cast<void **>(&s));
    if (FAILED(e)) { say("no NetworkInformation: ", e); ExitProcess(0); }
    static Told told;
    EventRegistrationToken t;
    s->add_NetworkStatusChanged(&told, &t);
    NC::IConnectionProfile *p = nullptr;
    NC::NetworkConnectivityLevel level = NC::NetworkConnectivityLevel_None;
    if (SUCCEEDED(s->GetInternetConnectionProfile(&p)) && p && SUCCEEDED(p->GetNetworkConnectivityLevel(&level)) && level == NC::NetworkConnectivityLevel_InternetAccess) r |= 1;
    NC::IConnectionCost *c;
    NC::NetworkCostType cost;
    NC::INetworkAdapter *a;
    UINT32 kind;
    if (p && SUCCEEDED(p->GetConnectionCost(&c)) && SUCCEEDED(c->get_NetworkCostType(&cost)) && cost == NC::NetworkCostType_Unrestricted && SUCCEEDED(p->get_NetworkAdapter(&a)) &&
        SUCCEEDED(a->get_IanaInterfaceType(&kind)) && kind == 71) r |= 2;
    __FIVectorView_1_Windows__CNetworking__CHostName *v;
    WCHAR mine[64] = L"";
    if (SUCCEEDED(e = s->GetHostNames(&v))) {
        UINT k = 0;
        v->get_Size(&k);
        for (UINT i = 0; i < k; i++) {
            ABI::Windows::Networking::IHostName *x;
            ABI::Windows::Networking::HostNameType type;
            NC::IIPInformation *w;
            HSTRING raw;
            __FIReference_1_byte *bits;
            BYTE b = 0;
            v->GetAt(i, &x);
            x->get_Type(&type);
            x->get_RawName(&raw);
            if (type != ABI::Windows::Networking::HostNameType_Ipv4 || FAILED(e = x->get_IPInformation(&w)) || !w) continue;
            if (SUCCEEDED(e = w->get_PrefixLength(&bits)) && SUCCEEDED(bits->get_Value(&b)) && b == 24) r |= 4;
            lstrcpynW(mine, WindowsGetStringRawBuffer(raw, nullptr), ARRAYSIZE(mine));
        }
        if (!(r & 4)) say("host names: ", k), say("the last answer: ", e);
    } else say("no host names: ", e);
    static BYTE room[16384];
    ULONG size = sizeof room;
    e = GetAdaptersAddresses(AF_INET, 0, nullptr, reinterpret_cast<IP_ADAPTER_ADDRESSES *>(room), &size);
    WSADATA d;
    WSAStartup(0x202, &d);
    for (IP_ADAPTER_ADDRESSES *x = e ? nullptr : reinterpret_cast<IP_ADAPTER_ADDRESSES *>(room); x; x = x->Next) {
        WCHAR b[64];
        DWORD k = ARRAYSIZE(b);
        if (x->FirstUnicastAddress && !WSAAddressToStringW(x->FirstUnicastAddress->Address.lpSockaddr, x->FirstUnicastAddress->Address.iSockaddrLength, nullptr, b, &k) && *mine && !lstrcmpW(b, mine)) r |= 8;
    }
    if (!(r & 8)) say("adapters: ", e);
    if (WaitForSingleObject(g_changed, 30000) == WAIT_OBJECT_0 && SUCCEEDED(p->GetConnectionCost(&c)) && SUCCEEDED(c->get_NetworkCostType(&cost)) && cost == NC::NetworkCostType_Fixed) r |= 16;
    ExitProcess(r);
}
