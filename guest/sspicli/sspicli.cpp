// Vindu's own part of sspicli.dll: SSPI with one security package, Windows' own schannel.dll (TLS). In Windows its first half works in lsass.exe, where
// the handshake is made, and its second in the program, which gets the keys at the end; both have documented interfaces (ntsecpkg.h), and
// here both are taken in by the program itself. NTLM, Kerberos and the like, which are for a domain, are not here.
#define SECURITY_WIN32
#include "../vindu.h"
#include <intrin.h>
#include <ntsecapi.h>
#include <security.h>
#include <ntsecpkg.h>
#include <schannel.h>

void *__cdecl operator new(size_t n) { return HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, n); }
void __cdecl operator delete(void *p) noexcept { HeapFree(GetProcessHeap(), 0, p); }
void __cdecl operator delete(void *p, size_t) noexcept { HeapFree(GetProcessHeap(), 0, p); }

#ifdef TALKS
#define SAY(...) vlog(__VA_ARGS__)
#else
#define SAY(...)
#endif

// ---- what the package asks of its LSA ----

static PVOID NTAPI allocate(ULONG n) { return HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, n); }
static VOID NTAPI release(PVOID p) { HeapFree(GetProcessHeap(), 0, p); }
static PVOID NTAPI allocate2(SIZE_T n) { return HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, n); }
static NTSTATUS NTAPI allocateClient(PLSA_CLIENT_REQUEST, ULONG n, PVOID *p) { *p = allocate(n); SAY("sspicli: client's %u bytes at %p", n, *p); return *p ? 0 : 0xC0000017; }
static NTSTATUS NTAPI freeClient(PLSA_CLIENT_REQUEST, PVOID p) { SAY("sspicli: client's memory at %p goes", p); release(p); return 0; }
static NTSTATUS NTAPI toClient(PLSA_CLIENT_REQUEST, ULONG n, PVOID to, PVOID from) { memcpy(to, from, n); return 0; }
static NTSTATUS NTAPI fromClient(PLSA_CLIENT_REQUEST, ULONG n, PVOID to, PVOID from) { memcpy(to, from, n); return 0; }
static NTSTATUS NTAPI fine() { return 0; }
static NTSTATUS NTAPI duplicate(HANDLE h, PHANDLE o) { return DuplicateHandle(GetCurrentProcess(), h, GetCurrentProcess(), o, 0, FALSE, DUPLICATE_SAME_ACCESS) ? 0 : 0xC0000008; }
static NTSTATUS NTAPI client(PSECPKG_CLIENT_INFO i) {
    memset(i, 0, sizeof *i);
    i->LogonId.LowPart = 0x3E7;
    i->ProcessID = GetCurrentProcessId();
    i->ThreadID = GetCurrentThreadId();
    i->ImpersonationLevel = SecurityImpersonation;
    HANDLE own;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY | TOKEN_DUPLICATE, &own)) return 0xC0000022;
    BOOL made = DuplicateTokenEx(own, TOKEN_QUERY | TOKEN_DUPLICATE | TOKEN_IMPERSONATE, nullptr, SecurityImpersonation, TokenImpersonation, &i->ClientToken);  // (the package closes it)
    CloseHandle(own);
    return made ? 0 : 0xC0000022;
}
static BOOLEAN NTAPI callInfo(PSECPKG_CALL_INFO i) {
    static LONG n;
    memset(i, 0, sizeof *i);
    i->ProcessId = GetCurrentProcessId();
    i->ThreadId = GetCurrentThreadId();
    i->Attributes = SECPKG_CALL_IN_PROC;
    i->CallCount = InterlockedIncrement(&n);
    return TRUE;
}
static NTSTATUS NTAPI mapBuffer(PSecBuffer from, PSecBuffer to) { *to = *from; return 0; }
static HANDLE NTAPI thread(SEC_ATTRS a, ULONG stack, SEC_THREAD_START f, PVOID p, ULONG flags, PULONG id) { return CreateThread(static_cast<LPSECURITY_ATTRIBUTES>(static_cast<void *>(a)), stack, f, p, flags, id); }
struct Later { SEC_THREAD_START f; void *p; };
static HANDLE NTAPI notify(SEC_THREAD_START, PVOID, ULONG kind, ULONG, ULONG, ULONG, HANDLE) {  // of times and of changes that do not come
    vlog("sspicli: the package wants to be told of %u", kind);
    return reinterpret_cast<HANDLE>(1);
}
static VOID NTAPI plain(PVOID, ULONG) {}  // (memory that is to be protected stays as it is, in the same process as before)
// The first half of the package calls the second one, which in Windows is in another process.
static PLSA_CALLBACK_FUNCTION g_calls[16];
static NTSTATUS NTAPI take(ULONG n, PLSA_CALLBACK_FUNCTION f) {
    if (n >= ARRAYSIZE(g_calls)) return 0xC000000D;
    g_calls[n] = f;
    return 0;
}
static NTSTATUS NTAPI call(PCHAR which, ULONG_PTR a, ULONG_PTR b, PSecBuffer in, PSecBuffer out) {
    ULONG_PTR n = reinterpret_cast<ULONG_PTR>(which);
    if (n >= ARRAYSIZE(g_calls) || !g_calls[n]) { vlog("sspicli: the package calls its other half for %x, which is not known", UINT(n)); return 0xC000000D; }
    NTSTATUS st = g_calls[n](a, b, in, out);
    // The answer is in whole pages of the other half's, which who carries it over gives back; this half has it on the heap.
    MEMORY_BASIC_INFORMATION m;
    if (out && out->pvBuffer && VirtualQuery(out->pvBuffer, &m, sizeof m) && m.AllocationBase == out->pvBuffer) {
        PVOID p = allocate(out->cbBuffer);
        if (p) memcpy(p, out->pvBuffer, out->cbBuffer); else st = 0xC0000017;
        VirtualFree(out->pvBuffer, 0, MEM_RELEASE);
        out->pvBuffer = p;
    }
    return st;
}
template <int N>
static NTSTATUS NTAPI other() {
    HMODULE m = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, static_cast<LPCWSTR>(_ReturnAddress()), &m);
    vlog("sspicli: the package asks its LSA for function %d, which is not here (from +%x)", N, UINT(static_cast<BYTE *>(_ReturnAddress()) - reinterpret_cast<BYTE *>(m)));
    return static_cast<NTSTATUS>(0xC00000BB);
}
template <int N> struct Fill {
    static void in(void **t) { Fill<N - 1>::in(t); t[N - 1] = reinterpret_cast<void *>(other<N - 1>); }
};
template <> struct Fill<0> { static void in(void **) {} };

// ---- the package ----

static SECPKG_FUNCTION_TABLE *g_lsa;
static SECPKG_USER_FUNCTION_TABLE *g_user;
static ULONG g_which;            // schannel.dll has two packages, alike but for their names: this one is taken
static SecPkgInfoW g_info;
static SECURITY_STATUS g_ready = SEC_E_SECPKG_NOT_FOUND;

static BOOL CALLBACK begin(PINIT_ONCE, PVOID, PVOID *) {
    static void *functions[128];
    static SECPKG_PARAMETERS about;
    static SECPKG_DLL_FUNCTIONS mine;
    HMODULE m = LoadLibraryExW(L"schannel.dll", nullptr, 0);
    auto lsaMode = m ? reinterpret_cast<SpLsaModeInitializeFn>(GetProcAddress(m, "SpLsaModeInitialize")) : nullptr;
    auto userMode = m ? reinterpret_cast<SpUserModeInitializeFn>(GetProcAddress(m, "SpUserModeInitialize")) : nullptr;
    if (!lsaMode || !userMode) { vlog("sspicli: no schannel.dll"); return TRUE; }
    ULONG version, n = 0, k = 0;
    PSECPKG_FUNCTION_TABLE t;
    PSECPKG_USER_FUNCTION_TABLE u;
    NTSTATUS st = lsaMode(SECPKG_INTERFACE_VERSION, &version, &t, &n);
    if (st < 0 || !n) { vlog("sspicli: schannel's first half does not start: %08x", st); return TRUE; }
    Fill<128>::in(functions);
    auto f = reinterpret_cast<LSA_SECPKG_FUNCTION_TABLE *>(functions);
    f->AllocateLsaHeap = allocate, f->FreeLsaHeap = release;
    f->AllocateClientBuffer = allocateClient, f->FreeClientBuffer = freeClient, f->CopyToClientBuffer = toClient, f->CopyFromClientBuffer = fromClient;
    f->ImpersonateClient = fine, f->UnloadPackage = fine;
    f->DuplicateHandle = duplicate;
    f->CreateThread = thread;
    f->GetClientInfo = client, f->GetCallInfo = callInfo;
    f->RegisterNotification = notify, f->CancelNotification = reinterpret_cast<PLSA_CANCEL_NOTIFICATION>(fine);
    f->MapBuffer = mapBuffer;
    f->AllocatePrivateHeap = allocate2, f->FreePrivateHeap = release;
    f->ClientCallback = call;
    f->SetAppModeInfo = reinterpret_cast<PLSA_SET_APP_MODE_INFO>(fine);
    f->LsaProtectMemory = plain, f->LsaUnprotectMemory = plain;
    about.Version = 0x0A000000, about.MachineState = 0;
    for (ULONG i = 0; i < n; i++) {
        st = t[i].Initialize(i + 1, &about, f);
        SecPkgInfoW info = {};
        if (st >= 0 && t[i].GetInfo) t[i].GetInfo(&info);
        vlog("sspicli: package %u of schannel, %S: %08x", i, info.Name ? info.Name : L"?", st);
        if (st >= 0 && !g_lsa) g_lsa = &t[i], g_info = info, g_which = i;
    }
    if (!g_lsa) return TRUE;
    st = userMode(SECPKG_INTERFACE_VERSION, &version, &u, &k);
    if (st < 0 || g_which >= k) { vlog("sspicli: schannel's second half does not start: %08x", st); return TRUE; }
    mine.AllocateHeap = allocate, mine.FreeHeap = release;
    mine.RegisterCallback = take;
    PVOID more = nullptr;
    if (u[g_which].InstanceInit) st = u[g_which].InstanceInit(SECPKG_INTERFACE_VERSION, &mine, &more);
    SAY("sspicli: the second half, one of %u: %08x", k, st);
    g_user = &u[g_which];
    g_ready = SEC_E_OK;
    return TRUE;
}
static SECURITY_STATUS ready() {
    static INIT_ONCE once = INIT_ONCE_STATIC_INIT;
    InitOnceExecuteOnce(&once, begin, nullptr, nullptr);
    return g_ready;
}
static bool ours(LPCWSTR name) {
    static const LPCWSTR all[] = {UNISP_NAME_W, SCHANNEL_NAME_W, L"Default TLS SSP"};
    for (LPCWSTR n : all) if (CompareStringOrdinal(name, -1, n, -1, TRUE) == CSTR_EQUAL) return true;
    return false;
}
static SECURITY_STATUS code(NTSTATUS st) {  // the package speaks in both kinds
    if (st < 0) SAY("sspicli: the package says %08x", st);
    if ((st & 0xFFFF0000) == 0xC0000000) return st == static_cast<NTSTATUS>(0xC0000017) ? SEC_E_INSUFFICIENT_MEMORY : st == static_cast<NTSTATUS>(0xC0000008) ? SEC_E_INVALID_HANDLE : SEC_E_INTERNAL_ERROR;
    return st;
}
static void text(UNICODE_STRING *u, LPCWSTR s) {
    u->Buffer = const_cast<LPWSTR>(s);
    u->Length = s ? USHORT(lstrlenW(s) * sizeof(WCHAR)) : 0;
    u->MaximumLength = s ? u->Length + sizeof(WCHAR) : 0;
}

// ---- SSPI ----

struct Context { LSA_SEC_HANDLE h; bool mapped; };
#ifdef TALKS
static void tellBuffers(const char *when, PSecBufferDesc d) {
    for (ULONG i = 0; d && i < d->cBuffers; i++) {
        SecBuffer &b = d->pBuffers[i];
        BYTE none[6] = {}, *p = b.pvBuffer && b.cbBuffer >= 6 ? static_cast<BYTE *>(b.pvBuffer) : none;
        SAY("sspicli:   %s, buffer %u: kind %x, %u bytes at %p: %02x %02x %02x %02x %02x %02x", when, i, b.BufferType, b.cbBuffer, b.pvBuffer, p[0], p[1], p[2], p[3], p[4], p[5]);
    }
}
#else
#define tellBuffers(...)
#endif
static const ULONG_PTR CREDENTIAL = 0x43524544, CONTEXT_ = 0x43545854;
static Context *contextOf(PCtxtHandle h) { return h && h->dwUpper == CONTEXT_ ? reinterpret_cast<Context *>(h->dwLower) : nullptr; }
static bool credentialOf(PCredHandle c, LSA_SEC_HANDLE *h) { *h = c && c->dwUpper == CREDENTIAL ? c->dwLower : 0; return *h != 0; }

extern "C" SECURITY_STATUS WINAPI AcquireCredentialsHandleW(LPWSTR who, LPWSTR package, ULONG use, void *logon, void *data, SEC_GET_KEY_FN key, void *arg, PCredHandle c, PTimeStamp until) {
    if (!package || !ours(package)) { vlog("sspicli: no package %S", package ? package : L"?"); return SEC_E_SECPKG_NOT_FOUND; }
    SECURITY_STATUS st = ready();
    if (st) return st;
    UNICODE_STRING w;
    text(&w, who);
    LSA_SEC_HANDLE h = 0;
    TimeStamp t;
    st = code(g_lsa->AcquireCredentialsHandle(who ? &w : nullptr, use, static_cast<PLUID>(logon), data, reinterpret_cast<PVOID>(key), arg, &h, until ? until : &t));
    if (st < 0) { vlog("sspicli: credentials for TLS: %08x", st); return st; }
    c->dwLower = h, c->dwUpper = CREDENTIAL;
    return st;
}
extern "C" SECURITY_STATUS WINAPI AcquireCredentialsHandleA(LPSTR, LPSTR package, ULONG use, void *logon, void *data, SEC_GET_KEY_FN key, void *arg, PCredHandle c, PTimeStamp until) {
    WCHAR w[100];
    if (!package || !MultiByteToWideChar(CP_ACP, 0, package, -1, w, ARRAYSIZE(w))) return SEC_E_SECPKG_NOT_FOUND;
    return AcquireCredentialsHandleW(nullptr, w, use, logon, data, key, arg, c, until);
}
extern "C" SECURITY_STATUS WINAPI FreeCredentialsHandle(PCredHandle c) {
    LSA_SEC_HANDLE h;
    if (!credentialOf(c, &h)) return SEC_E_INVALID_HANDLE;
    c->dwLower = c->dwUpper = 0;
    return code(g_lsa->FreeCredentialsHandle(h));
}
extern "C" SECURITY_STATUS WINAPI InitializeSecurityContextW(PCredHandle c, PCtxtHandle old, LPWSTR target, ULONG want, ULONG, ULONG data, PSecBufferDesc in, ULONG, PCtxtHandle made, PSecBufferDesc out,
                                                             ULONG *got, PTimeStamp until) {
    if (ready()) return g_ready;
    Context *x = old && (old->dwLower || old->dwUpper) ? contextOf(old) : nullptr;
    LSA_SEC_HANDLE cred, h = 0;
    if (old && (old->dwLower || old->dwUpper) && !x) return SEC_E_INVALID_HANDLE;
    if (!credentialOf(c, &cred) && !x) return SEC_E_INVALID_HANDLE;
    UNICODE_STRING t;
    text(&t, target);
    SecBufferDesc none = {SECBUFFER_VERSION, 0, nullptr};
    SecBuffer keys = {};
    BOOLEAN mapped = FALSE;
    ULONG flags = 0;
    TimeStamp time;
    const PSecBufferDesc both[] = {in, out};
    tellBuffers("in", in), tellBuffers("room", out);
    NTSTATUS st = g_lsa->InitLsaModeContext(cred, x ? x->h : 0, &t, want, data, in ? in : &none, &h, out ? out : &none, got ? got : &flags, until ? until : &time, &mapped, &keys);
    if (st >= 0) {
        if (!x) x = new Context;
        if (h) x->h = h;
        if (made) made->dwLower = reinterpret_cast<ULONG_PTR>(x), made->dwUpper = CONTEXT_;
        if (mapped) {
            NTSTATUS u = g_user->InitUserModeContext(x->h, &keys);
            if (u < 0) st = u; else x->mapped = true;  // (it gives the keys' memory back itself)
        }
    }
    for (PSecBufferDesc d : both) for (ULONG i = 0; d && i < d->cBuffers; i++) d->pBuffers[i].BufferType &= ~(SECBUFFER_UNMAPPED | SECBUFFER_KERNEL_MAP);  // (words between the package and its LSA)
    tellBuffers("left", in), tellBuffers("out", out);
    SAY("sspicli: step of a handshake: %08x, handle %x, mapped %d (%u bytes at %p), out %u bytes at %p", st, UINT(h), mapped, keys.cbBuffer, keys.pvBuffer, out && out->cBuffers ? out->pBuffers[0].cbBuffer : 0,
        out && out->cBuffers ? out->pBuffers[0].pvBuffer : nullptr);
    if (st < 0 && st != SEC_E_INCOMPLETE_MESSAGE) vlog("sspicli: a handshake with %S: %08x", target ? target : L"?", st);
    return code(st);
}
extern "C" SECURITY_STATUS WINAPI InitializeSecurityContextA(PCredHandle c, PCtxtHandle old, LPSTR target, ULONG want, ULONG a, ULONG data, PSecBufferDesc in, ULONG b, PCtxtHandle made, PSecBufferDesc out,
                                                             ULONG *got, PTimeStamp until) {
    WCHAR w[512];
    if (target && !MultiByteToWideChar(CP_ACP, 0, target, -1, w, ARRAYSIZE(w))) return SEC_E_TARGET_UNKNOWN;
    return InitializeSecurityContextW(c, old, target ? w : nullptr, want, a, data, in, b, made, out, got, until);
}
extern "C" SECURITY_STATUS WINAPI DeleteSecurityContext(PCtxtHandle h) {
    Context *x = contextOf(h);
    if (!x) return SEC_E_INVALID_HANDLE;
    h->dwLower = h->dwUpper = 0;
    if (x->mapped && g_user->DeleteUserModeContext) g_user->DeleteUserModeContext(x->h);
    g_lsa->DeleteContext(x->h);
    delete x;
    return SEC_E_OK;
}
extern "C" SECURITY_STATUS WINAPI QueryContextAttributesW(PCtxtHandle h, ULONG what, void *o) {
    Context *x = contextOf(h);
    if (!x) return SEC_E_INVALID_HANDLE;
    if (what == SECPKG_ATTR_PACKAGE_INFO) return QuerySecurityPackageInfoW(const_cast<LPWSTR>(UNISP_NAME_W), &static_cast<SecPkgContext_PackageInfoW *>(o)->PackageInfo);
    NTSTATUS st = SEC_E_UNSUPPORTED_FUNCTION;
    if (x->mapped) st = g_user->QueryContextAttributes(x->h, what, o);
    if (st == SEC_E_UNSUPPORTED_FUNCTION || st == static_cast<NTSTATUS>(0xC00000BB) || st == static_cast<NTSTATUS>(0xC0000002)) st = g_lsa->QueryContextAttributes(x->h, what, o);
    if (st < 0) vlog("sspicli: attribute %x of a connection: %08x", what, st);
    return code(st);
}
extern "C" SECURITY_STATUS WINAPI QueryContextAttributesA(PCtxtHandle h, ULONG what, void *o) { return QueryContextAttributesW(h, what, o); }
extern "C" SECURITY_STATUS WINAPI QueryContextAttributesExW(PCtxtHandle h, ULONG what, void *o, ULONG) { return QueryContextAttributesW(h, what, o); }
extern "C" SECURITY_STATUS WINAPI QueryContextAttributesExA(PCtxtHandle h, ULONG what, void *o, ULONG) { return QueryContextAttributesW(h, what, o); }
extern "C" SECURITY_STATUS WINAPI SetContextAttributesW(PCtxtHandle h, ULONG what, void *p, ULONG n) {
    Context *x = contextOf(h);
    return !x ? SEC_E_INVALID_HANDLE : g_lsa->SetContextAttributes ? code(g_lsa->SetContextAttributes(x->h, what, p, n)) : SEC_E_UNSUPPORTED_FUNCTION;
}
extern "C" SECURITY_STATUS WINAPI SetContextAttributesA(PCtxtHandle h, ULONG what, void *p, ULONG n) { return SetContextAttributesW(h, what, p, n); }
extern "C" SECURITY_STATUS WINAPI QueryCredentialsAttributesW(PCredHandle c, ULONG what, void *o) {
    LSA_SEC_HANDLE h;
    return !credentialOf(c, &h) ? SEC_E_INVALID_HANDLE : code(g_lsa->QueryCredentialsAttributes(h, what, o));
}
extern "C" SECURITY_STATUS WINAPI QueryCredentialsAttributesA(PCredHandle c, ULONG what, void *o) { return QueryCredentialsAttributesW(c, what, o); }
extern "C" SECURITY_STATUS WINAPI ApplyControlToken(PCtxtHandle h, PSecBufferDesc in) {
    Context *x = contextOf(h);
    return x ? code(g_lsa->ApplyControlToken(x->h, in)) : SEC_E_INVALID_HANDLE;
}
extern "C" SECURITY_STATUS WINAPI SealMessage(PCtxtHandle h, ULONG qop, PSecBufferDesc m, ULONG n) {
    Context *x = contextOf(h);
    return x && x->mapped ? code(g_user->SealMessage(x->h, qop, m, n)) : SEC_E_INVALID_HANDLE;
}
extern "C" SECURITY_STATUS WINAPI UnsealMessage(PCtxtHandle h, PSecBufferDesc m, ULONG n, PULONG qop) {
    Context *x = contextOf(h);
    ULONG q = 0;
    return x && x->mapped ? code(g_user->UnsealMessage(x->h, m, n, qop ? qop : &q)) : SEC_E_INVALID_HANDLE;
}
extern "C" SECURITY_STATUS WINAPI EncryptMessage(PCtxtHandle h, ULONG qop, PSecBufferDesc m, ULONG n) { return SealMessage(h, qop, m, n); }
extern "C" SECURITY_STATUS WINAPI DecryptMessage(PCtxtHandle h, PSecBufferDesc m, ULONG n, PULONG qop) { return UnsealMessage(h, m, n, qop); }
extern "C" SECURITY_STATUS WINAPI MakeSignature(PCtxtHandle, ULONG, PSecBufferDesc, ULONG) { return SEC_E_UNSUPPORTED_FUNCTION; }
extern "C" SECURITY_STATUS WINAPI VerifySignature(PCtxtHandle, PSecBufferDesc, ULONG, PULONG) { return SEC_E_UNSUPPORTED_FUNCTION; }
extern "C" SECURITY_STATUS WINAPI AcceptSecurityContext(PCredHandle, PCtxtHandle, PSecBufferDesc, ULONG, ULONG, PCtxtHandle, PSecBufferDesc, PULONG, PTimeStamp) { return SEC_E_UNSUPPORTED_FUNCTION; }
extern "C" SECURITY_STATUS WINAPI FreeContextBuffer(PVOID p) { release(p); return SEC_E_OK; }

extern "C" SECURITY_STATUS WINAPI EnumerateSecurityPackagesW(PULONG n, PSecPkgInfoW *o) {
    SECURITY_STATUS st = ready();
    *n = 0, *o = nullptr;
    if (st) return st;
    static const WCHAR name[] = UNISP_NAME_W, comment[] = L"Schannel Security Package";
    BYTE *b = static_cast<BYTE *>(allocate(sizeof(SecPkgInfoW) + sizeof name + sizeof comment));
    if (!b) return SEC_E_INSUFFICIENT_MEMORY;
    SecPkgInfoW *i = reinterpret_cast<SecPkgInfoW *>(b);
    *i = g_info;
    i->Name = reinterpret_cast<LPWSTR>(b + sizeof *i), i->Comment = i->Name + ARRAYSIZE(name);
    memcpy(i->Name, name, sizeof name), memcpy(i->Comment, comment, sizeof comment);
    *n = 1, *o = i;
    return SEC_E_OK;
}
extern "C" SECURITY_STATUS WINAPI EnumerateSecurityPackagesA(PULONG n, PSecPkgInfoA *o) {
    SECURITY_STATUS st = ready();
    *n = 0, *o = nullptr;
    if (st) return st;
    static const char name[] = UNISP_NAME_A, comment[] = "Schannel Security Package";
    BYTE *b = static_cast<BYTE *>(allocate(sizeof(SecPkgInfoA) + sizeof name + sizeof comment));
    if (!b) return SEC_E_INSUFFICIENT_MEMORY;
    SecPkgInfoA *i = reinterpret_cast<SecPkgInfoA *>(b);
    memcpy(i, &g_info, sizeof *i);
    i->Name = reinterpret_cast<LPSTR>(b + sizeof *i), i->Comment = i->Name + sizeof name;
    memcpy(i->Name, name, sizeof name), memcpy(i->Comment, comment, sizeof comment);
    *n = 1, *o = i;
    return SEC_E_OK;
}
extern "C" SECURITY_STATUS WINAPI QuerySecurityPackageInfoW(LPWSTR name, PSecPkgInfoW *o) {
    ULONG n;
    return name && ours(name) ? EnumerateSecurityPackagesW(&n, o) : SEC_E_SECPKG_NOT_FOUND;
}
extern "C" SECURITY_STATUS WINAPI QuerySecurityPackageInfoA(LPSTR name, PSecPkgInfoA *o) {
    WCHAR w[100];
    ULONG n;
    return name && MultiByteToWideChar(CP_ACP, 0, name, -1, w, ARRAYSIZE(w)) && ours(w) ? EnumerateSecurityPackagesA(&n, o) : SEC_E_SECPKG_NOT_FOUND;
}
static SECURITY_STATUS SEC_ENTRY notHere() { return SEC_E_UNSUPPORTED_FUNCTION; }
extern "C" PSecurityFunctionTableW WINAPI InitSecurityInterfaceW() {
    static SecurityFunctionTableW t;
    void **p = reinterpret_cast<void **>(&t);
    for (UINT i = 1; i < sizeof t / sizeof *p; i++) p[i] = reinterpret_cast<void *>(notHere);
    t.dwVersion = SECURITY_SUPPORT_PROVIDER_INTERFACE_VERSION_2;
    t.EnumerateSecurityPackagesW = EnumerateSecurityPackagesW, t.QueryCredentialsAttributesW = QueryCredentialsAttributesW, t.AcquireCredentialsHandleW = AcquireCredentialsHandleW;
    t.FreeCredentialsHandle = FreeCredentialsHandle, t.InitializeSecurityContextW = InitializeSecurityContextW, t.DeleteSecurityContext = DeleteSecurityContext;
    t.ApplyControlToken = ApplyControlToken, t.QueryContextAttributesW = QueryContextAttributesW, t.FreeContextBuffer = FreeContextBuffer;
    t.QuerySecurityPackageInfoW = QuerySecurityPackageInfoW, t.EncryptMessage = EncryptMessage, t.DecryptMessage = DecryptMessage, t.SetContextAttributesW = SetContextAttributesW;
    return &t;
}
extern "C" PSecurityFunctionTableA WINAPI InitSecurityInterfaceA() {
    static SecurityFunctionTableA t;
    void **p = reinterpret_cast<void **>(&t);
    for (UINT i = 1; i < sizeof t / sizeof *p; i++) p[i] = reinterpret_cast<void *>(notHere);
    t.dwVersion = SECURITY_SUPPORT_PROVIDER_INTERFACE_VERSION_2;
    t.EnumerateSecurityPackagesA = EnumerateSecurityPackagesA, t.QueryCredentialsAttributesA = QueryCredentialsAttributesA, t.AcquireCredentialsHandleA = AcquireCredentialsHandleA;
    t.FreeCredentialsHandle = FreeCredentialsHandle, t.InitializeSecurityContextA = InitializeSecurityContextA, t.DeleteSecurityContext = DeleteSecurityContext;
    t.ApplyControlToken = ApplyControlToken, t.QueryContextAttributesA = QueryContextAttributesA, t.FreeContextBuffer = FreeContextBuffer;
    t.QuerySecurityPackageInfoA = QuerySecurityPackageInfoA, t.EncryptMessage = EncryptMessage, t.DecryptMessage = DecryptMessage, t.SetContextAttributesA = SetContextAttributesA;
    return &t;
}
// The phone's account for all apps. (WinINet does not begin without a name.)
static const WCHAR USER[] = L"PHONE\\DefApps";
extern "C" BOOLEAN WINAPI GetUserNameExW(EXTENDED_NAME_FORMAT kind, LPWSTR o, PULONG n) {
    if (kind != NameSamCompatible) { SetLastError(ERROR_NONE_MAPPED); return FALSE; }
    ULONG room = *n;
    *n = ARRAYSIZE(USER) - (o && room >= ARRAYSIZE(USER) ? 1 : 0);
    if (!o || room < ARRAYSIZE(USER)) { SetLastError(ERROR_MORE_DATA); return FALSE; }
    memcpy(o, USER, sizeof USER);
    return TRUE;
}
extern "C" BOOLEAN WINAPI GetUserNameExA(EXTENDED_NAME_FORMAT kind, LPSTR o, PULONG n) {
    WCHAR w[ARRAYSIZE(USER)];
    ULONG room = *n;
    *n = o && room >= ARRAYSIZE(USER) ? ARRAYSIZE(USER) : 0;
    if (!GetUserNameExW(kind, *n ? w : nullptr, n)) return FALSE;
    for (UINT i = 0; i < ARRAYSIZE(USER); i++) o[i] = char(w[i]);
    return TRUE;
}
extern "C" BOOL WINAPI DllMain(HINSTANCE, DWORD, LPVOID) { return TRUE; }
