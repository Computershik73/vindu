// WNF: named pieces of state that whoever wants may watch ("the endpoint mapper runs", "the screen is on"). Here they are
// the process's own.
#include <algorithm>

#include "nt.h"

namespace {
struct State { std::vector<u8> data; u32 stamp = 0; };
struct Watch { u64 id, name; u32 mask, told; };
std::map<u64, State> g_states;
std::vector<Watch> g_watches;
Event* g_event;
u64 g_nextWatch = 1;
}  // namespace

SYS(NtCreateWnfStateName) {  // *name, lifetime, scope, persist, type, size, sd
    static u32 n = 0x1000;
    Lock l;
    *G<u64>(a[0]) = 0x41C64E6DA0000000ull | ++n;
    g_states[*G<u64>(a[0])];
    return ST_OK;
}
SYS(NtDeleteWnfStateName) { return ST_OK; }
SYS(NtDeleteWnfStateData) {
    Lock l;
    g_states[*G<u64>(a[0])].data.clear();
    return ST_OK;
}
SYS(NtQueryWnfStateData) {  // *name, *type, scope, *stamp, buffer, *size
    Lock l;
    State& s = g_states[*G<u64>(a[0])];
    if (g_trace) logf("  state %llx: %u bytes", static_cast<unsigned long long>(*G<u64>(a[0])), static_cast<u32>(s.data.size()));
    u32 room = *G<u32>(a[5]);
    *G<u32>(a[3]) = s.stamp;
    *G<u32>(a[5]) = s.data.size();
    if (s.data.size() > room) return ST_BUFFER_TOO_SMALL;
    if (!s.data.empty()) memcpy(G<void>(a[4]), s.data.data(), s.data.size());
    return ST_OK;
}
SYS(NtQueryWnfStateNameInformation) {  // *name, class, scope, buffer, size: does it exist, does anyone watch it
    if (a[3] && a[4] >= 4) *G<u32>(a[3]) = a[1] == 0;
    return ST_OK;
}
SYS(NtUpdateWnfStateData) {  // *name, buffer, size, *type, scope, matching stamp, check
    Lock l;
    u64 name = *G<u64>(a[0]);
    State& s = g_states[name];
    if (a[6] && a[5] != s.stamp) return ST_NOT_FOUND;
    s.data.assign(G<u8>(a[1]), G<u8>(a[1]) + (a[1] ? a[2] : 0));
    s.stamp++;
    if (g_trace) logf("  state %llx is now %u bytes", static_cast<unsigned long long>(name), a[2]);
    bool any = false;
    for (Watch& w : g_watches) any |= w.name == name;
    if (any && g_event) g_event->set = true, signalObj(g_event);
    return ST_OK;
}
SYS(NtSetWnfProcessNotificationEvent) {
    Lock l;
    Event* e = as<Event>(a[0], OT::Event);
    if (!e) return ST_INVALID_HANDLE;
    ref(e);
    g_event = e;
    return ST_OK;
}
SYS(NtSubscribeWnfStateChange) {  // *name, stamp seen, mask, *id
    Lock l;
    Watch w{g_nextWatch++, *G<u64>(a[0]), a[2], a[1]};
    if (a[3]) *G<u64>(a[3]) = w.id;
    g_watches.push_back(w);
    if (g_states[w.name].stamp > w.told && g_event) g_event->set = true, signalObj(g_event);
    return ST_OK;
}
SYS(NtUnsubscribeWnfStateChange) {
    Lock l;
    u64 name = *G<u64>(a[0]);
    g_watches.erase(std::remove_if(g_watches.begin(), g_watches.end(), [&](const Watch& w) { return w.name == name; }), g_watches.end());
    return ST_OK;
}
SYS(NtGetCompleteWnfStateSubscription) {  // *old name, *old id, old mask, old status, where to, its size
    struct Delivery { u64 id, name; u32 stamp, size, mask; u8 type[16]; u32 offset; };
    Lock l;
    for (Watch& w : g_watches) {
        State& s = g_states[w.name];
        if (s.stamp <= w.told) continue;
        u32 need = sizeof(Delivery) + s.data.size();
        if (a[5] < need) return ST_BUFFER_TOO_SMALL;
        w.told = s.stamp;
        Delivery d{};
        d.id = w.id;
        d.name = w.name;
        d.stamp = s.stamp;
        d.size = s.data.size();
        d.mask = 1;
        d.offset = 48;
        memcpy(G<void>(a[4]), &d, sizeof d);
        if (d.size) memcpy(G<u8>(a[4]) + d.offset, s.data.data(), d.size);
        return ST_OK;
    }
    return 0xC0000001;  // nothing more
}
