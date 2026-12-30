// PasswordVault, as an app uses it. vault1.exe empties it and leaves one password in it, 15 is right: 1 what is not there is said to be so (0x80070490),
// 2 a password comes back, whatever the case of its name, 4 one for a resource and a name, and found ones come without it until it is asked for, 8 removing.
// vault2.exe, run after it, finds that password and removes it: 16 is right. vault3.exe finds nothing: 32 is right.
#include <windows.h>
#include <roapi.h>
#include <winstring.h>
#include <windows.security.credentials.h>

extern "C" int _fltused = 0;
extern "C" int __cdecl _purecall() { return 0; }
namespace SC = ABI::Windows::Security::Credentials;
typedef __FIVectorView_1_Windows__CSecurity__CCredentials__CPasswordCredential View;
static const HRESULT GONE = 0x80070490;

struct Text {
    HSTRING_HEADER h;
    HSTRING s;
    explicit Text(LPCWSTR t) { WindowsCreateStringReference(t, lstrlenW(t), &h, &s); }
};
static SC::IPasswordVault *g_vault;
static SC::ICredentialFactory *g_make;
static SC::IPasswordCredential *make(LPCWSTR resource, LPCWSTR name, LPCWSTR password) {
    SC::IPasswordCredential *c = nullptr;
    g_make->CreatePasswordCredential(Text(resource).s, Text(name).s, Text(password).s, &c);
    return c;
}
static bool add(LPCWSTR resource, LPCWSTR name, LPCWSTR password) {
    SC::IPasswordCredential *c = make(resource, name, password);
    return c && SUCCEEDED(g_vault->Add(c));
}
static bool is(SC::IPasswordCredential *c, LPCWSTR password) {
    HSTRING p = nullptr;
    return c && SUCCEEDED(c->get_Password(&p)) && !lstrcmpW(WindowsGetStringRawBuffer(p, nullptr), password);
}
static UINT count(View *v) {
    UINT n = 0;
    if (v) v->get_Size(&n);
    return n;
}
static SC::IPasswordCredential *at(View *v, UINT i) {
    SC::IPasswordCredential *c = nullptr;
    v->GetAt(i, &c);
    return c;
}
extern "C" void start() {
    static const WCHAR SECRET[] = L"S3cret-\x043F\x0430\x0440\x043E\x043B\x044C";
    int r = 0;
    RoInitialize(RO_INIT_MULTITHREADED);
    IInspectable *o = nullptr;
    HRESULT e = RoActivateInstance(Text(L"Windows.Security.Credentials.PasswordVault").s, &o);
    if (SUCCEEDED(e)) e = o->QueryInterface(__uuidof(SC::IPasswordVault), reinterpret_cast<void **>(&g_vault));
    if (SUCCEEDED(e)) e = RoGetActivationFactory(Text(L"Windows.Security.Credentials.PasswordCredential").s, __uuidof(SC::ICredentialFactory), reinterpret_cast<void **>(&g_make));
    if (FAILED(e)) ExitProcess(e);
    WCHAR path[260];
    WCHAR which = path[GetModuleFileNameW(nullptr, path, 260) - 5];
    View *v = nullptr;
    SC::IPasswordCredential *c = nullptr;
    e = g_vault->RetrieveAll(&v);
    if (which == '3') ExitProcess(e == S_OK && !count(v) ? 32 : 0);
    if (which == '2') {
        if (e == S_OK && count(v) == 1 && SUCCEEDED(at(v, 0)->RetrievePassword()) && is(at(v, 0), SECRET) && g_vault->Remove(at(v, 0)) == S_OK) r |= 16;
        ExitProcess(r);
    }
    for (UINT i = 0; i < count(v); i++) g_vault->Remove(at(v, i));
    if (g_vault->FindAllByResource(Text(L"nowhere").s, &v) == GONE && g_vault->Retrieve(Text(L"nowhere").s, Text(L"nobody").s, &c) == GONE && g_vault->RetrieveAll(&v) == S_OK && !count(v)) r |= 1;
    if (add(L"https://example.com/", L"User", L"first") && g_vault->Retrieve(Text(L"HTTPS://example.com/").s, Text(L"user").s, &c) == S_OK && is(c, L"first")) r |= 2;
    if (add(L"https://example.com/", L"user", SECRET) && add(L"other", L"User", L"second") && g_vault->FindAllByResource(Text(L"https://example.com/").s, &v) == S_OK && count(v) == 1 &&
        is(at(v, 0), L"") && at(v, 0)->RetrievePassword() == S_OK && is(at(v, 0), SECRET) && g_vault->FindAllByUserName(Text(L"USER").s, &v) == S_OK && count(v) == 2) r |= 4;
    c = make(L"other", L"User", L"whatever");
    if (g_vault->Remove(c) == S_OK && g_vault->Remove(c) == GONE && c->RetrievePassword() == GONE && g_vault->RetrieveAll(&v) == S_OK && count(v) == 1) r |= 8;
    ExitProcess(r);
}
