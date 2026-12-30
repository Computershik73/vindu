/* Says whether the sound device is right: a second of 440 Hz through WASAPI, as Windows' players do it. 7 is right; what was heard is for
   tools/host.py to say. */
#define COBJMACROS
#define INITGUID
#include <windows.h>
#include <mmdeviceapi.h>
#include <audioclient.h>

DEFINE_GUID(CLSID_Enumerator, 0xBCDE0395, 0xE52F, 0x467C, 0x8E, 0x3D, 0xC4, 0x57, 0x92, 0x91, 0x69, 0x2E);
DEFINE_GUID(IID_Enumerator, 0xA95664D2, 0x9614, 0x4F35, 0xA7, 0x46, 0xDE, 0x8D, 0xB6, 0x36, 0x17, 0xE6);
DEFINE_GUID(IID_Client, 0x1CB9AD4C, 0xDBFA, 0x4c32, 0xB1, 0x78, 0xC2, 0xF5, 0x68, 0xA7, 0x03, 0xB2);
DEFINE_GUID(IID_Render, 0xF294ACFC, 0x3146, 0x4483, 0xA7, 0xBF, 0xAD, 0xDC, 0xA7, 0xC2, 0x60, 0xE2);
DEFINE_GUID(IID_Clock, 0xCD63314F, 0x3FBA, 0x4a1b, 0x81, 0x2C, 0xEF, 0x96, 0x35, 0x87, 0x28, 0xE7);
int _fltused;

static int play(void) {
    IMMDeviceEnumerator *e;
    IMMDevice *d;
    IAudioClient *c;
    IAudioRenderClient *r;
    IAudioClock *k;
    WAVEFORMATEX *f;
    HANDLE ready = CreateEventW(NULL, FALSE, FALSE, NULL);
    UINT32 size, there, n, i, done = 0;
    UINT64 at = 0, rate;
    BYTE *b;
    float s = 0, q = 0.5f;                                  /* a pair that turns by 440/48000 of a circle each time: sine and cosine */
    const float w = 0.05759587f;
    if (FAILED(CoInitializeEx(NULL, COINIT_MULTITHREADED))) return 1;
    if (FAILED(CoCreateInstance(&CLSID_Enumerator, NULL, CLSCTX_ALL, &IID_Enumerator, (void **)&e))) return 2;
    if (FAILED(IMMDeviceEnumerator_GetDefaultAudioEndpoint(e, eRender, eConsole, &d))) return 3;
    if (FAILED(IMMDevice_Activate(d, &IID_Client, CLSCTX_ALL, NULL, (void **)&c)) || FAILED(IAudioClient_GetMixFormat(c, &f))) return 4;
    if (FAILED(IAudioClient_Initialize(c, AUDCLNT_SHAREMODE_SHARED, AUDCLNT_STREAMFLAGS_EVENTCALLBACK, 500000, 0, f, NULL))) return 5;
    if (FAILED(IAudioClient_SetEventHandle(c, ready)) || FAILED(IAudioClient_GetBufferSize(c, &size)) || FAILED(IAudioClient_GetService(c, &IID_Render, (void **)&r)) ||
        FAILED(IAudioClient_GetService(c, &IID_Clock, (void **)&k))) return 6;
    IAudioClock_GetFrequency(k, &rate);
    for (i = 0; done < 48000; i++) {
        if (FAILED(IAudioClient_GetCurrentPadding(c, &there))) return 8;
        n = size - there;
        if (n && FAILED(IAudioRenderClient_GetBuffer(r, n, &b))) return 9;
        if (n) {
            float *o = (float *)b;
            UINT32 j;
            for (j = 0; j < n; j++) { q -= w * s; s += w * q; o[2 * j] = s; o[2 * j + 1] = -s; }
            IAudioRenderClient_ReleaseBuffer(r, n, 0);
            done += n;
        }
        if (!i) IAudioClient_Start(c);
        if (WaitForSingleObject(ready, 2000)) return 10;
    }
    do { IAudioClient_GetCurrentPadding(c, &there); Sleep(5); } while (there);
    Sleep(150);
    IAudioClock_GetPosition(k, &at, NULL);
    IAudioClient_Stop(c);
    return (UINT32)rate == 48000 && (UINT32)at == done ? 7 : 11;
}
void start(void) { ExitProcess(play()); }
