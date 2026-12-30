// The kernel of graphics, as far as WARP (Direct3D's own renderer on the processor) goes through it: one adapter, which is software,
// its devices, contexts, allocations (which are plain memory), and fences. The numbers are d3dkmthk.h's of the Windows SDK.
#include <string.h>

#include <deque>

#include "compose.h"
#include "nt.h"

namespace {
struct Luid { u32 low; i32 high; };
const Luid LUID = {0x5649, 0};
enum : u32 { ADAPTER = 0x40000040, COMMANDS = 0x1000 };

struct AdapterInfo { u32 adapter; Luid luid; u32 sources, moveRegions; };

const char* typeName(u32 t) {
    static const char* const n[] = {"UMDRIVERPRIVATE", "UMDRIVERNAME", "UMOPENGLINFO", "GETSEGMENTSIZE", "ADAPTERGUID", "FLIPQUEUEINFO", "ADAPTERADDRESS",
        "SETWORKINGSETINFO", "ADAPTERREGISTRYINFO", "CURRENTDISPLAYMODE", "MODELIST", "CHECKDRIVERUPDATESTATUS", "VIRTUALADDRESSINFO", "DRIVERVERSION", "14",
        "ADAPTERTYPE", "OUTPUTDUPLCONTEXTSCOUNT", "WDDM_1_2_CAPS", "UMD_DRIVER_VERSION", "DIRECTFLIP_SUPPORT", "MULTIPLANEOVERLAY_SUPPORT", "DLIST_DRIVER_NAME",
        "WDDM_1_3_CAPS", "MULTIPLANEOVERLAY_HUD_SUPPORT", "WDDM_2_0_CAPS", "NODEMETADATA", "CPDRIVERNAME", "XBOX", "INDEPENDENTFLIP_SUPPORT",
        "MIRACASTCOMPANIONDRIVERNAME", "PHYSICALADAPTERCOUNT", "PHYSICALADAPTERDEVICEIDS", "DRIVERCAPS_EXT"};
    return t < sizeof n / sizeof *n ? n[t] : "?";
}
void put(gva at, u32 chars, const char16_t* s) {
    char16_t* o = G<char16_t>(at);
    u32 i = 0;
    for (; s[i] && i + 1 < chars; i++) o[i] = s[i];
    o[i] = 0;
}
}  // namespace

static void dump(const char* what, gva at, u32 bytes) {
    if (!g_trace && !g_snaps) return;
    std::string s;
    char b[16];
    for (u32 i = 0; at && i < bytes; i += 4) {
        snprintf(b, sizeof b, " %x", *G<u32>(at + i));
        s += b;
    }
    logf("vindu: %s:%s", what, s.c_str());
}

namespace {
struct Thing;
// What a context has still to do, in order. WARP renders on its own threads: SYNC tells them "your turn" and is over when they
// say "done".
struct Op {
    enum Kind { Sync, Signal, Wait } kind;
    Event *go = nullptr, *done = nullptr;  // referenced
    std::vector<u32> fences;
    u64 value = 0;
    bool begun = false;
    u64 number = ++last;           // of all there were
    static u64 last;
    explicit Op(Kind k) : kind(k) {}
};
u64 Op::last;
std::vector<gva> g_later;  // memory of textures that went away while a frame was drawn of them
bool g_pinned;
struct Thing {  // of whatever the graphics kernel gives handles to
    enum Kind { Device, Context, Resource, Allocation, Fence } kind;
    u32 device = 0, resource = 0, size = 0;
    gva memory = 0;
    bool ours = false;             // the memory is Vindu's to give back
    std::vector<u8> data;          // the driver's own words about it
    u32 type = 0;                  // a fence's: 1 mutex, 2 semaphore, 3 fence, 4 an event of the program's
    u64 value = 0;
    Event* event = nullptr;
    std::deque<Op> todo;           // a context's
    bool waits = false;            // for an Op's event, to which a packet is attached
};
std::map<u32, Thing*> g_things;
u32 g_nextThing = 0x40000080;
u32 give(Thing* t) {
    g_things[g_nextThing += 0x40] = t;
    return g_nextThing;
}
Thing* find(u32 h, Thing::Kind k) {
    auto it = g_things.find(h);
    return it == g_things.end() || it->second->kind != k ? nullptr : it->second;
}
void drop(u32 h) {
    auto it = g_things.find(h);
    if (it == g_things.end()) return;
    Thing* t = it->second;
    if (t->ours) {
        if (g_pinned) g_later.push_back(t->memory);
        else vmRelease(t->memory);
    }
    if (t->event) unref(t->event);
    for (Op& o : t->todo) {
        if (o.go) unref(o.go);
        if (o.done) unref(o.done);
    }
    delete t;
    g_things.erase(it);
}
gva memory(u32 size) {
    size = (size + 0xFFFF) & ~0xFFFFu;
    gva at = vmReserve(0, size, PG_RW, MEM_PRIVATE_, false, false);
    if (at) vmCommit(at, size, PG_RW);
    return at;
}
void setEvent(Event* e) {
    e->set = true;
    signalObj(e);
}

void advanceAll();
void advance(u32 h) {  // does what can be done of a context's work now
    Thing* c = find(h, Thing::Context);
    bool others = false;
    while (c && !c->waits && !c->todo.empty()) {
        Op& o = c->todo.front();
        if (o.kind == Op::Sync) {
            if (!o.begun) {
                o.begun = true;
                if (o.go) setEvent(o.go);
            }
            if (o.done) {
                if (!o.done->ready(nullptr)) {
                    Packet* p = new Packet;
                    p->call = [](void* w) {
                        u32 h = static_cast<u32>(reinterpret_cast<uintptr_t>(w));
                        if (Thing* c = find(h, Thing::Context)) {
                            c->waits = false;
                            if (!c->todo.empty()) {
                                Op& o = c->todo.front();
                                if (o.go) unref(o.go);
                                if (o.done) unref(o.done);
                                c->todo.pop_front();
                            }
                        }
                        advanceAll();
                    };
                    p->with = reinterpret_cast<void*>(static_cast<uintptr_t>(h));
                    c->waits = true;
                    associate(p, nullptr, o.done, Completion{});
                    unref(p);
                    return;
                }
                o.done->take(nullptr);
            }
            if (o.go) unref(o.go);
            if (o.done) unref(o.done);
        } else {
            bool ok = true;
            if (o.kind == Op::Wait)
                for (u32 f : o.fences)
                    if (Thing* t = find(f, Thing::Fence)) ok &= t->type == 3 || t->type == 5 ? t->value >= o.value : t->value > 0;
            if (!ok) break;
            for (u32 f : o.fences)
                if (Thing* t = find(f, Thing::Fence)) {
                    if (t->type == 3 || t->type == 5) {
                        if (o.kind == Op::Signal) t->value = o.value;
                    } else {
                        t->value = o.kind == Op::Signal ? (t->type == 1 ? 1 : t->value + 1) : t->value - 1;
                    }
                    if (o.kind == Op::Signal && t->event) setEvent(t->event);
                }
            if (o.go) {
                setEvent(o.go);
                unref(o.go);
            }
            others |= o.kind == Op::Signal;
        }
        c->todo.pop_front();
    }
    if (others) advanceAll();
}
void advanceAll() {
    std::vector<u32> all;
    for (auto& t : g_things)
        if (t.second->kind == Thing::Context && !t.second->todo.empty() && !t.second->waits) all.push_back(t.first);
    for (u32 h : all) advance(h);
}
Event* eventOf(u32 h) {
    Event* e = h ? as<Event>(h, OT::Event) : nullptr;
    if (e) ref(e);
    return e;
}
}  // namespace

SYS(NtGdiDdDDICreateDevice) {  // {adapter, flags, *device, and a command buffer, which only the oldest drivers get}
    Lock l;
    u32* p = G<u32>(a[0]);
    if (p[0] != ADAPTER) return ST_INVALID_PARAMETER;
    p[2] = give(new Thing{Thing::Device});
    for (int i = 3; i < 9; i++) p[i] = 0;
    return ST_OK;
}
SYS(NtGdiDdDDIDestroyDevice) {
    Lock l;
    u32 d = *G<u32>(a[0]);
    std::vector<u32> its;
    for (auto& t : g_things)
        if (t.second->device == d) its.push_back(t.first);
    for (u32 h : its) drop(h);
    drop(d);
    return ST_OK;
}
SYS(NtGdiDdDDICreateContext) {
    Lock l;
    u32* p = G<u32>(a[0]);
    dump("D3DKMTCreateContext", a[0], 0x40);
    Thing* t = new Thing{Thing::Context};
    t->device = p[0];
    t->ours = true;
    t->memory = memory(0x30000);
    p[7] = give(t);
    p[8] = t->memory;  // commands, allocations, places to patch
    p[9] = COMMANDS;
    p[10] = t->memory + 0x10000;
    p[11] = 0x10000 / 8;
    p[12] = t->memory + 0x20000;
    p[13] = 0x10000 / 24;
    p[14] = p[15] = 0;
    return ST_OK;
}
SYS(NtGdiDdDDIDestroyContext) {
    Lock l;
    drop(*G<u32>(a[0]));
    return ST_OK;
}
SYS(NtGdiDdDDICreateAllocation) {
    Lock l;
    u32* p = G<u32>(a[0]);  // device, *resource, *share, runtime's data, size, driver's data, size, count, allocations, flags, handle
    dump("D3DKMTCreateAllocation", a[0], 0x2C);
    if (p[5]) dump("  the driver's data", p[5], std::min<u32>(p[6], 128));
    u32 flags = p[9];
    if (flags & 1) {
        Thing* r = new Thing{Thing::Resource};
        r->device = p[0];
        if (p[5]) r->data.assign(G<u8>(p[5]), G<u8>(p[5]) + p[6]);
        p[1] = give(r);
    }
    for (u32 i = 0; i < p[7]; i++) {
        gva at = p[8] + i * 0x40;  // D3DDDI_ALLOCATIONINFO2: *allocation, memory, driver's data, size, source, flags, *address (8), priority, 5 spare
        u32* q = G<u32>(at);
        dump("  allocation", at, 0x40);
        if (q[2]) dump("  its driver's data", q[2], std::min<u32>(q[3], 128));
        Thing* t = new Thing{Thing::Allocation};
        t->device = p[0];
        t->resource = p[1];
        t->memory = q[1];
        if (q[2]) t->data.assign(G<u8>(q[2]), G<u8>(q[2]) + q[3]);
        if (!t->memory && q[3] >= 28) {  // shared ones have none of the program's; WARP's word to its driver: 3, width, height, depth, format, pitch, size
            t->memory = memory(G<u32>(q[2])[6]);
            if (!t->memory) { delete t; return ST_NO_MEMORY; }
            t->ours = true;
        }
        q[0] = give(t);
    }
    return ST_OK;
}
static u32 destroyAllocations(const u32* p) {  // device, resource, allocations, count
    Lock l;
    if (p[1]) {
        std::vector<u32> its;
        for (auto& t : g_things)
            if (t.second->kind == Thing::Allocation && t.second->resource == p[1]) its.push_back(t.first);
        for (u32 h : its) drop(h);
        drop(p[1]);
    }
    for (u32 i = 0; p[2] && i < p[3]; i++) drop(G<u32>(p[2])[i]);
    return ST_OK;
}
SYS(NtGdiDdDDIDestroyAllocation) { return destroyAllocations(G<u32>(a[0])); }
SYS(NtGdiDdDDIDestroyAllocation2) { return destroyAllocations(G<u32>(a[0])); }
SYS(NtGdiDdDDIGetDeviceState) {  // {device, what, the answer}: it runs, nothing was lost
    u32* p = G<u32>(a[0]);
    if (p[1] == 1) p[2] = 1;
    else if (p[1] == 3) p[2] = 0;
    else return dump("D3DKMTGetDeviceState", a[0], 0x10), static_cast<u32>(ST_INVALID_PARAMETER);
    return ST_OK;
}
SYS(NtGdiDdDDIEscape) {  // {adapter, device, type (0: the driver's own), flags, data, size, context}
    const u32* p = G<u32>(a[0]);
    if (p[2] || p[5] < 8) {
        dump("D3DKMTEscape", a[0], 0x1C);
        return ST_NOT_SUPPORTED;
    }
    u32 *d = G<u32>(p[4]), size = p[5];
    switch (d[0]) {  // what WARP asks BasicRender.sys
    case 0:          // here is a page of mine, and my word for it
        if (size != 0x38 || d[6] != 0x1000) return ST_INVALID_PARAMETER;
        d[7] = 1;
        d[8] = 0;
        return ST_OK;
    case 1:          // {-, -, which engine is for this process, there is one}
        if (size != 0x10) return ST_INVALID_PARAMETER;
        d[2] = 0;
        d[3] = 1;
        return ST_OK;
    case 3:          // which version are you
        d[1] = 2;
        return ST_OK;
    case 4: case 5: case 7: {  // the same of a context; and with 5 and 7, buffers to be had back
        if (d[6] != 0x1000) return ST_INVALID_PARAMETER;
        d[2] = p[6];           // whatever a context is called
        d[3] = 0;
        if (d[0] == 5 && size == 0x130) d[72] = d[73] = d[74] = 0;
        if (d[0] == 7 && size == 0x30) d[8] = d[9] = d[10] = 0;
        return ST_OK;
    }
    }
    dump("D3DKMTEscape", p[4], size);
    return ST_NOT_SUPPORTED;
}
SYS(NtGdiDdDDIRender) {  // {context, offset, length, allocations, patches, *new buffer, ...}
    Lock l;
    u32* p = G<u32>(a[0]);
    Thing* c = find(p[0], Thing::Context);
    if (!c) return ST_INVALID_PARAMETER;
    u32 at = 0, end = p[2];
    while (at + 8 <= end) {
        const u32* q = G<u32>(c->memory + p[1] + at);
        if (q[0] == 0x434E5953 && q[1] == 0x18) {  // SYNC: {its turn's event (8 bytes), the end's}
            Op o{Op::Sync};
            o.go = eventOf(q[2]);
            o.done = eventOf(q[4]);
            c->todo.push_back(o);
        } else {
            dump("D3DKMTRender, a command", c->memory + p[1] + at, std::min<u32>(end - at, 0x40));
            if (q[1] < 8) break;
        }
        at += q[1];
    }
    p[5] = c->memory;
    p[6] = COMMANDS;
    p[7] = c->memory + 0x10000;
    p[8] = 0x10000 / 8;
    p[9] = c->memory + 0x20000;
    p[10] = 0x10000 / 24;
    advance(p[0]);
    return ST_OK;
}
SYS(NtGdiDdDDICreateSynchronizationObject) {  // {device; type, flags, 64 bytes by the type, share, *object}
    Lock l;
    u32* p = G<u32>(a[0]);
    Thing* t = new Thing{Thing::Fence};
    t->device = p[0];
    t->type = p[2];
    if (t->type == 1) t->value = p[4] ? 0 : 1;
    else if (t->type == 2) t->value = p[5];
    else if (t->type == 3 || t->type == 5) memcpy(&t->value, p + 4, 8);
    else if (t->type == 4) t->event = eventOf(p[4]);
    if (t->type > 4 || p[3]) dump("D3DKMTCreateSynchronizationObject", a[0], 0x60);
    p[22] = give(t);
    return ST_OK;
}
SYS(NtGdiDdDDIDestroySynchronizationObject) {
    Lock l;
    drop(*G<u32>(a[0]));
    return ST_OK;
}
static u32 queueFences(u32 context, Op::Kind kind, const u32* handles, u32 n, u64 value, u32 event) {
    Thing* c = find(context, Thing::Context);
    if (!c || n > 64) return ST_INVALID_PARAMETER;
    Op o{kind};
    o.fences.assign(handles, handles + n);
    o.value = value;
    o.go = eventOf(event);
    c->todo.push_back(o);
    advance(context);
    return ST_OK;
}
SYS(NtGdiDdDDISignalSynchronizationObject) {  // {context, count, 32 objects, flags, contexts, 64 of them, value or event}
    Lock l;
    const u32* p = G<u32>(a[0]);
    u64 v;
    memcpy(&v, p + 100, 8);
    bool event = p[34] & 2;
    return queueFences(p[0], Op::Signal, p + 2, p[1], v, event ? p[100] : 0);
}
SYS(NtGdiDdDDIWaitForSynchronizationObject) {  // {context, count, 32 objects, value}
    Lock l;
    const u32* p = G<u32>(a[0]);
    u64 v;
    memcpy(&v, p + 34, 8);
    return queueFences(p[0], Op::Wait, p + 2, p[1], v, 0);
}
SYS(NtGdiDdDDILock) {  // {device, allocation, driver's word, pages, their list, *memory, flags, *address for the GPU}
    Lock l;
    u32* p = G<u32>(a[0]);
    auto t = g_things.find(p[1]);
    if (t == g_things.end() || t->second->kind != Thing::Allocation) return ST_INVALID_PARAMETER;
    p[5] = t->second->memory;
    return ST_OK;
}
SYS(NtGdiDdDDIShareObjects) {  // count, objects, attributes, access, *handle
    Lock l;
    *G<u32>(a[4]) = addHandle(new Shared(Shared::Resource, *G<u32>(a[1])));
    return ST_OK;
}
SYS(NtGdiDdDDIPresent) {  // {context, window, source on the screen, what, where, ...}
    dump("D3DKMTPresent", a[0], 0x60);
    return ST_OK;
}
void texturesPinned(bool on) {
    g_pinned = on;
    if (on) return;
    for (gva a : g_later) vmRelease(a);
    g_later.clear();
}
bool textureBits(u32 resource, Bits* b) {
    for (auto& t : g_things) {
        if (t.second->kind != Thing::Allocation || (t.second->resource != resource && t.first != resource) || !t.second->memory || t.second->data.size() < 28) continue;
        const u32* w = reinterpret_cast<const u32*>(t.second->data.data());  // WARP's word to its driver, see NtGdiDdDDICreateAllocation
        b->data = G<u8>(t.second->memory);
        b->width = w[1], b->height = w[2], b->format = w[4], b->pitch = w[5];
        return true;
    }
    return false;
}
u64 graphicsMark() { return Op::last; }
bool graphicsReached(u64 mark) {
    for (auto& t : g_things)
        if (t.second->kind == Thing::Context && !t.second->todo.empty() && t.second->todo.front().number <= mark) return false;
    return true;
}
SYS(NtGdiDdDDIUnlock) { return ST_OK; }
SYS(NtGdiDdDDISetAllocationPriority) { return ST_OK; }
SYS(NtGdiDdDDISetContextInProcessSchedulingPriority) { return ST_OK; }
SYS(NtGdiDdDDISetContextSchedulingPriority) { return ST_OK; }
SYS(NtGdiDdDDISetProcessSchedulingPriorityClass) { return ST_OK; }
SYS(NtGdiDdDDISetProcessSchedulingPriorityBand) { return ST_OK; }
SYS(NtGdiDdDDISetQueuedLimit) { return ST_OK; }
SYS(NtGdiDdDDIOfferAllocations) { return ST_OK; }  // memory that may be taken away while nobody needs it: it never is
SYS(NtGdiDdDDITrimProcessCommitment) { return ST_OK; }

SYS(NtGdiDdDDIEnumAdapters2) {  // {count, adapters}
    u32* p = G<u32>(a[0]);
    if (p[1]) {
        if (!p[0]) return ST_BUFFER_TOO_SMALL;
        *G<AdapterInfo>(p[1]) = AdapterInfo{ADAPTER, LUID, 0, 0};
    }
    p[0] = 1;
    return ST_OK;
}
SYS(NtGdiDdDDIEnumAdapters) {  // {count, 16 adapters}
    u32* p = G<u32>(a[0]);
    p[0] = 1;
    *G<AdapterInfo>(a[0] + 4) = AdapterInfo{ADAPTER, LUID, 0, 0};
    return ST_OK;
}
SYS(NtGdiDdDDIOpenAdapterFromLuid) {
    u32* p = G<u32>(a[0]);
    if (p[0] != LUID.low || p[1]) return ST_INVALID_PARAMETER;
    p[2] = ADAPTER;
    return ST_OK;
}
SYS(NtGdiDdDDICloseAdapter) { return ST_OK; }
SYS(NtGdiDdDDIQueryAdapterInfo) {  // {adapter, type, buffer, size}
    u32* p = G<u32>(a[0]);
    u32 type = p[1], size = p[3];
    u32* o = G<u32>(p[2]);
    u8* b = G<u8>(p[2]);
    auto number = [&](u32 v) {
        if (size < 4) return static_cast<u32>(ST_BUFFER_TOO_SMALL);
        memset(b, 0, size);
        o[0] = v;
        return static_cast<u32>(ST_OK);
    };
    switch (type) {
    case 0:  // the driver's own: the version of its two halves' talk, how many engines, what is known of memory
        if (size < 8) return ST_BUFFER_TOO_SMALL;
        o[0] = 2;
        o[1] = 1;
        if (size >= 12) o[2] = 0;
        return ST_OK;
    case 1:  // the driver, of the version asked for (0 for Direct3D 9, 1: 10, 2: 11)
        if (size < 4 + 520) return ST_BUFFER_TOO_SMALL;
        if (o[0] > 2) return ST_INVALID_PARAMETER;
        put(p[2] + 4, 260, u"C:\\Windows\\System32\\d3d10warp.dll");
        return ST_OK;
    case 3: {  // memory: none of its own, half of the phone's to share
        if (size < 24) return ST_BUFFER_TOO_SMALL;
        u64 v[3] = {0, 0, 512ull << 20};
        memcpy(o, v, 24);
        return ST_OK;
    }
    case 8:
        if (size < 2080) return ST_BUFFER_TOO_SMALL;
        memset(b, 0, size);
        put(p[2], 260, u"Microsoft Basic Render Driver");
        put(p[2] + 1560, 260, u"Vindu");
        return ST_OK;
    case 11: return number(0);
    case 13: return number(1300);  // WDDM 1.3, as of Windows' own basic adapter: no paging queues, no addresses of the processor's
    case 15: return number(5);     // renders, software; and shows nothing itself
    case 18: {
        if (size < 8) return ST_BUFFER_TOO_SMALL;
        u64 v = 0x000A00003AD70129ull;  // 10.0.15063.297
        memcpy(o, &v, 8);
        return ST_OK;
    }
    case 16: case 17: case 19: case 20: case 22: case 23: case 24: case 27: case 28: case 32: case 34: case 35: case 36: case 37:
    case 38: case 39: case 40: case 43: case 44: case 45: case 46:  // what it can do beyond the least: nothing
        return number(0);
    case 30: return number(1);
    case 31:  // {which adapter, vendor, device, subvendor, subsystem, revision, bus}
        if (size < 28 || o[0]) return ST_INVALID_PARAMETER;
        o[1] = 0x1414;
        o[2] = 0x8C;
        o[3] = o[4] = o[5] = 0;
        o[6] = ~0u;
        return ST_OK;
    }
    logf("vindu: D3DKMTQueryAdapterInfo %u (%s), %u bytes", type, typeName(type), size);
    return ST_INVALID_PARAMETER;
}
