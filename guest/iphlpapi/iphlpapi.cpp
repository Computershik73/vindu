// Vindu's own part of iphlpapi.dll: what Windows' asks of the driver Nsi. A program sees two interfaces: the loop, and one for whatever network
// the phone is in, with the addresses that connections go out by (NtVinduNet). What only counts, parses or converts is Windows' own.
#define _IPHLPAPI_
#include <winsock2.h>
#include "../vindu.h"
#include <ws2ipdef.h>
#include <iphlpapi.h>
#include <netioapi.h>

static const NET_IFINDEX LOOP = 1, NET = 2;
static const GUID LOOP_ID = {0x6b1e1f00, 0x5a1c, 0x11e7, {0x90, 0x7b, 0x80, 0x6e, 0x6f, 0x6e, 0x69, 0x63}},
                  NET_ID = {0x3c9f8a52, 0x71d4, 0x4e0b, {0xa6, 0x15, 0x56, 0x49, 0x4e, 0x44, 0x55, 0x01}};
static const char LOOP_NAME[] = "{6B1E1F00-5A1C-11E7-907B-806E6F6E6963}", NET_NAME[] = "{3C9F8A52-71D4-4E0B-A615-56494E445501}";
static const ADDRESS_FAMILY FAMILIES[] = {AF_INET, AF_INET6};
static const BYTE MAC[6] = {2, 0, 0, 0, 0, 0};  // what Android tells apps

static VINDU_NET net() {
    VINDU_NET n;
    NtVinduNet(&n, 0);
    return n;
}
static bool there(const VINDU_NET &n) { return (n.flags & 3) != 0; }
static IFTYPE kindOf(const VINDU_NET &n) { return n.flags & 8 ? IFTYPE(IF_TYPE_WWANPP) : IFTYPE(IF_TYPE_IEEE80211); }
static NET_LUID luid(NET_IFINDEX i, const VINDU_NET &n) {
    NET_LUID l;
    l.Value = 0;
    l.Info.NetLuidIndex = i == LOOP ? 0 : 1;
    l.Info.IfType = i == LOOP ? IF_TYPE_SOFTWARE_LOOPBACK : kindOf(n);
    return l;
}
static NET_IFINDEX indexOf(const NET_LUID *l) { return !l->Value ? 0 : l->Info.IfType == IF_TYPE_SOFTWARE_LOOPBACK ? LOOP : l->Info.NetLuidIndex == 1 ? NET : 0; }
static NET_IFINDEX which(const NET_LUID &l, NET_IFINDEX i) { return l.Value ? indexOf(&l) : i == LOOP || i == NET ? i : 0; }
static LPCWSTR alias(NET_IFINDEX i, const VINDU_NET &n) { return i == LOOP ? L"Loopback Pseudo-Interface 1" : n.flags & 8 ? L"Cellular" : L"Wi-Fi"; }
static LPCWSTR describe(NET_IFINDEX i, const VINDU_NET &n) { return i == LOOP ? L"Software Loopback Interface 1" : n.flags & 8 ? L"Mobile Broadband Adapter" : L"Wi-Fi Adapter"; }
static PVOID room(SIZE_T n) { return HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, n); }

// An interface's address of a family, if it has one.
static bool address(NET_IFINDEX i, ADDRESS_FAMILY family, const VINDU_NET &n, SOCKADDR_INET *a) {
    memset(a, 0, sizeof *a);
    a->si_family = family;
    if (family == AF_INET) {
        if (i == LOOP) a->Ipv4.sin_addr.S_un.S_addr = 0x0100007F;
        else if (n.flags & 1) memcpy(&a->Ipv4.sin_addr, n.four, 4);
        else return false;
    } else if (family == AF_INET6) {
        if (i == LOOP) a->Ipv6.sin6_addr.u.Byte[15] = 1;
        else if (n.flags & 2) memcpy(&a->Ipv6.sin6_addr, n.six, 16);
        else return false;
    } else return false;
    return true;
}
static UINT8 prefixOf(NET_IFINDEX i, ADDRESS_FAMILY family) { return family == AF_INET ? i == LOOP ? 8 : 24 : i == LOOP ? 128 : 64; }
static bool looped(const SOCKADDR *a) {
    if (a->sa_family == AF_INET) return reinterpret_cast<const BYTE *>(&reinterpret_cast<const SOCKADDR_IN *>(a)->sin_addr)[0] == 127;
    const BYTE *b = reinterpret_cast<const SOCKADDR_IN6 *>(a)->sin6_addr.u.Byte;
    for (int i = 0; i < 15; i++) if (b[i]) return b[10] == 0xFF && b[11] == 0xFF && b[12] == 127;
    return b[15] == 1;
}

// ---- names of interfaces ----

extern "C" NETIO_STATUS WINAPI ConvertInterfaceLuidToIndex(const NET_LUID *l, PNET_IFINDEX i) { return (*i = indexOf(l)) ? NO_ERROR : ERROR_INVALID_PARAMETER; }
extern "C" NETIO_STATUS WINAPI ConvertInterfaceIndexToLuid(NET_IFINDEX i, PNET_LUID l) {
    if (i != LOOP && i != NET) { l->Value = 0; return ERROR_FILE_NOT_FOUND; }
    *l = luid(i, net());
    return NO_ERROR;
}
extern "C" NETIO_STATUS WINAPI ConvertInterfaceLuidToGuid(const NET_LUID *l, GUID *g) {
    NET_IFINDEX i = indexOf(l);
    if (!i) return ERROR_INVALID_PARAMETER;
    *g = i == LOOP ? LOOP_ID : NET_ID;
    return NO_ERROR;
}
extern "C" NETIO_STATUS WINAPI ConvertInterfaceGuidToLuid(const GUID *g, PNET_LUID l) {
    NET_IFINDEX i = *g == LOOP_ID ? LOOP : *g == NET_ID ? NET : 0;
    l->Value = 0;
    if (!i) return ERROR_INVALID_PARAMETER;
    *l = luid(i, net());
    return NO_ERROR;
}
static NETIO_STATUS give(LPCWSTR s, PWSTR o, SIZE_T n) {
    SIZE_T k = lstrlenW(s) + 1;
    if (n < k) return ERROR_NOT_ENOUGH_MEMORY;
    memcpy(o, s, k * sizeof(WCHAR));
    return NO_ERROR;
}
extern "C" NETIO_STATUS WINAPI ConvertInterfaceLuidToAlias(const NET_LUID *l, PWSTR o, SIZE_T n) { return indexOf(l) ? give(alias(indexOf(l), net()), o, n) : ERROR_INVALID_PARAMETER; }
extern "C" NETIO_STATUS WINAPI ConvertInterfaceAliasToLuid(const WCHAR *s, PNET_LUID l) {
    VINDU_NET n = net();
    l->Value = 0;
    for (NET_IFINDEX i = LOOP; i <= NET; i++) if (!lstrcmpiW(s, alias(i, n))) { *l = luid(i, n); return NO_ERROR; }
    return ERROR_INVALID_PARAMETER;
}
extern "C" PCHAR WINAPI if_indextoname(NET_IFINDEX i, PCHAR o) {
    if (i != LOOP && i != NET) return nullptr;
    lstrcpyA(o, i == LOOP ? "loopback_0" : net().flags & 8 ? "wwanpp_1" : "wireless_1");
    return o;
}
extern "C" NET_IFINDEX WINAPI if_nametoindex(PCSTR s) { return !lstrcmpiA(s, "loopback_0") ? LOOP : !lstrcmpiA(s, "wwanpp_1") || !lstrcmpiA(s, "wireless_1") ? NET : 0; }

// ---- interfaces ----

static void fill(NET_IFINDEX i, const VINDU_NET &n, MIB_IF_ROW2 *r) {
    memset(r, 0, sizeof *r);
    r->InterfaceLuid = luid(i, n);
    r->InterfaceIndex = i;
    r->InterfaceGuid = i == LOOP ? LOOP_ID : NET_ID;
    lstrcpyW(r->Alias, alias(i, n));
    lstrcpyW(r->Description, describe(i, n));
    r->Type = r->InterfaceLuid.Info.IfType;
    r->Mtu = i == LOOP ? ~0u : 1500;
    r->AdminStatus = NET_IF_ADMIN_STATUS_UP;
    r->OperStatus = i == LOOP || there(n) ? IfOperStatusUp : IfOperStatusDown;
    r->MediaConnectState = i == LOOP || there(n) ? MediaConnectStateConnected : MediaConnectStateDisconnected;
    r->ConnectionType = NET_IF_CONNECTION_DEDICATED;
    r->AccessType = i == LOOP ? NET_IF_ACCESS_LOOPBACK : NET_IF_ACCESS_BROADCAST;
    r->DirectionType = NET_IF_DIRECTION_SENDRECEIVE;
    r->TransmitLinkSpeed = r->ReceiveLinkSpeed = i == LOOP ? 1073741824 : 100000000;
    if (i == LOOP) { r->MediaType = NdisMediumLoopback; return; }
    r->MediaType = n.flags & 8 ? NdisMediumWirelessWan : NdisMedium802_3;
    r->PhysicalMediumType = n.flags & 8 ? NdisPhysicalMediumWirelessWan : NdisPhysicalMediumNative802_11;
    r->PhysicalAddressLength = sizeof MAC;
    memcpy(r->PhysicalAddress, MAC, sizeof MAC);
    memcpy(r->PermanentPhysicalAddress, MAC, sizeof MAC);
    r->InterfaceAndOperStatusFlags.HardwareInterface = r->InterfaceAndOperStatusFlags.ConnectorPresent = TRUE;
    r->InterfaceAndOperStatusFlags.NotMediaConnected = !there(n);
}
extern "C" NETIO_STATUS WINAPI GetIfEntry2(PMIB_IF_ROW2 r) {
    NET_IFINDEX i = which(r->InterfaceLuid, r->InterfaceIndex);
    if (!i) return ERROR_FILE_NOT_FOUND;
    fill(i, net(), r);
    return NO_ERROR;
}
extern "C" NETIO_STATUS WINAPI GetIfEntry2Ex(MIB_IF_ENTRY_LEVEL, PMIB_IF_ROW2 r) { return GetIfEntry2(r); }
extern "C" NETIO_STATUS WINAPI GetIfTable2(PMIB_IF_TABLE2 *o) {
    MIB_IF_TABLE2 *t = *o = static_cast<MIB_IF_TABLE2 *>(room(sizeof(MIB_IF_TABLE2) + sizeof(MIB_IF_ROW2)));
    if (!t) return ERROR_NOT_ENOUGH_MEMORY;
    VINDU_NET n = net();
    t->NumEntries = 2;
    fill(LOOP, n, &t->Table[0]), fill(NET, n, &t->Table[1]);
    return NO_ERROR;
}
extern "C" NETIO_STATUS WINAPI GetIfTable2Ex(MIB_IF_TABLE_LEVEL, PMIB_IF_TABLE2 *o) { return GetIfTable2(o); }
extern "C" NETIO_STATUS WINAPI GetIfStackTable(PMIB_IFSTACK_TABLE *o) { return (*o = static_cast<PMIB_IFSTACK_TABLE>(room(sizeof(MIB_IFSTACK_TABLE)))) ? NO_ERROR : ERROR_NOT_ENOUGH_MEMORY; }
extern "C" NETIO_STATUS WINAPI GetInvertedIfStackTable(PMIB_INVERTEDIFSTACK_TABLE *o) {
    return (*o = static_cast<PMIB_INVERTEDIFSTACK_TABLE>(room(sizeof(MIB_INVERTEDIFSTACK_TABLE)))) ? NO_ERROR : ERROR_NOT_ENOUGH_MEMORY;
}
extern "C" VOID WINAPI FreeMibTable(PVOID p) { if (p) HeapFree(GetProcessHeap(), 0, p); }
extern "C" DWORD WINAPI GetNumberOfInterfaces(PDWORD n) { *n = 2; return NO_ERROR; }
static void fill(NET_IFINDEX i, const VINDU_NET &n, MIB_IFROW *r) {
    MIB_IF_ROW2 a;
    fill(i, n, &a);
    memset(r, 0, sizeof *r);
    lstrcpyW(r->wszName, a.Alias);
    r->dwIndex = i, r->dwType = a.Type, r->dwMtu = a.Mtu, r->dwSpeed = DWORD(a.TransmitLinkSpeed);
    r->dwPhysAddrLen = a.PhysicalAddressLength;
    memcpy(r->bPhysAddr, a.PhysicalAddress, a.PhysicalAddressLength);
    r->dwAdminStatus = MIB_IF_ADMIN_STATUS_UP;
    r->dwOperStatus = a.OperStatus == IfOperStatusUp ? IF_OPER_STATUS_OPERATIONAL : IF_OPER_STATUS_NON_OPERATIONAL;
    r->dwDescrLen = WideCharToMultiByte(CP_ACP, 0, a.Description, -1, reinterpret_cast<LPSTR>(r->bDescr), sizeof r->bDescr, nullptr, nullptr);
}
extern "C" DWORD WINAPI GetIfEntry(PMIB_IFROW r) {
    if (r->dwIndex != LOOP && r->dwIndex != NET) return ERROR_INVALID_DATA;
    fill(r->dwIndex, net(), r);
    return NO_ERROR;
}
extern "C" DWORD WINAPI GetIfTable(PMIB_IFTABLE t, PULONG size, BOOL) {
    ULONG need = sizeof(MIB_IFTABLE) + sizeof(MIB_IFROW), had = *size;
    *size = need;
    if (!t || had < need) return ERROR_INSUFFICIENT_BUFFER;
    VINDU_NET n = net();
    t->dwNumEntries = 2;
    fill(LOOP, n, &t->table[0]), fill(NET, n, &t->table[1]);
    return NO_ERROR;
}
static void fill(NET_IFINDEX i, ADDRESS_FAMILY family, const VINDU_NET &n, MIB_IPINTERFACE_ROW *r) {
    SOCKADDR_INET a;
    memset(r, 0, sizeof *r);
    r->Family = family, r->InterfaceIndex = i, r->InterfaceLuid = luid(i, n);
    r->MaxReassemblySize = 65535, r->UseAutomaticMetric = TRUE, r->UseNeighborUnreachabilityDetection = i == NET;
    r->RouterDiscoveryBehavior = RouterDiscoveryDhcp, r->DadTransmits = family == AF_INET ? 3 : 1, r->BaseReachableTime = 30000, r->RetransmitTime = 1000;
    r->SitePrefixLength = 64, r->Metric = i == LOOP ? 75 : 35, r->NlMtu = i == LOOP ? ~0u : 1500, r->ReachableTime = 30000;
    r->Connected = address(i, family, n, &a);
}
extern "C" NETIO_STATUS WINAPI GetIpInterfaceEntry(PMIB_IPINTERFACE_ROW r) {
    NET_IFINDEX i = which(r->InterfaceLuid, r->InterfaceIndex);
    if (r->Family != AF_INET && r->Family != AF_INET6) return ERROR_INVALID_PARAMETER;
    if (!i) return ERROR_FILE_NOT_FOUND;
    fill(i, r->Family, net(), r);
    return NO_ERROR;
}
extern "C" NETIO_STATUS WINAPI GetIpInterfaceTable(ADDRESS_FAMILY family, PMIB_IPINTERFACE_TABLE *o) {
    MIB_IPINTERFACE_TABLE *t = *o = static_cast<MIB_IPINTERFACE_TABLE *>(room(sizeof(MIB_IPINTERFACE_TABLE) + 3 * sizeof(MIB_IPINTERFACE_ROW)));
    if (!t) return ERROR_NOT_ENOUGH_MEMORY;
    VINDU_NET n = net();
    for (NET_IFINDEX i = LOOP; i <= NET; i++) {
        if (family != AF_INET6) fill(i, AF_INET, n, &t->Table[t->NumEntries++]);
        if (family != AF_INET) fill(i, AF_INET6, n, &t->Table[t->NumEntries++]);
    }
    return NO_ERROR;
}

// ---- addresses ----

static bool fill(NET_IFINDEX i, ADDRESS_FAMILY family, const VINDU_NET &n, MIB_UNICASTIPADDRESS_ROW *r) {
    memset(r, 0, sizeof *r);
    if (!address(i, family, n, &r->Address)) return false;
    r->InterfaceIndex = i, r->InterfaceLuid = luid(i, n);
    r->PrefixOrigin = i == LOOP ? IpPrefixOriginWellKnown : family == AF_INET ? IpPrefixOriginDhcp : IpPrefixOriginRouterAdvertisement;
    r->SuffixOrigin = i == LOOP ? IpSuffixOriginWellKnown : family == AF_INET ? IpSuffixOriginDhcp : IpSuffixOriginLinkLayerAddress;
    r->ValidLifetime = r->PreferredLifetime = ~0u;
    r->OnLinkPrefixLength = prefixOf(i, family);
    r->DadState = IpDadStatePreferred;
    return true;
}
extern "C" NETIO_STATUS WINAPI GetUnicastIpAddressTable(ADDRESS_FAMILY family, PMIB_UNICASTIPADDRESS_TABLE *o) {
    MIB_UNICASTIPADDRESS_TABLE *t = *o = static_cast<MIB_UNICASTIPADDRESS_TABLE *>(room(sizeof(MIB_UNICASTIPADDRESS_TABLE) + 4 * sizeof(MIB_UNICASTIPADDRESS_ROW)));
    if (!t) return ERROR_NOT_ENOUGH_MEMORY;
    VINDU_NET n = net();
    for (NET_IFINDEX i = LOOP; i <= NET; i++) {
        if (family != AF_INET6) t->NumEntries += fill(i, AF_INET, n, &t->Table[t->NumEntries]);
        if (family != AF_INET) t->NumEntries += fill(i, AF_INET6, n, &t->Table[t->NumEntries]);
    }
    if (!t->NumEntries) { HeapFree(GetProcessHeap(), 0, t); *o = nullptr; return ERROR_NOT_FOUND; }
    return NO_ERROR;
}
extern "C" NETIO_STATUS WINAPI GetUnicastIpAddressEntry(PMIB_UNICASTIPADDRESS_ROW r) {
    VINDU_NET n = net();
    MIB_UNICASTIPADDRESS_ROW a;
    for (NET_IFINDEX i = LOOP; i <= NET; i++) {
        if (which(r->InterfaceLuid, r->InterfaceIndex) != i || !fill(i, r->Address.si_family, n, &a)) continue;
        if (a.Address.si_family == AF_INET ? memcmp(&a.Address.Ipv4.sin_addr, &r->Address.Ipv4.sin_addr, 4) : memcmp(&a.Address.Ipv6.sin6_addr, &r->Address.Ipv6.sin6_addr, 16)) continue;
        *r = a;
        return NO_ERROR;
    }
    return ERROR_NOT_FOUND;
}
extern "C" DWORD WINAPI GetIpAddrTable(PMIB_IPADDRTABLE t, PULONG size, BOOL) {
    VINDU_NET n = net();
    SOCKADDR_INET a;
    ULONG rows = n.flags & 1 ? 2 : 1, need = sizeof(DWORD) + rows * sizeof(MIB_IPADDRROW), had = *size;
    *size = need;
    if (!t || had < need) return ERROR_INSUFFICIENT_BUFFER;
    memset(t, 0, need);
    t->dwNumEntries = rows;
    for (ULONG i = 0; i < rows; i++) {
        NET_IFINDEX k = i == 0 && rows == 2 ? NET : LOOP;
        address(k, AF_INET, n, &a);
        t->table[i].dwAddr = a.Ipv4.sin_addr.S_un.S_addr, t->table[i].dwIndex = k;
        t->table[i].dwMask = k == LOOP ? 0xFF : 0xFFFFFF, t->table[i].dwBCastAddr = 1, t->table[i].dwReasmSize = 65535;
        t->table[i].wType = MIB_IPADDR_PRIMARY | (k == NET ? MIB_IPADDR_DYNAMIC : 0);
    }
    return NO_ERROR;
}

// GetAdaptersAddresses: everything in the caller's memory, one thing after another.
struct Pile {
    BYTE *at;
    ULONG room, used;
    PVOID take(ULONG n) {  // counts on when there is no more room
        PVOID p = at && used + n <= room ? at + used : nullptr;
        used += (n + 7) & ~7u;
        if (p) memset(p, 0, n);
        return p;
    }
    PWCHAR text(LPCWSTR s) {
        ULONG n = (lstrlenW(s) + 1) * sizeof(WCHAR);
        PVOID p = take(n);
        if (p) memcpy(p, s, n);
        return static_cast<PWCHAR>(p);
    }
    PSOCKADDR address(const SOCKADDR_INET &a, INT *n) {
        *n = a.si_family == AF_INET ? sizeof(SOCKADDR_IN) : sizeof(SOCKADDR_IN6);
        PVOID p = take(*n);
        if (p) memcpy(p, &a, *n);
        return static_cast<PSOCKADDR>(p);
    }
};
extern "C" ULONG WINAPI GetAdaptersAddresses(ULONG family, ULONG flags, PVOID, PIP_ADAPTER_ADDRESSES out, PULONG size) {
    if (!size || (family != AF_UNSPEC && family != AF_INET && family != AF_INET6)) return ERROR_INVALID_PARAMETER;
    VINDU_NET n = net();
    Pile p = {reinterpret_cast<BYTE *>(out), out ? *size : 0, 0};
    IP_ADAPTER_ADDRESSES *last = nullptr;
    for (NET_IFINDEX i = NET; i >= LOOP; i--) {
        IP_ADAPTER_ADDRESSES spare, *a = static_cast<IP_ADAPTER_ADDRESSES *>(p.take(sizeof *a));
        if (last && a) last->Next = a;
        last = a;
        if (!a) a = &spare, memset(a, 0, sizeof *a);
        LPCSTR name = i == LOOP ? LOOP_NAME : NET_NAME;
        LPSTR to = static_cast<LPSTR>(p.take(lstrlenA(name) + 1));
        if (to) lstrcpyA(to, name);
        a->Length = sizeof *a, a->IfIndex = a->Ipv6IfIndex = i;
        a->AdapterName = to;
        a->DnsSuffix = p.text(L""), a->Description = p.text(describe(i, n));
        a->FriendlyName = flags & GAA_FLAG_SKIP_FRIENDLY_NAME ? nullptr : p.text(alias(i, n));
        if (i == NET) a->PhysicalAddressLength = sizeof MAC, memcpy(a->PhysicalAddress, MAC, sizeof MAC);
        a->Flags = IP_ADAPTER_IPV4_ENABLED | IP_ADAPTER_IPV6_ENABLED | (i == NET ? IP_ADAPTER_DHCP_ENABLED : 0);
        a->Mtu = i == LOOP ? ~0u : 1500, a->IfType = i == LOOP ? IF_TYPE_SOFTWARE_LOOPBACK : kindOf(n);
        a->OperStatus = i == LOOP || there(n) ? IfOperStatusUp : IfOperStatusDown;
        a->TransmitLinkSpeed = a->ReceiveLinkSpeed = i == LOOP ? 1073741824 : 100000000;
        a->Ipv4Metric = a->Ipv6Metric = i == LOOP ? 75 : 35;
        a->Luid = luid(i, n), a->CompartmentId = 1, a->ConnectionType = NET_IF_CONNECTION_DEDICATED;
        a->NetworkGuid = i == LOOP ? LOOP_ID : NET_ID;
        for (ULONG z = 0; z < ARRAYSIZE(a->ZoneIndices); z++) a->ZoneIndices[z] = i;
        PIP_ADAPTER_UNICAST_ADDRESS *next = &a->FirstUnicastAddress;
        PIP_ADAPTER_PREFIX *prefix = &a->FirstPrefix;
        for (ADDRESS_FAMILY f : FAMILIES) {
            SOCKADDR_INET s;
            if ((family && family != f) || !address(i, f, n, &s)) continue;
            if (!(flags & GAA_FLAG_SKIP_UNICAST)) {
                IP_ADAPTER_UNICAST_ADDRESS other, *u = static_cast<IP_ADAPTER_UNICAST_ADDRESS *>(p.take(sizeof *u));
                *next = u;
                if (!u) u = &other;
                u->Next = nullptr, u->Length = sizeof *u, u->Flags = IP_ADAPTER_ADDRESS_DNS_ELIGIBLE;
                u->PrefixOrigin = i == LOOP ? IpPrefixOriginWellKnown : f == AF_INET ? IpPrefixOriginDhcp : IpPrefixOriginRouterAdvertisement;
                u->SuffixOrigin = i == LOOP ? IpSuffixOriginWellKnown : f == AF_INET ? IpSuffixOriginDhcp : IpSuffixOriginLinkLayerAddress;
                u->DadState = IpDadStatePreferred, u->ValidLifetime = u->PreferredLifetime = u->LeaseLifetime = ~0u;
                u->OnLinkPrefixLength = prefixOf(i, f);
                u->Address.lpSockaddr = p.address(s, &u->Address.iSockaddrLength);
                if (*next) next = &(*next)->Next;
            }
            if (flags & GAA_FLAG_INCLUDE_PREFIX) {
                IP_ADAPTER_PREFIX other, *x = static_cast<IP_ADAPTER_PREFIX *>(p.take(sizeof *x));
                *prefix = x;
                if (!x) x = &other;
                UINT8 bits = prefixOf(i, f);
                BYTE *b = f == AF_INET ? reinterpret_cast<BYTE *>(&s.Ipv4.sin_addr) : s.Ipv6.sin6_addr.u.Byte;
                for (UINT k = bits / 8; k < (f == AF_INET ? 4u : 16u); k++) b[k] = 0;
                x->Next = nullptr, x->Length = sizeof *x, x->Flags = 0, x->PrefixLength = bits;
                x->Address.lpSockaddr = p.address(s, &x->Address.iSockaddrLength);
                if (*prefix) prefix = &(*prefix)->Next;
            }
        }
    }
    ULONG had = out ? *size : 0;
    if (p.used <= had) return NO_ERROR;
    *size = p.used;
    return ERROR_BUFFER_OVERFLOW;
}
extern "C" ULONG WINAPI GetAdaptersInfo(PIP_ADAPTER_INFO o, PULONG size) {
    VINDU_NET n = net();
    ULONG had = *size;
    if (!(n.flags & 1)) return ERROR_NO_DATA;
    *size = sizeof *o;
    if (!o || had < sizeof *o) return ERROR_BUFFER_OVERFLOW;
    memset(o, 0, sizeof *o);
    lstrcpyA(o->AdapterName, NET_NAME);
    WideCharToMultiByte(CP_ACP, 0, describe(NET, n), -1, o->Description, sizeof o->Description, nullptr, nullptr);
    o->AddressLength = sizeof MAC;
    memcpy(o->Address, MAC, sizeof MAC);
    o->Index = NET, o->Type = kindOf(n), o->DhcpEnabled = 1;
    LPSTR t = o->IpAddressList.IpAddress.String;
    for (UINT i = 0; i < 4; i++) {
        BYTE b = n.four[i];
        if (b > 99) *t++ = char('0' + b / 100);
        if (b > 9) *t++ = char('0' + b / 10 % 10);
        *t++ = char('0' + b % 10), *t++ = i < 3 ? '.' : 0;
    }
    lstrcpyA(o->IpAddressList.IpMask.String, "255.255.255.0");
    o->CurrentIpAddress = &o->IpAddressList;
    return NO_ERROR;
}
extern "C" DWORD WINAPI GetNetworkParams(PFIXED_INFO o, PULONG size) {
    ULONG had = *size;
    *size = sizeof *o;
    if (!o || had < sizeof *o) return ERROR_BUFFER_OVERFLOW;
    memset(o, 0, sizeof *o);
    DWORD k = sizeof o->HostName;
    GetComputerNameExA(ComputerNameDnsHostname, o->HostName, &k);
    lstrcpyA(o->DnsServerList.IpAddress.String, "127.0.0.1");  // (names are looked up by the phone)
    o->CurrentDnsServer = &o->DnsServerList;
    o->NodeType = 8;
    return NO_ERROR;
}

// ---- ways ----

extern "C" DWORD WINAPI GetBestInterfaceEx(PSOCKADDR to, PDWORD i) {
    VINDU_NET n = net();
    if (to->sa_family != AF_INET && to->sa_family != AF_INET6) return ERROR_INVALID_PARAMETER;
    *i = looped(to) ? LOOP : NET;
    return *i == LOOP || (n.flags & (to->sa_family == AF_INET ? 1 : 2)) ? NO_ERROR : ERROR_NETWORK_UNREACHABLE;
}
extern "C" DWORD WINAPI GetBestInterface(IPAddr to, PDWORD i) {
    SOCKADDR_IN a = {AF_INET};
    a.sin_addr.S_un.S_addr = to;
    return GetBestInterfaceEx(reinterpret_cast<PSOCKADDR>(&a), i);
}
static void fill(ADDRESS_FAMILY family, const VINDU_NET &n, MIB_IPFORWARD_ROW2 *r) {  // all that is outside
    memset(r, 0, sizeof *r);
    r->InterfaceIndex = NET, r->InterfaceLuid = luid(NET, n);
    r->DestinationPrefix.Prefix.si_family = r->NextHop.si_family = family;
    r->ValidLifetime = r->PreferredLifetime = ~0u, r->Protocol = RouteProtocolNetMgmt, r->Origin = NlroDHCP, r->Immortal = TRUE;
}
extern "C" NETIO_STATUS WINAPI GetIpForwardTable2(ADDRESS_FAMILY family, PMIB_IPFORWARD_TABLE2 *o) {
    MIB_IPFORWARD_TABLE2 *t = *o = static_cast<MIB_IPFORWARD_TABLE2 *>(room(sizeof(MIB_IPFORWARD_TABLE2) + sizeof(MIB_IPFORWARD_ROW2)));
    if (!t) return ERROR_NOT_ENOUGH_MEMORY;
    VINDU_NET n = net();
    if (family != AF_INET6 && (n.flags & 1)) fill(AF_INET, n, &t->Table[t->NumEntries++]);
    if (family != AF_INET && (n.flags & 2)) fill(AF_INET6, n, &t->Table[t->NumEntries++]);
    return NO_ERROR;
}
extern "C" NETIO_STATUS WINAPI GetBestRoute2(NET_LUID *, NET_IFINDEX, const SOCKADDR_INET *, const SOCKADDR_INET *to, ULONG, PMIB_IPFORWARD_ROW2 r, SOCKADDR_INET *from) {
    VINDU_NET n = net();
    NET_IFINDEX i = looped(reinterpret_cast<const SOCKADDR *>(to)) ? LOOP : NET;
    if (!address(i, to->si_family, n, from)) return ERROR_NETWORK_UNREACHABLE;
    fill(to->si_family, n, r);
    if (i == LOOP) r->InterfaceIndex = i, r->InterfaceLuid = luid(i, n), r->Loopback = TRUE;
    return NO_ERROR;
}
// Which address of a server to try first, each with the own one that it is reached from: those that there is a way to, in the order they came in.
extern "C" NETIO_STATUS WINAPI CreateSortedAddressPairs(const PSOCKADDR_IN6, ULONG, const PSOCKADDR_IN6 to, ULONG count, ULONG, PSOCKADDR_IN6_PAIR *o, ULONG *pairs) {
    VINDU_NET n = net();
    BYTE *b = static_cast<BYTE *>(room(count * (sizeof(SOCKADDR_IN6_PAIR) + 2 * sizeof(SOCKADDR_IN6))));
    *o = reinterpret_cast<PSOCKADDR_IN6_PAIR>(b), *pairs = 0;
    if (!b) return ERROR_NOT_ENOUGH_MEMORY;
    SOCKADDR_IN6 *a = reinterpret_cast<SOCKADDR_IN6 *>(b + count * sizeof(SOCKADDR_IN6_PAIR));
    for (int pass = 0; pass < 2; pass++) {
        for (ULONG i = 0; i < count; i++) {
            const BYTE *d = to[i].sin6_addr.u.Byte;
            bool four = d[10] == 0xFF && d[11] == 0xFF && !d[0] && !d[1], loop = looped(reinterpret_cast<const SOCKADDR *>(&to[i]));
            SOCKADDR_INET s;
            bool way = address(loop ? LOOP : NET, four ? AF_INET : AF_INET6, n, &s);
            if (way != (pass == 0)) continue;
            SOCKADDR_IN6 *from = a++, *dest = a++;
            *dest = to[i];
            from->sin6_family = AF_INET6;
            if (four) from->sin6_addr.u.Byte[10] = from->sin6_addr.u.Byte[11] = 0xFF, memcpy(from->sin6_addr.u.Byte + 12, &s.Ipv4.sin_addr, 4);
            else from->sin6_addr = s.Ipv6.sin6_addr;
            (*o)[*pairs].SourceAddress = from, (*o)[(*pairs)++].DestinationAddress = dest;
        }
    }
    return NO_ERROR;
}
extern "C" NETIO_STATUS WINAPI GetIpNetEntry2(PMIB_IPNET_ROW2) { return ERROR_NOT_FOUND; }  // (who is next on the wire is not told to apps)
extern "C" NETIO_STATUS WINAPI ResolveIpNetEntry2(PMIB_IPNET_ROW2, const SOCKADDR_INET *) { return ERROR_BAD_NET_NAME; }
extern "C" NET_IF_COMPARTMENT_ID WINAPI GetCurrentThreadCompartmentId() { return NET_IF_COMPARTMENT_ID(1); }
extern "C" NET_IF_COMPARTMENT_ID WINAPI GetDefaultCompartmentId() { return NET_IF_COMPARTMENT_ID(1); }
extern "C" NETIO_STATUS WINAPI SetCurrentThreadCompartmentId(NET_IF_COMPARTMENT_ID i) { return i <= 1 ? NO_ERROR : ERROR_INVALID_PARAMETER; }

// ---- changes ----

struct Listener { Listener *next; int kind; PVOID call, context; ADDRESS_FAMILY family; LONG busy; DWORD thread; bool gone; };
static Listener *g_all;
static SRWLOCK g_lock = SRWLOCK_INIT;
static void tell(Listener *l, MIB_NOTIFICATION_TYPE what) {
    VINDU_NET n = net();
    for (ADDRESS_FAMILY f : FAMILIES) {
        if (l->family && l->family != f) continue;
        bool first = what == MibInitialNotification;
        if (l->kind == 0) {
            MIB_IPINTERFACE_ROW r;
            fill(NET, f, n, &r);
            reinterpret_cast<PIPINTERFACE_CHANGE_CALLBACK>(l->call)(l->context, first ? nullptr : &r, what);
        } else if (l->kind == 1) {
            MIB_UNICASTIPADDRESS_ROW r;
            bool has = fill(NET, f, n, &r);
            if (!has) r.InterfaceIndex = NET, r.InterfaceLuid = luid(NET, n), r.Address.si_family = f;
            reinterpret_cast<PUNICAST_IPADDRESS_CHANGE_CALLBACK>(l->call)(l->context, first ? nullptr : &r, first ? what : has ? MibAddInstance : MibDeleteInstance);
        } else {
            MIB_IPFORWARD_ROW2 r;
            fill(f, n, &r);
            reinterpret_cast<PIPFORWARD_CHANGE_CALLBACK>(l->call)(l->context, first ? nullptr : &r, first ? what : n.flags & (f == AF_INET ? 1 : 2) ? MibAddInstance : MibDeleteInstance);
        }
        if (first) return;
    }
}
static DWORD WINAPI watch(PVOID) {
    VINDU_NET n = net();
    for (;;) {
        NtVinduNet(&n, n.count);  // comes back when it is another
        AcquireSRWLockExclusive(&g_lock);
        for (Listener *l = g_all; l;) {
            if (l->gone) { l = l->next; continue; }
            l->busy++, l->thread = GetCurrentThreadId();
            ReleaseSRWLockExclusive(&g_lock);
            tell(l, MibParameterNotification);
            AcquireSRWLockExclusive(&g_lock);
            l->busy--, l->thread = 0;
            l = l->next;
        }
        for (Listener **p = &g_all; *p;) {
            Listener *l = *p;
            if (l->gone && !l->busy) *p = l->next, HeapFree(GetProcessHeap(), 0, l); else p = &l->next;
        }
        ReleaseSRWLockExclusive(&g_lock);
    }
}
static BOOL CALLBACK begin(PINIT_ONCE, PVOID, PVOID *) {
    HANDLE t = CreateThread(nullptr, 0x10000, watch, nullptr, 0, nullptr);
    if (t) CloseHandle(t);
    return t != nullptr;
}
static NETIO_STATUS listen(int kind, PVOID call, PVOID context, ADDRESS_FAMILY family, BOOLEAN first, HANDLE *h) {
    static INIT_ONCE once = INIT_ONCE_STATIC_INIT;
    if (!InitOnceExecuteOnce(&once, begin, nullptr, nullptr)) return ERROR_NOT_ENOUGH_MEMORY;
    Listener *l = static_cast<Listener *>(room(sizeof *l));
    if (!l) return ERROR_NOT_ENOUGH_MEMORY;
    l->kind = kind, l->call = call, l->context = context, l->family = family;
    AcquireSRWLockExclusive(&g_lock);
    l->next = g_all, g_all = l;
    ReleaseSRWLockExclusive(&g_lock);
    *h = l;
    if (first) tell(l, MibInitialNotification);
    return NO_ERROR;
}
extern "C" NETIO_STATUS WINAPI NotifyIpInterfaceChange(ADDRESS_FAMILY f, PIPINTERFACE_CHANGE_CALLBACK call, PVOID context, BOOLEAN first, HANDLE *h) { return listen(0, reinterpret_cast<PVOID>(call), context, f, first, h); }
extern "C" NETIO_STATUS WINAPI NotifyUnicastIpAddressChange(ADDRESS_FAMILY f, PUNICAST_IPADDRESS_CHANGE_CALLBACK call, PVOID context, BOOLEAN first, HANDLE *h) { return listen(1, reinterpret_cast<PVOID>(call), context, f, first, h); }
extern "C" NETIO_STATUS WINAPI NotifyRouteChange2(ADDRESS_FAMILY f, PIPFORWARD_CHANGE_CALLBACK call, PVOID context, BOOLEAN first, HANDLE *h) { return listen(2, reinterpret_cast<PVOID>(call), context, f, first, h); }
extern "C" NETIO_STATUS WINAPI CancelMibChangeNotify2(HANDLE h) {  // comes back when nobody calls the listener any more, unless it is itself that asks
    AcquireSRWLockExclusive(&g_lock);
    for (Listener *l = g_all; l; l = l->next) {
        if (l != h) continue;
        l->gone = true;
        while (l->busy && l->thread != GetCurrentThreadId()) {
            ReleaseSRWLockExclusive(&g_lock);
            Sleep(1);
            AcquireSRWLockExclusive(&g_lock);
        }
        break;
    }
    ReleaseSRWLockExclusive(&g_lock);
    return NO_ERROR;
}

extern "C" BOOL WINAPI DllMain(HINSTANCE, DWORD, LPVOID) { return TRUE; }
