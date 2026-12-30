// What the classes of vindurt.dll share.
#pragma once
#include "../vindu.h"
#include <winstring.h>
#include <inspectable.h>
#include <activation.h>
#include <eventtoken.h>

// A class is asked for an interface that it has not. Said aloud: an app that casts to it ends there.
inline HRESULT refuse(const char *who, REFIID i) {
    static const IID quiet[] = {__uuidof(IMarshal), {0x0000001b, 0, 0, {0xc0, 0, 0, 0, 0, 0, 0, 0x46}}, {0x00000018, 0, 0, {0xc0, 0, 0, 0, 0, 0, 0, 0x46}},
                                {0x00000019, 0, 0, {0xc0, 0, 0, 0, 0, 0, 0, 0x46}}, {0x4c1e39e1, 0xe3e3, 0x4296, {0xaa, 0x86, 0xec, 0x93, 0x8d, 0x89, 0x6e, 0x92}}};
    for (const IID &q : quiet)
        if (i == q) return E_NOINTERFACE;  // (COM's and .NET's own, asked of everything)
    vlog("vindurt: %s has no {%08x-%04x-%04x-%02x%02x-%02x%02x%02x%02x%02x%02x}", who, i.Data1, i.Data2, i.Data3, i.Data4[0], i.Data4[1], i.Data4[2],
         i.Data4[3], i.Data4[4], i.Data4[5], i.Data4[6], i.Data4[7]);
    return E_NOINTERFACE;
}

#define INSPECTABLE(name)                                                                                              \
    STDMETHODIMP GetIids(ULONG *n, IID **i) override { *n = 0; *i = nullptr; return S_OK; }                            \
    STDMETHODIMP GetRuntimeClassName(HSTRING *s) override { return WindowsCreateString(name, ARRAYSIZE(name) - 1, s); } \
    STDMETHODIMP GetTrustLevel(TrustLevel *t) override { *t = BaseTrust; return S_OK; }                                \
    STDMETHODIMP_(ULONG) AddRef() override { return InterlockedIncrement(&refs); }                                     \
    STDMETHODIMP_(ULONG) Release() override { ULONG r = InterlockedDecrement(&refs); if (!r) delete this; return r; }
