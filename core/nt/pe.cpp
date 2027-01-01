// Windows' executables: mapped as the kernel maps them (headers, sections, relocations), with ntdll's and win32u's
// system calls turned to Vindu.
#include <fcntl.h>
#include <sched.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <unordered_map>

#include "nt.h"

#pragma pack(push, 1)
struct FileHeader { u16 machine, sections; u32 time, symbols, symbolCount; u16 optSize, characteristics; };
struct Opt32 {
    u16 magic; u8 lmaj, lmin; u32 code, idata, udata, entry, baseCode, baseData, imageBase, sectAlign, fileAlign;
    u16 osMaj, osMin, imgMaj, imgMin, subMaj, subMin; u32 win32, imageSize, headerSize, checksum;
    u16 subsystem, dllChar; u32 stackReserve, stackCommit, heapReserve, heapCommit, loader, dirCount;
    struct { u32 rva, size; } dir[16];
};
struct SectionHeader { char name[8]; u32 vsize, rva, rawSize, raw, relocs, lines; u16 nrelocs, nlines; u32 flags; };
struct ExportDir { u32 flags, time; u16 maj, min; u32 name, base, funcs, names, funcRva, nameRva, ordRva; };
#pragma pack(pop)

static bool headers(const u8* p, size_t n, const FileHeader** fh, const Opt32** oh) {
    if (n < 0x40 || p[0] != 'M' || p[1] != 'Z') return false;
    u32 pe = *reinterpret_cast<const u32*>(p + 0x3C);
    if (pe > n || pe + 24 + sizeof(Opt32) > n || memcmp(p + pe, "PE\0\0", 4)) return false;
    *fh = reinterpret_cast<const FileHeader*>(p + pe + 4);
    *oh = reinterpret_cast<const Opt32*>(p + pe + 24);
    return (*oh)->magic == 0x10B;
}

static void describe(const FileHeader* fh, const Opt32* oh, Image* o) {
    o->size = (oh->imageSize + 0xFFF) & ~0xFFFu;
    o->entry = oh->entry;
    o->preferred = oh->imageBase;
    o->stackReserve = oh->stackReserve;
    o->stackCommit = oh->stackCommit;
    o->checksum = oh->checksum;
    o->headerSize = oh->headerSize;
    o->machine = fh->machine;
    o->subsystem = oh->subsystem;
    o->subMajor = oh->subMaj;
    o->subMinor = oh->subMin;
    o->characteristics = fh->characteristics;
    o->dllCharacteristics = oh->dllChar;
    o->managed = oh->dirCount > 14 && oh->dir[14].rva;
}

u32 imageInfo(int fd, Image* o, u64 base) {
    u8 head[0x1000];
    ssize_t n = pread64(fd, head, sizeof head, base);
    const FileHeader* fh;
    const Opt32* oh;
    if (n <= 0 || !headers(head, n, &fh, &oh)) return ST_INVALID_IMAGE;
    if (fh->machine != 0x1C4 && fh->machine != 0x14C) return ST_INVALID_IMAGE;
    describe(fh, oh, o);
    if (fh->machine != 0x1C4 && !o->managed) return ST_INVALID_IMAGE;
    return ST_OK;
}

static u32 movImm(const u16* p) {  // the 16 bits a Thumb-2 MOVW or MOVT carries
    return (p[0] & 0xF) << 12 | (p[0] >> 10 & 1) << 11 | (p[1] >> 12 & 7) << 8 | (p[1] & 0xFF);
}
static void setMovImm(u16* p, u32 v) {
    p[0] = (p[0] & 0xFBF0) | (v >> 12 & 0xF) | (v >> 11 & 1) << 10;
    p[1] = (p[1] & 0x8F00) | (v >> 8 & 7) << 12 | (v & 0xFF);
}

static void relocate(gva base, const Opt32* oh, u32 delta) {
    if (oh->dirCount <= 5 || !oh->dir[5].rva) return;
    gva at = base + oh->dir[5].rva, end = at + oh->dir[5].size;
    while (at + 8 <= end) {
        u32 page = G<u32>(at)[0], size = G<u32>(at)[1];
        if (size < 8) break;
        for (gva e = at + 8; e + 2 <= at + size; e += 2) {
            u16 v = *G<u16>(e);
            gva t = base + page + (v & 0xFFF);
            switch (v >> 12) {
            case 3: {
                u32 x;
                memcpy(&x, G<void>(t), 4);
                x += delta;
                memcpy(G<void>(t), &x, 4);
                break;
            }
            case 5: case 7: {  // ARM_MOV32 is Thumb's too in what link.exe writes for Windows on ARM
                u16* p = G<u16>(t);
                u32 x = movImm(p) | movImm(p + 2) << 16;
                x += delta;
                setMovImm(p, x & 0xFFFF);
                setMovImm(p + 2, x >> 16);
                break;
            }
            }
        }
        at += size;
    }
}

static std::string fileName(const std::string& p) {
    size_t s = p.rfind('/');
    return s == std::string::npos ? p : p.substr(s + 1);
}

// --at <file>, lines "<dll> <hex rva>": marks which tell, once each, that a thread has come by. tools/path.sh makes them.
const char* g_marks;
bool g_markStacks, g_markPeek;  // --at-stacks, --at-peek
gva g_throw, g_throwHard, g_raise, g_says, g_saysWide, g_failFast;  // the first two are .NET Native's, of mrt100_app.dll
u32 g_markValue;    // --at-value <hex>: only the marks passed with this in one of r0-r7 tell, and all of them once
static std::unordered_map<gva, u16> g_marked;
static std::atomic_flag g_marking = ATOMIC_FLAG_INIT;  // (a mutex is not for a signal)
struct Marking {
    Marking() { while (g_marking.test_and_set(std::memory_order_acquire)) sched_yield(); }
    ~Marking() { g_marking.clear(std::memory_order_release); }
};
static void setMarks(gva base, u32 size, const std::string& low) {
    static std::map<std::string, std::vector<u32>> all;
    static bool read;
    if (!read) {
        read = true;
        FILE* f = fopen(g_marks, "r");
        char line[120];
        std::string last;
        std::vector<u32>* v = nullptr;
        while (f && fgets(line, sizeof line, f)) {
            char* space = strchr(line, ' ');
            if (!space) continue;
            *space = 0;
            if (!v || last != line) v = &all[last = line];
            v->push_back(strtoul(space + 1, nullptr, 16));
        }
        if (f) fclose(f);
    }
    auto it = all.find(low);
    if (it == all.end()) return;
    Marking hold;
    g_marked.reserve(g_marked.size() + it->second.size());
    for (u32 rva : it->second) {
        u16* p = G<u16>(base + rva);
        if (rva + 2 > size || *p == 0xDEB1) continue;
        g_marked[base + rva] = *p;
        *p = 0xDEB1;
    }
}
const char* g_markAfter;  // --at-after <text>: the marks are not there until one of Vindu's DLLs has said this
struct ToMark { std::string low; gva base; u32 size; };
static std::vector<ToMark> g_toMark;
void markNow(const char* said) {
    if (!g_markAfter || !strstr(said, g_markAfter)) return;
    g_markAfter = nullptr;
    for (auto& t : g_toMark) {
        mprotect(reinterpret_cast<void*>(t.base), t.size, PROT_READ | PROT_WRITE | PROT_EXEC);
        setMarks(t.base, t.size, t.low);
        __builtin___clear_cache(G<char>(t.base), G<char>(t.base + t.size));
    }
}
int passMark(gva pc, u32 regs[16]) {  // from the signal. 1: the instruction is itself again; 2: a function's push, done here, and the mark stays
    Marking hold;
    auto it = g_marked.find(pc);
    if (it == g_marked.end()) return 0;
    u32 list = g_markValue && pc != g_throw && pc != g_throwHard && pc != g_raise && pc != g_failFast && pc != g_says && pc != g_saysWide ? 0 : it->second == 0xE92D ? *G<u16>(pc + 2) : (it->second & 0xFE00) == 0xB400 ? (it->second & 0xFF) | (it->second & 0x100) << 6 : 0;
    if (list) {
        for (int i = 15; i >= 0; i--)
            if (list >> i & 1) *G<u32>(regs[13] -= 4) = regs[i];
        regs[15] += it->second == 0xE92D ? 4 : 2;
        return 2;
    }
    mprotect(reinterpret_cast<void*>(pc & ~0xFFFu), 0x1000, PROT_READ | PROT_WRITE | PROT_EXEC);
    *G<u16>(pc) = it->second;
    __builtin___clear_cache(G<char>(pc), G<char>(pc + 2));
    return 1;
}

u32 mapImage(const std::string& host, const wstr& nt, Image* o) {
    u64 from, size;
    int fd = hostOpen(host, O_RDONLY, &from, &size);
    if (fd < 0) return ST_NAME_NOT_FOUND;
    u32 st = imageInfo(fd, o, from);
    if (st) {
        close(fd);
        return st;
    }
    u32 room = g_tebInTls ? (o->size / 64 + 0x1FFF) & ~0xFFFu : 0;  // for what patchTeb adds, behind the image
    gva base = vmReserve(o->preferred, o->size + room, PG_XWC, MEM_IMAGE_, false, true);
    if (!base) base = vmReserve(0, o->size + room, PG_XWC, MEM_IMAGE_, false, false);
    if (!base) {
        close(fd);
        return ST_NO_MEMORY;
    }
    o->base = base;
    vmCommit(base, o->size, PG_RW);
    pread64(fd, G<void>(base), o->headerSize, from);
    const FileHeader* fh;
    const Opt32* oh;
    headers(G<u8>(base), o->size, &fh, &oh);
    const SectionHeader* sh = reinterpret_cast<const SectionHeader*>(reinterpret_cast<const u8*>(oh) + fh->optSize);
    for (int i = 0; i < fh->sections; i++) {
        u32 n = sh[i].vsize ? std::min(sh[i].rawSize, (sh[i].vsize + 0xFFF) & ~0xFFFu) : sh[i].rawSize;
        if (sh[i].rva + n > o->size || !n) continue;
        if (pread64(fd, G<void>(base + sh[i].rva), n, from + sh[i].raw) < 0) logf("vindu: %s: a section cannot be read", host.c_str());
    }
    close(fd);
    if (base != o->preferred) {
        relocate(base, oh, base - o->preferred);
        const_cast<Opt32*>(oh)->imageBase = base;
    }
    Region* r = vmFind(base);
    r->file = nt;
    r->name = host[0] == 1 ? narrow(nt.substr(nt.rfind(u'\\') + 1)) : fileName(host);
    std::string low = narrow(lower(wide(r->name.c_str())));
    if (low == "ntdll.dll" || low == "win32u.dll" || exportOf(base, "NtVinduLog")) patchCalls(base);
    if (room) {
        vmCommit(base + o->size, room, PG_RW);
        patchTeb(base, o->size, base + o->size, room);
        vmProtect(base + o->size, room, PG_RX, nullptr);
    }
    if (low == "sechost.dll") {
        // Every security descriptor in words makes it ask lsass.exe for the domain, in vain and at length: "it does not answer" at once.
        if (u16* p = G<u16>(exportOf(base, "LsaLookupOpenLocalPolicy") & ~1u)) {
            static const u16 no[] = {0xF240, 0x0017, 0xF2CC, 0x0002, 0x4770};  // movw r0, #0x17; movt r0, #0xC002; bx lr
            memcpy(p, no, sizeof no);
        }
    }
    if (low == "windows.ui.xaml.dll") {
        // A text box takes its letters from the text service (TSF3) or from the window's messages; the second is how they come from
        // Android's keyboard, and a phone's text service is not here. Which it is, is a feature that Windows has switched on:
        // "movs r3, #1; strb.w r3, [r4, #0x1b0]" in the text box's constructor gets a 0.
        static const u8 on[] = {0x01, 0x23, 0x84, 0xF8, 0xB0, 0x31};
        u8 *from = G<u8>(base), *end = from + o->size, *found = nullptr;
        int n = 0;
        for (u8* p = from; (p = static_cast<u8*>(memmem(p, end - p, on, sizeof on))); p++) found = p, n++;
        if (n == 1) *found = 0;
        else logf("vindu: the text boxes of this XAML are not known (%d)", n);
        // The other keys (arrows, Backspace) come to it from CoreWindow's KeyDown and KeyUp, unless features 0x18 and 0x40 are there:
        // then the shell's text service is to hand them over. "if (has(0x18) || has(0x40)) skip" loses both of its jumps.
        for (u8* p = from; p + 20 <= end && (p = static_cast<u8*>(memmem(p, end - p, "\x18\x20", 2))); p++) {
            if (p + 20 > end || memcmp(p + 6, "\x00\x28", 2) || p[9] != 0xD1 || memcmp(p + 10, "\x40\x20", 2) || memcmp(p + 16, "\x00\x28", 2) || p[19] != 0xD1) continue;
            p[8] = p[18] = 0x00, p[9] = p[19] = 0xBF;  // nop
            break;
        }
    }
    static gva packageOf;
    if (low == "vindurt.dll") packageOf = exportOf(base, "VinduPackageOf");
    if (low == "mrmcorer.dll" && packageOf) {
        // Where the resources of another package are, a framework's (Microsoft.UI.Xaml), it asks StateRepository, a service. Vindu's own answer
        // (guest/vindurt/packages.cpp) takes the place of the function that asks: push.w; add.w; bl; sub sp; strd r1, r0, [sp, #0x4c]; ldr r1; mov r8, r3
        u8 *from = G<u8>(base), *end = from + o->size;
        static const u8 look[] = {0xCD, 0xE9, 0x13, 0x10};
        bool done = false;
        for (u8* p = from + 16; p + 10 <= end && (p = static_cast<u8*>(memmem(p, end - p, look, sizeof look))); p++) {
            u8* f = p - 14;
            if (p[5] != 0x49 || p[6] != 0x98 || p[7] != 0x46 || f[0] != 0x2D || f[1] != 0xE9 || (reinterpret_cast<uintptr_t>(f) & 3)) continue;
            const u32 go[2] = {0xF000F8DF, packageOf | 1};  // ldr.w pc, [pc, #0]
            memcpy(f, go, sizeof go);
            done = true;
            break;
        }
        if (!done) logf("vindu: this MrmCoreR.dll is not known");
    }
    if (g_snaps && low == "kernelbase.dll" && (g_raise = exportOf(base, "RaiseException") & ~1u)) {
        Marking hold;
        g_says = exportOf(base, "OutputDebugStringA") & ~1u;
        g_saysWide = exportOf(base, "OutputDebugStringW") & ~1u;
        g_failFast = exportOf(base, "RaiseFailFastException") & ~1u;
        for (gva f : {g_raise, g_says, g_saysWide, g_failFast})
            if (f) g_marked[f] = *G<u16>(f), *G<u16>(f) = 0xDEB1;
    }
    if (g_snaps && low == "mrt100_app.dll") {
        Marking hold;
        g_throw = exportOf(base, "RhThrowEx") & ~1u;
        g_throwHard = exportOf(base, "RhThrowHwEx") & ~1u;
        for (gva f : {g_throw, g_throwHard})
            if (f && *G<u16>(f) == 0xE92D) g_marked[f] = *G<u16>(f), *G<u16>(f) = 0xDEB1;
    }
    if (g_marks && !g_markAfter) setMarks(base, o->size, low);
    else if (g_marks) g_toMark.push_back({low, base, o->size});
    vmProtect(base, o->headerSize, PG_R, nullptr);
    for (int i = 0; i < fh->sections; i++) {
        u32 f = sh[i].flags, n = std::max(sh[i].vsize, sh[i].rawSize);
        bool x = f & 0x20000000, w = f & 0x80000000;
        if (n && sh[i].rva + n <= ((o->size + 0xFFF) & ~0xFFFu))
            vmProtect(base + sh[i].rva, n, x ? (w ? PG_XWC : PG_RX) : (w ? PG_WC : PG_R), nullptr);
    }
    o->entry = o->entry ? base + o->entry : 0;
    if (g_trace) logf("vindu: %s at %08x, %u KB%s", r->name.c_str(), base, o->size >> 10, base != o->preferred ? ", moved" : "");
    return ST_OK;
}

bool g_tebInTls;

static void branch(gva at, gva to) {  // B.W, 16 MB either way
    i32 d = static_cast<i32>(to - at - 4);
    u32 s = d < 0, j1 = !((d >> 23 & 1) ^ s), j2 = !((d >> 22 & 1) ^ s);
    u16* p = G<u16>(at);
    p[0] = 0xF000 | s << 10 | (d >> 12 & 0x3FF);
    p[1] = 0x9000 | j1 << 13 | j2 << 11 | (d >> 1 & 0x7FF);
}

// Code of a very big library (Telegram's is 43 MB) is too far from what stands behind it. But the register is about to change anyway, so it can take
// a short address first: "movw rX, #stub; bx rX" has the place of the read and of the load that follows it, and its stubs are below 64 KB,
// where Android lets a program have memory from 32 KB on and Windows has none. False: there is no room, or something else follows.
static bool shortWay(gva p) {
    static gva at, end;
    if (!end) {
        void* m = mmap(reinterpret_cast<void*>(0x8000), 0x8000, PROT_READ | PROT_WRITE | PROT_EXEC, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        if (m == reinterpret_cast<void*>(0x8000)) at = 0x8000, end = 0x10000;
        else {
            if (m != MAP_FAILED) munmap(m, 0x8000);
            at = end = 1;
        }
    }
    u16* c = G<u16>(p);
    u32 r = c[1] >> 12;
    if (at + 20 > end || (c[2] & 0xF800) != 0x6800 || (c[2] >> 3 & 7) != r) return false;  // ldr rY, [rX, #n]
    u16* o = G<u16>(at);
    o[0] = 0xEE1D;  // as below
    o[1] = r << 12 | 0x0F70;
    o[2] = 0xF8D0 | r;
    o[3] = r << 12 | TEB_SLOT * 4;
    o[4] = c[2];
    o[5] = 0xBF00;  // nop
    o[6] = 0xF8DF;  // ldr.w pc, [pc, #0]
    o[7] = 0xF000;
    *G<u32>(at + 16) = (p + 6) | 1;
    __builtin___clear_cache(G<char>(at), G<char>(at + 20));
    u32 to = at | 1;
    c[0] = 0xF240 | (to >> 11 & 1) << 10 | to >> 12;  // movw rX, #to
    c[1] = (to >> 8 & 7) << 12 | r << 8 | (to & 0xFF);
    c[2] = 0x4700 | r << 3;  // bx rX
    at += 20;
    return true;
}

// Every "mrc p15, 0, rX, c13, c0, 2" of the image's code goes to three instructions of its own behind the image: the C
// library's thread block, the TEB out of it, and back. Windows' compilers never put it into an IT block.
void patchTeb(gva image, u32 size, gva room, u32 roomSize) {
    const FileHeader* fh;
    const Opt32* oh;
    if (!headers(G<u8>(image), size, &fh, &oh)) return;
    const SectionHeader* sh = reinterpret_cast<const SectionHeader*>(reinterpret_cast<const u8*>(oh) + fh->optSize);
    gva at = room;
    int n = 0, far = 0, left = 0;
    for (int i = 0; i < fh->sections; i++) {
        if (!(sh[i].flags & 0x20000000)) continue;
        gva from = image + sh[i].rva, to = from + std::min(sh[i].vsize, sh[i].rawSize);
        for (gva p = from; p + 4 <= to; p += 2) {
            u16* c = G<u16>(p);
            if (c[0] != 0xEE1D || (c[1] & 0x0FFF) != 0x0F50 || c[1] >> 12 == 15) continue;
            u32 r = c[1] >> 12;
            if (at + 12 > room + roomSize || at - p >= 0xFFFFF0) {
                if (shortWay(p)) far++;
                else c[0] = 0xF7F0, c[1] = 0xA7E0 | r, left++;  // udf.w #0x7e0 + r: the handler of signals reads it (exceptions.cpp)
                p += 2;
                continue;
            }
            u16* o = G<u16>(at);
            o[0] = 0xEE1D;  // mrc p15, 0, rX, c13, c0, 3
            o[1] = r << 12 | 0x0F70;
            o[2] = 0xF8D0 | r;  // ldr.w rX, [rX, #TEB_SLOT * 4]
            o[3] = r << 12 | TEB_SLOT * 4;
            branch(at + 8, p + 4);
            branch(p, at);
            at += 12;
            n++;
            p += 2;
        }
    }
    if (g_trace || far || left) logf("vindu: %d reads of the TEB redirected, %d by the short way, %d left to a signal", n, far, left);
}

template <class F>
static void eachExport(gva image, F f) {
    const FileHeader* fh;
    const Opt32* oh;
    if (!headers(G<u8>(image), 0x1000, &fh, &oh) || !oh->dir[0].rva) return;
    const ExportDir* e = G<ExportDir>(image + oh->dir[0].rva);
    const u32* fn = G<u32>(image + e->funcRva);
    const u32* nm = G<u32>(image + e->nameRva);
    const u16* od = G<u16>(image + e->ordRva);
    for (u32 i = 0; i < e->names; i++)
        if (f(G<char>(image + nm[i]), image + fn[od[i]])) return;
}

gva exportOf(gva image, const char* name) {
    gva r = 0;
    eachExport(image, [&](const char* n, gva a) { return !strcmp(n, name) ? (r = a, true) : false; });
    return r;
}

void patchCalls(gva image) {
    int n = 0;
    eachExport(image, [&](const char* name, gva a) {
        if (!(a & 1)) return false;
        u16* p = G<u16>(a & ~1u);
        // mov.w ip, #n (a modified immediate) or movw ip, #n; svc #1; bx lr; and zeros to the next 16 bytes
        bool movw = (p[0] & 0xFBF0) == 0xF240, mov = (p[0] & 0xFBEF) == 0xF04F;
        if ((!movw && !mov) || (p[1] >> 8 & 0xF) != 12 || p[2] != 0xDF01 || p[3] != 0x4770) return false;
        u32 number;
        if (movw) {
            number = movImm(p);
        } else {
            u32 i = (p[0] >> 10 & 1) << 11 | (p[1] >> 12 & 7) << 8 | (p[1] & 0xFF);
            u32 b = i & 0xFF;
            if (i >> 10) {
                u32 rot = i >> 7, v = 0x80 | (i & 0x7F);
                number = v >> rot | v << (32 - rot);
            } else {
                number = (i >> 8 & 3) == 0 ? b : (i >> 8 & 3) == 1 ? b << 16 | b : (i >> 8 & 3) == 2 ? b << 24 | b << 8 : b * 0x01010101;
            }
        }
        if (name[0] == 'N' && name[1] == 't') nameCall(number, name);
        p[2] = 0xF8DF;  // ldr.w pc, [pc, #0]: the stub is at a multiple of 16, the word 8 bytes on
        p[3] = 0xF000;
        gva entry = H(reinterpret_cast<void*>(g_tebInTls ? cpuCallEntryTls : cpuCallEntry)) | 1;
        memcpy(p + 4, &entry, 4);
        n++;
        return false;
    });
    logf("vindu: %d system calls of the module at %08x are Vindu's", n, image);
}

const char* nameOfAddress(gva a, char* buf, size_t n) {
    Region* r = vmFind(a);
    if (!r || r->type != MEM_IMAGE_) {
        snprintf(buf, n, "%08x", a);
        return buf;
    }
    const char* best = nullptr;
    gva at = 0;
    eachExport(r->base, [&](const char* nm, gva e) {
        e &= ~1u;
        if (e <= (a & ~1u) && e > at) at = e, best = nm;
        return false;
    });
    if (best) snprintf(buf, n, "%s!%s+%x (%x)", r->name.c_str(), best, (a & ~1u) - at, a - r->base);
    else snprintf(buf, n, "%s+%x", r->name.c_str(), a - r->base);
    return buf;
}
