// The local security authority's few answers that somebody in an app's process asks for: the accounts' domain, which is this
// device, and nobody's name. (core/nt/calls.cpp has the same user's SID in the tokens.)
#include "../vindu.h"

struct Text { USHORT length, room; LPWSTR text; };
struct AccountDomain { Text name; PSID sid; };
static const LONG NOT_FOUND = 0xC0000034;

extern "C" {
LONG WINAPI LsaLookupOpenLocalPolicy(void *, ACCESS_MASK, HANDLE *h) {
    *h = reinterpret_cast<HANDLE>(0x15A0);
    return 0;
}
LONG WINAPI LsaLookupClose(HANDLE) { return 0; }
LONG WINAPI LsaLookupFreeMemory(void *p) {
    HeapFree(GetProcessHeap(), 0, p);
    return 0;
}
LONG WINAPI LsaLookupGetDomainInfo(HANDLE, int what, void **out) {
    if (what != 5) return NOT_FOUND;  // of a DNS domain, which there is none
    struct Room { AccountDomain d; BYTE sid[68]; WCHAR name[8]; } *r = static_cast<Room *>(HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(Room)));
    HANDLE t;
    BYTE user[96];
    DWORD n = sizeof user;
    if (!r) return 0xC0000017;
    r->d.sid = r->sid;
    if (OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &t)) {
        if (GetTokenInformation(t, TokenUser, user, n, &n)) CopySid(sizeof r->sid, r->sid, reinterpret_cast<TOKEN_USER *>(user)->User.Sid);
        CloseHandle(t);
    }
    if (BYTE *count = GetSidSubAuthorityCount(r->sid)) if (*count) --*count;  // the user's SID without the user
    lstrcpyW(r->name, L"VINDU");
    r->d.name.text = r->name;
    r->d.name.length = 10;
    r->d.name.room = 12;
    *out = r;
    return 0;
}
BOOL WINAPI LookupAccountNameLocalW(LPCWSTR name, PSID, LPDWORD, LPWSTR, LPDWORD, PSID_NAME_USE) {
    vlog("vindurt: whose account is \"%S\"?", name);
    SetLastError(ERROR_NONE_MAPPED);
    return FALSE;
}
BOOL WINAPI LookupAccountSidLocalW(PSID, LPWSTR, LPDWORD, LPWSTR, LPDWORD, PSID_NAME_USE) {
    SetLastError(ERROR_NONE_MAPPED);
    return FALSE;
}
}
