// vindu-run: one Windows program in this process.
//
//   vindu-run --root <folder that is C:> [-t|-tt] [-s call] [--package <full name>!<app>] 'C:\path\program.exe' [arguments]
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "host.h"
#include "nt.h"

extern const char* g_stackOf;
void setPackage(const wstr& full, const wstr& appId, const wstr& entry);

void guestStack(u32 fp, u32 lr);
void showThread(Thread* t);  // exceptions.cpp
static int g_dumpAfter;
static void* dumpThread(void*) {  // --dump <seconds>: where every thread is by then; and the end
    sleep(g_dumpAfter);
    Lock l;
    for (Thread* t : g_threads) {
        if (t->inCall) logf("[%x] waits in %s%s%s", t->tid, t->call, t->description.empty() ? "" : ", ", narrow(t->description).c_str());
        else {
            logf("[%x] runs", t->tid);
            for (int i = 0; i < 3; i++) showThread(t), usleep(50000);
            continue;
        }
        guestStack(t->regs->ctx.r[11], t->regs->ctx.lr);
    }
    _exit(99);
}

static const char* g_frames;  // --frames <folder>: what the program shows, as BMP: the first ones and the last
static void saveFrame(const u8* bits, u32 stride, u32 width, u32 height) {
    static u32 n;
    std::string name = std::string(g_frames) + "/" + (n < 12 ? std::to_string(n) : "last") + ".bmp";
    n++;
    FILE* f = fopen(name.c_str(), "wb");
    if (!f) return;
    u32 size = width * 4 * height;
    u8 h[54] = {'B', 'M'};
    auto put = [&](int at, u32 v) { memcpy(h + at, &v, 4); };
    put(2, 54 + size), put(10, 54), put(14, 40), put(18, width), put(22, -height), put(26, 1 | 32 << 16), put(34, size);
    fwrite(h, 1, 54, f);
    for (u32 y = 0; y < height; y++) fwrite(bits + y * stride, 1, width * 4, f);
    fclose(f);
}

int main(int argc, char** argv) {
    Start s;
    int i = 1;
    for (; i < argc && argv[i][0] == '-'; i++) {
        if (!strcmp(argv[i], "--root") && i + 1 < argc) g_root = argv[++i];
        else if (!strcmp(argv[i], "--host") && i + 1 < argc) linkTo(atoi(argv[++i]));
        else if (!strcmp(argv[i], "--screen") && i + 1 < argc) sscanf(argv[++i], "%ux%u@%u", &g_host.width, &g_host.height, &g_host.dpi);  // 720x1280@192
        else if (!strcmp(argv[i], "--packed") && i + 1 < argc) g_packed = argv[++i];
        else if (!strcmp(argv[i], "--zone") && i + 1 < argc) g_zone = argv[++i];
        else if (!strcmp(argv[i], "--zip") && i + 3 < argc) {  // <file, or fd:number> <folder in it, "assets/app/"> <folder of C:>
            if (!addArchive(argv[i + 1], argv[i + 2], argv[i + 3])) logf("vindu: %s cannot be read", argv[i + 1]);
            i += 3;
        }
        else if (!strcmp(argv[i], "-t")) g_trace = 1;
        else if (!strcmp(argv[i], "--snaps")) g_snaps = true;
        else if (!strcmp(argv[i], "--debugged")) g_debugged = true;
        else if (!strcmp(argv[i], "--ldr")) g_snaps = g_loaderSnaps = true;
        else if (!strcmp(argv[i], "--dump") && i + 1 < argc) g_dumpAfter = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--at") && i + 1 < argc) g_marks = argv[++i];
        else if (!strcmp(argv[i], "--at-after") && i + 1 < argc) g_markAfter = argv[++i];
        else if (!strcmp(argv[i], "--at-value") && i + 1 < argc) g_markValue = strtoul(argv[++i], nullptr, 16);
        else if (!strcmp(argv[i], "--at-stacks")) g_markStacks = true;
        else if (!strcmp(argv[i], "--at-peek")) g_markPeek = true;
        else if (!strcmp(argv[i], "--frames") && i + 1 < argc) g_frames = argv[++i], g_host.present = saveFrame;
        else if (!strcmp(argv[i], "--teb-in-tls")) g_tebInTls = true;  // as on an old kernel, for the tests
        else if (!strcmp(argv[i], "-tt")) g_trace = 2;
        else if (!strcmp(argv[i], "-s") && i + 1 < argc) g_stackOf = argv[++i];
        else if (!strcmp(argv[i], "--package") && i + 1 < argc) {  // <full name>!<application>!<entry point>
            std::string p = argv[++i];
            size_t e = p.find('!'), f = e == std::string::npos ? e : p.find('!', e + 1);
            setPackage(wide(p.substr(0, e).c_str()), wide(e == std::string::npos ? "App" : p.substr(e + 1, f - e - 1).c_str()),
                       wide(f == std::string::npos ? "" : p.c_str() + f + 1));
        }
        else break;
    }
    if (g_root.empty() || i >= argc) {
        fprintf(stderr, "usage: vindu-run --root <folder that is C:> [-t|-tt] [-s call] [--package <full name>!<app>] 'C:\\path\\program.exe' [arguments]\n");
        return 2;
    }
    if (g_packed.empty()) g_packed = g_root + "/../packed";
    s.exe = wide(argv[i++]);
    for (; i < argc; i++) s.args += (s.args.empty() ? u"" : u" ") + wide(argv[i]);
    if (g_dumpAfter) {
        pthread_t t;
        pthread_create(&t, nullptr, dumpThread, nullptr);
    }
    return runProcess(s);
}
