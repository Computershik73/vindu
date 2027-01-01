// Vindu's NT layer: what stands under Windows 10 Mobile's own user-mode DLLs in place of its kernel.
//
// Guest addresses are 32-bit numbers (gva) and every structure shared with the guest is spelled with fixed-width
// fields, so that the same code can serve a 32-bit host, where the guest runs on the processor itself, and a 64-bit
// one, where a translator runs it (docs/ARCHITECTURE.md).
#pragma once
#include <pthread.h>
#include <stdint.h>
#include <string.h>

#include <map>
#include <string>
#include <vector>

typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef uint64_t u64;
typedef int32_t i32;
typedef int64_t i64;
typedef u32 gva;
typedef std::u16string wstr;

template <class T>
inline T* G(gva a) {
    return reinterpret_cast<T*>(static_cast<uintptr_t>(a));
}
inline gva H(const void* p) { return static_cast<gva>(reinterpret_cast<uintptr_t>(p)); }

enum : u32 {
    ST_OK = 0,
    ST_WAIT_1 = 1,
    ST_ABANDONED = 0x80,
    ST_USER_APC = 0xC0,
    ST_ALERTED = 0x101,
    ST_TIMEOUT = 0x102,
    ST_PENDING = 0x103,
    ST_NAME_EXISTS = 0x40000000,
    ST_NOT_AT_BASE = 0x40000003,
    ST_GUARD_PAGE = 0x80000001,
    ST_BREAKPOINT = 0x80000003,
    ST_BUFFER_OVERFLOW = 0x80000005,
    ST_NO_MORE_FILES = 0x80000006,
    ST_NO_MORE_ENTRIES = 0x8000001A,
    ST_NOT_IMPLEMENTED = 0xC0000002,
    ST_INVALID_INFO_CLASS = 0xC0000003,
    ST_LENGTH_MISMATCH = 0xC0000004,
    ST_ACCESS_VIOLATION = 0xC0000005,
    ST_INVALID_HANDLE = 0xC0000008,
    ST_INVALID_PARAMETER = 0xC000000D,
    ST_NO_SUCH_FILE = 0xC000000F,
    ST_INVALID_DEVICE_REQUEST = 0xC0000010,
    ST_END_OF_FILE = 0xC0000011,
    ST_NO_MEMORY = 0xC0000017,
    ST_CONFLICTING_ADDRESSES = 0xC0000018,
    ST_NOT_MAPPED_VIEW = 0xC0000019,
    ST_ILLEGAL_INSTRUCTION = 0xC000001D,
    ST_ACCESS_DENIED = 0xC0000022,
    ST_BUFFER_TOO_SMALL = 0xC0000023,
    ST_OBJECT_TYPE_MISMATCH = 0xC0000024,
    ST_NAME_NOT_FOUND = 0xC0000034,
    ST_NAME_COLLISION = 0xC0000035,
    ST_PATH_NOT_FOUND = 0xC000003A,
    ST_MUTANT_NOT_OWNED = 0xC0000046,
    ST_SEMAPHORE_LIMIT = 0xC0000047,
    ST_SECTION_PROTECTION = 0xC000004E,
    ST_INVALID_IMAGE = 0xC000007B,
    ST_NO_TOKEN = 0xC000007C,
    ST_INSUFFICIENT_RESOURCES = 0xC000009A,
    ST_FILE_IS_A_DIRECTORY = 0xC00000BA,
    ST_NOT_SUPPORTED = 0xC00000BB,
    ST_NOT_A_DIRECTORY = 0xC0000103,
    ST_CANCELLED = 0xC0000120,
    ST_CANNOT_DELETE = 0xC0000121,
    ST_NOT_FOUND = 0xC0000225,
};

enum : u32 {
    PG_NOACCESS = 1, PG_R = 2, PG_RW = 4, PG_WC = 8, PG_X = 0x10, PG_RX = 0x20, PG_RWX = 0x40, PG_XWC = 0x80,
    PG_GUARD = 0x100,
    MEM_COMMIT_ = 0x1000, MEM_RESERVE_ = 0x2000, MEM_DECOMMIT_ = 0x4000, MEM_RELEASE_ = 0x8000, MEM_FREE_ = 0x10000,
    MEM_PRIVATE_ = 0x20000, MEM_MAPPED_ = 0x40000, MEM_RESET_ = 0x80000, MEM_IMAGE_ = 0x1000000,
};

struct UStr { u16 len, max; gva buf; };
struct ObjAttr { u32 size; u32 root; gva name; u32 attributes; gva sd, sqos; };
struct IoStatus { u32 status, info; };
struct ClientId { u32 process, thread; };

// The ARM CONTEXT of winnt.h; also where a guest thread's registers are kept while Vindu serves its call.
struct Context {
    u32 flags;
    u32 r[13];
    u32 sp, lr, pc, cpsr;
    u32 fpscr, pad;
    u64 d[32];
    u32 bvr[8], bcr[8], wvr[1], wcr[1], pad2[2];
};
static_assert(sizeof(Context) == 0x1A0, "CONTEXT");
struct ExceptionRecord { u32 code, flags; gva next, address; u32 count; u32 info[15]; };
static_assert(sizeof(ExceptionRecord) == 80, "EXCEPTION_RECORD");

enum class OT { Event, Mutant, Semaphore, Timer, Thread, Process, Section, File, Key, Directory, Port, IoPort, Factory,
                Packet, Token, Channel, Surface, Other };  // Channel, Surface: dcomp.cpp

struct Thread;
struct Packet;
struct Obj {
    OT type;
    int refs = 1;
    wstr name;
    std::vector<Thread*> waiters;
    std::vector<Packet*> packets;
    explicit Obj(OT t) : type(t) {}
    virtual ~Obj() {}
    virtual bool ready(Thread*) { return false; }  // would a wait for it end now?
    virtual void take(Thread*) {}                  // a wait has ended by it
};

struct Event : Obj {
    bool manual, set;
    Event(bool m, bool s) : Obj(OT::Event), manual(m), set(s) {}
    bool ready(Thread*) override { return set; }
    void take(Thread*) override { if (!manual) set = false; }
};
struct Mutant : Obj {
    Thread* owner = nullptr;
    int count = 0;
    bool abandoned = false;
    Mutant() : Obj(OT::Mutant) {}
    bool ready(Thread* t) override { return !owner || owner == t; }
    void take(Thread* t) override { owner = t; count++; }
};
struct Semaphore : Obj {
    i32 count, max;
    Semaphore(i32 c, i32 m) : Obj(OT::Semaphore), count(c), max(m) {}
    bool ready(Thread*) override { return count > 0; }
    void take(Thread*) override { count--; }
};
struct Apc { gva routine; u32 a, b, c; };
struct Timer : Obj {
    bool manual, set = false, armed = false;
    u64 due = 0, period = 0;  // 100 ns of the monotonic clock
    Apc apc{};
    Thread* apcThread = nullptr;
    explicit Timer(bool m) : Obj(OT::Timer), manual(m) {}
    bool ready(Thread*) override { return set; }
    void take(Thread*) override { if (!manual) set = false; }
};
struct Completion { u32 key, apc, status, info; };
struct Factory;
struct IoPort : Obj {
    std::vector<Completion> queue;
    Factory* factory = nullptr;
    IoPort() : Obj(OT::IoPort) {}
    bool ready(Thread*) override { return !queue.empty(); }
};
struct Packet : Obj {
    Obj* target = nullptr;
    IoPort* port = nullptr;
    Completion what{};
    void (*call)(void*) = nullptr;  // Vindu's own: this instead of a completion
    void* with = nullptr;
    Packet() : Obj(OT::Packet) {}
};
struct Factory : Obj {
    IoPort* port = nullptr;
    gva start = 0;
    u32 param = 0, max = 500, min = 0, stackReserve = 0, timeoutMs = 60000;
    int total = 0, waiting = 0, pending = 0;
    bool shutdown = false;
    Factory() : Obj(OT::Factory) {}
};
struct Node;  // archive.cpp: a file or a folder in a ZIP that is laid over C:
struct File : Obj {
    int fd = -1;
    std::string host;  // the path on this device, or a name in an archive (archive.cpp)
    Node* node = nullptr;  // a folder that is in an archive too
    u64 base = 0, size = 0;  // where in fd it begins; the size of an archive's
    bool fixed = false;    // an archive's: nothing can be written to it
    wstr nt;           // the path as the guest knows it, "\Windows\System32\x.dll"
    bool dir = false, append = false, deleteOnClose = false, console = false, device = false, socket = false, sync = true;
    u64 pos = 0;
    IoPort* port = nullptr;
    u32 portKey = 0;
    std::vector<std::string> list;  // a directory being enumerated
    size_t next = 0;
    bool listed = false;
    std::string pattern;
    File() : Obj(OT::File) {}
    ~File() override;
};
struct Section : Obj {
    bool image = false;
    std::string host;
    wstr nt;
    int fd = -1;       // a file's, or anonymous memory's own
    u64 base = 0;      // where in fd it begins
    u64 size = 0;
    u32 prot = 0;
    gva fixed = 0;     // a section of Vindu's that is mapped already (NLS tables, the CSR heap)
    Section() : Obj(OT::Section) {}
    ~Section() override;
};
bool plainSection(Section* s, u64 size);
struct RegKey;
struct Key : Obj {
    RegKey* k;
    explicit Key(RegKey* k_) : Obj(OT::Key), k(k_) {}
};
struct Simple : Obj {  // tokens, directories, ports: a name and a type
    bool set = false, ofThread = false;  // (a token: of an impersonating thread)
    explicit Simple(OT t, bool th = false) : Obj(t), ofThread(th) {}
    bool ready(Thread*) override { return set; }
};

struct Shared : Obj {  // what a handle stands for that graphics and composition pass around
    enum Kind { Target, Surface, Resource, Token, Movement } kind;  // a window's root of composition, a surface of it, a shared resource of dxg.cpp, what a finger moves
    u32 id = 0;                                    // the window, or the resource
    float move[6] = {0, 0, 0, 1, 1, 1};            // a movement's offset and scale (dcomp.cpp)
    explicit Shared(Kind k, u32 i = 0) : Obj(OT::Surface), kind(k), id(i) {}
};

struct Thread : Obj {
    // --- the assembly knows these offsets (cpu_arm.S) ---
    // (they are in Regs, whose address the thread's TEB block keeps)
    struct Regs {
        Context ctx;
        u32 hostSp;
        Thread* self;
    }* regs;
    // -----------------------------------------------------
    gva teb = 0;
    u32 tid = 0;
    pthread_t host{};
    pthread_cond_t cv;
    bool exited = false, alertedById = false, alerted = false;
    // Stopping a thread (exceptions.cpp): while inCall it is on the host's side and stops on its way back (cpuCall), else a signal finds it.
    volatile bool inCall = true, stopped = false, changed = false, ping = false;
    bool impersonates = false;  // a service answering a caller, with the caller's token (the same one here)
    u32 exitStatus = ST_PENDING;
    volatile u32 suspend = 0;
    std::vector<Apc> apcs;
    std::vector<Mutant*> owned;
    gva stackBase = 0, stackLow = 0;
    Factory* worker = nullptr;
    wstr description;
    const char* call = "";
    void* recover = nullptr;  // jmp_buf of the call being served, for a bad guest pointer
    Thread() : Obj(OT::Thread) {}
    bool ready(Thread*) override { return exited; }
};

// ---- kernel.cpp: objects, handles, waits ----
extern pthread_mutex_t g_lock;
struct Lock {
    Lock();
    ~Lock();
};
Thread* self();
u32 addHandle(Obj* o);                      // takes over the caller's reference
Obj* byHandle(u32 h);                       // borrowed; g_lock held
template <class T>
T* as(u32 h, OT t) {
    Obj* o = byHandle(h);
    return o && o->type == t ? static_cast<T*>(o) : nullptr;
}
void ref(Obj* o);
void unref(Obj* o);
void signalObj(Obj* o);                     // o may have become ready: wake who waits for it
bool associate(Packet* p, IoPort* port, Obj* target, const Completion& c);
u32 waitFor(Thread* t, Obj** objs, u32 n, bool all, bool alertable, const i64* timeout);
bool deliverApcs(Thread* t, u32 status);    // sets up KiUserApcDispatcher; g_lock held
void queueApc(Thread* t, const Apc& a);
void post(IoPort* p, const Completion& c);
void feedFactory(Factory* f);
u64 now100ns();                             // monotonic
u64 systemTime();                           // FILETIME
Obj* findNamed(const wstr& name);
void setNamed(const wstr& name, Obj* o);
wstr objectName(const ObjAttr* oa);

// ---- package.cpp ----
gva packageGraph(const wstr& full, const wstr& path);

// ---- vm.cpp ----
struct Region {
    gva base;
    u32 size, prot, type;
    std::vector<u16> pages;  // the protection of each page; 0: reserved only
    wstr file;
    std::string name;        // an image's file name, for the log
};
gva vmReserve(gva want, u32 size, u32 prot, u32 type, bool commit, bool exact, gva top = 0);
u32 vmCommit(gva at, u32 size, u32 prot);
u32 vmDecommit(gva at, u32 size);
u32 vmRelease(gva base);
u32 vmReleasePart(gva at, u32 size);
u32 vmProtect(gva at, u32 size, u32 prot, u32* old);
Region* vmFind(gva a);                      // g_lock held
gva vmNextUsed(gva a);
bool vmGuardHit(gva a);
bool vmIsGuest(gva a);

// ---- pe.cpp ----
struct Image {
    gva base = 0, entry = 0;
    u32 size = 0, stackReserve = 0, stackCommit = 0, checksum = 0, headerSize = 0;
    u16 machine = 0, subsystem = 0, subMajor = 0, subMinor = 0, characteristics = 0, dllCharacteristics = 0;
    gva preferred = 0;
    bool managed = false;
};
u32 mapImage(const std::string& host, const wstr& nt, Image* out);
u32 imageInfo(int fd, Image* out, u64 base = 0);
gva exportOf(gva image, const char* name);
const u32 PID = 0x100;                      // the one process
extern bool g_tebInTls;                     // the system loses TPIDRURW: the TEB is found through the C library's block
void patchTeb(gva image, u32 size, gva room, u32 roomSize);
void patchCalls(gva image);                 // the svc stubs of ntdll and win32u become calls of cpuCallEntry
extern const char* g_marks;
extern bool g_markStacks, g_markPeek;
extern u32 g_markValue;
extern const char* g_markAfter;
void markNow(const char* said);
extern gva g_throw, g_throwHard, g_raise, g_says, g_saysWide, g_failFast;  // KernelBase's RaiseException and its like, marked with --snaps
void tellException(u32 code, u32 count, const u32* info, gva at, gva fp, gva lr);
void tellFailFast(gva record, gva fp, gva lr);
int passMark(gva pc, u32 regs[16]);
const char* nameOfAddress(gva a, char* buf, size_t n);

// ---- files.cpp, registry.cpp ----
extern std::string g_root;                  // the folder that is the phone's C:
bool hostPath(const ObjAttr* oa, std::string* host, wstr* nt, bool* parentExists, Node** node = nullptr, std::string* real = nullptr);
bool addArchive(const char* file, const std::string& prefix, const std::string& to);
Node* archiveTop();
Node* archiveFind(Node* n, const std::string& name);
const std::string& archiveName(const Node* n);
bool archiveIsFolder(const Node* n);
std::string archiveHost(const Node* n);
void archiveList(const Node* n, std::vector<std::string>* names);
int hostOpen(const std::string& host, int flags, u64* base, u64* size);
bool hostStat(const std::string& host, struct stat* st);
extern std::string g_packed;
std::string hostFile(const std::string& path);
std::vector<std::string> hostList(const std::string& folder);
extern std::vector<wstr> g_packageDirs;     // package.cpp
void registryInit();
void hivesSave();                           // the programs' own hives that have changed, to their files
void makeFolder(const std::string& path);   // of C:, "Data/Users", with all it is in
bool registryGet(const wstr& key, const wstr& value, std::vector<u8>* data);
void registrySet(const char* key, const char* value, u32 type, const void* data, u32 size);
void registrySetString(const char* key, const char* value, const char* text);
void registrySetDword(const char* key, const char* value, u32 v);
extern std::string g_zone;                  // zone.cpp: --zone, "<Windows' name of the time zone>,<minutes east of Greenwich now>"
void zoneInit(u8* sharedPage);
u32 zoneInformation(bool dynamic, u8* o, u32 room, gva len);
bool condWait(Thread* t, u64 deadline);     // kernel.cpp: until somebody signals the thread; false when the deadline (now100ns) has come. g_lock held
void trustInit();                           // trust.cpp: the authorities that the phone trusts, into the registry

// ---- process.cpp ----
struct Start {
    wstr exe, args;
    std::string log;
};
int runProcess(const Start& s);
Thread* createThread(gva start, u32 param, u32 stackReserve, bool suspended, Factory* worker);
extern gva g_peb, g_ntdll;
extern Thread* g_main;
extern std::vector<Thread*> g_threads;           // the living ones; g_lock
[[noreturn]] void endProcess(u32 status);
[[noreturn]] void endThread(Thread* t, u32 status);

// ---- calls.cpp ----
struct Args {
    Thread* t;
    u32 operator[](int i) const {
        const Context& c = t->regs->ctx;
        return i < 4 ? c.r[i] : G<u32>(c.sp)[i - 4];
    }
};
typedef u32 (*Handler)(Args a);
File* socketOpen(const wstr& name, gva attributes, u32 length, u32* status);  // net.cpp
u32 socketControl(Args a, File* f);
u32 socketRead(Args a, File* f, bool out);
u32 socketCancel(File* f, gva status);
void socketModes(File* f, u32 modes);
u32 alpcSend(Thread* t, u32 port, u32 flags, gva message);  // alpc.cpp
struct Register {
    Register(const char* name, Handler h);
};
#define SYS(name)                              \
    static u32 sys_##name(Args a);             \
    static Register reg_##name(#name, sys_##name); \
    static u32 sys_##name([[maybe_unused]] Args a)
void nameCall(u32 number, const char* name);
enum : u32 { RET_CONTEXT = 0x7E57C0DE };    // a handler's answer: the registers are to be loaded whole

// ---- exceptions.cpp, cpu_arm.S ----
void signalsInit();
void signalsThread();
void stopThread(Thread* t);                  // counts one more; back when it stands. g_lock held
void letThread(Thread* t);
void backToGuest(Thread* t);                // the way out of a call: waits there while the thread is to stand
void passBarrier(Thread* me);               // every other thread sees what was written before
void raiseGuest(Thread* t, const ExceptionRecord& r);  // the next instruction is KiUserExceptionDispatcher's
extern "C" void cpuCallEntry();
extern "C" void cpuCallEntryTls();
enum { TEB_SLOT = 7 };                      // the word of the C library's thread block that is ART's, which is not here
extern "C" [[noreturn]] void cpuLoad(const Context* c);
extern "C" void cpuEnter(Thread::Regs* r);

// ---- log ----
extern int g_trace;
extern bool g_debugged;                          // --debugged: the program is told that a debugger is there
extern bool g_loaderSnaps;                       // --ldr: the loader's own messages, very many
extern bool g_snaps;                             // the loader tells what it does
void logf(const char* fmt, ...) __attribute__((format(printf, 1, 2)));
std::string narrow(const wstr& s);
std::string narrow(const UStr* s);
wstr wide(const char* s);
wstr lower(wstr s);
inline wstr text(const UStr* s) { return s && s->buf ? wstr(G<char16_t>(s->buf), s->len / 2) : wstr(); }
