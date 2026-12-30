// The way of games: XAudio2 (Windows' own XAudio2_9.dll) with a voice of its own rate, half a second of 660 Hz at 22050. 7 is right.
#include <windows.h>
#include <xaudio2.h>

extern "C" int _fltused = 0;
extern "C" int __cdecl _purecall() { return 0; }
extern "C" void *__cdecl memset(void *, int, size_t);
#pragma function(memset)
extern "C" void *__cdecl memset(void *p, int v, size_t n) { for (size_t i = 0; i < n; i++) static_cast<volatile char *>(p)[i] = char(v); return p; }

static short g_wave[11025];
static int play() {
    HMODULE m = LoadLibraryExW(L"xaudio2_9.dll", nullptr, 0);
    auto create = m ? reinterpret_cast<HRESULT(WINAPI *)(IXAudio2 **, UINT32, XAUDIO2_PROCESSOR)>(GetProcAddress(m, "XAudio2Create")) : nullptr;
    if (!create) return 1;
    IXAudio2 *x;
    IXAudio2MasteringVoice *out;
    IXAudio2SourceVoice *v;
    if (FAILED(CoInitializeEx(nullptr, COINIT_MULTITHREADED)) || FAILED(create(&x, 0, XAUDIO2_DEFAULT_PROCESSOR))) return 2;
    if (FAILED(x->CreateMasteringVoice(&out))) return 3;
    WAVEFORMATEX f = {WAVE_FORMAT_PCM, 1, 22050, 44100, 2, 16, 0};
    if (FAILED(x->CreateSourceVoice(&v, &f))) return 4;
    float s = 0, q = 0.4f;
    const float w = 0.18806840f;  // 660 of 22050 parts of a circle
    for (short &o : g_wave) q -= w * s, s += w * q, o = short(s * 32767);
    XAUDIO2_BUFFER b = {};
    b.Flags = XAUDIO2_END_OF_STREAM, b.AudioBytes = sizeof g_wave, b.pAudioData = reinterpret_cast<BYTE *>(g_wave);
    if (FAILED(v->SubmitSourceBuffer(&b)) || FAILED(v->Start())) return 5;
    XAUDIO2_VOICE_STATE t;
    for (int i = 0; i < 400; i++) {
        v->GetState(&t);
        if (!t.BuffersQueued) break;
        Sleep(10);
    }
    Sleep(100);
    x->Release();
    return t.BuffersQueued ? 6 : 7;
}
extern "C" void start() { ExitProcess(play()); }
