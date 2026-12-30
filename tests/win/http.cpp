// Pages by the two ways of apps: WinINet, and Windows.Web.Http.HttpClient (System.Net.Http is made of it), each by http and by https.
// Says what came. The exit code: 1 for WinINet's http, 2 its https, 4 HttpClient's http, 8 its https; 15 is right.
// A copy named with one of these digits before .exe (http8.exe) does only that one; http9.exe goes to https://localhost:8443/, whose certificate it must refuse (16 is right).
#include <windows.h>
#include <wininet.h>
#include <roapi.h>
#include <winstring.h>
#include <windows.foundation.h>
#include <windows.web.http.h>

extern "C" int _fltused = 0;
extern "C" int __cdecl _purecall() { return 0; }
using namespace ABI::Windows::Foundation;
using namespace ABI::Windows::Web::Http;

static void say(const char *what, unsigned n, const char *more = "\n") {
    char b[120];
    int i = 0, k = 0;
    while (*what) b[i++] = *what++;
    char d[12];
    do d[k++] = "0123456789abcdef"[n & 15], n >>= 4; while (n);
    while (k) b[i++] = d[--k];
    while (*more) b[i++] = *more++;
    DWORD w;
    WriteFile(GetStdHandle(STD_OUTPUT_HANDLE), b, i, &w, nullptr);
}
static bool byInet(const WCHAR *url) {
    static char b[4096];
    HINTERNET s = InternetOpenW(L"Vindu test", INTERNET_OPEN_TYPE_PRECONFIG, nullptr, nullptr, 0);
    HINTERNET r = s ? InternetOpenUrlW(s, url, nullptr, 0, INTERNET_FLAG_RELOAD | INTERNET_FLAG_NO_CACHE_WRITE, 0) : nullptr;
    if (!r) { DWORD e = GetLastError(); say("WinINet: error ", e); SetLastError(e); return false; }
    DWORD status = 0, n = sizeof status, all = 0;
    HttpQueryInfoW(r, HTTP_QUERY_STATUS_CODE | HTTP_QUERY_FLAG_NUMBER, &status, &n, nullptr);
    while (InternetReadFile(r, b, sizeof b, &n) && n) all += n;
    say("WinINet: status ", status, ", "), say("bytes ", all);
    InternetCloseHandle(r), InternetCloseHandle(s);
    return status == 200 && all > 300;
}
template <class T> static HRESULT factory(const WCHAR *name, T **o) {
    HSTRING_HEADER h;
    HSTRING s;
    WindowsCreateStringReference(name, lstrlenW(name), &h, &s);
    return RoGetActivationFactory(s, __uuidof(T), reinterpret_cast<void **>(o));
}
static bool byClient(const WCHAR *url) {
    IUriRuntimeClassFactory *uris;
    IActivationFactory *f;
    IInspectable *o;
    IHttpClient *c;
    IUriRuntimeClass *u;
    HSTRING_HEADER h;
    HSTRING s;
    HRESULT e = factory(L"Windows.Foundation.Uri", &uris);
    WindowsCreateStringReference(url, lstrlenW(url), &h, &s);
    if (SUCCEEDED(e)) e = uris->CreateUri(s, &u);
    if (SUCCEEDED(e)) e = factory(L"Windows.Web.Http.HttpClient", &f);
    if (SUCCEEDED(e)) e = f->ActivateInstance(&o);
    if (SUCCEEDED(e)) e = o->QueryInterface(__uuidof(IHttpClient), reinterpret_cast<void **>(&c));
    __FIAsyncOperationWithProgress_2_HSTRING_Windows__CWeb__CHttp__CHttpProgress *a;
    if (FAILED(e) || FAILED(e = c->GetStringAsync(u, &a))) { say("HttpClient: cannot begin: ", e); return false; }
    IAsyncInfo *i;
    a->QueryInterface(__uuidof(IAsyncInfo), reinterpret_cast<void **>(&i));
    AsyncStatus st = Started;
    for (int k = 0; k < 1200 && SUCCEEDED(i->get_Status(&st)) && st == Started; k++) Sleep(10);
    if (st != Completed) {
        HRESULT why = 0;
        i->get_ErrorCode(&why);
        say("HttpClient: state ", unsigned(st), ", "), say("error ", why);
        return false;
    }
    HSTRING text;
    a->GetResults(&text);
    say("HttpClient: letters ", WindowsGetStringLen(text));
    return WindowsGetStringLen(text) > 300;
}
extern "C" void start() {
    RoInitialize(RO_INIT_MULTITHREADED);
    WCHAR path[260];
    int c = path[GetModuleFileNameW(nullptr, path, 260) - 5], only = c > '0' && c <= '9' ? c - '0' : 15, r = 0;
    if (only == 9) ExitProcess(!byInet(L"https://localhost:8443/") && GetLastError() == ERROR_INTERNET_INVALID_CA ? 16 : 0);  // a server that nobody vouches for
    if ((only & 1) && byInet(L"http://example.com/")) r |= 1;
    if ((only & 4) && byClient(L"http://example.com/")) r |= 4;
    if ((only & 2) && byInet(L"https://example.com/")) r |= 2;
    if ((only & 8) && byClient(L"https://example.com/")) r |= 8;
    ExitProcess(r);
}
