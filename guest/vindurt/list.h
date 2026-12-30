// Lists of the Windows Runtime (IVectorView) for the classes of vindurt.dll.
#pragma once
#include "rt.h"

#define PLAIN(who, I)                                                                                                      \
    STDMETHODIMP QueryInterface(REFIID i, void **o) override {                                                             \
        *o = nullptr;                                                                                                      \
        if (i != __uuidof(I) && i != __uuidof(IInspectable) && i != __uuidof(IUnknown) && i != __uuidof(IAgileObject)) return refuse(who, i); \
        *o = static_cast<I *>(this);                                                                                       \
        AddRef();                                                                                                          \
        return S_OK;                                                                                                       \
    }
inline HRESULT text(LPCWSTR s, HSTRING *o) { return WindowsCreateString(s, lstrlenW(s), o); }

inline HSTRING keep(HSTRING s) { HSTRING o = nullptr; WindowsDuplicateString(s, &o); return o; }
inline void drop(HSTRING s) { WindowsDeleteString(s); }
template <class I> inline I *keep(I *p) { if (p) p->AddRef(); return p; }
template <class I> inline void drop(I *p) { if (p) p->Release(); }
template <class V, class A, class W, class T> class List final : public V, public A {
    LONG refs = 1;
    class Walk final : public W {
        LONG refs = 1;
        List *of;
        UINT at = 0;
    public:
        explicit Walk(List *l) : of(l) { of->AddRef(); }
        ~Walk() { of->Release(); }
        INSPECTABLE(L"Windows.Foundation.Collections.IIterator`1")
        PLAIN("Walk", W)
        STDMETHODIMP get_Current(T *v) override { return of->GetAt(at, v); }
        STDMETHODIMP get_HasCurrent(boolean *v) override { *v = at < of->count; return S_OK; }
        STDMETHODIMP MoveNext(boolean *v) override { if (at < of->count) at++; *v = at < of->count; return S_OK; }
        STDMETHODIMP GetMany(unsigned n, T *v, unsigned *got) override { of->GetMany(at, n, v, got); at += *got; return S_OK; }
    };
public:
    T *item = nullptr;
    UINT count = 0, room = 0;
    ~List() {
        for (UINT i = 0; i < count; i++) drop(item[i]);
        if (item) HeapFree(GetProcessHeap(), 0, item);
    }
    void add(T t) {  // takes it
        if (!t) return;
        if (count == room) {
            T *more = static_cast<T *>(HeapAlloc(GetProcessHeap(), 0, (room + 8) * sizeof(T)));
            if (!more) { drop(t); return; }
            for (UINT i = 0; i < count; i++) more[i] = item[i];
            if (item) HeapFree(GetProcessHeap(), 0, item);
            item = more, room += 8;
        }
        item[count++] = t;
    }
    INSPECTABLE(L"Windows.Foundation.Collections.IVectorView`1")
    STDMETHODIMP QueryInterface(REFIID i, void **o) override {
        *o = nullptr;
        if (i == __uuidof(A)) *o = static_cast<A *>(this);
        else if (i == __uuidof(V) || i == __uuidof(IInspectable) || i == __uuidof(IUnknown) || i == __uuidof(IAgileObject)) *o = static_cast<V *>(this);
        else return refuse("List", i);
        AddRef();
        return S_OK;
    }
    STDMETHODIMP GetAt(unsigned i, T *v) override {
        *v = nullptr;
        if (i >= count) return E_BOUNDS;
        *v = keep(item[i]);
        return S_OK;
    }
    STDMETHODIMP get_Size(unsigned *n) override { *n = count; return S_OK; }
    STDMETHODIMP IndexOf(T t, unsigned *n, boolean *found) override {
        for (*n = 0, *found = false; *n < count; (*n)++) if (item[*n] == t) { *found = true; return S_OK; }
        *n = 0;
        return S_OK;
    }
    STDMETHODIMP GetMany(unsigned at, unsigned n, T *v, unsigned *got) override {
        for (*got = 0; *got < n && at < count; at++) v[(*got)++] = keep(item[at]);
        return S_OK;
    }
    STDMETHODIMP First(W **w) override { *w = new Walk(this); return S_OK; }
};
#define LIST(x, T) List<__FIVectorView_1_##x, __FIIterable_1_##x, __FIIterator_1_##x, T>
