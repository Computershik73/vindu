// The audio service's side of what Windows' players tell it and ask of it: {6e21ea0b-4042-49fd-4844-cc07c3a3c117} 1.6 at the endpoint "Audiosrv".
// In Windows it decides which app may be heard; here there is one app, and it always may. The sound itself does not come this way (guest/mmdevapi).
// The answers are written into the messages by hand, as the interface's NDR says: the outgoing values in their order, then the HRESULT.
#include "../vindu.h"
#include <rpc.h>
#include <rpcndr.h>

static const GUID PLAYER = {0x76696e64, 0x7500, 0x4000, {0x80, 0, 0, 0, 0, 0, 0, 2}};

static void __RPC_STUB answer(PRPC_MESSAGE m) {
    // bytes of the outgoing values; -1: nobody was seen to call it, and its values would have to be known
    static const signed char sizes[] = {-1, 0, 0, 0, 0, 8, 20, 20, -1, 0, 0, 0, 4, 4, 0, 0, 0, 4, 0, 16, 0, -1};
    UINT n = m->ProcNum;
    if (n >= ARRAYSIZE(sizes) || sizes[n] < 0) {
        vlog("vindurt: the audio service is asked %u, and has no answer", n);
        RpcRaiseException(RPC_S_CANNOT_SUPPORT);
    }
    BYTE b[24] = {};
    if (n == 12) b[0] = 2;  // SoundLevel_Full
    if (n == 19) memcpy(b, &PLAYER, sizeof PLAYER);
    m->BufferLength = sizes[n] + 4;
    RPC_STATUS e = I_RpcGetBuffer(m);
    if (e) RpcRaiseException(e);
    memcpy(m->Buffer, b, sizes[n] + 4);
    m->BufferLength = sizes[n] + 4;
}

void soundService() {
    static LONG done;
    if (InterlockedExchange(&done, 1)) return;
    static RPC_DISPATCH_FUNCTION all[22];
    static RPC_DISPATCH_TABLE table = {ARRAYSIZE(all), all, 0};
    static RPC_SERVER_INTERFACE spec = {sizeof(RPC_SERVER_INTERFACE), {{0x6e21ea0b, 0x4042, 0x49fd, {0x48, 0x44, 0xcc, 0x07, 0xc3, 0xa3, 0xc1, 0x17}}, {1, 6}},
                                        {{0x8a885d04, 0x1ceb, 0x11c9, {0x9f, 0xe8, 0x08, 0x00, 0x2b, 0x10, 0x48, 0x60}}, {2, 0}}, &table, 0, nullptr, nullptr, nullptr, 0};
    for (auto &f : all) f = answer;
    WCHAR local[] = L"ncalrpc", name[] = L"Audiosrv";
    RPC_STATUS e = RpcServerUseProtseqEpW(reinterpret_cast<RPC_WSTR>(local), RPC_C_LISTEN_MAX_CALLS_DEFAULT, reinterpret_cast<RPC_WSTR>(name), nullptr);
    if (!e) e = RpcServerRegisterIf2(&spec, nullptr, nullptr, RPC_IF_AUTOLISTEN | RPC_IF_ALLOW_LOCAL_ONLY, RPC_C_LISTEN_MAX_CALLS_DEFAULT, static_cast<unsigned>(-1), nullptr);
    if (e) vlog("vindurt: the audio service cannot listen: %u", e);
}
