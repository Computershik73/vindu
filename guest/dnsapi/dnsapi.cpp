// Vindu's own part of dnsapi.dll: the questions. In Windows they go to the DNS client's service, which asks the servers of the network's settings;
// here the phone itself is asked (NtVinduResolve), which knows its servers, its VPN and its own rules. Of the kinds of records there are the
// addresses, A and AAAA; everything else that is in the DLL works on records or texts and is Windows' own.
#include "../vindu.h"
#include <windns.h>

extern "C" {
PDNS_RECORD __stdcall DnsRecordSetCopyEx(PDNS_RECORD r, DNS_CHARSET in, DNS_CHARSET out);
}
static const WORD A = DNS_TYPE_A, AAAA = DNS_TYPE_AAAA;
static const ULONG64 BOTH = 0x4000;  // DNS_QUERY_DUAL_ADDR: addresses of both kinds, all written as of the sixth protocol

struct Found { BYTE bytes[16]; };
static BOOL same(LPCWSTR a, LPCWSTR b) { return CompareStringOrdinal(a, -1, b, -1, TRUE) == CSTR_EQUAL; }

static UINT lookUp(LPCWSTR name, UINT family, Found *f, UINT room) {
    char utf8[1024];
    UINT n = 0;
    if (same(name, L"localhost") || same(name, L"localhost.") || same(name, L"loopback")) {
        memset(f, 0, sizeof *f);
        if (family == 6) f->bytes[15] = 1; else f->bytes[0] = 127, f->bytes[3] = 1;
        return 1;
    }
    // Windows looks for a proxy by this name whatever its settings say, and would take it from anybody in the network. It is the phone that knows its proxy.
    if (CompareStringOrdinal(name, min(lstrlenW(name), 5), L"wpad.", 5, TRUE) == CSTR_EQUAL || same(name, L"wpad")) return 0;
    WCHAR me[256];
    DWORD k = ARRAYSIZE(me);
    if (GetComputerNameExW(ComputerNameDnsHostname, me, &k) && same(name, me)) {
        VINDU_NET net;
        NtVinduNet(&net, 0);
        if (!(net.flags & (family == 6 ? 2 : 1))) return 0;
        memset(f, 0, sizeof *f);
        memcpy(f->bytes, family == 6 ? net.six : net.four, family == 6 ? 16 : 4);
        return 1;
    }
    // A name in other letters goes over the wire in its form for that.
    WCHAR plain[256];
    BOOL other = FALSE;
    for (LPCWSTR p = name; *p; p++) other |= *p > 127;
    if (other && IdnToAscii(0, name, -1, plain, ARRAYSIZE(plain))) name = plain;
    if (!WideCharToMultiByte(CP_UTF8, 0, name, -1, utf8, sizeof utf8, nullptr, nullptr)) return 0;
    return NtVinduResolve(utf8, family, f, room, &n) ? 0 : n;
}

static DNS_STATUS ask(LPCWSTR name, WORD type, ULONG64 options, DNS_CHARSET letters, PDNS_RECORD *out) {
    static const UINT ROOM = 32;
    struct Work { Found found[2 * ROOM]; DNS_RECORDW records[2 * ROOM]; };
    if (out) *out = nullptr;
    if (!name || !*name) return ERROR_INVALID_PARAMETER;
    if (type != A && type != AAAA && type != DNS_TYPE_ALL) {
        vlog("dnsapi: records of kind %u of %S are asked for, and are not here", type, name);
        return DNS_INFO_NO_RECORDS;
    }
    Work *w = static_cast<Work *>(HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof *w));
    if (!w) return ERROR_NOT_ENOUGH_MEMORY;
    UINT six = type != A ? lookUp(name, 6, w->found, ROOM) : 0, four = type != AAAA || (options & BOTH) ? lookUp(name, 4, w->found + six, ROOM) : 0;
    for (UINT i = 0; i < six + four; i++) {
        DNS_RECORDW &r = w->records[i];
        BOOL mapped = i >= six && type == AAAA;
        r.pNext = i + 1 < six + four ? &w->records[i + 1] : nullptr;
        r.pName = const_cast<LPWSTR>(name);
        r.wType = i < six || mapped ? AAAA : A;
        r.wDataLength = r.wType == A ? 4 : 16;
        r.Flags.DW = DnsSectionAnswer | DnsCharSetUnicode << 3;
        r.dwTtl = 300;
        BYTE *to = reinterpret_cast<BYTE *>(&r.Data);
        if (mapped) to[10] = to[11] = 0xFF, memcpy(to + 12, w->found[i].bytes, 4);
        else memcpy(to, w->found[i].bytes, r.wDataLength);
    }
    DNS_STATUS st = six + four ? ERROR_SUCCESS : DNS_ERROR_RCODE_NAME_ERROR;
    if (!st && out && !(*out = DnsRecordSetCopyEx(reinterpret_cast<PDNS_RECORD>(w->records), DnsCharSetUnicode, letters))) st = ERROR_NOT_ENOUGH_MEMORY;
    HeapFree(GetProcessHeap(), 0, w);
    return st;
}

// ---- a question whose answer comes later ----

struct Job {
    LONG refs, over;
    WORD type;
    ULONG64 options;
    PDNS_QUERY_RESULT result;
    PDNS_QUERY_COMPLETION_ROUTINE tell;
    void *context;
    WCHAR name[256];
};
static void letGo(Job *j) { if (!InterlockedDecrement(&j->refs)) HeapFree(GetProcessHeap(), 0, j); }
static void answer(Job *j, DNS_STATUS st, PDNS_RECORD r) {
    if (InterlockedExchange(&j->over, 1)) {  // it has been given up
        if (r) DnsRecordListFree(r, DnsFreeRecordList);
        return;
    }
    j->result->QueryStatus = st, j->result->pQueryRecords = r;
    j->tell(j->context, j->result);
}
static DWORD WINAPI find(void *p) {
    Job *j = static_cast<Job *>(p);
    PDNS_RECORD r;
    DNS_STATUS st = ask(j->name, j->type, j->options, DnsCharSetUnicode, &r);
    answer(j, st, r);
    letGo(j);
    return 0;
}
static DWORD WINAPI giveUp(void *p) {
    answer(static_cast<Job *>(p), ERROR_CANCELLED, nullptr);
    letGo(static_cast<Job *>(p));
    return 0;
}

extern "C" DNS_STATUS WINAPI DnsQueryEx(PDNS_QUERY_REQUEST q, PDNS_QUERY_RESULT result, PDNS_QUERY_CANCEL cancel) {
    if (!q || !result) return ERROR_INVALID_PARAMETER;
    result->pQueryRecords = nullptr;
    result->QueryOptions = q->QueryOptions;
    if (!q->pQueryCompletionCallback) return result->QueryStatus = ask(q->QueryName, q->QueryType, q->QueryOptions, DnsCharSetUnicode, &result->pQueryRecords);
    Job *j = static_cast<Job *>(HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof *j));
    if (!j) return ERROR_NOT_ENOUGH_MEMORY;
    if (!q->QueryName || lstrlenW(q->QueryName) >= ARRAYSIZE(j->name)) { HeapFree(GetProcessHeap(), 0, j); return ERROR_INVALID_PARAMETER; }
    lstrcpyW(j->name, q->QueryName);
    j->refs = cancel ? 2 : 1;  // (the one of "cancel" is never given back: it may be used long after)
    j->type = q->QueryType, j->options = q->QueryOptions, j->result = result, j->tell = q->pQueryCompletionCallback, j->context = q->pQueryContext;
    if (cancel) *reinterpret_cast<Job **>(cancel) = j;
    HANDLE t = CreateThread(nullptr, 0, find, j, 0, nullptr);
    if (!t) return ERROR_NOT_ENOUGH_MEMORY;
    CloseHandle(t);
    return DNS_REQUEST_PENDING;
}
extern "C" DNS_STATUS WINAPI DnsCancelQuery(PDNS_QUERY_CANCEL cancel) {
    Job *j = cancel ? *reinterpret_cast<Job **>(cancel) : nullptr;
    if (!j) return ERROR_INVALID_PARAMETER;
    InterlockedIncrement(&j->refs);
    HANDLE t = CreateThread(nullptr, 0, giveUp, j, 0, nullptr);
    if (t) CloseHandle(t);
    return ERROR_SUCCESS;
}
extern "C" DNS_STATUS WINAPI DnsQuery_W(PCWSTR name, WORD type, DWORD options, PVOID, PDNS_RECORD *out, PVOID *) { return ask(name, type, options, DnsCharSetUnicode, out); }
static DNS_STATUS narrow(PCSTR name, UINT page, WORD type, DWORD options, DNS_CHARSET letters, PDNS_RECORD *out) {
    WCHAR w[256];
    if (!name || !MultiByteToWideChar(page, 0, name, -1, w, ARRAYSIZE(w))) return ERROR_INVALID_PARAMETER;
    return ask(w, type, options, letters, out);
}
extern "C" DNS_STATUS WINAPI DnsQuery_A(PCSTR name, WORD type, DWORD options, PVOID, PDNS_RECORD *out, PVOID *) { return narrow(name, CP_ACP, type, options, DnsCharSetAnsi, out); }
extern "C" DNS_STATUS WINAPI DnsQuery_UTF8(PCSTR name, WORD type, DWORD options, PVOID, PDNS_RECORD *out, PVOID *) { return narrow(name, CP_UTF8, type, options, DnsCharSetUtf8, out); }
extern "C" BOOL WINAPI DllMain(HINSTANCE, DWORD, LPVOID) { return TRUE; }
