// Vindu's own MMDevAPI.dll: the one sound device of the phone and all that Windows' players ask of it (WASAPI). In Windows an app's sound goes
// through shared memory to the audio service, which mixes; here every stream of the process is mixed on one thread and given to Vindu, 48000 times
// two 16-bit numbers a second (NtVinduSound). Media Foundation, XAudio2 and AudioGraph all come here, and are Windows' own.
#include "../vindurt/rt.h"
#include <mmdeviceapi.h>
#include <audioclient.h>
#include <audiopolicy.h>
#include <endpointvolume.h>
#include <propsys.h>
#include <mmreg.h>

void *__cdecl operator new(size_t n) { return HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, n); }
void __cdecl operator delete(void *p) noexcept { HeapFree(GetProcessHeap(), 0, p); }
void __cdecl operator delete(void *p, size_t) noexcept { HeapFree(GetProcessHeap(), 0, p); }
extern "C" int __cdecl _purecall() { return 0; }

static const UINT RATE = 48000, BLOCK = 480;  // frames in a second, and in the 10 ms that are mixed at once
static const REFERENCE_TIME PERIOD = 100000;
static const WCHAR DEVICE[] = L"{0.0.0.00000000}.{76696e64-7500-4000-8000-000000000001}";  // "vindu"
static const GUID ENDPOINT = {0x76696e64, 0x7500, 0x4000, {0x80, 0, 0, 0, 0, 0, 0, 1}};
static const GUID PCM = {1, 0, 0x10, {0x80, 0, 0, 0xaa, 0, 0x38, 0x9b, 0x71}}, FLOATS = {3, 0, 0x10, {0x80, 0, 0, 0xaa, 0, 0x38, 0x9b, 0x71}};

#define COUNTED                                                                    \
    LONG refs = 1;                                                                 \
    STDMETHODIMP_(ULONG) AddRef() override { return InterlockedIncrement(&refs); } \
    STDMETHODIMP_(ULONG) Release() override { ULONG r = InterlockedDecrement(&refs); if (!r) delete this; return r; }

#ifdef TALKS
#define SAY(...) vlog(__VA_ARGS__)
#else
#define SAY(...)
#endif

struct Hold {
    SRWLOCK &l;
    explicit Hold(SRWLOCK &k) : l(k) { AcquireSRWLockExclusive(&l); }
    ~Hold() { ReleaseSRWLockExclusive(&l); }
};

// ---- the mixer ----

struct Session {  // whose volume a player turns: streams that name the same GUID share one
    Session *next;
    GUID id;
    float volume;
    BOOL mute;
};
struct Stream {
    Stream *next;
    WAVEFORMATEX format;
    bool floats;
    float *ring;             // two numbers a frame, at the client's rate
    UINT size;               // frames of it
    UINT written, read;      // so many ever since the last Reset (both go round)
    UINT64 played;           // the same as read, long
    UINT idle;               // frames mixed since its last one: that much of what the ear has not heard yet is not its own
    double between;          // how far the mixer is on the way from one frame to the next
    bool running;
    HANDLE event;
    Session *session;
    float volumes[8];
};
static SRWLOCK g_mix = SRWLOCK_INIT;
static Stream *g_streams;
static Session *g_sessions;
static HANDLE g_wake;
static UINT g_behind;        // frames that the ear has not heard yet at that moment
static LONGLONG g_when, g_frequency;

// (The compiler's own functions for these two are in a library that is not here.)
static double real(LONGLONG n) { return double(LONG(n >> 32)) * 4294967296.0 + double(DWORD(n)); }
static UINT64 whole(double d) {
    if (!(d > 0)) return 0;
    DWORD high = DWORD(d / 4294967296.0);
    return UINT64(high) << 32 | DWORD(d - double(high) * 4294967296.0);
}
static LONGLONG ticks() { LARGE_INTEGER t; QueryPerformanceCounter(&t); return t.QuadPart; }

static Session *sessionOf(const GUID *id) {
    static const GUID none = {};
    if (!id) id = &none;
    Hold h(g_mix);
    for (Session *s = g_sessions; s; s = s->next) if (s->id == *id) return s;
    Session *s = new Session;
    s->id = *id;
    s->volume = 1;
    s->next = g_sessions;
    return g_sessions = s;
}

static bool mixInto(Stream *s, float *to) {
    UINT have = s->written - s->read, at = s->read % s->size;
    double step = double(s->format.nSamplesPerSec) / RATE, x = s->between;
    float v = s->session->mute ? 0 : s->session->volume, l = v * s->volumes[0], r = v * s->volumes[s->format.nChannels > 1 ? 1 : 0];
    UINT used = 0, i = 0;
    for (; i < BLOCK && used < have; i++) {
        const float *a = s->ring + at * 2, *b = used + 1 < have ? s->ring + (at + 1 == s->size ? 0 : at + 1) * 2 : a;
        float k = float(x);
        to[i * 2] += (a[0] + (b[0] - a[0]) * k) * l;
        to[i * 2 + 1] += (a[1] + (b[1] - a[1]) * k) * r;
        x += step;
        while (x >= 1 && used < have) {
            x -= 1, used++;
            if (++at == s->size) at = 0;
        }
    }
    s->between = x >= 1 ? 0 : x;
    s->idle = i ? BLOCK - i : s->idle + BLOCK;
    s->read += used;
    s->played += used;
    return used != 0;
}
static DWORD WINAPI mixer(void *) {
    static float sum[BLOCK * 2];
    static short out[BLOCK * 2];
    UINT quiet = 50;
    for (;;) {
        bool any = false;
        memset(sum, 0, sizeof sum);
        {
            Hold h(g_mix);
            for (Stream *s = g_streams; s; s = s->next) {
                if (!s->running) continue;
                any = true;
                mixInto(s, sum);
                if (s->event) SetEvent(s->event);
            }
        }
        if (!any && ++quiet > 50) {  // half a second of silence after the last one, so that a game's short sounds do not switch the device all the time
            UINT dummy;
            NtVinduSound(nullptr, 0, &dummy);
            WaitForSingleObject(g_wake, INFINITE);
            quiet = 0;
            continue;
        }
        if (any) quiet = 0;
        for (UINT i = 0; i < BLOCK * 2; i++) {
            float f = sum[i] * 32767;
            out[i] = f >= 32767 ? 32767 : f <= -32768 ? -32768 : short(f);
        }
        UINT behind = 0;
        NtVinduSound(out, BLOCK, &behind);  // comes back when there is room for it
        Hold h(g_mix);
        g_behind = behind;
        g_when = ticks();
    }
}
static void needMixer() {
    static LONG begun;
    if (InterlockedExchange(&begun, 1)) return;
    LARGE_INTEGER f;
    QueryPerformanceFrequency(&f);
    g_frequency = f.QuadPart;
    HANDLE t = CreateThread(nullptr, 0, mixer, nullptr, 0, nullptr);
    SetThreadPriority(t, THREAD_PRIORITY_TIME_CRITICAL);
    CloseHandle(t);
}

// ---- formats ----

static void mixFormat(WAVEFORMATEXTENSIBLE *f) {
    memset(f, 0, sizeof *f);
    f->Format.wFormatTag = WAVE_FORMAT_EXTENSIBLE;
    f->Format.nChannels = 2;
    f->Format.nSamplesPerSec = RATE;
    f->Format.wBitsPerSample = 32;
    f->Format.nBlockAlign = 8;
    f->Format.nAvgBytesPerSec = RATE * 8;
    f->Format.cbSize = sizeof *f - sizeof f->Format;
    f->Samples.wValidBitsPerSample = 32;
    f->dwChannelMask = SPEAKER_FRONT_LEFT | SPEAKER_FRONT_RIGHT;
    f->SubFormat = FLOATS;
}
static bool understood(const WAVEFORMATEX *f, bool *floats) {
    if (!f || !f->nChannels || f->nChannels > 8 || f->nSamplesPerSec < 4000 || f->nSamplesPerSec > 384000) return false;
    WORD tag = f->wFormatTag;
    if (tag == WAVE_FORMAT_EXTENSIBLE && f->cbSize >= 22) {
        const GUID &g = reinterpret_cast<const WAVEFORMATEXTENSIBLE *>(f)->SubFormat;
        tag = g == PCM ? WAVE_FORMAT_PCM : g == FLOATS ? WAVE_FORMAT_IEEE_FLOAT : 0;
    }
    *floats = tag == WAVE_FORMAT_IEEE_FLOAT;
    if (f->nBlockAlign != f->nChannels * (f->wBitsPerSample / 8)) return false;
    return *floats ? f->wBitsPerSample == 32 : tag == WAVE_FORMAT_PCM && (f->wBitsPerSample == 8 || f->wBitsPerSample == 16 || f->wBitsPerSample == 24 || f->wBitsPerSample == 32);
}
static float number(const BYTE *p, UINT bits, bool floats) {
    if (floats) return *reinterpret_cast<const UNALIGNED float *>(p);
    switch (bits) {
    case 8: return (*p - 128) / 128.f;
    case 16: return *reinterpret_cast<const UNALIGNED short *>(p) / 32768.f;
    case 24: return ((p[0] << 8 | p[1] << 16 | p[2] << 24) >> 8) / 8388608.f;
    }
    return *reinterpret_cast<const UNALIGNED int *>(p) / 2147483648.f;
}

// ---- a stream ----

class Client final : public IAudioClient3 {
    // The services of a stream are parts of the one object: whoever has one of them has it all.
    struct Render final : IAudioRenderClient {
        Client *c;
        STDMETHODIMP QueryInterface(REFIID i, void **o) override { return c->part(i, __uuidof(IAudioRenderClient), this, o); }
        STDMETHODIMP_(ULONG) AddRef() override { return c->AddRef(); }
        STDMETHODIMP_(ULONG) Release() override { return c->Release(); }
        STDMETHODIMP GetBuffer(UINT32 n, BYTE **b) override {
            if (!b) return E_POINTER;
            *b = nullptr;
            Hold h(g_mix);
            SAY("mmdevapi: a buffer of %u, taken %u, there are %u of %u", n, c->lent, c->s.written - c->s.read, c->s.size);
            if (c->lent) return AUDCLNT_E_OUT_OF_ORDER;
            if (n > c->s.size - (c->s.written - c->s.read)) return AUDCLNT_E_BUFFER_TOO_LARGE;
            c->lent = n;
            *b = c->staged;
            return S_OK;
        }
        STDMETHODIMP ReleaseBuffer(UINT32 n, DWORD flags) override {
            Hold h(g_mix);
            Stream &s = c->s;
            if (!n) { c->lent = 0; return S_OK; }
            if (!c->lent) return AUDCLNT_E_OUT_OF_ORDER;
            if (n > c->lent) return AUDCLNT_E_INVALID_SIZE;
            c->lent = 0;
            UINT at = s.written % s.size, ch = s.format.nChannels, one = s.format.wBitsPerSample / 8;
            const BYTE *p = c->staged;
            for (UINT i = 0; i < n; i++, p += s.format.nBlockAlign) {
                float *to = s.ring + at * 2, l = 0, r = 0;
                if (!(flags & AUDCLNT_BUFFERFLAGS_SILENT)) {
                    l = r = number(p, s.format.wBitsPerSample, s.floats);
                    if (ch > 1) r = number(p + one, s.format.wBitsPerSample, s.floats);
                    if (ch > 2 && ch != 4) {  // the middle one to both
                        float m = number(p + 2 * one, s.format.wBitsPerSample, s.floats) * 0.7f;
                        l += m, r += m;
                    }
                    if (ch >= 4 && ch != 5) {  // those behind to their sides
                        l += number(p + (ch == 4 ? 2 : 4) * one, s.format.wBitsPerSample, s.floats) * 0.7f;
                        r += number(p + (ch == 4 ? 3 : 5) * one, s.format.wBitsPerSample, s.floats) * 0.7f;
                    }
                }
                to[0] = l, to[1] = r;
                if (++at == s.size) at = 0;
            }
            s.written += n;
#ifdef TALKS
            {
                static float top;
                static UINT told;
                for (UINT i = 0; i < n * 2; i++) { float v = s.ring[(s.written - n + i / 2) % s.size * 2 + (i & 1)]; if (v < 0) v = -v; if (v > top) top = v; }
                if (told++ < 40) vlog("mmdevapi: %u frames, flags %x, loudest so far %d, written %u, read %u, running %d", n, flags, int(top * 32768), s.written, s.read, s.running);
            }
#endif
            return S_OK;
        }
    } render;
    struct Clock final : IAudioClock {
        Client *c;
        STDMETHODIMP QueryInterface(REFIID i, void **o) override {
            if (i == __uuidof(IAudioClock2)) { c->AddRef(); *o = &c->clock2; return S_OK; }
            return c->part(i, __uuidof(IAudioClock), this, o);
        }
        STDMETHODIMP_(ULONG) AddRef() override { return c->AddRef(); }
        STDMETHODIMP_(ULONG) Release() override { return c->Release(); }
        STDMETHODIMP GetFrequency(UINT64 *f) override { *f = c->s.format.nSamplesPerSec; return S_OK; }
        STDMETHODIMP GetPosition(UINT64 *p, UINT64 *t) override {
            LONGLONG now = ticks();
            *p = c->heard(now);
            SAY("mmdevapi: heard %u", UINT(*p));
            if (t) *t = whole(real(now) * 1e7 / real(g_frequency));
            return S_OK;
        }
        STDMETHODIMP GetCharacteristics(DWORD *d) override { *d = AUDIOCLOCK_CHARACTERISTIC_FIXED_FREQ; return S_OK; }
    } clock;
    struct Clock2 final : IAudioClock2 {
        Client *c;
        STDMETHODIMP QueryInterface(REFIID i, void **o) override {
            if (i == __uuidof(IAudioClock)) { c->AddRef(); *o = &c->clock; return S_OK; }
            return c->part(i, __uuidof(IAudioClock2), this, o);
        }
        STDMETHODIMP_(ULONG) AddRef() override { return c->AddRef(); }
        STDMETHODIMP_(ULONG) Release() override { return c->Release(); }
        STDMETHODIMP GetDevicePosition(UINT64 *p, UINT64 *t) override { return c->clock.GetPosition(p, t); }
    } clock2;
    struct Adjust final : IAudioClockAdjustment {
        Client *c;
        STDMETHODIMP QueryInterface(REFIID i, void **o) override { return c->part(i, __uuidof(IAudioClockAdjustment), this, o); }
        STDMETHODIMP_(ULONG) AddRef() override { return c->AddRef(); }
        STDMETHODIMP_(ULONG) Release() override { return c->Release(); }
        STDMETHODIMP SetSampleRate(float f) override {
            if (!(f >= 4000 && f <= 384000)) return E_INVALIDARG;
            Hold h(g_mix);
            c->s.format.nSamplesPerSec = DWORD(f + 0.5f);
            return S_OK;
        }
    } adjust;
    struct Channels final : IAudioStreamVolume {
        Client *c;
        STDMETHODIMP QueryInterface(REFIID i, void **o) override { return c->part(i, __uuidof(IAudioStreamVolume), this, o); }
        STDMETHODIMP_(ULONG) AddRef() override { return c->AddRef(); }
        STDMETHODIMP_(ULONG) Release() override { return c->Release(); }
        STDMETHODIMP GetChannelCount(UINT32 *n) override { *n = c->s.format.nChannels; return S_OK; }
        STDMETHODIMP SetChannelVolume(UINT32 i, float v) override { if (i >= c->s.format.nChannels || !(v >= 0 && v <= 1)) return E_INVALIDARG; c->s.volumes[i] = v; return S_OK; }
        STDMETHODIMP GetChannelVolume(UINT32 i, float *v) override { if (i >= c->s.format.nChannels) return E_INVALIDARG; *v = c->s.volumes[i]; return S_OK; }
        STDMETHODIMP SetAllVolumes(UINT32 n, const float *v) override { for (UINT32 i = 0; i < n; i++) if (FAILED(SetChannelVolume(i, v[i]))) return E_INVALIDARG; return S_OK; }
        STDMETHODIMP GetAllVolumes(UINT32 n, float *v) override { for (UINT32 i = 0; i < n; i++) if (FAILED(GetChannelVolume(i, v + i))) return E_INVALIDARG; return S_OK; }
    } channels;

    LONG refs = 1;
    Stream s;
    BYTE *staged;
    UINT lent;
    bool ready, events, listed;
    UINT64 last;        // the clock never goes back
    GUID session;

    HRESULT part(REFIID i, REFIID its, IUnknown *me, void **o) {
        if (i != __uuidof(IUnknown) && i != its) { *o = nullptr; return refuse("a sound stream's part", i); }
        AddRef();
        *o = me;
        return S_OK;
    }
    UINT64 heard(LONGLONG now) {
        Hold h(g_mix);
        double back = s.running && g_when ? double(g_behind) - double(s.idle) - real(now - g_when) * RATE / real(g_frequency) : 0;
        if (back < 0) back = 0;
        UINT64 behind = whole(back * s.format.nSamplesPerSec / RATE), p = s.played > behind ? s.played - behind : 0;
        if (p < last) p = last;
        return last = p;
    }
    HRESULT begin(DWORD flags, UINT frames, const WAVEFORMATEX *f, const GUID *id) {
        bool floats;
        if (ready) return AUDCLNT_E_ALREADY_INITIALIZED;
        if (!understood(f, &floats)) return AUDCLNT_E_UNSUPPORTED_FORMAT;
        if (flags & (AUDCLNT_STREAMFLAGS_LOOPBACK)) return AUDCLNT_E_WRONG_ENDPOINT_TYPE;
        s.format = *f;
        s.floats = floats;
        s.size = frames;
        s.ring = static_cast<float *>(HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, frames * 8));
        staged = static_cast<BYTE *>(HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, frames * f->nBlockAlign));
        if (!s.ring || !staged) return E_OUTOFMEMORY;
        for (float &v : s.volumes) v = 1;
        s.session = sessionOf(id);
        events = flags & AUDCLNT_STREAMFLAGS_EVENTCALLBACK;
        ready = true;
        needMixer();
        vlog("mmdevapi: a stream of %u channels, %u a second, %u bits%s, %u frames, flags %x", f->nChannels, f->nSamplesPerSec, f->wBitsPerSample, floats ? " (float)" : "", frames, flags);
        Hold h(g_mix);
        s.next = g_streams;
        g_streams = &s;
        listed = true;
        return S_OK;
    }

public:
    Client() { render.c = clock.c = clock2.c = adjust.c = channels.c = this; }
    ~Client() {
        {
            Hold h(g_mix);
            for (Stream **p = &g_streams; listed && *p; p = &(*p)->next) if (*p == &s) { *p = s.next; break; }
        }
        HeapFree(GetProcessHeap(), 0, s.ring);
        HeapFree(GetProcessHeap(), 0, staged);
        if (s.event) CloseHandle(s.event);
    }
    STDMETHODIMP QueryInterface(REFIID i, void **o) override {
        if (i != __uuidof(IUnknown) && i != __uuidof(IAudioClient) && i != __uuidof(IAudioClient2) && i != __uuidof(IAudioClient3)) { *o = nullptr; return refuse("a sound stream", i); }
        AddRef();
        *o = static_cast<IAudioClient3 *>(this);
        return S_OK;
    }
    STDMETHODIMP_(ULONG) AddRef() override { return InterlockedIncrement(&refs); }
    STDMETHODIMP_(ULONG) Release() override { ULONG r = InterlockedDecrement(&refs); if (!r) delete this; return r; }

    STDMETHODIMP Initialize(AUDCLNT_SHAREMODE mode, DWORD flags, REFERENCE_TIME length, REFERENCE_TIME, const WAVEFORMATEX *f, LPCGUID id) override {
        if (!f) return E_POINTER;
        if (mode == AUDCLNT_SHAREMODE_EXCLUSIVE) return AUDCLNT_E_EXCLUSIVE_MODE_NOT_ALLOWED;
        if (length < 3 * PERIOD) length = 3 * PERIOD;
        if (length > 20000000) length = 20000000;
        return begin(flags, UINT(real(length) * f->nSamplesPerSec / 1e7 + 0.5), f, id);
    }
    STDMETHODIMP GetBufferSize(UINT32 *n) override { if (!ready) return AUDCLNT_E_NOT_INITIALIZED; *n = s.size; return S_OK; }
    STDMETHODIMP GetStreamLatency(REFERENCE_TIME *t) override { if (!ready) return AUDCLNT_E_NOT_INITIALIZED; *t = 4 * PERIOD; return S_OK; }
    STDMETHODIMP GetCurrentPadding(UINT32 *n) override {
        if (!ready) return AUDCLNT_E_NOT_INITIALIZED;
        Hold h(g_mix);
        *n = s.written - s.read;
        SAY("mmdevapi: padding %u", *n);
        return S_OK;
    }
    STDMETHODIMP IsFormatSupported(AUDCLNT_SHAREMODE mode, const WAVEFORMATEX *f, WAVEFORMATEX **near_) override {
        bool floats;
        if (near_) *near_ = nullptr;
        if (mode == AUDCLNT_SHAREMODE_EXCLUSIVE) return AUDCLNT_E_UNSUPPORTED_FORMAT;
        if (understood(f, &floats)) return S_OK;
        return near_ && SUCCEEDED(GetMixFormat(near_)) ? S_FALSE : AUDCLNT_E_UNSUPPORTED_FORMAT;
    }
    STDMETHODIMP GetMixFormat(WAVEFORMATEX **f) override {
        WAVEFORMATEXTENSIBLE *x = static_cast<WAVEFORMATEXTENSIBLE *>(CoTaskMemAlloc(sizeof *x));
        if (!x) return E_OUTOFMEMORY;
        mixFormat(x);
        *f = &x->Format;
        return S_OK;
    }
    STDMETHODIMP GetDevicePeriod(REFERENCE_TIME *usual, REFERENCE_TIME *least) override { if (usual) *usual = PERIOD; if (least) *least = PERIOD; return S_OK; }
    STDMETHODIMP Start() override {
        if (!ready) return AUDCLNT_E_NOT_INITIALIZED;
        if (events && !s.event) return AUDCLNT_E_EVENTHANDLE_NOT_SET;
        {
            Hold h(g_mix);
            SAY("mmdevapi: start");
            if (s.running) return AUDCLNT_E_NOT_STOPPED;
            s.running = true;
        }
        SetEvent(g_wake);
        return S_OK;
    }
    STDMETHODIMP Stop() override {
        if (!ready) return AUDCLNT_E_NOT_INITIALIZED;
        Hold h(g_mix);
        bool was = s.running;
        SAY("mmdevapi: stop");
        s.running = false;
        return was ? S_OK : S_FALSE;
    }
    STDMETHODIMP Reset() override {
        if (!ready) return AUDCLNT_E_NOT_INITIALIZED;
        Hold h(g_mix);
        SAY("mmdevapi: reset");
        if (s.running) return AUDCLNT_E_NOT_STOPPED;
        if (lent) return AUDCLNT_E_BUFFER_OPERATION_PENDING;
        s.written = s.read = 0, s.played = last = 0, s.between = 0, s.idle = 0;
        return S_OK;
    }
    STDMETHODIMP SetEventHandle(HANDLE e) override {
        if (!ready) return AUDCLNT_E_NOT_INITIALIZED;
        if (!events) return AUDCLNT_E_EVENTHANDLE_NOT_EXPECTED;
        HANDLE mine;
        if (!DuplicateHandle(GetCurrentProcess(), e, GetCurrentProcess(), &mine, 0, FALSE, DUPLICATE_SAME_ACCESS)) return E_INVALIDARG;
        Hold h(g_mix);
        if (s.event) CloseHandle(s.event);
        s.event = mine;
        return S_OK;
    }
    STDMETHODIMP GetService(REFIID i, void **o) override;

    STDMETHODIMP IsOffloadCapable(AUDIO_STREAM_CATEGORY, BOOL *b) override { *b = FALSE; return S_OK; }
    STDMETHODIMP SetClientProperties(const AudioClientProperties *) override { return S_OK; }
    STDMETHODIMP GetBufferSizeLimits(const WAVEFORMATEX *, BOOL, REFERENCE_TIME *, REFERENCE_TIME *) override { return AUDCLNT_E_OFFLOAD_MODE_ONLY; }

    STDMETHODIMP GetSharedModeEnginePeriod(const WAVEFORMATEX *f, UINT32 *usual, UINT32 *step, UINT32 *least, UINT32 *most) override {
        *usual = *step = *least = *most = f->nSamplesPerSec / 100;
        return S_OK;
    }
    STDMETHODIMP GetCurrentSharedModeEnginePeriod(WAVEFORMATEX **f, UINT32 *n) override { *n = BLOCK; return GetMixFormat(f); }
    STDMETHODIMP InitializeSharedAudioStream(DWORD flags, UINT32 period, const WAVEFORMATEX *f, LPCGUID id) override {
        if (!f) return E_POINTER;
        UINT least = f->nSamplesPerSec / 100;
        return begin(flags, 3 * (period > least ? period : least), f, id);
    }
};

// ---- volumes and sessions ----

class Volume final : public ISimpleAudioVolume, public IChannelAudioVolume {
    Session *s;
public:
    COUNTED
    explicit Volume(Session *x) : s(x) {}
    STDMETHODIMP QueryInterface(REFIID i, void **o) override {
        if (i == __uuidof(IUnknown) || i == __uuidof(ISimpleAudioVolume)) *o = static_cast<ISimpleAudioVolume *>(this);
        else if (i == __uuidof(IChannelAudioVolume)) *o = static_cast<IChannelAudioVolume *>(this);
        else { *o = nullptr; return refuse("a session's volume", i); }
        AddRef();
        return S_OK;
    }
    STDMETHODIMP SetMasterVolume(float v, LPCGUID) override { if (!(v >= 0 && v <= 1)) return E_INVALIDARG; s->volume = v; return S_OK; }
    STDMETHODIMP GetMasterVolume(float *v) override { *v = s->volume; return S_OK; }
    STDMETHODIMP SetMute(const BOOL b, LPCGUID) override { s->mute = b; return S_OK; }
    STDMETHODIMP GetMute(BOOL *b) override { *b = s->mute; return S_OK; }
    STDMETHODIMP GetChannelCount(UINT32 *n) override { *n = 2; return S_OK; }
    STDMETHODIMP SetChannelVolume(UINT32, const float, LPCGUID) override { return S_OK; }
    STDMETHODIMP GetChannelVolume(UINT32, float *v) override { *v = 1; return S_OK; }
    STDMETHODIMP SetAllVolumes(UINT32, const float *, LPCGUID) override { return S_OK; }
    STDMETHODIMP GetAllVolumes(UINT32 n, float *v) override { while (n--) v[n] = 1; return S_OK; }
};
class Control final : public IAudioSessionControl2 {
    Session *s;
public:
    COUNTED
    explicit Control(Session *x) : s(x) {}
    STDMETHODIMP QueryInterface(REFIID i, void **o) override {
        if (i == __uuidof(ISimpleAudioVolume)) { *o = static_cast<ISimpleAudioVolume *>(new Volume(s)); return S_OK; }
        if (i != __uuidof(IUnknown) && i != __uuidof(IAudioSessionControl) && i != __uuidof(IAudioSessionControl2)) { *o = nullptr; return refuse("a sound session", i); }
        AddRef();
        *o = static_cast<IAudioSessionControl2 *>(this);
        return S_OK;
    }
    static HRESULT empty(LPWSTR *w) {
        *w = static_cast<LPWSTR>(CoTaskMemAlloc(2));
        if (!*w) return E_OUTOFMEMORY;
        **w = 0;
        return S_OK;
    }
    STDMETHODIMP GetState(AudioSessionState *a) override {
        Hold h(g_mix);
        *a = AudioSessionStateInactive;
        for (Stream *x = g_streams; x; x = x->next) if (x->session == s && x->running) *a = AudioSessionStateActive;
        return S_OK;
    }
    STDMETHODIMP GetDisplayName(LPWSTR *w) override { return empty(w); }
    STDMETHODIMP SetDisplayName(LPCWSTR, LPCGUID) override { return S_OK; }
    STDMETHODIMP GetIconPath(LPWSTR *w) override { return empty(w); }
    STDMETHODIMP SetIconPath(LPCWSTR, LPCGUID) override { return S_OK; }
    STDMETHODIMP GetGroupingParam(GUID *g) override { *g = s->id; return S_OK; }
    STDMETHODIMP SetGroupingParam(LPCGUID, LPCGUID) override { return S_OK; }
    STDMETHODIMP RegisterAudioSessionNotification(IAudioSessionEvents *) override { return S_OK; }  // (nothing changes but by the app itself)
    STDMETHODIMP UnregisterAudioSessionNotification(IAudioSessionEvents *) override { return S_OK; }
    STDMETHODIMP GetSessionIdentifier(LPWSTR *w) override { return empty(w); }
    STDMETHODIMP GetSessionInstanceIdentifier(LPWSTR *w) override { return empty(w); }
    STDMETHODIMP GetProcessId(DWORD *p) override { *p = GetCurrentProcessId(); return S_OK; }
    STDMETHODIMP IsSystemSoundsSession() override { return S_FALSE; }
    STDMETHODIMP SetDuckingPreference(BOOL) override { return S_OK; }
};
class Manager final : public IAudioSessionManager2 {
public:
    COUNTED
    STDMETHODIMP QueryInterface(REFIID i, void **o) override {
        if (i != __uuidof(IUnknown) && i != __uuidof(IAudioSessionManager) && i != __uuidof(IAudioSessionManager2)) { *o = nullptr; return refuse("the sessions' manager", i); }
        AddRef();
        *o = static_cast<IAudioSessionManager2 *>(this);
        return S_OK;
    }
    STDMETHODIMP GetAudioSessionControl(LPCGUID g, DWORD, IAudioSessionControl **o) override { *o = new Control(sessionOf(g)); return S_OK; }
    STDMETHODIMP GetSimpleAudioVolume(LPCGUID g, DWORD, ISimpleAudioVolume **o) override { *o = new Volume(sessionOf(g)); return S_OK; }
    STDMETHODIMP GetSessionEnumerator(IAudioSessionEnumerator **o) override { *o = nullptr; return E_NOTIMPL; }
    STDMETHODIMP RegisterSessionNotification(IAudioSessionNotification *) override { return S_OK; }
    STDMETHODIMP UnregisterSessionNotification(IAudioSessionNotification *) override { return S_OK; }
    STDMETHODIMP RegisterDuckNotification(LPCWSTR, IAudioVolumeDuckNotification *) override { return S_OK; }
    STDMETHODIMP UnregisterDuckNotification(IAudioVolumeDuckNotification *) override { return S_OK; }
};
class Master final : public IAudioEndpointVolumeEx {  // the phone's keys turn the volume, not an app
public:
    COUNTED
    STDMETHODIMP QueryInterface(REFIID i, void **o) override {
        if (i != __uuidof(IUnknown) && i != __uuidof(IAudioEndpointVolume) && i != __uuidof(IAudioEndpointVolumeEx)) { *o = nullptr; return refuse("the device's volume", i); }
        AddRef();
        *o = static_cast<IAudioEndpointVolumeEx *>(this);
        return S_OK;
    }
    STDMETHODIMP RegisterControlChangeNotify(IAudioEndpointVolumeCallback *) override { return S_OK; }
    STDMETHODIMP UnregisterControlChangeNotify(IAudioEndpointVolumeCallback *) override { return S_OK; }
    STDMETHODIMP GetChannelCount(UINT *n) override { *n = 2; return S_OK; }
    STDMETHODIMP SetMasterVolumeLevel(float, LPCGUID) override { return S_OK; }
    STDMETHODIMP SetMasterVolumeLevelScalar(float, LPCGUID) override { return S_OK; }
    STDMETHODIMP GetMasterVolumeLevel(float *v) override { *v = 0; return S_OK; }
    STDMETHODIMP GetMasterVolumeLevelScalar(float *v) override { *v = 1; return S_OK; }
    STDMETHODIMP SetChannelVolumeLevel(UINT, float, LPCGUID) override { return S_OK; }
    STDMETHODIMP SetChannelVolumeLevelScalar(UINT, float, LPCGUID) override { return S_OK; }
    STDMETHODIMP GetChannelVolumeLevel(UINT, float *v) override { *v = 0; return S_OK; }
    STDMETHODIMP GetChannelVolumeLevelScalar(UINT, float *v) override { *v = 1; return S_OK; }
    STDMETHODIMP SetMute(BOOL, LPCGUID) override { return S_OK; }
    STDMETHODIMP GetMute(BOOL *b) override { *b = FALSE; return S_OK; }
    STDMETHODIMP GetVolumeStepInfo(UINT *a, UINT *n) override { *a = 30; *n = 31; return S_OK; }
    STDMETHODIMP VolumeStepUp(LPCGUID) override { return S_OK; }
    STDMETHODIMP VolumeStepDown(LPCGUID) override { return S_OK; }
    STDMETHODIMP QueryHardwareSupport(DWORD *d) override { *d = 0; return S_OK; }
    STDMETHODIMP GetVolumeRange(float *a, float *b, float *step) override { *a = -96; *b = 0; *step = 1; return S_OK; }
    STDMETHODIMP GetVolumeRangeChannel(UINT, float *a, float *b, float *step) override { return GetVolumeRange(a, b, step); }
};

HRESULT Client::GetService(REFIID i, void **o) {
    if (!o) return E_POINTER;
    *o = nullptr;
    if (!ready) return AUDCLNT_E_NOT_INITIALIZED;
    if (i == __uuidof(IAudioSessionControl) || i == __uuidof(IAudioSessionControl2)) { *o = static_cast<IAudioSessionControl2 *>(new Control(s.session)); return S_OK; }
    if (i == __uuidof(ISimpleAudioVolume)) { *o = static_cast<ISimpleAudioVolume *>(new Volume(s.session)); return S_OK; }
    if (i == __uuidof(IChannelAudioVolume)) { *o = static_cast<IChannelAudioVolume *>(new Volume(s.session)); return S_OK; }
    IUnknown *p = i == __uuidof(IAudioRenderClient) ? static_cast<IUnknown *>(&render) : i == __uuidof(IAudioClock) ? static_cast<IUnknown *>(&clock)
                : i == __uuidof(IAudioClock2) ? static_cast<IUnknown *>(&clock2) : i == __uuidof(IAudioClockAdjustment) ? static_cast<IUnknown *>(&adjust)
                : i == __uuidof(IAudioStreamVolume) ? static_cast<IUnknown *>(&channels) : nullptr;
    SAY("mmdevapi: service {%08x-...}", i.Data1);
    if (!p) return refuse("a sound stream's service", i);
    AddRef();
    *o = p;
    return S_OK;
}

// ---- the device ----

static HRESULT textOf(LPCWSTR s, LPWSTR *o) {
    SIZE_T n = (lstrlenW(s) + 1) * sizeof(WCHAR);
    *o = static_cast<LPWSTR>(CoTaskMemAlloc(n));
    if (!*o) return E_OUTOFMEMORY;
    memcpy(*o, s, n);
    return S_OK;
}
class Store final : public IPropertyStore {
public:
    COUNTED
    STDMETHODIMP QueryInterface(REFIID i, void **o) override {
        if (i != __uuidof(IUnknown) && i != __uuidof(IPropertyStore)) { *o = nullptr; return refuse("the device's properties", i); }
        AddRef();
        *o = static_cast<IPropertyStore *>(this);
        return S_OK;
    }
    STDMETHODIMP GetCount(DWORD *n) override { *n = 0; return S_OK; }
    STDMETHODIMP GetAt(DWORD, PROPERTYKEY *) override { return E_INVALIDARG; }
    STDMETHODIMP GetValue(REFPROPERTYKEY k, PROPVARIANT *v) override {
        static const GUID device = {0xa45c254e, 0xdf1c, 0x4efd, {0x80, 0x20, 0x67, 0xd1, 0x46, 0xa8, 0x50, 0xe0}}, shape = {0x1da5d803, 0xd492, 0x4edd, {0x8c, 0x23, 0xe0, 0xc0, 0xff, 0xee, 0x7f, 0x0e}},
                          engine = {0xf19f064d, 0x082c, 0x4e27, {0xbc, 0x73, 0x68, 0x82, 0xa1, 0xbb, 0x8e, 0x4c}}, face = {0x026e516e, 0xb814, 0x414b, {0x83, 0xcd, 0x85, 0x6d, 0x6f, 0xef, 0x48, 0x22}};
        memset(v, 0, sizeof *v);
        if ((k.fmtid == device && (k.pid == 14 || k.pid == 2)) || (k.fmtid == face && k.pid == 2)) {
            v->vt = VT_LPWSTR;
            return textOf(L"Speakers", &v->pwszVal);
        }
        if (k.fmtid == shape && k.pid == 0) v->vt = VT_UI4, v->ulVal = Speakers;
        else if (k.fmtid == shape && k.pid == 3) v->vt = VT_UI4, v->ulVal = SPEAKER_FRONT_LEFT | SPEAKER_FRONT_RIGHT;
        else if (k.fmtid == shape && k.pid == 4) { v->vt = VT_LPWSTR; return textOf(DEVICE + 17, &v->pwszVal); }
        else if (k.fmtid == engine && (k.pid == 0 || k.pid == 3)) {
            WAVEFORMATEXTENSIBLE *f = static_cast<WAVEFORMATEXTENSIBLE *>(CoTaskMemAlloc(sizeof *f));
            if (!f) return E_OUTOFMEMORY;
            mixFormat(f);
            v->vt = VT_BLOB, v->blob.cbSize = sizeof *f, v->blob.pBlobData = reinterpret_cast<BYTE *>(f);
        } else {
            vlog("mmdevapi: the device has no property {%08x-%04x-...} %u", k.fmtid.Data1, k.fmtid.Data2, k.pid);
        }
        return S_OK;
    }
    STDMETHODIMP SetValue(REFPROPERTYKEY, REFPROPVARIANT) override { return STG_E_ACCESSDENIED; }
    STDMETHODIMP Commit() override { return S_OK; }
};
static HRESULT make(REFIID i, void **o) {
    *o = nullptr;
    if (i == __uuidof(IAudioClient) || i == __uuidof(IAudioClient2) || i == __uuidof(IAudioClient3)) *o = static_cast<IAudioClient3 *>(new Client);
    else if (i == __uuidof(IAudioSessionManager) || i == __uuidof(IAudioSessionManager2)) *o = static_cast<IAudioSessionManager2 *>(new Manager);
    else if (i == __uuidof(IAudioEndpointVolume) || i == __uuidof(IAudioEndpointVolumeEx)) *o = static_cast<IAudioEndpointVolumeEx *>(new Master);
    else return refuse("the sound device", i);
    return S_OK;
}
class Device final : public IMMDevice, public IMMEndpoint {
public:
    COUNTED
    STDMETHODIMP QueryInterface(REFIID i, void **o) override {
        if (i == __uuidof(IUnknown) || i == __uuidof(IMMDevice)) *o = static_cast<IMMDevice *>(this);
        else if (i == __uuidof(IMMEndpoint)) *o = static_cast<IMMEndpoint *>(this);
        else { *o = nullptr; return refuse("the sound device itself", i); }
        AddRef();
        return S_OK;
    }
    STDMETHODIMP Activate(REFIID i, DWORD, PROPVARIANT *, void **o) override { return o ? make(i, o) : E_POINTER; }
    STDMETHODIMP OpenPropertyStore(DWORD, IPropertyStore **o) override { *o = new Store; return S_OK; }
    STDMETHODIMP GetId(LPWSTR *o) override { return textOf(DEVICE, o); }
    STDMETHODIMP GetState(DWORD *d) override { *d = DEVICE_STATE_ACTIVE; return S_OK; }
    STDMETHODIMP GetDataFlow(EDataFlow *f) override { *f = eRender; return S_OK; }
};
class Devices final : public IMMDeviceCollection {
    UINT n;
public:
    COUNTED
    explicit Devices(UINT k) : n(k) {}
    STDMETHODIMP QueryInterface(REFIID i, void **o) override {
        if (i != __uuidof(IUnknown) && i != __uuidof(IMMDeviceCollection)) { *o = nullptr; return refuse("the sound devices", i); }
        AddRef();
        *o = static_cast<IMMDeviceCollection *>(this);
        return S_OK;
    }
    STDMETHODIMP GetCount(UINT *k) override { *k = n; return S_OK; }
    STDMETHODIMP Item(UINT i, IMMDevice **o) override { *o = i < n ? new Device : nullptr; return i < n ? S_OK : E_INVALIDARG; }
};
class Enumerator final : public IMMDeviceEnumerator {
public:
    COUNTED
    STDMETHODIMP QueryInterface(REFIID i, void **o) override {
        if (i != __uuidof(IUnknown) && i != __uuidof(IMMDeviceEnumerator)) { *o = nullptr; return refuse("MMDeviceEnumerator", i); }
        AddRef();
        *o = static_cast<IMMDeviceEnumerator *>(this);
        return S_OK;
    }
    STDMETHODIMP EnumAudioEndpoints(EDataFlow f, DWORD state, IMMDeviceCollection **o) override {
        *o = new Devices(f != eCapture && (state & DEVICE_STATE_ACTIVE) ? 1 : 0);
        return S_OK;
    }
    STDMETHODIMP GetDefaultAudioEndpoint(EDataFlow f, ERole, IMMDevice **o) override {
        *o = f == eRender ? new Device : nullptr;
        return *o ? S_OK : HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
    }
    STDMETHODIMP GetDevice(LPCWSTR id, IMMDevice **o) override {
        if (!id || !o) return E_POINTER;
        *o = lstrcmpiW(id, DEVICE) ? nullptr : new Device;
        return *o ? S_OK : HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
    }
    STDMETHODIMP RegisterEndpointNotificationCallback(IMMNotificationClient *) override { return S_OK; }  // (it is always the same one)
    STDMETHODIMP UnregisterEndpointNotificationCallback(IMMNotificationClient *) override { return S_OK; }
};

// ---- what is asked for by the DLL's own names ----

class Asked final : public IActivateAudioInterfaceAsyncOperation, public IAgileObject {
public:
    COUNTED
    IID iid;
    HRESULT result;
    IUnknown *made;
    IActivateAudioInterfaceCompletionHandler *handler;
    ~Asked() { if (made) made->Release(); if (handler) handler->Release(); }
    STDMETHODIMP QueryInterface(REFIID i, void **o) override {
        if (i == __uuidof(IUnknown) || i == __uuidof(IActivateAudioInterfaceAsyncOperation)) *o = static_cast<IActivateAudioInterfaceAsyncOperation *>(this);
        else if (i == __uuidof(IAgileObject)) *o = static_cast<IAgileObject *>(this);
        else { *o = nullptr; return refuse("a question for a sound device", i); }
        AddRef();
        return S_OK;
    }
    STDMETHODIMP GetActivateResult(HRESULT *r, IUnknown **o) override {
        *r = result;
        *o = made;
        if (made) made->AddRef();
        return S_OK;
    }
    static DWORD WINAPI answer(void *p) {
        Asked *a = static_cast<Asked *>(p);
        CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        void *o = nullptr;
        a->result = make(a->iid, &o);
        a->made = static_cast<IUnknown *>(o);
        a->handler->ActivateCompleted(a);
        a->Release();
        CoUninitialize();
        return 0;
    }
};
STDAPI ActivateAudioInterfaceAsync(LPCWSTR path, REFIID i, PROPVARIANT *, IActivateAudioInterfaceCompletionHandler *h, IActivateAudioInterfaceAsyncOperation **o);
extern "C" HRESULT WINAPI ActivateAudioInterfaceAsync(LPCWSTR path, REFIID i, PROPVARIANT *, IActivateAudioInterfaceCompletionHandler *h, IActivateAudioInterfaceAsyncOperation **o) {
    if (!path || !h || !o) return E_POINTER;
    vlog("mmdevapi: %S is asked for", path);
    Asked *a = new Asked;
    a->iid = i;
    a->handler = h;
    h->AddRef();
    a->AddRef();
    HANDLE t = CreateThread(nullptr, 0, Asked::answer, a, 0, nullptr);
    if (!t) { delete a; return E_OUTOFMEMORY; }
    CloseHandle(t);
    *o = a;
    return S_OK;
}

class Factory final : public IClassFactory {
public:
    COUNTED
    STDMETHODIMP QueryInterface(REFIID i, void **o) override {
        if (i != __uuidof(IUnknown) && i != __uuidof(IClassFactory)) { *o = nullptr; return refuse("mmdevapi's factory", i); }
        AddRef();
        *o = static_cast<IClassFactory *>(this);
        return S_OK;
    }
    STDMETHODIMP CreateInstance(IUnknown *outer, REFIID i, void **o) override {
        *o = nullptr;
        if (outer) return CLASS_E_NOAGGREGATION;
        Enumerator *e = new Enumerator;
        HRESULT h = e->QueryInterface(i, o);
        e->Release();
        return h;
    }
    STDMETHODIMP LockServer(BOOL) override { return S_OK; }
};
// Who wants to hear that another app plays now, or a call comes (kinds, an object of theirs): it never does.
extern "C" HRESULT WINAPI ord_10(DWORD, IUnknown *) { return S_OK; }
extern "C" HRESULT WINAPI ord_11(IUnknown *) { return S_OK; }

extern "C" HRESULT WINAPI DllGetClassObject(REFCLSID c, REFIID i, LPVOID *o) {
    *o = nullptr;
    if (c != __uuidof(MMDeviceEnumerator)) {
        vlog("mmdevapi: no class {%08x-%04x-...}", c.Data1, c.Data2);
        return CLASS_E_CLASSNOTAVAILABLE;
    }
    Factory *f = new Factory;
    HRESULT h = f->QueryInterface(i, o);
    f->Release();
    return h;
}
extern "C" HRESULT WINAPI DllCanUnloadNow() { return S_FALSE; }
extern "C" HRESULT WINAPI DllRegisterServer() { return S_OK; }
extern "C" HRESULT WINAPI DllUnregisterServer() { return S_OK; }

extern "C" void *__stdcall missing(const char *what) {
    vlog("mmdevapi: %s is asked for, and is not there yet", what);
    return nullptr;
}
extern "C" BOOL WINAPI DllMain(HINSTANCE, DWORD why, LPVOID) {
    if (why == DLL_PROCESS_ATTACH) g_wake = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    return TRUE;
}
