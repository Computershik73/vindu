// The process as Windows' kernel leaves it for ntdll!LdrInitializeThunk: PEB, TEB, parameters, the page of shared data,
// ntdll and the executable mapped. From there on Windows' own loader does everything.
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <unistd.h>

#include "host.h"
#include "nt.h"

void setSelf(Thread* t);
void kernelInit();
void csrInit();
extern wstr g_package;

gva g_peb, g_ntdll;
Thread* g_main;
std::vector<Thread*> g_threads;
Image g_exe;
static u32 g_nextTid = 0x104;
static int g_live;

template <class T>
static void put(gva at, T v) {
    memcpy(G<void>(at), &v, sizeof v);
}

// ---- KUSER_SHARED_DATA ----

static const gva SHARED = 0x7FFE0000;

static void tick(u8* page) {
    u64 up = now100ns(), st = systemTime();
    auto triple = [&](u32 off, u64 v) {
        volatile u32* p = reinterpret_cast<volatile u32*>(page + off);
        p[2] = v >> 32;
        __sync_synchronize();
        p[0] = static_cast<u32>(v);
        __sync_synchronize();
        p[1] = v >> 32;
    };
    triple(0x08, up);
    triple(0x14, st);
    triple(0x320, up / 156250);
}
static void* clockThread(void* p) {
    for (;;) {
        tick(static_cast<u8*>(p));
        usleep(10000);
    }
    return nullptr;
}

static u8* g_page;  // the clock's view of it
static bool sharedData() {
    // Two views of one page: the guest reads the one, the clock writes the other.
    int fd = syscall(__NR_memfd_create, "shared-data", 0);
    u8* w;
    if (fd >= 0 && !ftruncate(fd, 0x1000)) {
        w = static_cast<u8*>(mmap(nullptr, 0x1000, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0));
        void* r = mmap(G<void>(SHARED), 0x1000, PROT_READ, MAP_SHARED, fd, 0);
        if (r != G<void>(SHARED)) return false;
        close(fd);
    } else {  // a kernel before 3.17
        w = static_cast<u8*>(mmap(G<void>(SHARED), 0x1000, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0));
        if (w != G<u8>(SHARED)) return false;
    }
    auto p32 = [&](u32 o, u32 v) { memcpy(w + o, &v, 4); };
    auto p16 = [&](u32 o, u16 v) { memcpy(w + o, &v, 2); };
    p32(0x04, 0x0FA00000);           // TickCountMultiplier: 15.625 ms
    p16(0x2C, 0x1C4);
    p16(0x2E, 0x1C4);
    const char16_t root[] = u"C:\\Windows";
    memcpy(w + 0x30, root, sizeof root);
    p32(0x260, 15063);
    p32(0x264, 1);
    w[0x268] = 1;
    p16(0x26A, 5);                   // PROCESSOR_ARCHITECTURE_ARM
    p32(0x26C, 10);
    p32(0x270, 0);
    for (int f : {2, 12, 17, 18, 19, 21, 24, 25, 27}) w[0x274 + f] = 1;  // as a phone says: VFP, NEON, division, ...
    p32(0x2D0, 0x100);
    p32(0x2E8, 0x80000);             // 2 GB of physical memory
    u64 f = 10000000;
    memcpy(w + 0x300, &f, 8);
    p32(0x330, 0x5EC0DE17);
    p32(0x3C0, sysconf(_SC_NPROCESSORS_CONF));
    g_page = w;
    tick(w);
    pthread_t t;
    pthread_create(&t, nullptr, clockThread, w);
    pthread_detach(t);
    return true;
}

// ---- threads ----

static gva makeTeb(Thread* t) {
    gva teb = vmReserve(0, 0x2000, PG_RW, MEM_PRIVATE_, true, false);
    if (!teb) return 0;
    put<u32>(teb + 0x00, 0xFFFFFFFF);
    put<u32>(teb + 0x04, t->stackBase);
    put<u32>(teb + 0x08, t->stackLow);
    put<u32>(teb + 0x10, 0x1E00);          // FiberData: the version
    put<u32>(teb + 0x18, teb);
    put<u32>(teb + 0x20, PID);
    put<u32>(teb + 0x24, t->tid);
    put<u32>(teb + 0x30, g_peb);
    put<u32>(teb + 0xC4, 0x419);           // CurrentLocale
    put<u16>(teb + 0xBFA, 522);            // StaticUnicodeString.MaximumLength
    put<u32>(teb + 0xBFC, teb + 0xC00);
    put<u32>(teb + 0xE0C, t->stackLow);    // DeallocationStack
    put<u32>(teb + 0x6B4, PID);            // RealClientId
    put<u32>(teb + 0x6B8, t->tid);
    put<u32>(teb + 0xF78, 0x4000);         // GuaranteedStackBytes
    t->regs = G<Thread::Regs>(teb + 0x1000);
    t->regs->self = t;
    put<u32>(teb + 0x1FF0, H(t->regs));
    return teb;
}

static void setTeb(gva teb) {
    __asm__ volatile("mcr p15, 0, %0, c13, c0, 2" ::"r"(g_tebInTls ? 0 : teb));  // 0: a read that was missed shows at once
    static_cast<u32*>(__builtin_thread_pointer())[TEB_SLOT] = teb;
}

// arm64 kernels before 4.2 and arm ones before 3.11 set TPIDRURW to 0 whenever another thread has had the processor.
static bool tpidrurwKept() {
    u32 v = 0x5AFE0000;
    __asm__ volatile("mcr p15, 0, %0, c13, c0, 2" ::"r"(v));
    for (int i = 0; i < 12; i++) {
        usleep(1000);
        __asm__ volatile("mrc p15, 0, %0, c13, c0, 2" : "=r"(v));
        if (v != 0x5AFE0000) return false;
    }
    return true;
}

static void* threadMain(void* p) {
    Thread* t = static_cast<Thread*>(p);
    setSelf(t);
    signalsThread();
    setTeb(t->teb);
    backToGuest(t);
    cpuEnter(t->regs);
    return nullptr;
}

Thread* createThread(gva start, u32 param, u32 stackReserve, bool suspended, Factory* worker) {
    static gva thunk, userStart;
    if (!thunk) {
        thunk = exportOf(g_ntdll, "LdrInitializeThunk");
        userStart = exportOf(g_ntdll, "RtlUserThreadStart");
    }
    Thread* t = new Thread;
    u32 size = stackReserve ? (stackReserve + 0xFFFF) & ~0xFFFFu : g_exe.stackReserve ? g_exe.stackReserve : 0x100000;
    if (size < 0x40000) size = 0x40000;
    t->stackLow = vmReserve(0, size, PG_RW, MEM_PRIVATE_, true, false);
    if (!t->stackLow) return nullptr;
    vmProtect(t->stackLow, 0x1000, PG_NOACCESS, nullptr);
    t->stackBase = t->stackLow + size;
    t->tid = g_nextTid;
    g_nextTid += 4;
    t->suspend = suspended;
    t->worker = worker;
    t->teb = makeTeb(t);
    if (!t->teb) return nullptr;
    pthread_condattr_t ca;
    pthread_condattr_init(&ca);
    pthread_condattr_setclock(&ca, CLOCK_MONOTONIC);
    pthread_cond_init(&t->cv, &ca);

    // First the loader's thunk, which goes on with the CONTEXT it is given: RtlUserThreadStart(start, param).
    Context first;
    memset(&first, 0, sizeof first);
    first.flags = 0x20000F;
    first.r[0] = start;
    first.r[1] = param;
    first.pc = userStart | 1;
    first.cpsr = 0x30;
    first.sp = t->stackBase - 0x20;
    gva at = (first.sp - sizeof first) & ~7u;
    memcpy(G<void>(at), &first, sizeof first);
    Context& c = t->regs->ctx;
    c = first;
    c.r[0] = at;
    c.r[1] = g_ntdll;
    c.sp = at;
    c.pc = thunk;

    pthread_attr_t a;
    pthread_attr_init(&a);
    pthread_attr_setstacksize(&a, 256 << 10);
    pthread_attr_setdetachstate(&a, PTHREAD_CREATE_DETACHED);
    g_live++;
    g_threads.push_back(t);
    int e = pthread_create(&t->host, &a, threadMain, t);
    pthread_attr_destroy(&a);
    if (e) {
        g_live--;
        g_threads.pop_back();
        logf("vindu: a thread cannot be made: %s", strerror(e));
        return nullptr;
    }
    return t;
}

static int g_exit = -1;
static pthread_cond_t g_exitCv = PTHREAD_COND_INITIALIZER;

void endProcess(u32 status) {
    logf("vindu: the process ended with %08x", status);
    hivesSave();
    linkEnded(status);
    fflush(nullptr);
    _exit(status > 255 ? 255 : status);
}

void endThread(Thread* t, u32 status) {
    bool last;
    {
        Lock l;
        for (Mutant* m : t->owned)
            if (m->owner == t) {
                m->owner = nullptr;
                m->count = 0;
                m->abandoned = true;
                signalObj(m);
            }
        t->exitStatus = status;
        t->exited = true;
        if (t->worker) {
            t->worker->total--;
            unref(t->worker);
            t->worker = nullptr;
        }
        for (size_t i = 0; i < g_threads.size(); i++)
            if (g_threads[i] == t) g_threads.erase(g_threads.begin() + i--);
        signalObj(t);
        vmRelease(t->stackLow);
        // The TEB stays: a debugger's or a sampler's question about a dead thread is answered from it.
        last = --g_live == 0;
    }
    if (last) endProcess(status);
    setSelf(nullptr);
    pthread_exit(nullptr);
}

// ---- the process ----

static gva g_params;

static gva mapFile(const char* name, u32* size = nullptr) {
    u64 from, n;
    int fd = hostOpen(hostFile(std::string("Windows/System32/") + name), O_RDONLY, &from, &n);
    if (fd < 0) {
        logf("vindu: %s is not there", name);
        return 0;
    }
    gva at = vmReserve(0, n, PG_RW, MEM_MAPPED_, true, false);
    if (at) {
        pread64(fd, G<void>(at), n, from);
        vmProtect(at, n, PG_R, nullptr);
    }
    if (size) *size = n;
    close(fd);
    return at;
}

static void makeParams(const Start& s) {
    gva p = vmReserve(0, 0x10000, PG_RW, MEM_PRIVATE_, true, false);
    g_params = p;
    gva at = p + 0x300;
    auto str = [&](u32 off, const wstr& v, u32 room = 0) {
        u32 n = v.size() * 2, max = room ? room : n + 2;
        put<u16>(p + off, n);
        put<u16>(p + off + 2, max);
        put<u32>(p + off + 4, at);
        memcpy(G<void>(at), v.c_str(), n + 2);
        at = (at + max + 7) & ~7u;
    };
    wstr dir = s.exe.substr(0, s.exe.rfind(u'\\') + 1);
    str(0x24, dir, 520);
    wstr path;
    for (const wstr& d : g_packageDirs) path += d + u";";
    if (!path.empty()) path += u"C:\\Windows\\System32";
    str(0x30, path);
    str(0x38, s.exe);
    str(0x40, u"\"" + s.exe + u"\"" + (s.args.empty() ? u"" : u" " + s.args));
    str(0x70, s.exe);
    str(0x78, u"");
    str(0x80, u"");
    str(0x88, u"");
    const char16_t* const env[] = {
        u"ALLUSERSPROFILE=C:\\ProgramData", u"ComSpec=C:\\Windows\\system32\\cmd.exe",
        u"LOCALAPPDATA=C:\\Data\\Users\\DefApps\\AppData\\Local", u"NUMBER_OF_PROCESSORS=4", u"OS=Windows_NT",
        u"Path=C:\\Windows\\system32;C:\\Windows", u"PROCESSOR_ARCHITECTURE=ARM", u"SystemDrive=C:", u"SystemRoot=C:\\Windows",
        u"TEMP=C:\\Data\\Users\\DefApps\\AppData\\Local\\Temp", u"TMP=C:\\Data\\Users\\DefApps\\AppData\\Local\\Temp",
        u"USERNAME=DefApps", u"USERPROFILE=C:\\Data\\Users\\DefApps", u"windir=C:\\Windows"};
    wstr e;
    for (const char16_t* v : env) e += v, e += u'\0';
    e += u'\0';
    put<u32>(p + 0x48, at);
    memcpy(G<void>(at), e.data(), e.size() * 2);
    put<u32>(p + 0x290, e.size() * 2);
    put<u32>(p + 0x00, 0x2000);
    put<u32>(p + 0x04, 0x2000);
    put<u32>(p + 0x08, 0x20000001);    // normalized; DLLs are looked for in System32\\Forwarders too (kernel32.dll is there)
    put<u32>(p + 0x2A0, 1);            // LoaderThreads: the loader works alone
    for (int i = 0; i < 3; i++) {
        File* f = new File;
        f->fd = i;
        f->console = true;
        f->nt = u"\\Device\\ConDrv";
        put<u32>(p + 0x18 + 4 * i, addHandle(f));
    }
    put<u32>(p + 0x10, 0xFFFFFFFF);    // ConsoleHandle: detached, so that kernelbase looks for no console host
}

// The map of API sets, with those of Vindu's own DLLs in it.
static gva apiSets(gva from) {
    static const struct { const char16_t *set, *host; } ours[] = {
        {u"api-ms-win-core-winrt-l1-1", u"vindurt.dll"},
        {u"api-ms-win-core-winrt-registration-l1-1", u"vindurt.dll"},
        {u"api-ms-win-service-management-l1-1", u"vindurt.dll"},
        {u"api-ms-win-service-management-l2-1", u"vindurt.dll"},
        {u"api-ms-win-service-winsvc-l1-2", u"vindurt.dll"},
        {u"api-ms-win-service-winsvc-l1-1", u"vindurt.dll"},
        {u"api-ms-win-service-private-l1-1", u"vindurt.dll"},
        {u"api-ms-win-security-lsalookup-l1-1", u"vindurt.dll"},
        {u"api-ms-win-power-setting-l1-1", u"vindurt.dll"},
        {u"api-ms-win-power-base-l1-1", u"vindurt.dll"},
        {u"api-ms-win-service-core-l1-1", u"vindurt.dll"},
    };
    u32 size = G<u32>(from)[1], at = (size + 7) & ~7u;
    gva to = vmReserve(0, size + 0x1000, PG_RW, MEM_MAPPED_, true, false);
    memcpy(G<void>(to), G<void>(from), size);
    u32* h = G<u32>(to);
    for (auto& o : ours) {
        wstr host = o.host, set = o.set;
        if (hostFile("Windows/System32/" + narrow(host)).empty()) continue;
        for (u32 i = 0; i < h[3]; i++) {
            u32* e = G<u32>(to + h[4] + 24 * i);  // flags, name, its length, the length without the last number, values, count
            if (lower(wstr(G<char16_t>(to + e[1]), e[3] / 2)) != set) continue;
            for (u32 k = 0; k < e[5]; k++) {
                u32* v = G<u32>(to + e[4] + 20 * k);  // flags, for whom, its length, the host's name, its length
                memcpy(G<void>(to + at), host.data(), host.size() * 2);
                v[3] = at;
                v[4] = host.size() * 2;
            }
            at += (host.size() * 2 + 7) & ~7u;
        }
    }
    h[1] = at;
    vmProtect(to, size + 0x1000, PG_R, nullptr);
    return to;
}

static void makePeb() {
    gva p = g_peb;
    put<u8>(p + 0x02, g_debugged);       // BeingDebugged: Windows then says to us what it says to a debugger
    put<u8>(p + 0x03, g_package.empty() ? 0 : 0x30);  // IsPackagedProcess, IsAppContainer
    put<u32>(p + 0x04, 0xFFFFFFFF);
    put<u32>(p + 0x68, g_loaderSnaps ? 2 : 0);
    put<u32>(p + 0x08, g_exe.base);
    put<u32>(p + 0x10, g_params);
    put<u32>(p + 0x64, sysconf(_SC_NPROCESSORS_CONF));
    i64 cs = -25920000000000ll;        // CriticalSectionTimeout: 30 days
    put<i64>(p + 0x70, cs);
    put<u32>(p + 0x78, 0x100000);
    put<u32>(p + 0x7C, 0x2000);
    put<u32>(p + 0x80, 0x10000);
    put<u32>(p + 0x84, 0x1000);
    put<u32>(p + 0x8C, (0x1000 - 0x480) / 4);
    put<u32>(p + 0x90, p + 0x480);
    // What gdi32 shares with the kernel: a table of handles, which stays empty, and behind it counters (0x100090: of changes of the screen).
    gva gdi = vmReserve(0, 0x190000, PG_RW, MEM_MAPPED_, false, false);
    vmCommit(gdi, 0x190000, PG_RW);
    put<u32>(gdi + 0x100090, 1);
    put<u32>(p + 0x94, gdi);
    put<u32>(p + 0xA4, 10);
    put<u32>(p + 0xA8, 0);
    put<u16>(p + 0xAC, 15063);
    put<u32>(p + 0xB0, 2);
    put<u32>(p + 0xB4, g_exe.subsystem);
    put<u32>(p + 0xB8, g_exe.subMajor);
    put<u32>(p + 0xBC, g_exe.subMinor);
    put<u32>(p + 0xC0, 0xF);
    put<u32>(p + 0x1D4, 0);            // SessionId
    put<u32>(p + 0x58, mapFile("C_1252.NLS"));
    put<u32>(p + 0x5C, G<u32>(p + 0x58)[0]);
    put<u32>(p + 0x60, mapFile("l_intl.nls"));

    // The API sets' map is the .apiset section of apisetschema.dll.
    Image schema;
    if (!mapImage(hostFile("Windows/System32/apisetschema.dll"), u"\\Windows\\System32\\apisetschema.dll", &schema)) {
        u32 pe = *G<u32>(schema.base + 0x3C);
        u16 n = *G<u16>(schema.base + pe + 6), opt = *G<u16>(schema.base + pe + 20);
        for (int i = 0; i < n; i++) {
            gva s = schema.base + pe + 24 + opt + 40 * i;
            if (!memcmp(G<char>(s), ".apiset", 7)) put<u32>(p + 0x38, apiSets(schema.base + *G<u32>(s + 12)));
        }
    }
}

extern "C" const u8 startCode[], startWords[], startEnd[];
static gva startAfterServices(gva entry) {
    gva at = vmReserve(0, 0x1000, PG_RW, MEM_PRIVATE_, true, false), text = at + 0x200;
    memcpy(G<void>(at), startCode, startEnd - startCode);
    memcpy(G<void>(text), u"vindurt.dll", 24);
    memcpy(G<void>(text + 0x20), "VinduStart", 11);
    put<u32>(text + 0x40, 22 | 24 << 16), put<u32>(text + 0x44, text);
    put<u32>(text + 0x48, 10 | 11 << 16), put<u32>(text + 0x4C, text + 0x20);
    u32* w = G<u32>(at + (startWords - startCode));
    w[0] = entry | 1, w[1] = text + 0x40, w[2] = exportOf(g_ntdll, "LdrLoadDll") | 1, w[3] = text + 0x48, w[4] = exportOf(g_ntdll, "LdrGetProcedureAddress") | 1;
    vmProtect(at, 0x1000, PG_RX, nullptr);
    __builtin___clear_cache(G<char>(at), G<char>(at + 0x200));
    return at | 1;
}

int runProcess(const Start& s) {
    signalsInit();
    if (!g_tebInTls && !tpidrurwKept()) {
        g_tebInTls = true;
        logf("vindu: this Linux kernel does not keep TPIDRURW: Windows' code is changed to do without");
    }
    kernelInit();
    registryInit();
    if (!sharedData()) {
        logf("vindu: the page of shared data cannot be at %08x: %s", SHARED, strerror(errno));
        return 1;
    }
    zoneInit(g_page);
    Lock l;
    Image nt;
    u32 st = mapImage(hostFile("Windows/System32/ntdll.dll"), u"\\Windows\\System32\\ntdll.dll", &nt);
    if (st) {
        logf("vindu: ntdll.dll cannot be mapped: %08x", st);
        return 1;
    }
    g_ntdll = nt.base;
    if (g_snaps) {  // LdrpDebugFlags of 15063.297: the loader says what it does and why it fails
        vmProtect(nt.base + 0xEF000, 0x1000, PG_RW, nullptr);  // (cpuCall keeps it set)
        vmProtect(nt.base + 0x3B000, 0x1000, PG_RWX, nullptr);
        if (*G<u16>(nt.base + 0x3B49A) == 0x7038) *G<u16>(nt.base + 0x3B49A) = 0xDEA0;  // "strb r0, [r7]" behind a DllMain
        vmProtect(nt.base + 0x3B000, 0x1000, PG_RX, nullptr);
    }
    UStr name;
    wstr full = u"\\??\\" + s.exe;
    name.len = name.max = full.size() * 2;
    name.buf = H(full.data());
    ObjAttr oa{};
    oa.name = H(&name);
    std::string host;
    wstr ntPath;
    if (!hostPath(&oa, &host, &ntPath, nullptr)) {
        logf("vindu: %s is not there", narrow(s.exe).c_str());
        return 1;
    }
    st = mapImage(host, ntPath, &g_exe);
    if (st) {
        logf("vindu: %s cannot be mapped: %08x", narrow(s.exe).c_str(), st);
        return 1;
    }
    g_peb = vmReserve(0, 0x1000, PG_RW, MEM_PRIVATE_, true, false);
    extern wstr g_package;
    // The package's folder: an app's program may lie in a folder below it.
    size_t slash = s.exe.rfind(u'\\'), own = lower(s.exe).find(u"\\windowsapps\\");
    if (own != wstr::npos && s.exe.find(u'\\', own + 13) != wstr::npos) slash = s.exe.find(u'\\', own + 13);
    gva graph = !g_package.empty() && slash != wstr::npos ? packageGraph(g_package, s.exe.substr(0, slash)) : 0;
    makeParams(s);
    put<u32>(g_params + 0x298, graph);
    makePeb();
    csrInit();
    if (gva block = exportOf(g_ntdll, "LdrSystemDllInitBlock")) {
        u32 size = *G<u32>(block);
        vmProtect(block, 0x100, PG_RW, nullptr);
        logf("vindu: LdrSystemDllInitBlock at %08x says %u bytes", block, size);
        put<u32>(block, 0x70);
        put<u32>(block + 0x0C, 0);
    }
    gva entry = g_exe.entry;
    if (graph) entry = startAfterServices(entry);
    g_main = createThread(entry, g_peb, g_exe.stackReserve, false, nullptr);
    if (!g_main) return 1;
    while (g_exit < 0) pthread_cond_wait(&g_exitCv, &g_lock);
    return g_exit;
}
