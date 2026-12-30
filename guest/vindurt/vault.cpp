// Windows.Security.Credentials.PasswordVault: the names and passwords that an app keeps. The system's goes to a service in lsass.exe, VaultSvc, which
// has a file for each user. Here an app has a file of its own (NtVinduVault), which the phone seals. The rules are the service's: a resource and a name
// are compared without regard to case, one password for both together, 0x80070490 for what is not there, and found credentials are without their
// passwords until RetrievePassword.
#include "list.h"
#include <roapi.h>
#include <windows.security.credentials.h>

namespace SC = ABI::Windows::Security::Credentials;
namespace WF = ABI::Windows::Foundation;
static const HRESULT GONE = HRESULT_FROM_WIN32(ERROR_NOT_FOUND);

// ---- what there is ----

struct Entry { Entry *next; HSTRING part[3]; };  // the resource, the name, the password
static Entry *g_all;
static bool g_read;
static SRWLOCK g_lock = SRWLOCK_INIT;
static const UINT ROOM = 60000;

static bool same(HSTRING a, HSTRING b) {
    UINT32 n, k;
    PCWSTR x = WindowsGetStringRawBuffer(a, &n), y = WindowsGetStringRawBuffer(b, &k);
    return CompareStringOrdinal(x, n, y, k, TRUE) == CSTR_EQUAL;
}
static void forget(Entry *e) {
    for (HSTRING s : e->part) WindowsDeleteString(s);
    delete e;
}
static void load() {  // the file: {letters, themselves} three times for each; the lock is held
    if (g_read) return;
    g_read = true;
    BYTE *b = static_cast<BYTE *>(HeapAlloc(GetProcessHeap(), 0, ROOM));
    UINT n = 0;
    if (b && !NtVinduVault(0, b, ROOM, &n)) {
        Entry **last = &g_all;
        for (UINT at = 0; at < n;) {
            Entry *e = new Entry{};
            bool whole = true;
            for (HSTRING &s : e->part) {
                UINT k = 0;
                if (at + 4 <= n) memcpy(&k, b + at, 4);
                if (at + 4 > n || k > (n - at - 4) / sizeof(WCHAR)) { whole = false; break; }
                WindowsCreateString(reinterpret_cast<PCWSTR>(b + at + 4), k, &s);
                at += 4 + k * sizeof(WCHAR);
                at = (at + 3) & ~3u;
            }
            if (!whole) { forget(e); break; }
            *last = e, last = &e->next;
        }
    }
    if (b) SecureZeroMemory(b, ROOM), HeapFree(GetProcessHeap(), 0, b);
}
static HRESULT save() {
    BYTE *b = static_cast<BYTE *>(HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, ROOM));
    UINT n = 0;
    HRESULT hr = b ? S_OK : E_OUTOFMEMORY;
    for (Entry *e = g_all; e && SUCCEEDED(hr); e = e->next) {
        for (HSTRING s : e->part) {
            UINT32 k;
            PCWSTR p = WindowsGetStringRawBuffer(s, &k);
            if (k > ROOM || n + 8 + k * sizeof(WCHAR) > ROOM) { hr = HRESULT_FROM_WIN32(ERROR_NOT_ENOUGH_QUOTA); break; }
            memcpy(b + n, &k, 4), memcpy(b + n + 4, p, k * sizeof(WCHAR));
            n = (n + 4 + k * sizeof(WCHAR) + 3) & ~3u;
        }
    }
    if (SUCCEEDED(hr) && NtVinduVault(1, b, n, nullptr)) hr = HRESULT_FROM_WIN32(ERROR_WRITE_FAULT);
    if (b) SecureZeroMemory(b, ROOM), HeapFree(GetProcessHeap(), 0, b);
    return hr;
}
static Entry **find(HSTRING resource, HSTRING name) {
    for (Entry **p = &g_all; *p; p = &(*p)->next) if (same((*p)->part[0], resource) && same((*p)->part[1], name)) return p;
    return nullptr;
}

// ---- one of them, in the app's hands ----

class Credential final : public SC::IPasswordCredential {
    LONG refs = 1;
    HSTRING part[3];
    WF::Collections::IPropertySet *more = nullptr;
    HRESULT give(int i, HSTRING *o) { return WindowsDuplicateString(part[i], o); }
    HRESULT take(int i, HSTRING s) {
        HSTRING n;
        HRESULT hr = WindowsDuplicateString(s, &n);
        if (SUCCEEDED(hr)) WindowsDeleteString(part[i]), part[i] = n;
        return hr;
    }
public:
    Credential(HSTRING resource, HSTRING name, HSTRING password) : part{keep(resource), keep(name), keep(password)} {}
    ~Credential() {
        for (HSTRING s : part) WindowsDeleteString(s);
        drop(more);
    }
    INSPECTABLE(L"Windows.Security.Credentials.PasswordCredential")
    PLAIN("PasswordCredential", SC::IPasswordCredential)
    STDMETHODIMP get_Resource(HSTRING *s) override { return give(0, s); }
    STDMETHODIMP put_Resource(HSTRING s) override { return take(0, s); }
    STDMETHODIMP get_UserName(HSTRING *s) override { return give(1, s); }
    STDMETHODIMP put_UserName(HSTRING s) override { return take(1, s); }
    STDMETHODIMP get_Password(HSTRING *s) override { return give(2, s); }
    STDMETHODIMP put_Password(HSTRING s) override { return take(2, s); }
    STDMETHODIMP RetrievePassword() override {
        AcquireSRWLockExclusive(&g_lock);
        load();
        Entry **e = find(part[0], part[1]);
        HRESULT hr = e ? take(2, (*e)->part[2]) : GONE;
        ReleaseSRWLockExclusive(&g_lock);
        return hr;
    }
    STDMETHODIMP get_Properties(WF::Collections::IPropertySet **p) override {
        *p = nullptr;
        if (!more) {
            static const WCHAR name[] = L"Windows.Foundation.Collections.PropertySet";
            HSTRING_HEADER head;
            HSTRING h;
            IInspectable *o;
            WF::Collections::IPropertySet *made = nullptr;
            HRESULT hr = WindowsCreateStringReference(name, ARRAYSIZE(name) - 1, &head, &h);
            if (SUCCEEDED(hr)) hr = RoActivateInstance(h, &o);
            if (FAILED(hr)) return hr;
            hr = o->QueryInterface(__uuidof(WF::Collections::IPropertySet), reinterpret_cast<void **>(&made));
            o->Release();
            if (FAILED(hr)) return hr;
            if (InterlockedCompareExchangePointer(reinterpret_cast<PVOID *>(&more), made, nullptr)) made->Release();
        }
        *p = keep(more);
        return S_OK;
    }
};

// ---- the vault ----

typedef LIST(Windows__CSecurity__CCredentials__CPasswordCredential, SC::IPasswordCredential *) Credentials;
typedef __FIVectorView_1_Windows__CSecurity__CCredentials__CPasswordCredential View;

class Vault final : public SC::IPasswordVault {
    LONG refs = 1;
    HRESULT some(int by, HSTRING s, View **v) {  // by the resource, by the name, or (-1) all of them
        *v = nullptr;
        if (by >= 0 && WindowsIsStringEmpty(s)) return E_INVALIDARG;
        Credentials *l = new Credentials;
        AcquireSRWLockExclusive(&g_lock);
        load();
        for (Entry *e = g_all; e; e = e->next) if (by < 0 || same(e->part[by], s)) l->add(new Credential(e->part[0], e->part[1], nullptr));
        ReleaseSRWLockExclusive(&g_lock);
        if (by >= 0 && !l->count) { l->Release(); return GONE; }
        *v = l;
        return S_OK;
    }
public:
    INSPECTABLE(L"Windows.Security.Credentials.PasswordVault")
    PLAIN("PasswordVault", SC::IPasswordVault)
    STDMETHODIMP Add(SC::IPasswordCredential *c) override {
        if (!c) return E_POINTER;
        Entry *e = new Entry{};
        HRESULT hr = c->get_Resource(&e->part[0]);
        if (SUCCEEDED(hr)) hr = c->get_UserName(&e->part[1]);
        if (SUCCEEDED(hr)) hr = c->get_Password(&e->part[2]);
        for (HSTRING s : e->part) if (SUCCEEDED(hr) && WindowsIsStringEmpty(s)) hr = E_INVALIDARG;
        if (FAILED(hr)) { forget(e); return hr; }
        AcquireSRWLockExclusive(&g_lock);
        load();
        Entry **was = find(e->part[0], e->part[1]), *old = was ? *was : nullptr, **at = was ? was : &g_all;
        if (!was) while (*at) at = &(*at)->next;
        e->next = old ? old->next : nullptr, *at = e;
        hr = save();
        if (FAILED(hr)) *at = old ? old : nullptr, old = e;  // as it was
        ReleaseSRWLockExclusive(&g_lock);
        if (old) forget(old);
        return hr;
    }
    STDMETHODIMP Remove(SC::IPasswordCredential *c) override {
        if (!c) return E_POINTER;
        HSTRING resource = nullptr, name = nullptr;
        HRESULT hr = c->get_Resource(&resource);
        if (SUCCEEDED(hr)) hr = c->get_UserName(&name);
        if (SUCCEEDED(hr)) {
            AcquireSRWLockExclusive(&g_lock);
            load();
            Entry **p = find(resource, name), *e = p ? *p : nullptr;
            if (e) *p = e->next, forget(e), hr = save(); else hr = GONE;
            ReleaseSRWLockExclusive(&g_lock);
        }
        WindowsDeleteString(resource), WindowsDeleteString(name);
        return hr;
    }
    STDMETHODIMP Retrieve(HSTRING resource, HSTRING name, SC::IPasswordCredential **c) override {
        *c = nullptr;
        if (WindowsIsStringEmpty(resource) || WindowsIsStringEmpty(name)) return E_INVALIDARG;
        AcquireSRWLockExclusive(&g_lock);
        load();
        Entry **e = find(resource, name);
        if (e) *c = new Credential((*e)->part[0], (*e)->part[1], (*e)->part[2]);
        ReleaseSRWLockExclusive(&g_lock);
        return *c ? S_OK : GONE;
    }
    STDMETHODIMP FindAllByResource(HSTRING resource, View **v) override { return some(0, resource, v); }
    STDMETHODIMP FindAllByUserName(HSTRING name, View **v) override { return some(1, name, v); }
    STDMETHODIMP RetrieveAll(View **v) override { return some(-1, nullptr, v); }
};

class VaultFactory final : public IActivationFactory, public SC::ICredentialFactory {
    LONG refs = 1;
    bool vault;
public:
    explicit VaultFactory(bool v) : vault(v) {}
    INSPECTABLE(L"Windows.Security.Credentials.PasswordVault")
    STDMETHODIMP QueryInterface(REFIID i, void **o) override {
        *o = nullptr;
        if (i == __uuidof(SC::ICredentialFactory) && !vault) *o = static_cast<SC::ICredentialFactory *>(this);
        else if (i == __uuidof(IActivationFactory) || i == __uuidof(IInspectable) || i == __uuidof(IUnknown) || i == __uuidof(IAgileObject)) *o = static_cast<IActivationFactory *>(this);
        else return refuse("VaultFactory", i);
        AddRef();
        return S_OK;
    }
    STDMETHODIMP ActivateInstance(IInspectable **o) override {
        *o = vault ? static_cast<IInspectable *>(new Vault) : new Credential(nullptr, nullptr, nullptr);
        return S_OK;
    }
    STDMETHODIMP CreatePasswordCredential(HSTRING resource, HSTRING name, HSTRING password, SC::IPasswordCredential **c) override {
        *c = nullptr;
        if (WindowsIsStringEmpty(resource) || WindowsIsStringEmpty(name) || WindowsIsStringEmpty(password)) return E_INVALIDARG;
        *c = new Credential(resource, name, password);
        return S_OK;
    }
};
IActivationFactory *newVaultFactory(bool vault) { return new VaultFactory(vault); }
