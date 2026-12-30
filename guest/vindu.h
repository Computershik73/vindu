/* What Vindu's own Windows DLLs ask of Vindu: system calls beside Windows' (stubs in vindu.asm, core/nt/host.cpp). */
#pragma once
#include <windows.h>

typedef struct { LONG width, height, dpi, refresh; } VINDU_SCREEN;
typedef struct {
    UINT kind;                 /* 1 pointer down, 2 update, 3 up, 4 key down, 5 key up, 6 character, 7 size, 8 back, 9 pause, 10 resume, 11 the keyboard covers y points at the bottom */
    UINT id;                   /* the pointer's, or the key */
    LONG x, y;
    UINT time, flags;
} VINDU_INPUT;

#ifdef __cplusplus
extern "C" {
#endif
LONG NTAPI NtVinduLog(const char *text);
LONG NTAPI NtVinduScreen(VINDU_SCREEN *s);
LONG NTAPI NtVinduInput(VINDU_INPUT *i);            /* waits for the next one */
LONG NTAPI NtVinduPresent(const void *bits, UINT stride, UINT width, UINT height);  /* BGRA, the whole screen */
LONG NTAPI NtVinduAppId(WCHAR *id, UINT chars);     /* the application's id in its package, "App" */
LONG NTAPI NtVinduTell(UINT kind, UINT a, UINT b);  /* to who shows the program: 4 Back was pressed and the app wants nothing of it, 5 show (a = 1) or hide the keyboard; the core itself: 6 keep the screen on (a = 1) or no more */
LONG NTAPI NtVinduSound(const void *frames, UINT n, UINT *behind);  /* n frames of two 16-bit numbers, 48000 a second; comes back when there is room for them. behind: how many the ear has yet to hear. Of nothing: the sound rests */
LONG NTAPI NtVinduResolve(const char *name, UINT family, void *addresses, UINT room, UINT *count);  /* the addresses of a name, 16 bytes each, of 4 or 6 (family): waits for the answer; 0: there are some */
typedef struct { UINT flags; BYTE four[4], six[16]; UINT count; } VINDU_NET;  /* 1 there is an address of the fourth protocol, 2 of the sixth, 4 the connection costs money, 8 it is a mobile one; count: how often it has been another */
LONG NTAPI NtVinduNet(VINDU_NET *n, UINT count);    /* waits while the count is this one; 0: does not wait */
LONG NTAPI NtVinduVault(UINT what, void *data, UINT size, UINT *used);  /* the app's passwords, kept sealed: 0 reads them, 1 writes them */
void __cdecl vlog(const char *fmt, ...);
#ifdef __cplusplus
}
#endif
