// Draws a frame of the compositor on the processor. A row of an item is where all its linear conditions hold (its rectangle and the clips, in
// whatever way they are turned), so that nothing is tested pixel by pixel.
#include "compose.h"

#include <math.h>
#include <sched.h>
#include <string.h>

#include <algorithm>
#include <atomic>

namespace {
inline u32 mul(u32 a, u32 b) {  // of two numbers of 0..255
    u32 t = a * b + 128;
    return (t + (t >> 8)) >> 8;
}
inline u32 scale(u32 c, u32 k) {  // all four parts of a color
    u32 rb = (c & 0xFF00FF) * k + 0x800080, ag = ((c >> 8) & 0xFF00FF) * k + 0x800080;
    rb = ((rb + ((rb >> 8) & 0xFF00FF)) >> 8) & 0xFF00FF;
    ag = (ag + ((ag >> 8) & 0xFF00FF)) & 0xFF00FF00;
    return rb | ag;
}
inline u32 over(u32 s, u32 d) { return (s >> 24) == 255 ? s : s + scale(d, 255 - (s >> 24)); }
inline u32 mix(u32 a, u32 b, u32 k) {  // k: 0..256
    u32 rb = ((a & 0xFF00FF) * (256 - k) + (b & 0xFF00FF) * k) >> 8, ag = ((a >> 8) & 0xFF00FF) * (256 - k) + ((b >> 8) & 0xFF00FF) * k;
    return (rb & 0xFF00FF) | (ag & 0xFF00FF00);
}
inline float half(u16 h) {
    u32 s = (h & 0x8000u) << 16, e = (h >> 10) & 31, m = h & 1023;
    if (!e) return 0;
    u32 v = s | (e + 112) << 23 | m << 13;
    float f;
    memcpy(&f, &v, 4);
    return f;
}
inline u32 byteOf(float f) { return f <= 0 ? 0 : f >= 1 ? 255 : static_cast<u32>(f * 255 + 0.5f); }

inline u32 texel(const Bits& b, int x, int y) {
    const u8* row = b.data + y * b.pitch;
    switch (b.format) {
    case 87: case 91: case 90: return reinterpret_cast<const u32*>(row)[x];                 // B8G8R8A8
    case 88: case 93: case 92: return reinterpret_cast<const u32*>(row)[x] | 0xFF000000;    // B8G8R8X8
    case 28: case 29: case 27: {                                                            // R8G8B8A8
        u32 c = reinterpret_cast<const u32*>(row)[x];
        return (c & 0xFF00FF00) | (c & 0xFF) << 16 | ((c >> 16) & 0xFF);
    }
    case 65: return row[x] * 0x01010101u;                                                   // A8
    case 61: return row[x] | row[x] << 8 | row[x] << 16 | 0xFF000000;                       // R8
    case 10: {                                                                              // R16G16B16A16 of halves
        const u16* h = reinterpret_cast<const u16*>(row) + x * 4;
        return byteOf(half(h[2])) | byteOf(half(h[1])) << 8 | byteOf(half(h[0])) << 16 | byteOf(half(h[3])) << 24;
    }
    }
    return 0;
}

struct Sampler {
    const Paint* p;
    bool smooth;
    int l, t, r, b;  // the texels there are
    i32 u, v, du, dv;  // of 65536ths
    void start(const Paint& q, float x, float y) {
        p = &q;
        const Mat& m = q.from;
        l = std::max(0, static_cast<int>(floorf(q.area.left + 0.01f)));
        t = std::max(0, static_cast<int>(floorf(q.area.top + 0.01f)));
        r = std::min<int>(q.bits.width, static_cast<int>(ceilf(q.area.right - 0.01f))) - 1;
        b = std::min<int>(q.bits.height, static_cast<int>(ceilf(q.area.bottom - 0.01f))) - 1;
        float fu = x * m.a + y * m.c + m.x, fv = x * m.b + y * m.d + m.y;
        // A picture that lies on the pixels one to one, turned or not, needs no smoothing.
        auto whole = [](float f) { return fabsf(f - floorf(f + 0.5f)) < 0.02f; };
        bool straight = whole(m.a) && whole(m.b) && whole(m.c) && whole(m.d) && fabsf(fabsf(m.a) + fabsf(m.b) - 1) < 0.02f && fabsf(fabsf(m.c) + fabsf(m.d) - 1) < 0.02f;
        smooth = q.smooth && !(straight && whole(fu - 0.5f) && whole(fv - 0.5f));
        if (smooth) fu -= 0.5f, fv -= 0.5f;
        u = static_cast<i32>(floorf(fu * 65536 + 0.5f)), v = static_cast<i32>(floorf(fv * 65536 + 0.5f));
        du = static_cast<i32>(floorf(m.a * 65536 + 0.5f)), dv = static_cast<i32>(floorf(m.b * 65536 + 0.5f));
    }
    bool empty() const { return r < l || b < t; }
    u32 next() {
        int x = u >> 16, y = v >> 16;
        u32 c;
        if (smooth) {
            u32 kx = (u >> 8) & 255, ky = (v >> 8) & 255;
            int x0 = std::min(std::max(x, l), r), x1 = std::min(std::max(x + 1, l), r), y0 = std::min(std::max(y, t), b), y1 = std::min(std::max(y + 1, t), b);
            c = mix(mix(texel(p->bits, x0, y0), texel(p->bits, x1, y0), kx), mix(texel(p->bits, x0, y1), texel(p->bits, x1, y1), kx), ky);
        } else {
            if (p->spread) {
                int n = r - l + 1, k = (x - l) % (p->spread == 2 ? 2 * n : n);
                if (k < 0) k += p->spread == 2 ? 2 * n : n;
                x = l + (k < n ? k : 2 * n - 1 - k);
            }
            c = texel(p->bits, std::min(std::max(x, l), r), std::min(std::max(y, t), b));
        }
        u += du, v += dv;
        return c;
    }
};

// Narrows [x0, x1) to where lo <= at + step * x < hi.
void narrow(float at, float step, float lo, float hi, float* x0, float* x1) {
    if (step > -1e-7f && step < 1e-7f) {
        if (at < lo || at >= hi) *x1 = *x0;
        return;
    }
    float p = (lo - at) / step, q = (hi - at) / step;
    if (p > q) std::swap(p, q);
    *x0 = std::max(*x0, p);
    *x1 = std::min(*x1, q);
}
}  // namespace

static void draw(const Canvas& c, const Item& i, int first, int last) {  // of the rows first..last
    u32 opacity = byteOf(i.opacity);
    if (!opacity) return;
    // The rows: from the corners of each clip.
    float top = 0, bottom = c.height;
    for (const Clip& k : i.clips) {
        Mat to;
        if (!k.from.inverse(&to)) return;
        float lo = 1e9f, hi = -1e9f;
        for (int n = 0; n < 4; n++) {
            float u = n & 1 ? k.area.right : k.area.left, v = n & 2 ? k.area.bottom : k.area.top, y = u * to.b + v * to.d + to.y;
            lo = std::min(lo, y), hi = std::max(hi, y);
        }
        top = std::max(top, lo), bottom = std::min(bottom, hi);
    }
    u32 solid = 0;
    if (i.colored) {
        u32 a = byteOf(i.color[3]);
        solid = mul(byteOf(i.color[2]), a) | mul(byteOf(i.color[1]), a) << 8 | mul(byteOf(i.color[0]), a) << 16 | a << 24;
        solid = scale(solid, opacity);
        if (!(solid >> 24)) return;
    }
    int y0 = std::max(first, static_cast<int>(ceilf(top - 0.5f))), y1 = std::min(last, static_cast<int>(ceilf(bottom - 0.5f)));
    for (int y = y0; y < y1; y++) {
        float cy = y + 0.5f, from = 0, to = c.width;  // in the middles of pixels, so x stands for x + 0.5
        for (const Clip& k : i.clips) {
            narrow(k.from.x + cy * k.from.c + 0.5f * k.from.a, k.from.a, k.area.left, k.area.right, &from, &to);
            narrow(k.from.y + cy * k.from.d + 0.5f * k.from.b, k.from.b, k.area.top, k.area.bottom, &from, &to);
            if (from >= to) break;
        }
        int x0 = std::max(0, static_cast<int>(ceilf(from - 1e-3f))), x1 = std::min<int>(c.width, static_cast<int>(ceilf(to - 1e-3f)));
        if (x0 >= x1) continue;
        u32 *o = c.pixels + y * c.width + x0, *end = c.pixels + y * c.width + x1;
        Sampler p, m;
        if (i.picture.bits.data) { p.start(i.picture, x0 + 0.5f, cy); if (p.empty()) return; }
        if (i.mask.bits.data) { m.start(i.mask, x0 + 0.5f, cy); if (m.empty()) return; }
        if (i.mask.bits.data) {
            for (; o < end; o++) {
                u32 s = i.colored ? solid : p.next(), k = m.next() >> 24;
                if (!i.colored) k = mul(k, opacity);
                if (!k) continue;
                *o = over(k == 255 ? s : scale(s, k), *o);
            }
        } else if (i.picture.bits.data) {
            if (opacity == 255) for (; o < end; o++) *o = over(p.next(), *o);
            else for (; o < end; o++) *o = over(scale(p.next(), opacity), *o);
        } else if (i.colored) {
            if (solid >> 24 == 255) std::fill(o, end, solid);
            else for (; o < end; o++) *o = over(solid, *o);
        }
    }
}

// A frame is drawn in bands of rows by a few threads: whoever is free takes the next one. (A phone's little cores need long for a page of pictures.)
namespace {
const int BAND = 48;
struct Work {
    pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
    pthread_cond_t begins = PTHREAD_COND_INITIALIZER, ends = PTHREAD_COND_INITIALIZER;
    const Canvas* canvas = nullptr;
    const std::vector<Item>* items = nullptr;
    std::atomic<int> next{0};
    u32 round = 0;
    int helpers = -1, busy = 0;
} g_work;

void bands(const Canvas& c, const std::vector<Item>& items) {
    for (int y; (y = g_work.next.fetch_add(BAND)) < static_cast<int>(c.height);) {
        int end = std::min<int>(y + BAND, c.height);
        std::fill(c.pixels + y * c.width, c.pixels + end * c.width, 0xFF000000);
        for (const Item& i : items) draw(c, i, y, end);
    }
}
void* helper(void*) {
    u32 seen = 0;
    pthread_mutex_lock(&g_work.lock);
    for (;;) {
        while (g_work.round == seen) pthread_cond_wait(&g_work.begins, &g_work.lock);
        seen = g_work.round;
        const Canvas* c = g_work.canvas;
        const std::vector<Item>* items = g_work.items;
        pthread_mutex_unlock(&g_work.lock);
        bands(*c, *items);
        pthread_mutex_lock(&g_work.lock);
        if (!--g_work.busy) pthread_cond_signal(&g_work.ends);
    }
    return nullptr;
}
}  // namespace

void drawAll(const Canvas& c, const std::vector<Item>& items) {
    if (g_work.helpers < 0) {
        cpu_set_t set;
        CPU_ZERO(&set);
        int cores = sched_getaffinity(0, sizeof set, &set) ? 1 : CPU_COUNT(&set);  // (some cores of new phones have no 32-bit ARM)
        g_work.helpers = 0;
        for (int i = 1; i < std::min(cores, 4); i++) {
            pthread_t t;
            if (pthread_create(&t, nullptr, helper, nullptr)) break;
            pthread_detach(t);
            g_work.helpers++;
        }
    }
    pthread_mutex_lock(&g_work.lock);
    g_work.canvas = &c, g_work.items = &items, g_work.next = 0;
    g_work.busy = g_work.helpers;
    g_work.round++;
    pthread_cond_broadcast(&g_work.begins);
    pthread_mutex_unlock(&g_work.lock);
    bands(c, items);
    pthread_mutex_lock(&g_work.lock);
    while (g_work.busy) pthread_cond_wait(&g_work.ends, &g_work.lock);
    pthread_mutex_unlock(&g_work.lock);
}
