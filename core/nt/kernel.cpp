// Objects, handles, waits, timers, completion ports and worker factories.
//
// One lock guards them all; a waiter sleeps on its own condition variable and is listed in the objects it waits for,
// so that a change wakes only those it concerns.
#include <errno.h>
#include <setjmp.h>
#include <stdarg.h>
#include <stdio.h>
#include <time.h>
#include <unistd.h>

#include <algorithm>

#include "nt.h"

pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static __thread Thread* t_self;
static __thread bool t_locked;
int g_trace;
bool g_snaps, g_loaderSnaps, g_debugged;

void setSelf(Thread* t) { t_self = t; }
Thread* self() { return t_self; }

Lock::Lock() {
    pthread_mutex_lock(&g_lock);
    t_locked = true;
}
Lock::~Lock() {
    t_locked = false;
    pthread_mutex_unlock(&g_lock);
}
void dropLockAfterFault() {
    if (t_locked) {
        t_locked = false;
        pthread_mutex_unlock(&g_lock);
    }
}

// ---- log and text ----

void logf(const char* fmt, ...) {
    char b[1200];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(b, sizeof b - 1, fmt, ap);
    va_end(ap);
    if (n > static_cast<int>(sizeof b) - 2) n = sizeof b - 2;
    b[n++] = '\n';
    ssize_t r = write(2, b, n);
    (void)r;
}

std::string narrow(const wstr& s) {
    std::string o;
    for (size_t i = 0; i < s.size(); i++) {
        u32 c = s[i];
        if (c >= 0xD800 && c < 0xDC00 && i + 1 < s.size()) c = 0x10000 + ((c - 0xD800) << 10) + (s[++i] - 0xDC00);
        if (c < 0x80) o += static_cast<char>(c);
        else if (c < 0x800) o += static_cast<char>(0xC0 | c >> 6), o += static_cast<char>(0x80 | (c & 63));
        else if (c < 0x10000)
            o += static_cast<char>(0xE0 | c >> 12), o += static_cast<char>(0x80 | (c >> 6 & 63)), o += static_cast<char>(0x80 | (c & 63));
        else
            o += static_cast<char>(0xF0 | c >> 18), o += static_cast<char>(0x80 | (c >> 12 & 63)),
                o += static_cast<char>(0x80 | (c >> 6 & 63)), o += static_cast<char>(0x80 | (c & 63));
    }
    return o;
}
std::string narrow(const UStr* s) { return narrow(text(s)); }
wstr wide(const char* s) {
    wstr o;
    for (const u8* p = reinterpret_cast<const u8*>(s); *p;) {
        u32 c = *p++;
        int more = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : c >= 0xC0 ? 1 : 0;
        if (more) c &= 0x3F >> more;
        while (more-- && *p) c = c << 6 | (*p++ & 63);
        if (c >= 0x10000) o += static_cast<char16_t>(0xD7C0 + (c >> 10)), o += static_cast<char16_t>(0xDC00 | (c & 0x3FF));
        else o += static_cast<char16_t>(c);
    }
    return o;
}
wstr lower(wstr s) {
    for (auto& c : s) {
        if (c >= 'A' && c <= 'Z') c += 32;
        else if ((c >= 0x410 && c < 0x430) || (c >= 0xC0 && c < 0xDF && c != 0xD7)) c += 32;
        else if (c >= 0x400 && c < 0x410) c += 80;
    }
    return s;
}

// ---- time ----

u64 now100ns() {
    timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec * 10000000ull + t.tv_nsec / 100;
}
u64 systemTime() {
    timespec t;
    clock_gettime(CLOCK_REALTIME, &t);
    return (t.tv_sec + 11644473600ull) * 10000000ull + t.tv_nsec / 100;
}

// ---- handles ----

static std::vector<Obj*> g_handles(1);
static std::vector<u32> g_free;
static std::map<wstr, Obj*> g_names;

void ref(Obj* o) { o->refs++; }
void unref(Obj* o) {
    if (--o->refs) return;
    if (!o->name.empty()) {
        auto it = g_names.find(o->name);
        if (it != g_names.end() && it->second == o) g_names.erase(it);
    }
    if (o->type != OT::Thread) delete o;  // a thread's last words are read after its end; it is small
}
u32 addHandle(Obj* o) {
    u32 i;
    if (!g_free.empty()) {
        i = g_free.back();
        g_free.pop_back();
        g_handles[i] = o;
    } else {
        i = g_handles.size();
        g_handles.push_back(o);
    }
    return i * 4;
}
Obj* byHandle(u32 h) {
    if (h == 0xFFFFFFFE) return self();
    u32 i = h >> 2;
    return !(h & 3) && i < g_handles.size() ? g_handles[i] : nullptr;
}
bool closeHandle(u32 h) {
    Obj* o = (h & 0x80000000) ? nullptr : byHandle(h);
    if (!o) return false;
    g_handles[h >> 2] = nullptr;
    g_free.push_back(h >> 2);
    unref(o);
    return true;
}
Obj* findNamed(const wstr& n) {
    auto it = g_names.find(n);
    return it == g_names.end() ? nullptr : it->second;
}
void setNamed(const wstr& n, Obj* o) {
    o->name = n;
    g_names[n] = o;
}

// ---- waits ----

static void firePacket(Packet* p) {
    Obj* o = p->target;
    auto& v = o->packets;
    v.erase(std::remove(v.begin(), v.end(), p), v.end());
    p->target = nullptr;
    if (p->call) p->call(p->with);
    else post(p->port, p->what);
    unref(o);
    unref(p);
}

void signalObj(Obj* o) {
    while (!o->packets.empty() && o->ready(nullptr)) {
        o->take(nullptr);
        firePacket(o->packets.front());
    }
    for (Thread* t : o->waiters) pthread_cond_signal(&t->cv);
}

bool associate(Packet* p, IoPort* port, Obj* target, const Completion& c) {
    p->port = port;
    p->what = c;
    p->target = target;
    ref(target);
    ref(p);
    target->packets.push_back(p);
    if (target->ready(nullptr)) {
        target->take(nullptr);
        firePacket(p);
        return true;
    }
    return false;
}
bool cancelPacket(Packet* p) {
    Obj* o = p->target;
    if (!o) return false;
    auto& v = o->packets;
    v.erase(std::remove(v.begin(), v.end(), p), v.end());
    p->target = nullptr;
    unref(o);
    unref(p);
    return true;
}

bool condWait(Thread* t, u64 deadline) {  // false: the deadline has come
    if (deadline == ~0ull) {
        pthread_cond_wait(&t->cv, &g_lock);
        return true;
    }
    timespec ts;
    ts.tv_sec = deadline / 10000000;
    ts.tv_nsec = deadline % 10000000 * 100;
    return pthread_cond_timedwait(&t->cv, &g_lock, &ts) != ETIMEDOUT;
}

u64 deadlineOf(const i64* timeout) {
    if (!timeout || *timeout == INT64_MIN) return ~0ull;
    i64 v = *timeout;
    if (v <= 0) return now100ns() + static_cast<u64>(-v);
    i64 left = v - static_cast<i64>(systemTime());
    return now100ns() + (left > 0 ? left : 0);
}

u32 waitFor(Thread* t, Obj** objs, u32 n, bool all, bool alertable, const i64* timeout) {
    u64 deadline = deadlineOf(timeout);
    for (u32 i = 0; i < n; i++) {
        ref(objs[i]);
        objs[i]->waiters.push_back(t);
    }
    u32 result;
    for (bool late = false;;) {
        u32 readyCount = 0, first = n;
        for (u32 i = 0; i < n; i++)
            if (objs[i]->ready(t)) {
                if (first == n) first = i;
                readyCount++;
                if (!all) break;
            }
        if (n && (all ? readyCount == n : first < n)) {
            result = all ? 0 : first;
            for (u32 i = all ? 0 : first; i < (all ? n : first + 1); i++) {
                objs[i]->take(t);
                if (objs[i]->type == OT::Mutant) {
                    Mutant* m = static_cast<Mutant*>(objs[i]);
                    if (m->count == 1) t->owned.push_back(m);
                    if (m->abandoned) m->abandoned = false, result += ST_ABANDONED;
                }
            }
            break;
        }
        if (alertable && !t->apcs.empty()) {
            result = ST_USER_APC;
            break;
        }
        if (alertable && t->alerted) {
            t->alerted = false;
            result = ST_ALERTED;
            break;
        }
        if (late || (deadline != ~0ull && now100ns() >= deadline)) {
            result = ST_TIMEOUT;
            break;
        }
        late = !condWait(t, deadline);
    }
    for (u32 i = 0; i < n; i++) {
        auto& w = objs[i]->waiters;
        auto it = std::find(w.begin(), w.end(), t);
        if (it != w.end()) w.erase(it);
        unref(objs[i]);
    }
    return result;
}

void queueApc(Thread* t, const Apc& a) {
    t->apcs.push_back(a);
    pthread_cond_signal(&t->cv);
}

// The frame that ntdll!KiUserApcDispatcher wants: the routine and its three arguments, then the CONTEXT to go on with.
bool deliverApcs(Thread* t, u32 status) {
    static gva dispatcher;
    if (t->apcs.empty()) return false;
    if (!dispatcher) dispatcher = exportOf(g_ntdll, "KiUserApcDispatcher");
    Apc a = t->apcs.front();
    t->apcs.erase(t->apcs.begin());
    Context& c = t->regs->ctx;
    c.r[0] = status;
    c.flags = 0x20000F;  // CONTEXT_ARM | CONTROL | INTEGER | FLOATING_POINT
    gva sp = (c.sp - sizeof(Context) - 16) & ~7u;
    memcpy(G<void>(sp + 16), &c, sizeof c);
    u32* f = G<u32>(sp);
    f[0] = a.routine;
    f[1] = a.a;
    f[2] = a.b;
    f[3] = a.c;
    c.sp = sp;
    c.pc = dispatcher;
    c.cpsr = 0x20 | 0x10;
    return true;
}

// ---- completion ports, worker factories ----

void feedFactory(Factory* f) {
    if (f->shutdown || !f->port) return;
    int wanted = static_cast<int>(f->port->queue.size()) + f->pending;
    if (wanted > f->waiting && f->total < static_cast<int>(f->max)) {
        f->total++;
        f->pending = 0;
        ref(f);
        if (!createThread(f->start, f->param, f->stackReserve, false, f)) {
            f->total--;
            unref(f);
        }
    }
}

void post(IoPort* p, const Completion& c) {
    p->queue.push_back(c);
    signalObj(p);
    if (p->factory) feedFactory(p->factory);
}

// ---- timers ----

static std::multimap<u64, Timer*> g_timers;
static pthread_cond_t g_timerCv;

static void* timerThread(void*) {
    pthread_mutex_lock(&g_lock);
    for (;;) {
        if (g_timers.empty()) {
            pthread_cond_wait(&g_timerCv, &g_lock);
            continue;
        }
        auto it = g_timers.begin();
        u64 now = now100ns();
        if (it->first > now) {
            timespec ts;
            ts.tv_sec = it->first / 10000000;
            ts.tv_nsec = it->first % 10000000 * 100;
            pthread_cond_timedwait(&g_timerCv, &g_lock, &ts);
            continue;
        }
        Timer* t = it->second;
        g_timers.erase(it);
        t->armed = false;
        t->set = true;
        if (t->period) {
            t->due = std::max(t->due + t->period, now);
            t->armed = true;
            g_timers.emplace(t->due, t);
        }
        if (t->apcThread) {
            Apc a = t->apc;
            u64 st = systemTime();
            a.b = static_cast<u32>(st);
            a.c = st >> 32;
            queueApc(t->apcThread, a);
        }
        signalObj(t);
    }
    return nullptr;
}

bool cancelTimer(Timer* t) {
    if (!t->armed) return false;
    for (auto it = g_timers.lower_bound(t->due); it != g_timers.end() && it->first == t->due; ++it)
        if (it->second == t) {
            g_timers.erase(it);
            break;
        }
    t->armed = false;
    unref(t);
    return true;
}
void startTimer(Timer* t, const i64* due, u64 period) {
    cancelTimer(t);
    t->set = false;
    t->due = deadlineOf(due);
    t->period = period;
    t->armed = true;
    ref(t);
    g_timers.emplace(t->due, t);
    pthread_cond_signal(&g_timerCv);
}

void kernelInit() {
    pthread_condattr_t a;
    pthread_condattr_init(&a);
    pthread_condattr_setclock(&a, CLOCK_MONOTONIC);
    pthread_cond_init(&g_timerCv, &a);
    pthread_t t;
    pthread_create(&t, nullptr, timerThread, nullptr);
    pthread_detach(t);
}
