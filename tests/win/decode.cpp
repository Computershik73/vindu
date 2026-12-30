// C:\Test\music.* through Windows' own decoders (IMFSourceReader) to the sound device's format. Gives 7 when a second or more came out; says how much.
#include <windows.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>

extern "C" int _fltused = 0;
extern "C" int __cdecl _purecall() { return 0; }
static const GUID MAJOR = {0x48eba18e, 0xf8c9, 0x4687, {0xbf, 0x11, 0x0a, 0x74, 0xc9, 0xf9, 0x6a, 0x8f}}, SUB = {0xf7e34c9a, 0x42e8, 0x4714, {0xb7, 0x4b, 0xcb, 0x29, 0xd7, 0x2c, 0x35, 0xe5}},
                  AUDIO = {0x73647561, 0, 0x10, {0x80, 0, 0, 0xaa, 0, 0x38, 0x9b, 0x71}}, PCM = {1, 0, 0x10, {0x80, 0, 0, 0xaa, 0, 0x38, 0x9b, 0x71}},
                  RATE = {0x5faeeae7, 0x0290, 0x4c31, {0x9e, 0x8a, 0xc5, 0x34, 0xf6, 0x8d, 0x9d, 0xba}}, CHANNELS = {0x37e48bf5, 0x645e, 0x4c5b, {0x89, 0xde, 0xad, 0xa9, 0xe2, 0x9b, 0x69, 0x6a}};
static void say(const char *what, unsigned n) {
    char b[80];
    int i = 0;
    while (*what) b[i++] = *what++;
    b[i++] = ' ';
    char d[12];
    int k = 0;
    do d[k++] = "0123456789abcdef"[n & 15], n >>= 4; while (n);
    while (k) b[i++] = d[--k];
    b[i++] = '\n';
    DWORD w;
    WriteFile(GetStdHandle(STD_OUTPUT_HANDLE), b, i, &w, nullptr);
}
static int play() {
    HRESULT h;
    WIN32_FIND_DATAW found;
    static WCHAR path[MAX_PATH] = L"C:\\Test\\";
    HANDLE f = FindFirstFileExW(L"C:\\Test\\music.*", FindExInfoBasic, &found, FindExSearchNameMatch, nullptr, 0);
    if (f == INVALID_HANDLE_VALUE) return 1;
    for (int i = 0; i < 100 && (path[8 + i] = found.cFileName[i]); i++) {}
    if (FAILED(CoInitializeEx(nullptr, COINIT_MULTITHREADED)) || FAILED(h = MFStartup(MF_VERSION, MFSTARTUP_LITE))) return 2;
    IMFSourceReader *r;
    if (FAILED(h = MFCreateSourceReaderFromURL(path, nullptr, &r))) return say("cannot be opened:", h), 3;
    IMFMediaType *t;
    MFCreateMediaType(&t);
    t->SetGUID(MAJOR, AUDIO), t->SetGUID(SUB, PCM);
    if (FAILED(h = r->SetCurrentMediaType(DWORD(MF_SOURCE_READER_FIRST_AUDIO_STREAM), nullptr, t))) return say("cannot be decoded:", h), 4;
    UINT32 rate = 0, channels = 0;
    IMFMediaType *got;
    if (SUCCEEDED(r->GetCurrentMediaType(DWORD(MF_SOURCE_READER_FIRST_AUDIO_STREAM), &got))) got->GetUINT32(RATE, &rate), got->GetUINT32(CHANNELS, &channels);
    UINT32 bytes = 0, top = 0;
    for (;;) {
        DWORD flags = 0;
        IMFSample *s = nullptr;
        if (FAILED(h = r->ReadSample(DWORD(MF_SOURCE_READER_FIRST_AUDIO_STREAM), 0, nullptr, &flags, nullptr, &s))) return say("cannot be read:", h), 5;
        if (s) {
            IMFMediaBuffer *b;
            BYTE *p;
            DWORD n;
            s->ConvertToContiguousBuffer(&b);
            b->Lock(&p, nullptr, &n);
            for (DWORD i = 0; i + 1 < n; i += 2) { int v = *reinterpret_cast<short *>(p + i); if (v < 0) v = -v; if (UINT32(v) > top) top = v; }
            b->Unlock(), b->Release(), s->Release();
            bytes += n;
        }
        if (flags & (MF_SOURCE_READERF_ENDOFSTREAM | MF_SOURCE_READERF_ERROR)) break;
    }
    say("rate, hex:", rate), say("channels:", channels), say("bytes, hex:", bytes), say("the loudest, hex:", top);
    return bytes > rate * channels * 2 / 2 && top > 100 ? 7 : 6;
}
extern "C" void start() { ExitProcess(play()); }
