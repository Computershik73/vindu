// Vindu's own part of mfpalwp.dll, by which Media Foundation asks the phone's media service whether it may play now: one app at a time has the
// sound and the video decoder, and is told when another takes them. Here there is one app, and it always may.
#include "../vindurt/rt.h"
#include <mfapi.h>

// The registration of a player: kept by it, given back in every other call.
static int g_player;
#ifdef TALKS
#define SAY(...) vlog(__VA_ARGS__)
#else
#define SAY(...)
#endif

// "Yes" to a question that is asked with a callback.
static HRESULT yes(IMFAsyncCallback *c, IUnknown *state) {
    if (!c) return E_POINTER;
    IMFAsyncResult *r;
    HRESULT h = MFCreateAsyncResult(nullptr, c, state, &r);
    if (FAILED(h)) return h;
    h = MFInvokeCallback(r);
    r->Release();
    return h;
}

extern "C" HRESULT WINAPI MFMEPalUpdateCreationInfo(DWORD flags, IUnknown *a, DWORD *newFlags, IUnknown **b) { SAY("mfpalwp: MFMEPalUpdateCreationInfo");  // what a player is made with: as it was asked for
    SAY("mfpalwp: a player with the flags %x", flags);
    *newFlags = flags;
    *b = a;
    if (a) a->AddRef();
    return S_OK;
}
extern "C" HRESULT WINAPI MFMEPalRegisterForNotifications(IUnknown *, void **token) { SAY("mfpalwp: MFMEPalRegisterForNotifications"); *token = &g_player; return S_OK; }
extern "C" HRESULT WINAPI MFMEPalUnRegisterForNotifications(void *) { SAY("mfpalwp: MFMEPalUnRegisterForNotifications"); return S_OK; }
extern "C" HRESULT WINAPI MFMEPalResetState(void *) { SAY("mfpalwp: MFMEPalResetState"); return S_OK; }
extern "C" HRESULT WINAPI MFMEPalEventNotify(void *, UINT_PTR a, UINT_PTR b, UINT_PTR c) { SAY("mfpalwp: the player tells of %x (%x, %x)", a, b, c); return S_OK; }
extern "C" HRESULT WINAPI MFMEPalUpdateTopologyAttributes(void *, void *, void *, void *) { SAY("mfpalwp: MFMEPalUpdateTopologyAttributes"); return S_OK; }
extern "C" HRESULT WINAPI MFMEPalUpdateTopologyAttributesEx(void *, void *, void *, void *, void *) { SAY("mfpalwp: MFMEPalUpdateTopologyAttributesEx"); return S_OK; }
extern "C" HRESULT WINAPI MFMEPalBeginAcquireExclusivity(UINT, UINT_PTR, void *, IMFAsyncCallback *c, IUnknown *state, UINT_PTR) { SAY("mfpalwp: MFMEPalBeginAcquireExclusivity"); return yes(c, state); }
extern "C" HRESULT WINAPI MFMEPalEndAcquireExclusivity(void *, IMFAsyncResult *) { SAY("mfpalwp: MFMEPalEndAcquireExclusivity"); return S_OK; }
extern "C" BOOL WINAPI MFPalLegacyProcess() { SAY("mfpalwp: MFPalLegacyProcess"); return FALSE; }
extern "C" HRESULT WINAPI MFPalGetSMTCInstance(void **o) { SAY("mfpalwp: MFPalGetSMTCInstance"); *o = nullptr; return E_NOTIMPL; }
extern "C" HRESULT WINAPI MFPalLaunchBackgroundAudioTask(void *, void *) { SAY("mfpalwp: MFPalLaunchBackgroundAudioTask"); return E_NOTIMPL; }
extern "C" BOOL WINAPI DllMain(HINSTANCE, DWORD, LPVOID) { return TRUE; }
