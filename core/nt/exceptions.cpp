// The processor's faults as Windows' exceptions: a Linux signal in guest code becomes a call of
// ntdll!KiUserExceptionDispatcher with the CONTEXT and the EXCEPTION_RECORD on the guest's stack.
#include <unistd.h>
#include <errno.h>
#include <setjmp.h>
#include <signal.h>
#include <stdio.h>
#include <sys/mman.h>
#include <ucontext.h>
#include <unistd.h>

#include "nt.h"

void dropLockAfterFault();
void guestStack(u32 fp, u32 lr);

static void fromSignal(const ucontext_t* uc, Context* c) {
    const mcontext_t& m = uc->uc_mcontext;
    memset(c, 0, sizeof *c);
    c->flags = 0x20000F;
    const unsigned long* r = &m.arm_r0;
    for (int i = 0; i < 13; i++) c->r[i] = i == 11 ? m.arm_fp : i == 12 ? m.arm_ip : r[i];
    c->sp = m.arm_sp;
    c->lr = m.arm_lr;
    c->pc = m.arm_pc;
    c->cpsr = m.arm_cpsr;
    const u32* v = reinterpret_cast<const u32*>(uc->uc_regspace);
    for (int i = 0; i < 100 && v[0]; i += 1) {
        if (v[0] == 0x56465001) {  // VFP_MAGIC: the size, then d0..d31 and FPSCR
            memcpy(c->d, v + 2, 256);
            c->fpscr = v[2 + 64];
            break;
        }
        if (v[1] < 8 || v[1] > 512) break;
        v += v[1] / 4;
    }
}

static gva pushException(Context* c, const ExceptionRecord& r) {
    gva sp = (c->sp - sizeof(Context) - sizeof(ExceptionRecord)) & ~7u;
    memcpy(G<void>(sp), c, sizeof *c);
    memcpy(G<void>(sp + sizeof *c), &r, sizeof r);
    return sp;
}

static gva dispatcher() {
    static gva d;
    if (!d) d = exportOf(g_ntdll, "KiUserExceptionDispatcher");
    return d;
}

void raiseGuest(Thread* t, const ExceptionRecord& r) {
    Context& c = t->regs->ctx;
    c.flags = 0x20000F;
    c.sp = pushException(&c, r);
    c.pc = dispatcher();
    c.cpsr = 0x30;
}

// What an argument points to (--at-peek): its first words, and a text there or one or two pointers further.
static bool readable(gva a, u32 n) {
    static int p[2];
    if (!p[1] && pipe(p)) return false;
    if (a < 0x10000 || write(p[1], G<char>(a), n) != static_cast<ssize_t>(n)) return false;
    char b[256];
    for (u32 got = 0; got < n;) got += read(p[0], b, std::min<u32>(n - got, sizeof b));
    return true;
}
static std::string textAt(gva a) {
    std::string s;
    for (; s.size() < 100 && readable(a, 2) && *G<u16>(a) >= 0x20 && *G<u16>(a) < 0x7F; a += 2) s += static_cast<char>(*G<u16>(a));
    return s.size() > 2 ? s : "";
}
static void peek(int i, gva v) {
    if (!readable(v, 32)) return;
    u32 w[8];
    memcpy(w, G<u32>(v), sizeof w);
    std::string t = textAt(v);
    for (int k = 0; k < 4 && t.empty(); k++) {
        t = textAt(w[k]);
        for (int j = 0; j < 4 && t.empty() && readable(w[k] & ~3u, 16); j++) t = textAt(G<u32>(w[k] & ~3u)[j]);
    }
    logf("    r%d -> %x %x %x %x %x %x %x %x%s%s%s", i, w[0], w[1], w[2], w[3], w[4], w[5], w[6], w[7], t.empty() ? "" : " \"", t.c_str(), t.empty() ? "" : "\"");
}

static void describe(const char* what, const ucontext_t* uc, const siginfo_t* si) {
    const mcontext_t& m = uc->uc_mcontext;
    char a[200], b[200];
    logf("vindu: %s at %s, address %08x, lr %s", what, nameOfAddress(m.arm_pc, a, sizeof a),
         static_cast<u32>(m.fault_address ? m.fault_address : reinterpret_cast<uintptr_t>(si->si_addr)),
         nameOfAddress(m.arm_lr, b, sizeof b));
    logf("  r0 %08lx r1 %08lx r2 %08lx r3 %08lx r4 %08lx r5 %08lx r6 %08lx r7 %08lx", m.arm_r0, m.arm_r1, m.arm_r2, m.arm_r3,
         m.arm_r4, m.arm_r5, m.arm_r6, m.arm_r7);
    logf("  r8 %08lx r9 %08lx r10 %08lx r11 %08lx r12 %08lx sp %08lx", m.arm_r8, m.arm_r9, m.arm_r10, m.arm_fp, m.arm_ip, m.arm_sp);
}

// The instructions that take several words at once want an address that is a multiple of 4. Windows' kernel carries them out all the same when it is
// not, and Microsoft's own code relies on that (MSAudDecMFT.dll does); Linux sends a signal. So they are carried out here.
static bool misaligned(ucontext_t* uc) {
    mcontext_t& m = uc->uc_mcontext;
    if (!(m.arm_cpsr & 0x20) || !vmIsGuest(m.arm_pc)) return false;
    u32* r = reinterpret_cast<u32*>(&m.arm_r0);
    u16 a = *G<u16>(m.arm_pc), b = *G<u16>(m.arm_pc + 2);
    u32 n = a & 15, size = 4, at, words, back, *to[16];
    bool load = a >> 4 & 1, up = a >> 7 & 1, keep;  // keep: the base register gets a new value
    if ((a & 0xFE40) == 0xE840 && (a & 0x0120)) {   // LDRD, STRD
        u32 other = up ? r[n] + (b & 255) * 4 : r[n] - (b & 255) * 4;
        at = a & 0x100 ? other : r[n];
        keep = a & 0x20, back = other, words = 2;
        to[0] = r + (b >> 12), to[1] = r + (b >> 8 & 15);
    } else if ((a & 0xFE40) == 0xE800 && ((a >> 7 & 3) == 1 || (a >> 7 & 3) == 2)) {  // LDMIA, STMIA, LDMDB, STMDB
        words = 0;
        for (u32 i = 0; i < 16; i++) if (b >> i & 1) to[words++] = r + i;
        at = up ? r[n] : r[n] - words * 4;
        keep = a & 0x20, back = up ? r[n] + words * 4 : at;
    } else if ((a & 0xF000) == 0xC000) {            // the short LDM, STM
        n = a >> 8 & 7, load = a >> 11 & 1, size = 2, words = 0;
        for (u32 i = 0; i < 8; i++) if (a >> i & 1) to[words++] = r + i;
        at = r[n], back = at + words * 4, keep = !(load && (a >> n & 1));
    } else if ((a & 0xFE00) == 0xEC00 && (b & 0x0E00) == 0x0A00) {  // VLDR, VSTR, VLDM, VSTM
        u32 kind = (a >> 8 & 1) << 2 | (a >> 7 & 1) << 1 | (a >> 5 & 1), by = (b & 255) * 4, *v = reinterpret_cast<u32*>(uc->uc_regspace);
        for (int i = 0; v[0] != 0x56465001; i++, v += v[1] / 4) if (i > 3 || !v[0] || !v[1]) return false;
        bool doubles = b & 0x100, one = (kind & 5) == 4;
        u32 first = doubles ? (a >> 6 & 1) << 5 | b >> 12 << 1 : b >> 12 << 1 | (a >> 6 & 1), count = one ? (doubles ? 2 : 1) : (b & 255) & (doubles ? ~1u : ~0u);
        if (!one && kind != 2 && kind != 3 && kind != 5) return false;
        at = one ? (up ? r[n] + by : r[n] - by) : kind == 5 ? r[n] - by : r[n];
        if (first + count > 64 || !vmIsGuest(at) || !vmIsGuest(at + count * 4 - 1)) return false;
        u32* d = v + 2 + first;
        if (load) memcpy(d, G<void>(at), count * 4); else memcpy(G<void>(at), d, count * 4);
        words = 0, keep = !one && kind != 2, back = kind == 5 ? at : r[n] + by;
    } else {
        return false;
    }
    if (words && (!vmIsGuest(at) || !vmIsGuest(at + words * 4 - 1))) return false;
    u32 values[16];
    if (load) memcpy(values, G<void>(at), words * 4);
    else for (u32 i = 0; i < words; i++) values[i] = *to[i];
    m.arm_pc += size;
    if (keep) r[n] = back;
    if (load) for (u32 i = 0; i < words; i++) *to[i] = values[i];
    else memcpy(G<void>(at), values, words * 4);
    m.arm_pc &= ~1u;                                // (it may have been loaded)
    u32 it = (m.arm_cpsr >> 10 & 0x3F) << 2 | (m.arm_cpsr >> 25 & 3);  // the instruction may have been one of an IT's
    it = it & 7 ? (it & 0xE0) | (it << 1 & 0x1F) : 0;
    m.arm_cpsr = (m.arm_cpsr & ~0x0600FC00u) | (it >> 2) << 10 | (it & 3) << 25;
    return true;
}

static void onSignal(int sig, siginfo_t* si, void* p) {
    ucontext_t* uc = static_cast<ucontext_t*>(p);
    mcontext_t& m = uc->uc_mcontext;
    Thread* t = self();
    gva at = reinterpret_cast<uintptr_t>(si->si_addr);
    if (sig == SIGSEGV && m.fault_address) at = m.fault_address;
    if (t && t->inCall) {
        if ((sig == SIGSEGV || sig == SIGBUS) && t->recover) {  // the guest gave its call a bad pointer
            if (vmGuardHit(at)) return;
            if (g_trace) describe("a bad pointer in a call", uc, si);
            void* j = t->recover;
            t->recover = nullptr;
            sigset_t s;
            sigemptyset(&s);
            sigaddset(&s, sig);
            pthread_sigmask(SIG_UNBLOCK, &s, nullptr);
            dropLockAfterFault();
            longjmp(*static_cast<jmp_buf*>(j), 1);
        }
        describe("a fault of Vindu's own", uc, si);
        logf("vindu: in %s", t->call);
        signal(sig, SIG_DFL);
        return;
    }
    if (!t || !vmIsGuest(m.arm_pc & ~1u)) {
        if (!(t && (m.arm_pc < 0x10000 || !m.arm_pc))) {
            describe("a fault outside the guest", uc, si);
            signal(sig, SIG_DFL);
            return;
        }
    }
    if (sig == SIGBUS && si->si_code == BUS_ADRALN && misaligned(uc)) return;
    ExceptionRecord r;
    memset(&r, 0, sizeof r);
    r.address = m.arm_pc & ~1u;
    switch (sig) {
    case SIGSEGV: case SIGBUS: {
        r.code = ST_ACCESS_VIOLATION;
        r.count = 2;
        bool write = m.error_code & 0x800, exec = (at & ~1u) == (m.arm_pc & ~1u);
        r.info[0] = exec ? 8 : write ? 1 : 0;
        r.info[1] = at;
        if (vmGuardHit(at)) r.code = ST_GUARD_PAGE;
        break;
    }
    case SIGFPE: r.code = 0xC0000094; break;
    default: {
        u16 op = r.address >= 0x10000 && vmIsGuest(r.address) ? *G<u16>(r.address) : 0;
        if (op == 0xF7F0 && (G<u16>(r.address)[1] & 0xFFF0) == 0xA7E0) {  // a read of the TEB that patchTeb could not redirect
            reinterpret_cast<u32*>(&m.arm_r0)[G<u16>(r.address)[1] & 15] = static_cast<u32*>(__builtin_thread_pointer())[TEB_SLOT];
            m.arm_pc += 4;
            return;
        }
        if (op == 0xDEFD) {  // the debugger's service: 1 prints r1 bytes at r0. The breakpoint behind it is for a debugger
            if (g_snaps && m.arm_ip == 1) logf("dbg: %.*s", static_cast<int>(m.arm_r1), G<char>(m.arm_r0));
            m.arm_r0 = 0;
            m.arm_pc += 4;
            return;
        }
        if (op == 0xDEB1) {
            Region* reg = vmFind(r.address);
            u32* regs = reinterpret_cast<u32*>(&m.arm_r0);
            u32 was[4] = {regs[0], regs[1], regs[2], regs[3]};
            int how = passMark(r.address, regs);
            if (how == 2 && r.address == g_says) {
                if (was[0]) logf("dbg: %s", G<char>(was[0]));
                return;
            }
            if (how == 2 && r.address == g_saysWide) {
                if (was[0]) logf("dbg: %s", narrow(wstr(G<char16_t>(was[0]))).c_str());
                return;
            }
            if (how == 2 && r.address == g_failFast) {
                tellFailFast(was[0], m.arm_fp, m.arm_lr);
                return;
            }
            if (how == 2 && (r.address == g_throw || r.address == g_throwHard)) {
                // The object: its type, the message, data, what is behind it, ..., the HRESULT; a string is a type, a length and the letters.
                if (r.address == g_throwHard) logf("[%x] .NET: a fault of the processor, %08x", t->tid, was[0]);
                for (gva e = r.address == g_throw ? was[0] : 0, n = 0; e && n < 5 && readable(e, 32); e = G<u32>(e)[3], n++) {
                    u32* x = G<u32>(e);
                    logf("[%x] .NET: %s%08x %s", t->tid, n ? "behind it " : "", x[6], x[1] && readable(x[1], 12) ? textAt(x[1] + 8).c_str() : "");
                }
                guestStack(m.arm_fp, m.arm_lr);
                return;
            }
            if (how == 2 && r.address == g_raise) {
                tellException(was[0], was[2], G<u32>(was[3]), m.arm_lr, m.arm_fp, m.arm_lr);
                return;
            }
            if (how == 2) {
                char fn[200], from[200];
                logf("[%x] %s(%x, %x, %x, %x) from %s", t->tid, nameOfAddress(r.address, fn, sizeof fn), was[0], was[1], was[2], was[3],
                     nameOfAddress(m.arm_lr, from, sizeof from));
                if (g_markPeek)
                    for (int i = 0; i < 4; i++) peek(i, was[i]);
                if (g_markStacks) guestStack(m.arm_fp, m.arm_lr);
                return;
            }
            if (!how) break;
            if (g_markValue) {
                bool has = false;
                for (int i = 0; i < 8; i++) has |= regs[i] == g_markValue;
                if (!has) return;
            }
            logf("[%x] at %s %x: r0 %lx r1 %lx r2 %lx r3 %lx r4 %lx r5 %lx r6 %lx r7 %lx", t->tid, reg->name.c_str(), r.address - reg->base,
                 m.arm_r0, m.arm_r1, m.arm_r2, m.arm_r3, m.arm_r4, m.arm_r5, m.arm_r6, m.arm_r7);
            if (g_markPeek)
                for (int i = 0; i < 13; i++)
                    if (Region* to = vmFind(regs[i])) {
                        if (to->type == MEM_IMAGE_) logf("    r%d is in %s+%x", i, to->name.c_str(), regs[i] - to->base);
                        else if (!textAt(regs[i]).empty()) logf("    r%d is \"%s\"", i, textAt(regs[i]).c_str());
                    }
            if (g_markPeek && readable(m.arm_sp, 96)) {
                u32* w = G<u32>(m.arm_sp);
                logf("    sp %lx: %x %x %x %x %x %x %x %x  %x %x %x %x %x %x %x %x  %x %x %x %x %x %x %x %x", m.arm_sp, w[0], w[1], w[2], w[3], w[4], w[5], w[6], w[7], w[8], w[9], w[10], w[11],
                     w[12], w[13], w[14], w[15], w[16], w[17], w[18], w[19], w[20], w[21], w[22], w[23]);
            }
            if (g_markStacks) guestStack(m.arm_fp, m.arm_lr);
            return;
        }
        if (op == 0xDEFA) {  // __rdpmccntr64: the processor's cycles; any clock that only goes on will do
            u64 v = now100ns() * 100;
            m.arm_r0 = static_cast<u32>(v);
            m.arm_r1 = v >> 32;
            m.arm_pc += 2;
            return;
        }
        if (op == 0xDEA0 && g_snaps) {  // our own mark: a DllMain has come back to the loader
            Region* reg = vmFind(m.arm_r6);
            if (!(m.arm_r0 & 0xFF) || g_trace) logf("vindu: DllMain of %s, reason %lu: %lu", reg ? reg->name.c_str() : "?", m.arm_r5, m.arm_r0 & 0xFF);
            *G<u8>(m.arm_r7) = m.arm_r0;
            m.arm_pc += 2;
            return;
        }
        if (op == 0xDEFE) {  // __debugbreak
            r.code = ST_BREAKPOINT;
            r.count = 1;
        } else if (op == 0xDEFB) {  // __fastfail
            r.code = 0xC0000409;
            r.count = 1;
            r.info[0] = m.arm_r0;
            r.flags = 1;
        } else if (op == 0xDEF9) {
            r.code = 0xC0000094;
        } else {
            r.code = ST_ILLEGAL_INSTRUCTION;
        }
    }
    }
    if (g_trace || g_snaps || r.code == 0xC0000409 || r.code == ST_ILLEGAL_INSTRUCTION) {
        char what[48];
        snprintf(what, sizeof what, "exception %08x", r.code);
        describe(what, uc, si);
        guestStack(m.arm_fp, m.arm_lr);
    }
    if (r.code == 0xC0000409) endProcess(r.code);
    Context c;
    fromSignal(uc, &c);
    m.arm_sp = pushException(&c, r);
    m.arm_pc = dispatcher() & ~1u;
    m.arm_cpsr = (m.arm_cpsr & ~0x0600FC00u) | 0x20;  // Thumb, no IT block
}

// Android lets an app's process make only the system calls it knows of. One that is refused is not the end of the process:
// it answers ENOSYS, as an older kernel would, and whoever made it goes another way.
static void onRefused(int, siginfo_t* si, void* p) {
    if (si->si_code != 1) return;  // SYS_SECCOMP
    static_cast<ucontext_t*>(p)->uc_mcontext.arm_r0 = -ENOSYS;
}

static volatile bool g_shown;
static void onShow(int, siginfo_t* si, void* p) {  // --dump: where a thread that is in no call is just now
    const mcontext_t& m = static_cast<ucontext_t*>(p)->uc_mcontext;
    if (vmIsGuest(m.arm_pc & ~1u)) {
        describe("now", static_cast<ucontext_t*>(p), si);
        guestStack(m.arm_fp, m.arm_lr);
    }
    g_shown = true;
}
void showThread(Thread* t) {
    struct sigaction sa = {};
    sa.sa_sigaction = onShow;
    sa.sa_flags = SA_SIGINFO | SA_ONSTACK;
    sigaction(SIGUSR2, &sa, nullptr);
    g_shown = false;
    pthread_kill(t->host, SIGUSR2);
    for (int i = 0; i < 50 && !g_shown; i++) usleep(10000);
}

// ---- threads that are made to stand ----

static void sleepOn(volatile void* at, u32 while_, long ns) {
    timespec t = {0, ns};
    syscall(240 /* futex */, at, 128 /* FUTEX_WAIT_PRIVATE */, while_, &t, nullptr, 0);
}
static void wake(volatile void* at) { syscall(240, at, 129 /* FUTEX_WAKE_PRIVATE */, 100, nullptr, nullptr, 0); }

static void toSignal(const Context& c, ucontext_t* uc) {
    mcontext_t& m = uc->uc_mcontext;
    unsigned long* r = &m.arm_r0;
    for (int i = 0; i < 11; i++) r[i] = c.r[i];
    m.arm_fp = c.r[11], m.arm_ip = c.r[12];
    m.arm_sp = c.sp, m.arm_lr = c.lr, m.arm_pc = c.pc & ~1u;
    m.arm_cpsr = (m.arm_cpsr & ~0xF80F0000u & ~0x0600FC00u) | (c.cpsr & 0xF80F0000u) | 0x20;
}
static void onStop(int, siginfo_t*, void* p) {
    int e = errno;
    ucontext_t* uc = static_cast<ucontext_t*>(p);
    Thread* t = self();
    if (t && !t->inCall && vmIsGuest(uc->uc_mcontext.arm_pc & ~1u)) {
        __sync_synchronize();
        t->ping = false;
        if (t->suspend) {
            fromSignal(uc, &t->regs->ctx);
            t->changed = false;
            __sync_synchronize();
            t->stopped = true;
            while (u32 n = t->suspend) sleepOn(&t->suspend, n, 100000000);
            if (t->changed) toSignal(t->regs->ctx, uc);
            t->changed = t->stopped = false;
        }
    }
    errno = e;
}
void stopThread(Thread* t) {
    t->suspend = t->suspend + 1;
    __sync_synchronize();
    if (t == self()) return;  // it stops itself: on its way out of this call
    while (!t->stopped && !t->inCall && !t->exited) {
        pthread_kill(t->host, SIGUSR1);
        for (int i = 0; i < 50 && !t->stopped && !t->inCall; i++) usleep(20);
    }
}
void letThread(Thread* t) {
    if (!t->suspend) return;
    t->suspend = t->suspend - 1;
    if (t->suspend) return;
    wake(&t->suspend);
    pthread_cond_signal(&t->cv);
}
void backToGuest(Thread* t) {
    for (;;) {
        t->inCall = false;
        __sync_synchronize();
        if (!t->suspend) return;
        t->inCall = true;
        Lock l;
        while (t->suspend) pthread_cond_wait(&t->cv, &g_lock);
    }
}
void passBarrier(Thread* me) {
    for (Thread* t : g_threads)
        if (t != me && !t->inCall && !t->stopped && !t->exited) {
            t->ping = true;
            pthread_kill(t->host, SIGUSR1);
        }
    for (Thread* t : g_threads)
        for (int i = 0; t != me && t->ping && !t->inCall && !t->stopped && !t->exited && i < 1000; i++) {
            if (i % 50 == 49) pthread_kill(t->host, SIGUSR1);  // the signal may have come between the two sides
            usleep(10);
        }
}

void signalsInit() {
    struct sigaction sa;
    memset(&sa, 0, sizeof sa);
    sa.sa_sigaction = onRefused;
    sa.sa_flags = SA_SIGINFO | SA_ONSTACK;
    sigaction(SIGSYS, &sa, nullptr);
    sa.sa_sigaction = onStop;
    sa.sa_flags = SA_SIGINFO | SA_ONSTACK | SA_RESTART;
    sigaction(SIGUSR1, &sa, nullptr);
    sa.sa_sigaction = onSignal;
    sa.sa_flags = SA_SIGINFO | SA_ONSTACK;
    sigemptyset(&sa.sa_mask);
    for (int s : {SIGSEGV, SIGBUS, SIGILL, SIGTRAP, SIGFPE}) sigaction(s, &sa, nullptr);
    signal(SIGPIPE, SIG_IGN);
}

void signalsThread() {
    stack_t ss;
    ss.ss_size = 65536;
    ss.ss_flags = 0;
    ss.ss_sp = mmap(nullptr, ss.ss_size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    sigaltstack(&ss, nullptr);
}
