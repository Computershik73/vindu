// The system calls themselves, and the way from a stub of ntdll's to one of them.
#include <fcntl.h>
#include <sched.h>
#include <setjmp.h>
#include <stdio.h>
#include <time.h>
#include <unistd.h>

#include <algorithm>

#include "host.h"
#include "nt.h"

bool closeHandle(u32 h);
bool condWait(Thread* t, u64 deadline);
u64 deadlineOf(const i64* timeout);
bool associate(Packet* p, IoPort* port, Obj* target, const Completion& c);
bool cancelPacket(Packet* p);
void startTimer(Timer* t, const i64* due, u64 period);
bool cancelTimer(Timer* t);
extern Image g_exe;

struct Entry {
    const char* name;
    Handler handler;
    u32 told;
};
static std::map<std::string, Handler>& handlers() {
    static std::map<std::string, Handler> m;
    return m;
}
static std::map<u32, Entry> g_calls;
Register::Register(const char* name, Handler h) { handlers()[name] = h; }

void nameCall(u32 number, const char* name) {
    auto it = handlers().find(name);
    g_calls[number] = Entry{name, it == handlers().end() ? nullptr : it->second, 0};
}

const char* g_stackOf;  // -s <call>: the guest's stack is shown whenever it makes this call

void guestStack(u32 fp, u32 lr) {  // Windows' ARM code keeps r11 as a chain: the caller's r11, then the way back
    char b[200];
    logf("    from %s", nameOfAddress(lr, b, sizeof b));
    for (int i = 0; i < 24 && fp && !(fp & 3); i++) {
        Region* r = vmFind(fp);
        if (!r || r->type != MEM_PRIVATE_) break;
        u32 next = G<u32>(fp)[0];
        logf("    from %s", nameOfAddress(G<u32>(fp)[1], b, sizeof b));
        if (next <= fp) break;
        fp = next;
    }
}

static volatile bool g_dying;

extern "C" int cpuCall(Thread::Regs* r) {
    Thread* t = r->self;
    Context& c = r->ctx;
    t->inCall = true;
    if (g_loaderSnaps) *G<u32>(g_ntdll + 0xEF690) = 1;
    while (g_dying && t != g_main) usleep(1000000);  // the process is ending: nobody else goes on
    auto it = g_calls.find(c.r[12]);
    Entry* e = it == g_calls.end() ? nullptr : &it->second;
    t->call = e ? e->name : "?";
    if (g_trace > 1 && e) {
        char b[160];
        logf("[%x] %s(%x, %x, %x, %x) from %s", t->tid, e->name, c.r[0], c.r[1], c.r[2], c.r[3], nameOfAddress(c.lr, b, sizeof b));
    }
    if (g_stackOf && e && !strcmp(g_stackOf, e->name)) {
        logf("[%x] %s(%x, %x, %x, %x)", t->tid, e->name, c.r[0], c.r[1], c.r[2], c.r[3]);
        guestStack(c.r[11], c.lr);
    }
    u32 st;
    if (!e || !e->handler) {
        if (!e || !e->told++) {
            char b[160];
            logf("vindu: no %s yet (%x), called from %s", t->call, c.r[12], nameOfAddress(c.lr, b, sizeof b));
            if (g_snaps && (!strncmp(t->call, "NtGdiDdDDI", 10) || !strncmp(t->call, "NtDComposition", 14)) && vmFind(c.r[0])) {
                const u32* w = G<u32>(c.r[0]);  // what it was given
                logf("  {%x %x %x %x %x %x %x %x %x %x %x %x}", w[0], w[1], w[2], w[3], w[4], w[5], w[6], w[7], w[8], w[9], w[10], w[11]);
            }
        }
        st = ST_NOT_IMPLEMENTED;
    } else {
        jmp_buf j;
        t->recover = &j;
        st = setjmp(j) ? static_cast<u32>(ST_ACCESS_VIOLATION) : e->handler(Args{t});
        t->recover = nullptr;
    }
    if (g_trace && st != ST_OK && st != RET_CONTEXT) logf("[%x] %s = %08x", t->tid, t->call, st);
    int whole = 0;
    if (st == RET_CONTEXT) {
        whole = 1;
    } else {
        c.r[0] = st;
        if (st == ST_USER_APC) {
            Lock l;
            whole = deliverApcs(t, st);
        }
    }
    backToGuest(t);
    if (t->changed) t->changed = false, whole = 1;  // somebody has set its registers meanwhile
    return whole;
}

// ---- memory ----

SYS(NtAllocateVirtualMemory) {  // process, *base, zero bits, *size, type, protection
    u32* base = G<u32>(a[1]);
    u32* size = G<u32>(a[3]);
    u32 at = *base, n = *size, type = a[4], prot = a[5];
    if (!n) return ST_INVALID_PARAMETER;
    Lock l;
    if (type & MEM_RESET_) return ST_OK;
    if (type & 0x200000) return ST_NOT_SUPPORTED;  // MEM_WRITE_WATCH: a garbage collector then does without
    if ((type & MEM_RESERVE_) || !at) {
        gva top = a[2] && a[2] > 32 ? a[2] : 0;
        gva got = vmReserve(at, n, prot, MEM_PRIVATE_, type & MEM_COMMIT_, at != 0, top);
        if (!got) return at ? ST_CONFLICTING_ADDRESSES : ST_NO_MEMORY;
        *base = got;
        *size = vmFind(got)->size;
        return ST_OK;
    }
    u32 st = vmCommit(at, n, prot);
    if (st) return st;
    *base = at & ~0xFFFu;
    *size = ((at + n + 0xFFF) & ~0xFFFu) - *base;
    return ST_OK;
}
SYS(NtFreeVirtualMemory) {  // process, *base, *size, type
    u32* base = G<u32>(a[1]);
    u32* size = G<u32>(a[2]);
    Lock l;
    if (a[3] & MEM_RELEASE_) {
        Region* r = vmFind(*base);
        if (!r) return ST_NOT_MAPPED_VIEW;
        if (*size) return vmReleasePart(*base, *size);
        if (r->base != (*base & ~0xFFFu)) return 0xC000009F;  // STATUS_FREE_VM_NOT_AT_BASE
        *size = r->size;
        *base = r->base;
        return vmRelease(r->base);
    }
    return vmDecommit(*base, *size);
}
SYS(NtProtectVirtualMemory) {
    u32* base = G<u32>(a[1]);
    u32* size = G<u32>(a[2]);
    u32 old = 0;
    Lock l;
    u32 at = *base & ~0xFFFu, n = ((*base + *size + 0xFFF) & ~0xFFFu) - at;
    u32 st = vmProtect(at, n, a[3], &old);
    if (st) return st;
    *base = at;
    *size = n;
    *G<u32>(a[4]) = old;
    return ST_OK;
}
SYS(NtQueryVirtualMemory) {  // process, address, class, buffer, length, *returned
    Lock l;
    gva at = a[1] & ~0xFFFu;
    u32* o = G<u32>(a[3]);
    if (at >= 0x7FFF0000) return ST_INVALID_PARAMETER;
    Region* r = vmFind(at);
    u32 used = 0, st = ST_OK;
    switch (a[2]) {
    case 0: {
        if (a[4] < 28) return ST_LENGTH_MISMATCH;
        o[0] = at;
        if (!r) {
            o[1] = o[2] = o[6] = 0;
            o[3] = vmNextUsed(at) - at;
            o[4] = MEM_FREE_;
            o[5] = PG_NOACCESS;
        } else {
            u32 i = (at - r->base) >> 12, n = i;
            while (n < r->pages.size() && r->pages[n] == r->pages[i]) n++;
            o[1] = r->base;
            o[2] = r->prot;
            o[3] = (n - i) << 12;
            o[4] = r->pages[i] ? MEM_COMMIT_ : MEM_RESERVE_;
            o[5] = r->pages[i];
            o[6] = r->type;
        }
        used = 28;
        break;
    }
    case 2: {
        if (!r || r->file.empty()) return 0xC0000098;  // STATUS_FILE_INVALID
        wstr n = u"\\Device\\HarddiskVolume1" + r->file;
        used = 8 + n.size() * 2 + 2;
        if (a[4] < used) {
            st = a[4] < 8 ? ST_LENGTH_MISMATCH : ST_BUFFER_OVERFLOW;
            break;
        }
        UStr* u = G<UStr>(a[3]);
        u->len = n.size() * 2;
        u->max = u->len + 2;
        u->buf = a[3] + 8;
        memcpy(o + 2, n.c_str(), n.size() * 2 + 2);
        break;
    }
    case 3:
        if (!r) return ST_INVALID_PARAMETER;
        o[0] = r->base;
        o[1] = r->prot;
        o[2] = r->type == MEM_PRIVATE_ ? 1 : r->type == MEM_IMAGE_ ? 4 : 2;
        o[3] = r->size;
        used = 16;
        if (a[4] >= 20) o[4] = r->size, used = 20;
        break;
    case 6:
        if (a[4] < 12) return ST_LENGTH_MISMATCH;
        if (!r) return ST_INVALID_PARAMETER;
        o[0] = r->type == MEM_IMAGE_ ? r->base : 0;
        o[1] = r->type == MEM_IMAGE_ ? r->size : 0;
        o[2] = 0;
        used = 12;
        break;
    default:
        logf("vindu: NtQueryVirtualMemory class %u", a[2]);
        return ST_INVALID_INFO_CLASS;
    }
    if (a[5]) *G<u32>(a[5]) = used;
    return st;
}
SYS(NtLockVirtualMemory) { return ST_OK; }
SYS(NtUnlockVirtualMemory) { return ST_OK; }
SYS(NtSetInformationVirtualMemory) { return ST_OK; }
SYS(NtFlushInstructionCache) {
    if (a[1]) __builtin___clear_cache(G<char>(a[1]), G<char>(a[1] + a[2]));
    return ST_OK;
}
SYS(NtReadVirtualMemory) {
    memmove(G<void>(a[2]), G<void>(a[1]), a[3]);
    if (a[4]) *G<u32>(a[4]) = a[3];
    return ST_OK;
}
SYS(NtWriteVirtualMemory) {
    memmove(G<void>(a[1]), G<void>(a[2]), a[3]);
    if (a[4]) *G<u32>(a[4]) = a[3];
    return ST_OK;
}

// ---- objects ----

wstr objectName(const ObjAttr* oa) {  // whole and in small letters; "" for an object without a name
    if (!oa || !oa->name) return wstr();
    wstr n = text(G<UStr>(oa->name));
    if (n.empty()) return n;
    if (oa->root)
        if (Obj* d = byHandle(oa->root)) n = d->name + u"\\" + n;
    return lower(n);
}

static u32 make(Args a, Obj* fresh) {  // handle, access, attributes: an object that may have a name
    const ObjAttr* oa = a[2] ? G<ObjAttr>(a[2]) : nullptr;
    wstr n = objectName(oa);
    Obj* o = fresh;
    u32 st = ST_OK;
    if (!n.empty()) {
        if (Obj* had = findNamed(n)) {
            delete fresh;
            if (had->type != fresh->type) return ST_OBJECT_TYPE_MISMATCH;
            if (!(oa->attributes & 0x80)) return ST_NAME_COLLISION;
            ref(had);
            o = had;
            st = ST_NAME_EXISTS;
        } else {
            setNamed(n, o);
        }
    }
    *G<u32>(a[0]) = addHandle(o);
    return st;
}
static u32 openNamed(Args a, OT type) {
    wstr n = objectName(G<ObjAttr>(a[2]));
    Obj* o = findNamed(n);
    if (g_trace) logf("  object %s%s", narrow(n).c_str(), o ? "" : " (absent)");
    if (!o) return ST_NAME_NOT_FOUND;
    if (o->type != type) return ST_OBJECT_TYPE_MISMATCH;
    ref(o);
    *G<u32>(a[0]) = addHandle(o);
    return ST_OK;
}

SYS(NtClose) {
    Lock l;
    return closeHandle(a[0]) ? ST_OK : ST_INVALID_HANDLE;
}
SYS(NtDuplicateObject) {  // process, handle, process, *handle, access, attributes, options
    Lock l;
    Obj* o = nullptr;
    if (a[1] == 0xFFFFFFFF) {
        static Simple* me;
        if (!me) me = new Simple(OT::Process);
        o = me;
    } else {
        o = byHandle(a[1]);
    }
    if (!o) return ST_INVALID_HANDLE;
    ref(o);
    if (a[3]) *G<u32>(a[3]) = addHandle(o);
    if (a[6] & 1) closeHandle(a[1]);
    return ST_OK;
}
SYS(NtCompareObjects) {
    Lock l;
    Obj *x = byHandle(a[0]), *y = byHandle(a[1]);
    return x && y ? (x == y ? ST_OK : 0xC00001AC) : ST_INVALID_HANDLE;
}
SYS(NtQueryObject) {
    Lock l;
    Obj* o = byHandle(a[0]);
    if (!o) return ST_INVALID_HANDLE;
    u32* p = G<u32>(a[2]);
    if (a[1] == 0) {
        memset(p, 0, std::min<u32>(a[3], 56));
        if (a[3] >= 16) p[1] = 0x1F0003, p[2] = o->refs, p[3] = o->refs;
        if (a[4]) *G<u32>(a[4]) = 56;
        return ST_OK;
    }
    if (a[1] == 1) {
        wstr n = o->type == OT::File ? u"\\Device\\HarddiskVolume1" + static_cast<File*>(o)->nt : o->name;
        u32 need = 8 + n.size() * 2 + 2;
        if (a[4]) *G<u32>(a[4]) = need;
        if (a[3] < need) return a[3] < 8 ? ST_LENGTH_MISMATCH : ST_BUFFER_OVERFLOW;
        UStr* u = G<UStr>(a[2]);
        u->len = n.size() * 2;
        u->max = u->len + 2;
        u->buf = a[2] + 8;
        memcpy(p + 2, n.c_str(), n.size() * 2 + 2);
        return ST_OK;
    }
    if (a[1] == 4) {
        *G<u16>(a[2]) = 0;
        return ST_OK;
    }
    return ST_INVALID_INFO_CLASS;
}
SYS(NtSetInformationObject) { return ST_OK; }

SYS(NtOpenDirectoryObject) {
    Lock l;
    Simple* d = new Simple(OT::Directory);
    d->name = objectName(G<ObjAttr>(a[2]));
    if (g_trace) logf("  directory %s", narrow(d->name).c_str());
    *G<u32>(a[0]) = addHandle(d);
    return ST_OK;
}
SYS(NtCreateDirectoryObject) {
    Lock l;
    *G<u32>(a[0]) = addHandle(new Simple(OT::Directory));
    return ST_OK;
}
SYS(NtOpenSymbolicLinkObject) {
    Lock l;
    wstr n = objectName(G<ObjAttr>(a[2]));
    if (g_trace) logf("  link %s", narrow(n).c_str());
    if (n != u"\\knowndlls\\knowndllpath") return ST_NAME_NOT_FOUND;
    Simple* o = new Simple(OT::Other);
    o->name = n;
    *G<u32>(a[0]) = addHandle(o);
    return ST_OK;
}
SYS(NtQuerySymbolicLinkObject) {  // the only link there is
    static const char16_t to[] = u"C:\\Windows\\System32";
    UStr* u = G<UStr>(a[1]);
    if (a[2]) *G<u32>(a[2]) = sizeof to;
    if (u->max < sizeof to) return ST_BUFFER_TOO_SMALL;
    memcpy(G<void>(u->buf), to, sizeof to);
    u->len = sizeof to - 2;
    return ST_OK;
}

SYS(NtCreateEvent) {
    Lock l;
    return make(a, new Event(a[3] == 0, a[4] & 0xFF));
}
SYS(NtOpenEvent) {
    Lock l;
    return openNamed(a, OT::Event);
}
static u32 setEvent(Args a, int how) {
    Lock l;
    Event* e = as<Event>(a[0], OT::Event);
    if (!e) return byHandle(a[0]) ? ST_OBJECT_TYPE_MISMATCH : ST_INVALID_HANDLE;
    if (a[1] && how != 2) *G<u32>(a[1]) = e->set;
    e->set = how == 1;
    if (e->set) signalObj(e);
    return ST_OK;
}
SYS(NtSetEvent) { return setEvent(a, 1); }
SYS(NtResetEvent) { return setEvent(a, 0); }
SYS(NtClearEvent) { return setEvent(a, 2); }
SYS(NtQueryEvent) {
    Lock l;
    Event* e = as<Event>(a[0], OT::Event);
    if (!e) return ST_INVALID_HANDLE;
    G<u32>(a[2])[0] = !e->manual;
    G<u32>(a[2])[1] = e->set;
    if (a[4]) *G<u32>(a[4]) = 8;
    return ST_OK;
}
SYS(NtCreateMutant) {
    Lock l;
    Mutant* m = new Mutant;
    u32 st = make(a, m);
    if (st == ST_OK && (a[3] & 0xFF)) {
        m->take(a.t);
        a.t->owned.push_back(m);
    }
    return st;
}
SYS(NtOpenMutant) {
    Lock l;
    return openNamed(a, OT::Mutant);
}
static u32 releaseMutant(Thread* t, u32 h, gva prev) {
    Mutant* m = as<Mutant>(h, OT::Mutant);
    if (!m) return ST_INVALID_HANDLE;
    if (m->owner != t) return ST_MUTANT_NOT_OWNED;
    if (prev) *G<i32>(prev) = 1 - m->count;
    if (!--m->count) {
        m->owner = nullptr;
        t->owned.erase(std::remove(t->owned.begin(), t->owned.end(), m), t->owned.end());
        signalObj(m);
    }
    return ST_OK;
}
SYS(NtReleaseMutant) {
    Lock l;
    return releaseMutant(a.t, a[0], a[1]);
}
SYS(NtCreateSemaphore) {
    Lock l;
    return make(a, new Semaphore(a[3], a[4]));
}
SYS(NtOpenSemaphore) {
    Lock l;
    return openNamed(a, OT::Semaphore);
}
static u32 releaseSemaphore(u32 h, i32 n, gva prev) {
    Semaphore* s = as<Semaphore>(h, OT::Semaphore);
    if (!s) return ST_INVALID_HANDLE;
    if (n <= 0 || n > s->max - s->count) return ST_SEMAPHORE_LIMIT;
    if (prev) *G<i32>(prev) = s->count;
    s->count += n;
    signalObj(s);
    return ST_OK;
}
SYS(NtReleaseSemaphore) {
    Lock l;
    return releaseSemaphore(a[0], a[1], a[2]);
}

SYS(NtWaitForSingleObject) {
    Lock l;
    Obj* o = byHandle(a[0]);
    if (!o) return a[0] == 0xFFFFFFFF ? ST_TIMEOUT : ST_INVALID_HANDLE;
    return waitFor(a.t, &o, 1, false, a[1] & 0xFF, a[2] ? G<i64>(a[2]) : nullptr);
}
SYS(NtWaitForMultipleObjects) {  // count, handles, type (0 all, 1 any), alertable, timeout
    u32 n = a[0];
    if (!n || n > 64) return 0xC00000EF;
    Obj* o[64];
    Lock l;
    for (u32 i = 0; i < n; i++)
        if (!(o[i] = byHandle(G<u32>(a[1])[i]))) return ST_INVALID_HANDLE;
    return waitFor(a.t, o, n, a[2] == 0, a[3] & 0xFF, a[4] ? G<i64>(a[4]) : nullptr);
}
SYS(NtSignalAndWaitForSingleObject) {
    Lock l;
    Obj *s = byHandle(a[0]), *o = byHandle(a[1]);
    if (!s || !o) return ST_INVALID_HANDLE;
    u32 st = ST_OK;
    if (s->type == OT::Event) static_cast<Event*>(s)->set = true, signalObj(s);
    else if (s->type == OT::Mutant) st = releaseMutant(a.t, a[0], 0);
    else if (s->type == OT::Semaphore) st = releaseSemaphore(a[0], 1, 0);
    else return ST_OBJECT_TYPE_MISMATCH;
    return st ? st : waitFor(a.t, &o, 1, false, a[2] & 0xFF, a[3] ? G<i64>(a[3]) : nullptr);
}
SYS(NtDelayExecution) {
    const i64* v = G<i64>(a[1]);
    if (!*v) {
        sched_yield();
        return ST_OK;
    }
    Lock l;
    u32 st = waitFor(a.t, nullptr, 0, false, a[0] & 0xFF, v);
    return st == ST_TIMEOUT ? ST_OK : st;
}
SYS(NtYieldExecution) {
    sched_yield();
    return ST_OK;
}
SYS(NtTestAlert) {
    Lock l;
    return a.t->apcs.empty() ? ST_OK : ST_USER_APC;
}

static Thread* byTid(u32 tid) {  // any living one; g_lock held
    for (Thread* t : g_threads)
        if (t->tid == tid) return t;
    return nullptr;
}
SYS(NtAlertThreadByThreadId) {
    Lock l;
    Thread* t = byTid(a[0]);  // (it may be alerted before it has ever waited, and is not to miss that)
    if (!t) return 0xC000000B;  // STATUS_INVALID_CID
    t->alertedById = true;
    pthread_cond_signal(&t->cv);
    return ST_OK;
}
SYS(NtWaitForAlertByThreadId) {
    Lock l;
    u64 deadline = deadlineOf(a[1] ? G<i64>(a[1]) : nullptr);
    while (!a.t->alertedById)
        if (!condWait(a.t, deadline) || (deadline != ~0ull && now100ns() >= deadline)) {
            if (a.t->alertedById) break;
            return ST_TIMEOUT;
        }
    a.t->alertedById = false;
    return ST_ALERTED;
}

// A keyed event is a place where two meet: who waits for a key and who releases it, whichever comes first waits for the other. ntdll.dll's
// InitOnce does it when two threads begin the same thing.
struct Meeting { gva key; Thread* t; bool met; };
static u32 meet(Thread* t, std::vector<Meeting*>& mine, std::vector<Meeting*>& theirs, gva key, gva timeout) {
    Lock l;
    for (size_t i = 0; i < theirs.size(); i++) {
        Meeting* m = theirs[i];
        if (m->key != key) continue;
        theirs.erase(theirs.begin() + i);
        m->met = true;
        pthread_cond_signal(&m->t->cv);
        return ST_OK;
    }
    Meeting me = {key, t, false};
    mine.push_back(&me);
    u64 deadline = deadlineOf(timeout ? G<i64>(timeout) : nullptr);
    while (!me.met)
        if (!condWait(t, deadline) || (deadline != ~0ull && now100ns() >= deadline)) {
            if (me.met) break;
            mine.erase(std::find(mine.begin(), mine.end(), &me));
            return ST_TIMEOUT;
        }
    return ST_OK;
}
static std::vector<Meeting*> g_waiters, g_releasers;
SYS(NtWaitForKeyedEvent) { return meet(a.t, g_waiters, g_releasers, a[1], a[3]); }      // event (0: everybody's), key, alertable, timeout
SYS(NtReleaseKeyedEvent) { return meet(a.t, g_releasers, g_waiters, a[1], a[3]); }

// ---- timers ----

SYS(NtCreateTimer) {
    Lock l;
    return make(a, new Timer(a[3] == 0));
}
SYS(NtCreateTimer2) {  // *handle, identity, attributes, flags, access
    Lock l;
    *G<u32>(a[0]) = addHandle(new Timer(a[3] & 1));
    return ST_OK;
}
SYS(NtSetTimer) {  // timer, due, apc, context, resume, period in ms, *previous
    Lock l;
    Timer* t = as<Timer>(a[0], OT::Timer);
    if (!t) return ST_INVALID_HANDLE;
    if (a[6]) *G<u8>(a[6]) = t->set;
    t->apcThread = a[2] ? a.t : nullptr;
    t->apc = Apc{a[2], a[3], 0, 0};
    startTimer(t, G<i64>(a[1]), a[5] * 10000ull);
    return ST_OK;
}
SYS(NtSetTimerEx) {
    if (a[1] != 0) return ST_INVALID_INFO_CLASS;
    struct In { i64 due; gva apc, ctx, wake; u32 period, delay; gva previous; }* i = G<In>(a[2]);
    Lock l;
    Timer* t = as<Timer>(a[0], OT::Timer);
    if (!t) return ST_INVALID_HANDLE;
    if (i->previous) *G<u8>(i->previous) = t->set;
    t->apcThread = i->apc ? a.t : nullptr;
    t->apc = Apc{i->apc, i->ctx, 0, 0};
    startTimer(t, &i->due, i->period * 10000ull);
    return ST_OK;
}
SYS(NtSetTimer2) {  // timer, *due, *period, parameters
    Lock l;
    Timer* t = as<Timer>(a[0], OT::Timer);
    if (!t) return ST_INVALID_HANDLE;
    startTimer(t, G<i64>(a[1]), a[2] ? *G<u64>(a[2]) : 0);
    return ST_OK;
}
SYS(NtCancelTimer) {
    Lock l;
    Timer* t = as<Timer>(a[0], OT::Timer);
    if (!t) return ST_INVALID_HANDLE;
    if (a[1]) *G<u8>(a[1]) = t->set;
    cancelTimer(t);
    return ST_OK;
}
SYS(NtCancelTimer2) {
    Lock l;
    Timer* t = as<Timer>(a[0], OT::Timer);
    if (!t) return ST_INVALID_HANDLE;
    cancelTimer(t);
    return ST_OK;
}

// ---- completion ports, worker factories ----

SYS(NtCreateIoCompletion) {
    Lock l;
    return make(a, new IoPort);
}
SYS(NtSetIoCompletion) {
    Lock l;
    IoPort* p = as<IoPort>(a[0], OT::IoPort);
    if (!p) return ST_INVALID_HANDLE;
    post(p, Completion{a[1], a[2], a[3], a[4]});
    return ST_OK;
}
SYS(NtAllocateReserveObject) {  // *handle, attributes, type: memory put by for one APC or completion. Here there is always enough
    Lock l;
    *G<u32>(a[0]) = addHandle(new Simple(OT::Other));
    return ST_OK;
}
SYS(NtSetIoCompletionEx) {  // port, reserve, key, APC context, status, information
    Lock l;
    IoPort* p = as<IoPort>(a[0], OT::IoPort);
    if (!p) return ST_INVALID_HANDLE;
    post(p, Completion{a[2], a[3], a[4], a[5]});
    return ST_OK;
}
SYS(NtRemoveIoCompletion) {
    Lock l;
    Obj* p = as<IoPort>(a[0], OT::IoPort);
    if (!p) return ST_INVALID_HANDLE;
    u32 st = waitFor(a.t, &p, 1, false, false, a[4] ? G<i64>(a[4]) : nullptr);
    if (st) return st;
    auto& q = static_cast<IoPort*>(p)->queue;
    Completion c = q.front();
    q.erase(q.begin());
    *G<u32>(a[1]) = c.key;
    *G<u32>(a[2]) = c.apc;
    G<IoStatus>(a[3])->status = c.status;
    G<IoStatus>(a[3])->info = c.info;
    return ST_OK;
}
static u32 removeMany(Thread* t, IoPort* p, gva out, u32 room, gva count, bool alertable, const i64* timeout) {
    Obj* o = p;
    u32 st = waitFor(t, &o, 1, false, alertable, timeout);
    if (st) return st;
    u32 n = std::min<u32>(room, p->queue.size());
    memcpy(G<void>(out), p->queue.data(), n * sizeof(Completion));
    p->queue.erase(p->queue.begin(), p->queue.begin() + n);
    *G<u32>(count) = n;
    return ST_OK;
}
SYS(NtRemoveIoCompletionEx) {
    Lock l;
    IoPort* p = as<IoPort>(a[0], OT::IoPort);
    if (!p) return ST_INVALID_HANDLE;
    return removeMany(a.t, p, a[1], a[2], a[3], a[5] & 0xFF, a[4] ? G<i64>(a[4]) : nullptr);
}
SYS(NtCreateWaitCompletionPacket) {
    Lock l;
    return make(a, new Packet);
}
SYS(NtAssociateWaitCompletionPacket) {  // packet, port, target, key, apc, status, info, *already
    Lock l;
    Packet* p = as<Packet>(a[0], OT::Packet);
    IoPort* q = as<IoPort>(a[1], OT::IoPort);
    Obj* o = byHandle(a[2]);
    if (!p || !q || !o) return ST_INVALID_HANDLE;
    if (p->target) return ST_INVALID_PARAMETER;
    bool now = associate(p, q, o, Completion{a[3], a[4], a[5], a[6]});
    if (a[7]) *G<u8>(a[7]) = now;
    return ST_OK;
}
SYS(NtCancelWaitCompletionPacket) {
    Lock l;
    Packet* p = as<Packet>(a[0], OT::Packet);
    if (!p) return ST_INVALID_HANDLE;
    return cancelPacket(p) ? ST_OK : ST_CANCELLED;
}

SYS(NtCreateWorkerFactory) {  // *handle, access, attributes, port, process, start, parameter, max, reserve, commit
    Lock l;
    IoPort* p = as<IoPort>(a[3], OT::IoPort);
    if (!p) return ST_INVALID_HANDLE;
    Factory* f = new Factory;
    f->port = p;
    ref(p);
    p->factory = f;
    f->start = a[5];
    f->param = a[6];
    if (a[7]) f->max = a[7];
    f->stackReserve = a[8];
    *G<u32>(a[0]) = addHandle(f);
    return ST_OK;
}
SYS(NtSetInformationWorkerFactory) {
    Lock l;
    Factory* f = as<Factory>(a[0], OT::Factory);
    if (!f) return ST_INVALID_HANDLE;
    if (a[1] == 4) {
        f->min = *G<u32>(a[2]);
        while (f->total < static_cast<int>(f->min)) {
            int had = f->total;
            f->pending++;
            feedFactory(f);
            if (f->total == had) break;
        }
    }
    if (a[1] == 5) f->max = *G<u32>(a[2]);
    return ST_OK;
}
SYS(NtQueryInformationWorkerFactory) { return ST_NOT_SUPPORTED; }
SYS(NtReleaseWorkerFactoryWorker) {
    Lock l;
    Factory* f = as<Factory>(a[0], OT::Factory);
    if (!f) return ST_INVALID_HANDLE;
    post(f->port, Completion{0, 0, 0, 0});
    return ST_OK;
}
SYS(NtWorkerFactoryWorkerReady) { return ST_OK; }
SYS(NtWaitForWorkViaWorkerFactory) {  // factory, packets, count, *removed, deferred work
    Lock l;
    Factory* f = as<Factory>(a[0], OT::Factory);
    if (!f) return ST_INVALID_HANDLE;
    struct Deferred { gva message; u32 port, flags, what; };
    if (a[4] && G<Deferred>(a[4])->what & 1) {  // a message, most often the answer to the request just served
        const Deferred* d = G<Deferred>(a[4]);
        u32 st = alpcSend(a.t, d->port, d->flags, d->message);
        if (st) logf("vindu: a worker's message was not sent: %08x", st);
    }
    if (f->shutdown) return ST_CANCELLED;
    f->waiting++;
    i64 idle = -300000000ll;  // half a minute without work, and a worker above the minimum goes
    u32 st = removeMany(a.t, f->port, a[1], a[2] ? a[2] : 1, a[3], false, f->total > static_cast<int>(f->min) ? &idle : nullptr);
    f->waiting--;
    return f->shutdown ? static_cast<u32>(ST_CANCELLED) : st;
}
SYS(NtShutdownWorkerFactory) {
    Lock l;
    Factory* f = as<Factory>(a[0], OT::Factory);
    if (!f) return ST_INVALID_HANDLE;
    f->shutdown = true;  // (a[1] points to the pool's references, from which those of workers still to be made go off: here there are none)
    for (int i = 0; i < f->waiting; i++) f->port->queue.push_back(Completion{0, 0, 0, 0});
    signalObj(f->port);
    return ST_OK;
}

// ---- threads ----

SYS(NtCreateThreadEx) {  // *handle, access, attributes, process, start, parameter, flags, zero bits, commit, reserve, list
    Lock l;
    Thread* t = createThread(a[4], a[5], a[9], a[6] & 1, nullptr);
    if (!t) return ST_NO_MEMORY;
    ref(t);
    *G<u32>(a[0]) = addHandle(t);
    if (a[10]) {
        u32* list = G<u32>(a[10]);
        for (u32 i = 1; i + 3 < list[0] / 4; i += 4) {
            u32 attr = list[i], size = list[i + 1];
            if (attr == 0x10003) *G<ClientId>(list[i + 2]) = ClientId{0x100, t->tid};
            else if (attr == 0x10004) *G<u32>(list[i + 2]) = t->teb;
            else continue;
            if (list[i + 3]) *G<u32>(list[i + 3]) = size;
        }
    }
    return ST_OK;
}
SYS(NtTerminateThread) {
    Thread* t;
    {
        Lock l;
        t = a[0] ? as<Thread>(a[0], OT::Thread) : a.t;
        if (!t) return ST_INVALID_HANDLE;
        if (t != a.t) {
            logf("vindu: another thread is to be ended: not done");
            return ST_ACCESS_DENIED;
        }
    }
    endThread(a.t, a[1]);
}
SYS(NtTerminateProcess) {
    if (!a[0]) {  // everyone but the caller
        g_main = a.t;
        g_dying = true;
        return ST_OK;
    }
    endProcess(a[1]);
}
SYS(NtResumeThread) {
    Lock l;
    Thread* t = as<Thread>(a[0], OT::Thread);
    if (!t) return ST_INVALID_HANDLE;
    if (a[1]) *G<u32>(a[1]) = t->suspend;
    letThread(t);
    return ST_OK;
}
SYS(NtSuspendThread) {
    Lock l;
    Thread* t = as<Thread>(a[0], OT::Thread);
    if (!t) return ST_INVALID_HANDLE;
    if (t->exited) return 0xC000004B;  // STATUS_THREAD_IS_TERMINATING
    if (a[1]) *G<u32>(a[1]) = t->suspend;
    stopThread(t);
    return ST_OK;
}
SYS(NtAlertResumeThread) {
    Lock l;
    Thread* t = as<Thread>(a[0], OT::Thread);
    if (!t) return ST_INVALID_HANDLE;
    if (a[1]) *G<u32>(a[1]) = t->suspend;
    letThread(t);
    return ST_OK;
}
SYS(NtFlushProcessWriteBuffers) {
    Lock l;
    passBarrier(a.t);
    return ST_OK;
}
SYS(NtOpenThread) {
    Lock l;
    Thread* t = byTid(G<ClientId>(a[3])->thread);
    if (!t) return 0xC000000B;
    ref(t);
    *G<u32>(a[0]) = addHandle(t);
    return ST_OK;
}
SYS(NtOpenProcess) {
    if (G<ClientId>(a[3])->process != 0x100) return 0xC000000B;
    Lock l;
    *G<u32>(a[0]) = addHandle(new Simple(OT::Process));
    return ST_OK;
}
static u32 queueUser(Args a, u32 h, int at) {
    Lock l;
    Thread* t = as<Thread>(h, OT::Thread);
    if (!t) return ST_INVALID_HANDLE;
    queueApc(t, Apc{a[at], a[at + 1], a[at + 2], a[at + 3]});
    return ST_OK;
}
SYS(NtQueueApcThread) { return queueUser(a, a[0], 1); }
SYS(NtQueueApcThreadEx) { return queueUser(a, a[0], 2); }

static void loadContext(Thread* t, const Context& c) {
    Context& o = t->regs->ctx;
    if (c.flags & 2) memcpy(o.r, c.r, sizeof c.r);
    if (c.flags & 1) o.sp = c.sp, o.lr = c.lr, o.pc = c.pc, o.cpsr = c.cpsr;
    if (c.flags & 4) o.fpscr = c.fpscr, memcpy(o.d, c.d, sizeof c.d);
}
SYS(NtContinue) {
    Context c = *G<Context>(a[0]);
    loadContext(a.t, c);
    if (a[1] & 0xFF) {
        Lock l;
        if (!a.t->apcs.empty()) deliverApcs(a.t, c.r[0]);
    }
    return RET_CONTEXT;
}
// With --snaps: an exception as it is raised, for most are caught by somebody and never heard of. (KernelBase's RaiseException is marked.)
void tellException(u32 code, u32 count, const u32* info, gva at, gva fp, gva lr) {
    if (code == 0x406D1388 || code == 0x40010006 || code == 0x4001000A) return;  // a thread's name, a debugger's texts
    char b[200];
    logf("vindu: first chance %08x (%x %x %x) at %s", code, count > 0 ? info[0] : 0, count > 1 ? info[1] : 0, count > 2 ? info[2] : 0,
         nameOfAddress(at, b, sizeof b));
    if (code == 0xE06D7363 && count >= 3 && info[1]) {  // a C++ exception: its class, and what is in it (an HRESULT, often)
        const u32* o = G<u32>(info[1]);
        gva image = count >= 4 ? info[3] : 0, types = G<u32>(info[2])[3];
        gva first = types ? G<u32>(image + types)[1] : 0, type = first ? G<u32>(image + first)[1] : 0;
        logf("  %s: %08x %08x %08x %08x", type ? G<char>(image + type + 8) : "?", o[0], o[1], o[2], o[3]);
    }
    guestStack(fp, lr);
}
// RaiseFailFastException. WinRT's "stowed" exceptions (c000027b) carry the errors that led there, each with where it was first raised.
void tellFailFast(gva record, gva fp, gva lr) {
    if (!record) return;
    const ExceptionRecord* r = G<ExceptionRecord>(record);
    logf("vindu: fail fast %08x, %u parameters", r->code, r->count);
    if (r->code == 0xC000027B && r->count >= 2 && r->info[0]) {
        for (u32 i = 0; i < r->info[1] && i < 8; i++) {
            const u32* e = G<u32>(G<u32>(r->info[0])[i]);  // size, "SE01" or "SE02", the HRESULT, form in 2 bits, address, size of a word, words, words at
            if (!e) continue;
            u32 form = e[3] & 3;
            logf("  stowed: %08x, form %u", e[2], form);
            if (form == 1 && e[5] == 4)
                for (u32 k = 0; k < e[6] && k < 40; k++) {
                    char b[200];
                    logf("    raised in %s", nameOfAddress(G<u32>(e[7])[k], b, sizeof b));
                }
            else if (form == 2 && e[4]) logf("    \"%s\"", narrow(wstr(G<char16_t>(e[4]))).c_str());
        }
    }
    guestStack(fp, lr);
}
SYS(NtRaiseException) {  // record, context, first chance
    ExceptionRecord r = *G<ExceptionRecord>(a[0]);
    Context c = *G<Context>(a[1]);
    char b[200];
    // What a debugger would be told (the process says it has one with --snaps): texts, and errors as they are first raised.
    if (r.code == 0x40010006 || r.code == 0x4001000A) {
        if (r.code == 0x40010006) logf("dbg: %.*s", static_cast<int>(r.info[0]), G<char>(r.info[1]));
        else logf("dbg: %s", narrow(wstr(G<char16_t>(r.info[1]))).c_str());
        loadContext(a.t, c);
        return RET_CONTEXT;
    }
    if (!(a[2] & 0xFF)) {
        logf("vindu: nobody took exception %08x at %s", r.code, nameOfAddress(r.address, b, sizeof b));
        for (u32 i = 0; i < r.count && i < 15; i++) logf("  information %u: %08x", i, r.info[i]);
        endProcess(r.code);
    }
    if (g_trace) logf("vindu: exception %08x raised at %s", r.code, nameOfAddress(r.address, b, sizeof b));
    loadContext(a.t, c);
    raiseGuest(a.t, r);
    return RET_CONTEXT;
}
SYS(NtSetContextThread) {
    Lock l;
    Thread* t = as<Thread>(a[0], OT::Thread);
    if (!t) return ST_INVALID_HANDLE;
    loadContext(t, *G<Context>(a[1]));
    t->changed = true;
    return t == a.t ? static_cast<u32>(RET_CONTEXT) : ST_OK;
}
SYS(NtGetContextThread) {
    Lock l;
    Thread* t = as<Thread>(a[0], OT::Thread);
    if (!t) return ST_INVALID_HANDLE;
    u32 f = G<Context>(a[1])->flags;
    *G<Context>(a[1]) = t->regs->ctx;
    G<Context>(a[1])->flags = f;
    return ST_OK;
}
SYS(NtQueryInformationThread) {
    Lock l;
    Thread* t = as<Thread>(a[0], OT::Thread);
    if (!t) return ST_INVALID_HANDLE;
    u32* o = G<u32>(a[2]);
    u32 used = 4;
    switch (a[1]) {
    case 0:
        o[0] = t->exited ? t->exitStatus : ST_PENDING;
        o[1] = t->teb;
        o[2] = 0x100;
        o[3] = t->tid;
        o[4] = 0xF;
        o[5] = o[6] = 8;
        used = 28;
        break;
    case 1: {
        u64 v[4] = {systemTime(), 0, 0, 0};
        memcpy(o, v, 32);
        used = 32;
        break;
    }
    case 9: case 23: o[0] = 0; break;  // the start address; whether it is a system thread, cycles
    case 12: o[0] = 0; break;
    case 16: case 20: case 35: o[0] = 0; break;
    case 30:
        o[0] = 0xF;
        o[1] = o[2] = 0;
        used = 12;
        break;
    default:
        logf("vindu: NtQueryInformationThread class %u", a[1]);
        return ST_INVALID_INFO_CLASS;
    }
    if (a[4]) *G<u32>(a[4]) = used;
    return ST_OK;
}
SYS(NtSetInformationThread) {
    if (a[1] == 5) {  // ThreadImpersonationToken
        Lock l;
        if (Thread* t = as<Thread>(a[0], OT::Thread)) t->impersonates = *G<u32>(a[2]) != 0;
    }
    if (a[1] == 38) {  // ThreadNameInformation
        Lock l;
        if (Thread* t = as<Thread>(a[0], OT::Thread)) t->description = text(G<UStr>(a[2]));
    }
    return ST_OK;
}

// ---- the process and the system ----

SYS(NtQueryInformationProcess) {
    u32* o = G<u32>(a[2]);
    u32 used = 4, room = a[3];
    switch (a[1]) {
    case 0:
        if (room < 24) return ST_LENGTH_MISMATCH;
        o[0] = ST_PENDING;
        o[1] = g_peb;
        o[2] = 0xF;
        o[3] = 8;
        o[4] = 0x100;
        o[5] = 4;
        used = 24;
        break;
    case 3: {
        memset(o, 0, std::min<u32>(room, 44));
        used = 44;
        break;
    }
    case 4: {
        u64 v[4] = {systemTime(), 0, 0, 0};
        memcpy(o, v, 32);
        used = 32;
        break;
    }
    case 7: case 12: case 24: case 26: case 29: o[0] = 0; break;
    case 30: return 0xC0000353;  // STATUS_PORT_NOT_SET: no debugger
    case 31: o[0] = 1; break;
    case 34: o[0] = 0x0D; break;
    case 36: o[0] = 0x5EC0DE17; break;
    case 23:
        memset(o, 0, std::min<u32>(room, 36));
        o[0] = 1u << 2;
        G<u8>(a[2])[4 + 2] = 3;
        used = 36;
        break;
    case 27: case 43: {
        std::string x = "C:\\app.exe";
        Lock l;
        Region* r = vmFind(g_exe.base);
        wstr n = u"\\Device\\HarddiskVolume1" + (r ? r->file : wstr());
        used = 8 + n.size() * 2 + 2;
        if (a[4]) *G<u32>(a[4]) = used;
        if (room < used) return ST_LENGTH_MISMATCH;
        UStr* u = G<UStr>(a[2]);
        u->len = n.size() * 2;
        u->max = u->len + 2;
        u->buf = a[2] + 8;
        memcpy(o + 2, n.c_str(), n.size() * 2 + 2);
        break;
    }
    case 37:
        if (room < 48) return ST_LENGTH_MISMATCH;
        memset(o, 0, 48);
        o[0] = g_exe.entry;
        o[2] = g_exe.stackReserve;
        o[3] = g_exe.stackCommit;
        o[4] = g_exe.subsystem;
        o[8] = g_exe.machine | 1u << 16;
        o[10] = g_exe.size;
        used = 48;
        break;
    case 52: o[1] = 0; used = 8; break;
    default:
        logf("vindu: NtQueryInformationProcess class %u", a[1]);
        return ST_INVALID_INFO_CLASS;
    }
    if (a[4]) *G<u32>(a[4]) = used;
    return ST_OK;
}
// A DLL with thread-local data has been loaded: every thread that has a table of such data gets the new entry, or the new
// and larger table, at once. What it had goes back in the same place, for the loader to free.
static u32 giveTls(u32* h, u32 size) {
    struct Entry { u32 flags; gva data; u32 thread; };
    if (size < 16 || size < 16 + h[2] * sizeof(Entry)) return ST_LENGTH_MISMATCH;
    Entry* e = reinterpret_cast<Entry*>(h + 4);
    u32 used = 0;
    Lock l;
    for (Thread* t : g_threads) {
        gva* table = G<gva>(t->teb + 0x2C);
        if (!*table || used >= h[2]) continue;
        Entry& x = e[used++];
        if (h[1] == 0) {  // one entry
            std::swap(G<gva>(*table)[h[3]], x.data);
        } else {
            memcpy(G<void>(x.data), G<void>(*table), h[3] * 4);
            std::swap(*table, x.data);
        }
        __sync_synchronize();
        x.thread = t->tid;
        x.flags = 2;
    }
    return ST_OK;
}
SYS(NtSetInformationProcess) { return a[1] == 35 ? giveTls(G<u32>(a[2]), a[3]) : static_cast<u32>(ST_OK); }
SYS(NtIsProcessInJob) { return 0x123; }  // STATUS_PROCESS_NOT_IN_JOB

SYS(NtQueryInformationJobObject) { return ST_ACCESS_DENIED; }  // the process is in none

static u32 systemInformation(u32 cls, gva out, u32 room, gva len) {
    u32* o = G<u32>(out);
    u32 used, cpus = sysconf(_SC_NPROCESSORS_CONF);
    switch (cls) {
    case 0: case 62: case 114:
        used = 44;
        if (len) *G<u32>(len) = used;
        if (room < used) return ST_LENGTH_MISMATCH;
        memset(o, 0, used);
        o[1] = 156250;
        o[2] = 4096;
        o[3] = 0x80000;
        o[4] = 1;
        o[5] = 0x80000;
        o[6] = 0x10000;
        o[7] = 0x10000;
        o[8] = 0x7FFEFFFF;
        o[9] = cpus >= 32 ? ~0u : (1u << cpus) - 1;
        G<u8>(out)[40] = cpus;
        return ST_OK;
    case 1: case 63:
        used = 12;
        if (len) *G<u32>(len) = used;
        if (room < used) return ST_LENGTH_MISMATCH;
        G<u16>(out)[0] = 5;
        G<u16>(out)[1] = 0xD03;
        G<u16>(out)[2] = 4;
        G<u16>(out)[3] = cpus;
        o[2] = 0;
        return ST_OK;
    case 3: {
        used = 48;
        memset(o, 0, std::min(room, used));
        u64 v[2] = {systemTime() - now100ns(), systemTime()};
        memcpy(o, v, std::min<u32>(room, 16));
        if (len) *G<u32>(len) = std::min(room, used);
        return ST_OK;
    }
    case 35:
        if (room < 2) return ST_LENGTH_MISMATCH;
        G<u8>(out)[0] = 0;
        G<u8>(out)[1] = 1;
        if (len) *G<u32>(len) = 2;
        return ST_OK;
    case 55:  // NumaProcessorMap: one node with all the processors
        if (room < 20) return ST_LENGTH_MISMATCH;
        memset(o, 0, room);
        o[2] = cpus >= 32 ? ~0u : (1u << cpus) - 1;
        if (len) *G<u32>(len) = room;
        return ST_OK;
    case 58:  // RecommendedSharedDataAlignment: a line of the cache
        o[0] = 64;
        if (len) *G<u32>(len) = 4;
        return ST_OK;
    case 50:
        o[0] = 0x80000000;
        if (len) *G<u32>(len) = 4;
        return ST_OK;
    case 44: case 102: return zoneInformation(cls == 102, reinterpret_cast<u8*>(o), room, len);  // CurrentTimeZone, DynamicTimeZone
    case 103:  // CodeIntegrity
        o[1] = 0;
        if (len) *G<u32>(len) = 8;
        return ST_OK;
    }
    logf("vindu: NtQuerySystemInformation class %u, %u bytes", cls, room);
    return ST_INVALID_INFO_CLASS;
}
SYS(NtQuerySystemInformation) { return systemInformation(a[0], a[1], a[2], a[3]); }
// SystemLogicalProcessorAndGroupInformation: every core by itself, one package, one node, one group.
static u32 processors(u32 what, u8* o, u32 room, gva len) {
    u32 cpus = std::min<long>(sysconf(_SC_NPROCESSORS_CONF), 32), mask = cpus >= 32 ? ~0u : (1u << cpus) - 1, at = 0;
    auto put = [&](u32 relation, u32 size, u32 m) {
        if (at + size <= room) {
            memset(o + at, 0, size);
            u32* d = reinterpret_cast<u32*>(o + at);
            d[0] = relation;
            d[1] = size;
            if (relation == 4) {
                o[at + 8] = o[at + 10] = 1;  // groups: at most, now
                o[at + 32] = o[at + 33] = cpus;
                d[18] = m;
            } else {
                if (relation != 1) o[at + 30] = 1;  // GroupCount
                d[8] = m;
            }
        }
        at += size;
    };
    if (what == 0 || what == 0xFFFF)
        for (u32 i = 0; i < cpus; i++) put(0, 44, 1u << i);
    if (what == 1 || what == 0xFFFF) put(1, 44, mask);
    if (what == 3 || what == 0xFFFF) put(3, 44, mask);
    if (what == 4 || what == 0xFFFF) put(4, 76, mask);
    if (len) *G<u32>(len) = at;
    return at > room ? ST_LENGTH_MISMATCH : ST_OK;
}
SYS(NtQuerySystemInformationEx) {
    if (a[0] == 107) return processors(a[2] >= 4 ? *G<u32>(a[1]) : 0xFFFF, G<u8>(a[3]), a[4], a[5]);
    return systemInformation(a[0], a[3], a[4], a[5]);
}
SYS(NtQuerySystemTime) {
    *G<u64>(a[0]) = systemTime();
    return ST_OK;
}
SYS(NtQueryPerformanceCounter) {
    *G<u64>(a[0]) = now100ns();
    if (a[1]) *G<u64>(a[1]) = 10000000;
    return ST_OK;
}
SYS(NtQueryTimerResolution) {
    *G<u32>(a[0]) = 156250;
    *G<u32>(a[1]) = 5000;
    *G<u32>(a[2]) = 10000;
    return ST_OK;
}
SYS(NtSetTimerResolution) {
    if (a[2]) *G<u32>(a[2]) = 10000;
    return ST_OK;
}
SYS(NtGetCurrentProcessorNumber) { return sched_getcpu() & 0x1F; }
SYS(NtQueryDefaultLocale) {
    *G<u32>(a[1]) = 0x419;
    return ST_OK;
}
SYS(NtQueryDefaultUILanguage) {
    *G<u16>(a[0]) = 0x409;
    return ST_OK;
}
SYS(NtQueryInstallUILanguage) {
    *G<u16>(a[0]) = 0x409;
    return ST_OK;
}
SYS(NtGetMUIRegistryInfo) { return ST_NAME_NOT_FOUND; }

static gva mapNls(const char* name, u32* size) {
    static std::map<std::string, std::pair<gva, u32>> had;
    auto it = had.find(name);
    if (it == had.end()) {
        u64 from, n;
        int fd = hostOpen(hostFile(std::string("Windows/") + name), O_RDONLY, &from, &n);
        if (fd < 0) {
            logf("vindu: %s is not there", name);
            return 0;
        }
        gva at = vmReserve(0, n, PG_RW, MEM_MAPPED_, true, false);
        pread64(fd, G<void>(at), n, from);
        close(fd);
        vmProtect(at, n, PG_R, nullptr);
        it = had.emplace(name, std::make_pair(at, n)).first;
    }
    *size = it->second.second;
    return it->second.first;
}
SYS(NtInitializeNlsFiles) {  // *base, *default locale, *size of the case table
    Lock l;
    u32 n;
    gva at = mapNls("System32/locale.nls", &n);
    if (!at) return ST_NAME_NOT_FOUND;
    *G<u32>(a[0]) = at;
    *G<u32>(a[1]) = 0x409;
    if (a[2]) G<u32>(a[2])[0] = n, G<u32>(a[2])[1] = 0;
    return ST_OK;
}
SYS(NtGetNlsSectionPtr) {  // type, id, context, *pointer, *size
    Lock l;
    char name[64];
    if (a[0] == 9) snprintf(name, sizeof name, "Globalization/Sorting/SortDefault.nls");
    else if (a[0] == 10) snprintf(name, sizeof name, "System32/l_intl.nls");
    else if (a[0] == 11) snprintf(name, sizeof name, "System32/C_%03u.NLS", a[1]);
    else if (a[0] == 12) snprintf(name, sizeof name, "System32/%s.nls", a[1] == 1 ? "normnfc" : a[1] == 2 ? "normnfd" : a[1] == 5 ? "normnfkc" : a[1] == 6 ? "normnfkd" : "normidna");
    else return ST_INVALID_PARAMETER;
    u32 n;
    gva at = mapNls(name, &n);
    if (!at) return ST_NAME_NOT_FOUND;
    *G<u32>(a[3]) = at;
    if (a[4]) *G<u32>(a[4]) = n;
    return ST_OK;
}

// ---- tokens: one user, no rights beyond an app's ----

extern const u8 SID_USER[28];
const u8 SID_USER[28] = {1, 5, 0, 0, 0, 0, 0, 5, 21, 0, 0, 0, 0xD1, 0xA7, 0x1A, 0xA1,
                              0x53, 0x9E, 0x65, 0x2F, 0x4B, 0x7F, 0x77, 0x1A, 0xDD, 0x0A, 0x00, 0x00};  // DefApps, the phone's user
static const u8 SID_MEDIUM[] = {1, 1, 0, 0, 0, 0, 0, 16, 0, 0x20, 0, 0};

// The container of a packaged app: its SID is S-1-15-2 and seven numbers made of the SHA-256 of its family's name.
u8 g_containerSid[8 + 4 * 8];
wstr g_package, g_family, g_appId;  // empty for a program that is no app

static void sha256(const u8* p, size_t n, u32 h[8]) {
    static const u32 k[64] = {
        0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5, 0xd807aa98, 0x12835b01, 0x243185be,
        0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174, 0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa,
        0x5cb0a9dc, 0x76f988da, 0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967, 0x27b70a85,
        0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85, 0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3,
        0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070, 0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f,
        0x682e6ff3, 0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2};
    static const u32 first[8] = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
    memcpy(h, first, 32);
    std::vector<u8> m(p, p + n);
    m.push_back(0x80);
    while (m.size() % 64 != 56) m.push_back(0);
    for (int i = 7; i >= 0; i--) m.push_back(static_cast<u64>(n) * 8 >> 8 * i);
    auto r = [](u32 x, int c) { return x >> c | x << (32 - c); };
    for (size_t at = 0; at < m.size(); at += 64) {
        u32 w[64], v[8];
        for (int i = 0; i < 16; i++) w[i] = m[at + 4 * i] << 24 | m[at + 4 * i + 1] << 16 | m[at + 4 * i + 2] << 8 | m[at + 4 * i + 3];
        for (int i = 16; i < 64; i++)
            w[i] = w[i - 16] + w[i - 7] + (r(w[i - 15], 7) ^ r(w[i - 15], 18) ^ w[i - 15] >> 3) + (r(w[i - 2], 17) ^ r(w[i - 2], 19) ^ w[i - 2] >> 10);
        memcpy(v, h, 32);
        for (int i = 0; i < 64; i++) {
            u32 a = v[7] + (r(v[4], 6) ^ r(v[4], 11) ^ r(v[4], 25)) + ((v[4] & v[5]) ^ (~v[4] & v[6])) + k[i] + w[i];
            u32 b = (r(v[0], 2) ^ r(v[0], 13) ^ r(v[0], 22)) + ((v[0] & v[1]) ^ (v[0] & v[2]) ^ (v[1] & v[2]));
            memmove(v + 1, v, 28);
            v[4] += a;
            v[0] = a + b;
        }
        for (int i = 0; i < 8; i++) h[i] += v[i];
    }
}

// full: Name_1.2.3.4_arm__publisher
void setPackage(const wstr& full, const wstr& appId, const wstr& entry) {
    g_package = full;
    g_appId = appId;
    g_family = full.substr(0, full.find(u'_')) + u"_" + full.substr(full.rfind(u'_') + 1);
    wstr low = lower(g_family);
    u32 h[8];
    sha256(reinterpret_cast<const u8*>(low.data()), low.size() * 2, h);
    static const u8 head[8] = {1, 8, 0, 0, 0, 0, 0, 15};
    memcpy(g_containerSid, head, 8);
    // What the deployment of a package writes for its application's class; its factory reads the entry point from there.
    std::string key = "\\Registry\\Machine\\SOFTWARE\\Microsoft\\WindowsRuntime\\ActivatableClassId\\" + narrow(appId);
    registrySetDword(key.c_str(), "ActivationType", 1);
    registrySetString(key.c_str(), "Server", (narrow(appId) + ".AppXvindu.mca").c_str());
    registrySetDword((key + "\\CustomAttributes").c_str(), "AppObject.Aliased", 1);  // its factory is the app model's, not its own
    registrySetString((key + "\\CustomAttributes").c_str(), "AppObject.EntryPoint", narrow(entry).c_str());
    key = "\\Registry\\Machine\\SOFTWARE\\Microsoft\\WindowsRuntime\\Server\\" + narrow(appId) + ".AppXvindu.mca";
    registrySetString(key.c_str(), "ExePath", "C:\\app.exe");
    registrySetDword(key.c_str(), "ServerType", 0);
    registrySetDword(key.c_str(), "IdentityType", 0);
    u32 two = 2;
    memcpy(g_containerSid + 8, &two, 4);
    for (int i = 0; i < 7; i++) {
        u32 v = __builtin_bswap32(h[i]);
        memcpy(g_containerSid + 12 + 4 * i, &v, 4);
    }
}

SYS(NtOpenProcessToken) {
    Lock l;
    *G<u32>(a[2]) = addHandle(new Simple(OT::Token));
    return ST_OK;
}
SYS(NtOpenProcessTokenEx) {
    Lock l;
    *G<u32>(a[3]) = addHandle(new Simple(OT::Token));
    return ST_OK;
}
static u32 threadToken(u32 thread, gva handle) {
    Lock l;
    Thread* t = as<Thread>(thread, OT::Thread);
    if (!t) return ST_INVALID_HANDLE;
    if (!t->impersonates) return ST_NO_TOKEN;
    *G<u32>(handle) = addHandle(new Simple(OT::Token, true));
    return ST_OK;
}
static bool impersonation(u32 h) {
    Lock l;
    Simple* s = h == 0xFFFFFFFB ? nullptr : as<Simple>(h, OT::Token);
    return h == 0xFFFFFFFB || (s && s->ofThread);
}
SYS(NtImpersonateAnonymousToken) {
    a.t->impersonates = true;
    return ST_OK;
}
SYS(NtOpenThreadToken) { return threadToken(a[0], a[3]); }
SYS(NtOpenThreadTokenEx) { return threadToken(a[0], a[4]); }
SYS(NtDuplicateToken) {  // token, access, attributes, effective only, type, *new
    Lock l;
    *G<u32>(a[5]) = addHandle(new Simple(OT::Token, a[4] == 2));
    return ST_OK;
}
SYS(NtAdjustPrivilegesToken) { return ST_OK; }
// Everything here is one user's, and whatever is asked for is granted: the one who keeps the app in its place is Android.
static u32 granted(gva descriptor, u32 wanted, gva mapping) {
    const u32 *m = mapping ? G<u32>(mapping) : nullptr;  // read, write, execute, all
    u32 all = m ? m[3] : 0x1F01FF;
    if (wanted & 0x02000000) {  // MAXIMUM_ALLOWED: also whatever the descriptor allows anybody, for its bits may be known to its owner only
        const u8* d = G<u8>(descriptor);
        u32 at = G<u32>(descriptor)[4];
        if (*reinterpret_cast<const u16*>(d + 2) & 4 && at) {
            const u8* acl = *reinterpret_cast<const u16*>(d + 2) & 0x8000 ? d + at : G<u8>(at);
            u32 n = *reinterpret_cast<const u16*>(acl + 4), size = *reinterpret_cast<const u16*>(acl + 2);
            for (u32 o = 8, i = 0; i < n && o + 8 <= size; i++) {
                if (acl[o] == 0 || acl[o] == 5) all |= *reinterpret_cast<const u32*>(acl + o + 4) & 0x1FFFFF;
                o += std::max<u32>(4, *reinterpret_cast<const u16*>(acl + o + 2));
            }
        }
    }
    if (wanted & 0x12000000) wanted = (wanted & ~0x12000000u) | all;
    if (m)
        for (int i = 0; i < 3; i++)
            if (wanted & 0x80000000u >> i) wanted = (wanted & ~(0x80000000u >> i)) | m[i];
    return wanted;
}
// CheckTokenMembership's way to ask "am I one of these?": a descriptor that lets the group in, and access 1. That one is answered in earnest.
static bool member(gva descriptor) {
    const u8* d = G<u8>(descriptor);
    u32 at = G<u32>(descriptor)[4];
    if (!at) return true;
    const u8* sid = (*reinterpret_cast<const u16*>(d + 2) & 0x8000 ? d + at : G<u8>(at)) + 16;
    u32 n = 8 + 4 * sid[1];
    static const u8 all[][16] = {{1, 1, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0}, {1, 1, 0, 0, 0, 0, 0, 5, 11, 0, 0, 0},  // everyone, whoever has signed in
                                 {1, 1, 0, 0, 0, 0, 0, 5, 4, 0, 0, 0}, {1, 2, 0, 0, 0, 0, 0, 5, 32, 0, 0, 0, 0x21, 2, 0, 0},  // interactive, users
                                 {1, 2, 0, 0, 0, 0, 0, 15, 2, 0, 0, 0, 1, 0, 0, 0}};  // the packages
    for (auto& s : all)
        if (n == 8u + 4 * s[1] && !memcmp(s, sid, n)) return s[7] != 15 || !g_package.empty();
    return (n == sizeof SID_USER && !memcmp(SID_USER, sid, n)) || (!g_package.empty() && n == sizeof g_containerSid && !memcmp(g_containerSid, sid, n));
}
SYS(NtAccessCheck) {  // descriptor, token, wanted, mapping, *privileges, *their size, *granted, *status
    if (a[4] && a[5] && *G<u32>(a[5]) >= 8) G<u32>(a[4])[0] = G<u32>(a[4])[1] = 0;
    if (a[2] == 1 && a[3] && G<u32>(a[3])[3] == 0x1F0001 && !member(a[0])) {
        if (a[6]) *G<u32>(a[6]) = 0;
        if (a[7]) *G<u32>(a[7]) = ST_ACCESS_DENIED;
        return ST_OK;
    }
    if (a[6]) *G<u32>(a[6]) = granted(a[0], a[2], a[3]);
    if (a[7]) *G<u32>(a[7]) = ST_OK;
    return ST_OK;
}
SYS(NtAccessCheckByType) {  // descriptor, self, token, wanted, types, their count, mapping, *privileges, *their size, *granted, *status
    if (a[7] && a[8] && *G<u32>(a[8]) >= 8) G<u32>(a[7])[0] = G<u32>(a[7])[1] = 0;
    if (a[9]) *G<u32>(a[9]) = granted(a[0], a[3], a[6]);
    if (a[10]) *G<u32>(a[10]) = ST_OK;
    return ST_OK;
}
SYS(NtIsUILanguageComitted) { return ST_OK; }
SYS(NtMapCMFModule) { return ST_NOT_FOUND; }  // the cache of all the message tables: there is none, each module has its own
SYS(NtSetUuidSeed) { return ST_OK; }
SYS(NtAreMappedFilesTheSame) {
    Region *x = vmFind(a[0]), *y = vmFind(a[1]);
    return x && y && x->type == MEM_IMAGE_ && y->type == MEM_IMAGE_ && x->file == y->file ? static_cast<u32>(ST_OK) : 0xC00000D4;
}
// What a token says of the package it is for: 1 WIN://SYSAPPID {full name, application, family}, 2 WIN://PKG.
static u32 giveClaims(const std::vector<int>& found, gva out, u32 room, gva needed) {
    struct Claim { UStr name; u16 type, zero; u32 flags, count; gva values; };
    const wstr ids[3] = {g_package, g_appId, g_family};
    u32 need = 12 + found.size() * sizeof(Claim) + 64;
    need = (need + 7) & ~7u;
    for (int f : found) need += f == 1 ? 24 + 2 * (ids[0].size() + ids[1].size() + ids[2].size() + 3 + 20) : 8 + 40;
    if (needed) *G<u32>(needed) = need;
    if (room < need) return ST_BUFFER_TOO_SMALL;
    memset(G<void>(out), 0, need);
    u32* head = G<u32>(out);
    head[0] = 1;
    head[1] = found.size();
    head[2] = out + 12;
    Claim* c = G<Claim>(out + 12);
    gva at = (out + 12 + found.size() * sizeof(Claim) + 7) & ~7u;
    auto str = [&](UStr* u, const wstr& v) {
        *u = UStr{static_cast<u16>(v.size() * 2), static_cast<u16>(v.size() * 2 + 2), at};
        memcpy(G<void>(at), v.c_str(), v.size() * 2 + 2);
        at = (at + v.size() * 2 + 2 + 1) & ~1u;
    };
    for (int f : found) {
        at = (at + 7) & ~7u;
        c->values = at;
        if (f == 1) {
            c->type = 3;  // texts
            c->count = 3;
            UStr* u = G<UStr>(at);
            at += 24;
            for (int i = 0; i < 3; i++) str(u + i, ids[i]);
            str(&c->name, u"WIN://SYSAPPID");
        } else {
            c->type = 2;  // numbers: what it is, 1 = a packaged application, and above that where it is from, 3 = sideloaded
            c->count = 1;
            *G<u64>(at) = 3ull << 16 | 1;
            at += 8;
            str(&c->name, u"WIN://PKG");
        }
        c++;
    }
    return ST_OK;
}
SYS(NtQueryInformationToken) {  // token, class, buffer, length, *returned
    u32* o = G<u32>(a[2]);
    u32 room = a[3];
    auto need = [&](u32 n) {
        if (a[4]) *G<u32>(a[4]) = n;
        return room >= n;
    };
    auto sid = [&](const u8* s, u32 n) {
        if (!need(8 + n)) return static_cast<u32>(ST_BUFFER_TOO_SMALL);
        o[0] = a[2] + 8;
        o[1] = 0;
        memcpy(o + 2, s, n);
        return static_cast<u32>(ST_OK);
    };
    switch (a[1]) {
    case 1: return sid(SID_USER, sizeof SID_USER);
    case 4: case 5:
        if (!need(4 + sizeof SID_USER)) return ST_BUFFER_TOO_SMALL;
        o[0] = a[2] + 4;
        memcpy(o + 1, SID_USER, sizeof SID_USER);
        return ST_OK;
    case 2:
        if (!need(4 + 8 + sizeof SID_USER)) return ST_BUFFER_TOO_SMALL;
        o[0] = 1;
        o[1] = a[2] + 12;
        o[2] = 7;
        memcpy(o + 3, SID_USER, sizeof SID_USER);
        return ST_OK;
    case 6: {  // DefaultDacl: everything to everyone
        static const u8 acl[] = {2, 0, 28, 0, 1, 0, 0, 0, 0, 0, 20, 0, 0, 0, 0, 0x10, 1, 1, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0};
        if (!need(4 + sizeof acl)) return ST_BUFFER_TOO_SMALL;
        o[0] = a[2] + 4;
        memcpy(o + 1, acl, sizeof acl);
        return ST_OK;
    }
    case 25: {
        u32 st = sid(SID_MEDIUM, sizeof SID_MEDIUM);
        if (!st) o[1] = 0x60;
        return st;
    }
    case 8:  // Type: primary or a thread's
        if (!need(4)) return ST_BUFFER_TOO_SMALL;
        o[0] = impersonation(a[0]) ? 2 : 1;
        return ST_OK;
    case 10:  // Statistics
        if (!need(56)) return ST_BUFFER_TOO_SMALL;
        memset(o, 0, 56);
        o[0] = 0x1234;
        o[2] = 0x3E7;
        o[6] = 1;
        return ST_OK;
    case 12: case 15: case 20: case 21: case 23: case 24: case 26: case 40: case 42: case 46:
        if (!need(4)) return ST_BUFFER_TOO_SMALL;
        o[0] = 0;
        return ST_OK;
    case 18:
        if (!need(4)) return ST_BUFFER_TOO_SMALL;
        o[0] = 1;
        return ST_OK;
    case 30:  // Capabilities
        if (!need(4)) return ST_BUFFER_TOO_SMALL;
        o[0] = 0;
        return ST_OK;
    case 41:  // ProcessTrustLevel: none
        if (!need(4)) return ST_BUFFER_TOO_SMALL;
        o[0] = 0;
        return ST_OK;
    case 39:  // SecurityAttributes, all of them
        return giveClaims(g_package.empty() ? std::vector<int>{} : std::vector<int>{1, 2}, a[2], room, a[4]);
    case 44:  // BnoIsolation: names of objects are not kept apart
        if (!need(8)) return ST_BUFFER_TOO_SMALL;
        o[0] = o[1] = 0;
        return ST_OK;
    case 29: case 32:  // IsAppContainer, AppContainerNumber
        if (!need(4)) return ST_BUFFER_TOO_SMALL;
        o[0] = !g_package.empty();
        return ST_OK;
    case 31:  // AppContainerSid
        if (!need(g_package.empty() ? 4 : 4 + sizeof g_containerSid)) return ST_BUFFER_TOO_SMALL;
        o[0] = g_package.empty() ? 0 : a[2] + 4;
        if (o[0]) memcpy(o + 1, g_containerSid, sizeof g_containerSid);
        return ST_OK;
    }
    logf("vindu: NtQueryInformationToken class %u", a[1]);
    return ST_INVALID_INFO_CLASS;
}
SYS(NtQuerySecurityAttributesToken) {  // token, names, how many, buffer, length, *returned
    std::vector<int> found;
    for (u32 i = 0; i < a[2]; i++) {
        wstr n = text(G<UStr>(a[1]) + i);
        if (n == u"WIN://SYSAPPID") found.push_back(1);
        else if (n == u"WIN://PKG") found.push_back(2);
        else if (g_trace) logf("  claim %s (absent)", narrow(n).c_str());
    }
    if (g_package.empty() || found.empty()) return ST_NOT_FOUND;
    return giveClaims(found, a[3], a[4], a[5]);
}
SYS(NtSetInformationToken) { return ST_OK; }
SYS(NtQuerySecurityObject) {  // object, what, buffer, length, *needed: owned by the user, open to all
    u32 need = 20 + sizeof SID_USER + 8;
    if (a[4]) *G<u32>(a[4]) = need;
    if (a[3] < need) return ST_BUFFER_TOO_SMALL;
    u8* o = G<u8>(a[2]);
    memset(o, 0, need);
    u32* d = reinterpret_cast<u32*>(o);
    d[0] = 1 | 0x8004u << 16;  // self-relative, with a DACL
    d[1] = d[2] = 20;
    memcpy(o + 20, SID_USER, sizeof SID_USER);
    d[4] = 0;
    return ST_OK;
}
SYS(NtSetSecurityObject) { return ST_OK; }

// ---- what an app can go without: tracing, state notifications, compatibility ----

SYS(NtTraceEvent) { return ST_OK; }
SYS(NtQueryDebugFilterState) { return g_snaps; }
SYS(NtTraceControl) {  // code, in, its size, out, its size, *returned
    if (a[0] == 0x1B) return ST_OK;  // the event that says a trace session wants something: none ever does
    if (a[0] == 0xF && a[4] >= 0x28) {  // a provider registers itself: it gets a handle, and no session listens to it
        memmove(G<void>(a[3]), G<void>(a[1]), std::min(a[2], a[4]));
        Lock l;
        G<u32>(a[3])[6] = addHandle(new Simple(OT::Other));
        if (a[5]) *G<u32>(a[5]) = a[4];
        return ST_OK;
    }
    if (a[0] == 0x1E) {  // the traits of a provider (its name and group); AppXDeploymentClient does not start when this is refused
        if (a[3] && a[4]) memset(G<void>(a[3]), 0, a[4]);
        if (a[5]) *G<u32>(a[5]) = a[4];
        return ST_OK;
    }
    if (g_trace) logf("  trace control %x, %u bytes in, %u out", a[0], a[2], a[4]);
    return ST_NOT_SUPPORTED;
}
SYS(NtApphelpCacheControl) { return ST_NOT_FOUND; }
SYS(NtQueryLicenseValue) {  // name, *type, data, room, *size. The edition is a matter of licence, and with it what an app takes the machine for
    static const struct { const char* name; u32 value; } known[] = {
        {"Kernel-OneCore-DeviceFamilyID", 4},  // DEVICEFAMILYINFOENUM_MOBILE; without it ntdll says 3, a desktop
        {"Kernel-ProductInfo", 0x68},          // PRODUCT_MOBILE_CORE
        {"Kernel-ProductInfoLegacyMapping", 0x68},
        {"AppXDeploymentServer-License-AllowAllTrustedApps", 1},
    };
    std::string n = narrow(G<UStr>(a[0]));
    for (auto& k : known) {
        if (n != k.name) continue;
        if (a[1]) *G<u32>(a[1]) = 4;
        if (a[4]) *G<u32>(a[4]) = 4;
        if (a[3] < 4) return ST_BUFFER_TOO_SMALL;
        *G<u32>(a[2]) = k.value;
        return ST_OK;
    }
    // The rest stands in the image itself, as the phone's kernel reads it: what this edition has (the decoders of AAC and H.264 for one).
    // A header of 20 bytes, whose second word is the size of the entries; an entry: its size, the name's, the type, the data's size, 8 bytes, the name, the data.
    static std::vector<u8> policy;
    Lock l;
    if (policy.empty() && !registryGet(u"\\Registry\\Machine\\SYSTEM\\CurrentControlSet\\Control\\ProductOptions", u"ProductPolicy", &policy)) policy.resize(20);
    for (size_t o = 20; o + 16 <= policy.size();) {
        u16 e[4];
        memcpy(e, &policy[o], 8);
        if (e[0] < 16u + e[1] + e[3] || o + e[0] > policy.size()) break;
        const u8* name = &policy[o + 16];
        if (e[1] == n.size() * 2 && !memcmp(name, G<u8>(G<UStr>(a[0])->buf), e[1])) {
            if (a[1]) *G<u32>(a[1]) = e[2];
            if (a[4]) *G<u32>(a[4]) = e[3];
            if (a[3] < e[3]) return ST_BUFFER_TOO_SMALL;
            memcpy(G<void>(a[2]), name + e[1], e[3]);
            return ST_OK;
        }
        o += e[0];
    }
    if (g_trace) logf("  licence value %s (absent)", n.c_str());
    return ST_NAME_NOT_FOUND;
}
SYS(NtPowerInformation) {  // level, in, its size, out, its size
    if ((a[0] == 43 || a[0] == 72) && a[3] && a[4] >= 4) {  // PowerRequestCreate: the owner may ask by it for the screen to stay on
        Lock l;
        *G<u32>(a[3]) = addHandle(new Simple(OT::Other));
        return ST_OK;
    }
    if (a[0] == 44 && a[1] && a[2] >= 9) {  // PowerRequestAction: the request, for what (0 the screen), on or off
        if (G<u32>(a[1])[1] == 0) linkTell(6, G<u8>(a[1])[8] != 0, 0);
        return ST_OK;
    }
    if (g_trace || g_snaps) logf("vindu: NtPowerInformation level %u, %u bytes in, %u out", a[0], a[2], a[4]);
    return ST_NOT_SUPPORTED;
}
SYS(NtSetThreadExecutionState) {
    if (a[1]) *G<u32>(a[1]) = 0x80000000;
    return ST_OK;
}
SYS(NtRaiseHardError) {
    logf("vindu: hard error %08x with %u parameters", a[0], a[1]);
    for (u32 i = 0; i < a[1] && i < 4; i++) {
        u32 v = G<u32>(a[3])[i];
        if (a[2] >> i & 1) logf("  %s", narrow(G<UStr>(v)).c_str());
        else logf("  %08x", v);
    }
    guestStack(a.t->regs->ctx.r[11], a.t->regs->ctx.lr);
    if (a[5]) *G<u32>(a[5]) = 0;
    return ST_OK;
}
static std::vector<std::pair<wstr, int>> g_atoms;  // the first is 0xC000
SYS(NtAddAtomEx) {  // name, its length in bytes, *atom, flags
    wstr n(G<char16_t>(a[0]), a[1] / 2);
    while (!n.empty() && !n.back()) n.pop_back();
    Lock l;
    size_t i = 0;
    while (i < g_atoms.size() && lower(g_atoms[i].first) != lower(n)) i++;
    if (i == g_atoms.size()) g_atoms.push_back({n, 0});
    g_atoms[i].second++;
    if (a[2]) *G<u16>(a[2]) = 0xC000 + i;
    return ST_OK;
}
SYS(NtFindAtom) {
    wstr n(G<char16_t>(a[0]), a[1] / 2);
    Lock l;
    for (size_t i = 0; i < g_atoms.size(); i++)
        if (g_atoms[i].second && lower(g_atoms[i].first) == lower(n)) {
            if (a[2]) *G<u16>(a[2]) = 0xC000 + i;
            return ST_OK;
        }
    return ST_NAME_NOT_FOUND;
}
SYS(NtDeleteAtom) { return ST_OK; }
SYS(NtQueryInformationAtom) {  // atom, class, buffer, length, *needed
    Lock l;
    u32 i = (a[0] & 0xFFFF) - 0xC000;
    if (i >= g_atoms.size() || a[1]) return ST_INVALID_HANDLE;
    const wstr& n = g_atoms[i].first;
    u32 need = 6 + n.size() * 2 + 2;
    if (a[4]) *G<u32>(a[4]) = need;
    if (a[3] < need) return ST_BUFFER_TOO_SMALL;
    u16* o = G<u16>(a[2]);
    o[0] = g_atoms[i].second;
    o[1] = 0;
    o[2] = n.size() * 2;
    memcpy(o + 3, n.c_str(), n.size() * 2 + 2);
    return ST_OK;
}

SYS(NtAllocateLocallyUniqueId) {
    static u32 n = 0x10000;
    G<u32>(a[0])[0] = __sync_add_and_fetch(&n, 1);
    G<u32>(a[0])[1] = 0;
    return ST_OK;
}
