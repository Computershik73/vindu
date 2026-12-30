/* Loads and stores of several words at an odd address, which Windows carries out though the processor does not: 9 is right. */
#include <windows.h>
#include <arm_neon.h>
#pragma optimize("", off)
int _fltused;
static __declspec(align(8)) BYTE g_b[64];
int start(void) {
    BYTE *p = g_b + 2;                          /* (the compiler believes these pointers, and takes LDRD, STRD, LDM and VLDR for them) */
    volatile unsigned __int64 *q = (unsigned __int64 *)p;
    volatile double *d = (double *)(g_b + 18);
    typedef struct { int a, b, c, d; } Four;
    Four f, *g = (Four *)(g_b + 34);
    int i, ok = 0;
    for (i = 0; i < 64; i++) g_b[i] = (BYTE)i;
    if (*q == 0x0908070605040302ull) ok++;
    *q = 0x1122334455667788ull;
    if (g_b[2] == 0x88 && g_b[9] == 0x11 && g_b[10] == 10) ok += 2;
    f = *g;
    if (f.a == 0x25242322 && f.d == 0x31302f2e) ok += 2;
    f.b = 0x01020304;
    *g = f;
    if (g_b[38] == 4 && g_b[41] == 1 && g_b[42] == 42) ok += 2;
    *d = 1.0;
    if (*d == 1.0 && g_b[25] == 0x3F && g_b[24] == 0xF0) ok += 2;
    ExitProcess(ok);
}
