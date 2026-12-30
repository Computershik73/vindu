// The kernel's half of Windows' cryptography (ksecdd.sys): which DLL has which algorithm, out of the registry.
#include <stdio.h>

#include <algorithm>

#include "nt.h"

static const char KEY[] = "\\Registry\\Machine\\SYSTEM\\CurrentControlSet\\Control\\Cryptography\\";

static std::vector<wstr> list(const std::vector<u8>& v) {
    std::vector<wstr> r;
    const char16_t* p = reinterpret_cast<const char16_t*>(v.data());
    for (size_t n = v.size() / 2, i = 0; i < n && p[i];) {
        wstr s;
        while (i < n && p[i]) s += p[i++];
        i++;
        r.push_back(s);
    }
    return r;
}

static const u32 INTERFACES[] = {1, 2, 3, 4, 5, 6, 7, 0x10001, 0x10002, 0x10003, 0x10004};

struct Answer {  // a buffer whose pointers are offsets from its beginning
    std::vector<u8> b;
    u32 room(u32 n) {
        while (b.size() & 3) b.push_back(0);
        u32 at = b.size();
        b.resize(at + n);
        return at;
    }
    u32 text(const wstr& s) {
        u32 at = room(s.size() * 2 + 2);
        memcpy(&b[at], s.c_str(), s.size() * 2);
        return at;
    }
    u32& word(u32 at) { return *reinterpret_cast<u32*>(&b[at]); }
};

struct Ref { u32 iface; wstr function, provider, image; u32 flags; };

static wstr textIn(const u8* in, u32 inLen, u32 off) {
    wstr s;
    for (; off != ~0u && off + 2 <= inLen; off += 2) {
        char16_t c = *reinterpret_cast<const char16_t*>(in + off);
        if (!c) break;
        s += c;
    }
    return s;
}

// The names of a context's functions, best first: which suites and signatures TLS may take ("SSL"); or, with a function's name, of its providers.
static u32 namesOf(const u8* in, u32 inLen, Answer* a) {  // ..., where the configuration is (1 this machine), the context, the interface
    const u32* h = reinterpret_cast<const u32*>(in);
    if (inLen < 24) return ST_INVALID_PARAMETER;
    char buf[24];
    snprintf(buf, sizeof buf, "%08X", h[4]);
    std::vector<u8> v;
    wstr context = textIn(in, inLen, h[3]), function = textIn(in, inLen, h[5]);
    wstr key = wide(KEY) + u"Configuration\\Local\\" + (context.empty() ? wstr(u"Default") : context) + u"\\" + wide(buf);
    if (h[1] == 0x10202 ? !registryGet(key, u"Functions", &v) : !registryGet(key + u"\\" + function, u"Providers", &v)) return ST_NOT_FOUND;
    std::vector<wstr> all = list(v);
    a->room(8);
    u32 table = a->room(4 * all.size());
    a->word(0) = all.size();
    a->word(4) = table;
    for (size_t i = 0; i < all.size(); i++) {
        u32 t = a->text(all[i]);
        a->word(table + 4 * i) = t;
    }
    return ST_OK;
}

// What a provider has registered (BCryptQueryProviderRegistration): its other names, its DLL and which functions of which interfaces are in it.
static u32 registration(const u8* in, u32 inLen, Answer* a) {  // ..., the provider, 1 for the DLL and 2 for the driver, the interface or 0
    const u32* h = reinterpret_cast<const u32*>(in);
    if (inLen < 24) return ST_INVALID_PARAMETER;
    wstr key = wide(KEY) + u"Providers\\" + textIn(in, inLen, h[2]);
    a->room(16);
    a->word(4) = a->word(8) = a->word(12) = ~0u;
    std::vector<u8> v;
    auto names = [&](const std::vector<wstr>& all) {
        if (all.empty()) return ~0u;
        u32 t = a->room(4 * all.size());
        for (size_t i = 0; i < all.size(); i++) {
            u32 x = a->text(all[i]);
            a->word(t + 4 * i) = x;
        }
        return t;
    };
    if (registryGet(key, u"Aliases", &v)) {
        std::vector<wstr> all = list(v);
        u32 t = names(all);
        a->word(0) = all.size(), a->word(4) = t;
    }
    bool any = false;
    for (u32 mode = 1; mode <= 2; mode++) {
        wstr at = key + (mode == 1 ? u"\\UM" : u"\\KM");
        if (!(h[3] & mode) || !registryGet(at, u"Image", &v)) continue;
        any = true;
        std::vector<wstr> image = list(v);
        u32 r = a->room(12);
        a->word(4 + 4 * mode) = r;
        u32 t = a->text(image.empty() ? wstr() : image[0]);
        a->word(r) = t;
        std::vector<u32> found;
        for (u32 i : INTERFACES) {
            char buf[12];
            snprintf(buf, sizeof buf, "\\%08X", i);
            if ((h[4] && h[4] != i) || !registryGet(at + wide(buf), u"Functions", &v)) continue;
            std::vector<wstr> all = list(v);
            u32 x = a->room(16);
            a->word(x) = i, a->word(x + 8) = all.size();
            if (registryGet(at + wide(buf), u"Flags", &v) && v.size() == 4) memcpy(&a->word(x + 4), v.data(), 4);
            t = names(all);
            a->word(x + 12) = t;
            found.push_back(x);
        }
        t = found.empty() ? ~0u : a->room(4 * found.size());
        for (size_t i = 0; i < found.size(); i++) a->word(t + 4 * i) = found[i];
        a->word(r + 4) = found.size(), a->word(r + 8) = t;
    }
    return any ? ST_OK : ST_NOT_FOUND;
}

static u32 resolve(const u8* in, u32 inLen, Answer* a) {
    const u32* h = reinterpret_cast<const u32*>(in);
    if (inLen < 32) return ST_INVALID_PARAMETER;
    wstr context = textIn(in, inLen, h[2]), function = textIn(in, inLen, h[4]), provider = textIn(in, inLen, h[5]);
    u32 iface = h[3];
    char buf[24];
    std::vector<Ref> found;
    for (u32 i : INTERFACES) {
        if (iface && i != iface) continue;
        snprintf(buf, sizeof buf, "%08X", i);
        wstr base = wide(KEY) + u"Configuration\\Local\\" + (context.empty() ? wstr(u"Default") : context) + u"\\" + wide(buf);
        std::vector<u8> v;
        std::vector<wstr> functions;
        if (!function.empty()) functions.push_back(function);
        else if (registryGet(base, u"Functions", &v)) functions = list(v);
        for (const wstr& f : functions) {
            if (!registryGet(base + u"\\" + f, u"Providers", &v)) continue;
            for (const wstr& p : list(v)) {
                if (!provider.empty() && lower(p) != lower(provider)) continue;
                std::vector<u8> image, flags;
                wstr um = wide(KEY) + u"Providers\\" + p + u"\\UM";
                if (!registryGet(um, u"Image", &image)) continue;
                registryGet(um, u"Flags", &flags);
                std::vector<wstr> im = list(image);
                if (!im.empty()) found.push_back(Ref{i, f, p, im[0], flags.size() == 4 ? *reinterpret_cast<u32*>(flags.data()) : 0});
            }
        }
    }
    if (g_trace) logf("  CNG: %s of %s (%x): %u providers", narrow(function).c_str(), narrow(provider).c_str(), iface, static_cast<u32>(found.size()));
    if (found.empty()) return ST_NOT_FOUND;
    a->room(8);
    u32 table = a->room(4 * found.size());
    a->word(0) = found.size();
    a->word(4) = table;
    for (size_t i = 0; i < found.size(); i++) {
        u32 r = a->room(28), f = a->text(found[i].function), p = a->text(found[i].provider), im = a->room(8), t = a->text(found[i].image);
        a->word(table + 4 * i) = r;
        a->word(r) = found[i].iface;
        a->word(r + 4) = f;
        a->word(r + 8) = p;
        a->word(r + 12) = 0;
        a->word(r + 16) = ~0u;
        a->word(r + 20) = im;
        a->word(r + 24) = ~0u;
        a->word(im) = t;
        a->word(im + 4) = found[i].flags;
    }
    return ST_OK;
}

u32 cngControl(const u8* in, u32 inLen, u8* out, u32 room, u32* used) {
    const u32* h = reinterpret_cast<const u32*>(in);
    *used = 0;
    if (inLen < 8 || h[0] != 0x1A2B3C4D) return ST_INVALID_PARAMETER;
    if (h[1] == 0x10500 || h[1] == 0x10600) return ST_OK;  // an event for when the configuration changes, and no more of it
    if (h[1] != 0x20000 && h[1] != 0x10202 && h[1] != 0x10302 && h[1] != 2) {
        std::string w;
        char b[12];
        for (u32 i = 2; i < std::min(inLen / 4, 24u); i++) snprintf(b, sizeof b, " %x", h[i]), w += b;
        logf("vindu: CNG request %x, %u bytes:%s", h[1], inLen, w.c_str());
        return ST_NOT_SUPPORTED;
    }
    Answer a;
    u32 st = h[1] == 2 ? registration(in, inLen, &a) : h[1] != 0x20000 ? namesOf(in, inLen, &a) : resolve(in, inLen, &a);
    if (st) return st;
    if (a.b.size() > room) {
        if (room < 8) return ST_BUFFER_TOO_SMALL;
        reinterpret_cast<u32*>(out)[0] = ST_BUFFER_TOO_SMALL;
        reinterpret_cast<u32*>(out)[1] = a.b.size();
        *used = 8;
        return ST_BUFFER_OVERFLOW;
    }
    memcpy(out, a.b.data(), a.b.size());
    *used = a.b.size();
    return ST_OK;
}
