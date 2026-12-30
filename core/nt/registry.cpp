// The registry: a tree in memory, filled from what the phone's own packages declare (tools/registry.py) and from here.
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/system_properties.h>
#include <unistd.h>

#include "nt.h"

struct RegValue {
    wstr name;
    u32 type;
    std::vector<u8> data;
    const char* raw = nullptr;  // as it stands in the file, until somebody asks for it
    u32 rawSize = 0;
    char form = 0;
};
struct RegKey {
    wstr name;
    RegKey* parent = nullptr;
    std::map<wstr, RegKey*> keys;
    std::map<wstr, RegValue> values;
    bool dead = false;
};
static RegKey g_top;

// A hive that a program loads for itself (RegLoadAppKey: where the settings of an app live). It is a tree like any other,
// and is written to its file a little after it has changed, since Android ends a process without a word.
struct Hive {
    std::string file;
    RegKey* top;
    bool changed = false;
};
static std::vector<Hive> g_hives;
static pthread_cond_t g_hiveChanged = PTHREAD_COND_INITIALIZER;

static void changed(RegKey* k) {
    if (g_hives.empty()) return;
    while (k->parent && k->parent != &g_top) k = k->parent;
    for (Hive& h : g_hives)
        if (h.top == k && !h.changed) h.changed = true, pthread_cond_signal(&g_hiveChanged);
}

static RegKey* walk(RegKey* k, const wstr& path, bool make, bool* made = nullptr) {
    size_t i = 0;
    if (made) *made = false;
    while (i < path.size()) {
        if (path[i] == u'\\') {
            i++;
            continue;
        }
        size_t e = path.find(u'\\', i);
        if (e == wstr::npos) e = path.size();
        wstr part = path.substr(i, e - i), low = lower(part);
        i = e;
        auto it = k->keys.find(low);
        if (it != k->keys.end()) {
            k = it->second;
            continue;
        }
        if (!make) return nullptr;
        RegKey* n = new RegKey;
        n->name = part;
        n->parent = k;
        k->keys[low] = n;
        k = n;
        if (made) *made = true;
    }
    return k;
}

void registrySet(const char* key, const char* value, u32 type, const void* data, u32 size) {
    RegKey* k = walk(&g_top, wide(key), true);
    if (!value) return;
    wstr n = wide(value);
    RegValue& v = k->values[lower(n)];
    v.name = n;
    v.type = type;
    v.raw = nullptr;
    v.data.assign(static_cast<const u8*>(data), static_cast<const u8*>(data) + size);
}
void registrySetString(const char* key, const char* value, const char* text) {
    wstr t = wide(text);
    registrySet(key, value, 1, t.c_str(), t.size() * 2 + 2);
}
void registrySetDword(const char* key, const char* value, u32 v) { registrySet(key, value, 4, &v, 4); }

static std::vector<u8>& bytes(RegValue& v) {
    if (!v.raw) return v.data;
    std::string d(v.raw, v.rawSize);
    v.raw = nullptr;
    auto text = [&](bool more) {
        wstr w = wide(d.c_str());
        if (more) {
            for (auto& c : w)
                if (c == u'|') c = 0;
            w += u'\0';
        }
        const u8* p = reinterpret_cast<const u8*>(w.c_str());
        v.data.assign(p, p + w.size() * 2 + 2);
    };
    if (v.form == 's' || v.form == 'x') text(false);
    else if (v.form == 'm') text(true);
    else if (v.form == 'd') {
        u32 n = strtoul(d.c_str(), nullptr, 0);
        v.data.assign(reinterpret_cast<u8*>(&n), reinterpret_cast<u8*>(&n) + 4);
    } else {
        for (size_t i = 0; i + 1 < d.size(); i += 2) v.data.push_back(strtoul(d.substr(i, 2).c_str(), nullptr, 16));
    }
    return v.data;
}

// Lines of "key<TAB>value<TAB>type<TAB>data", those of a key together: s text, x text to expand, m texts (each ended by "|"),
// d number, b and q hex. The file is mapped and stays so; a value is made of its line when it is first asked for.
static void load(const std::string& path) {
    u64 from, size;
    int fd = hostOpen(path, O_RDONLY, &from, &size);
    if (fd < 0 || !size) return;
    u32 skip = from & 4095;  // (it need not begin on a page of the archive)
    const char* p = static_cast<const char*>(mmap64(nullptr, size + skip, PROT_READ, MAP_PRIVATE, fd, from - skip));
    close(fd);
    if (p == MAP_FAILED) return;
    p += skip;
    const char *end = p + size, *lastKey = nullptr;
    size_t lastSize = 0;
    RegKey* k = nullptr;
    int n = 0;
    while (p < end) {
        const char* e = static_cast<const char*>(memchr(p, '\n', end - p));
        if (!e) e = end;
        const char* t1 = static_cast<const char*>(memchr(p, '\t', e - p));
        size_t size = (t1 ? t1 : e) - p;
        if (size && (!k || size != lastSize || memcmp(p, lastKey, size))) {
            k = walk(&g_top, wide(std::string(p, size).c_str()), true);
            lastKey = p;
            lastSize = size;
        }
        const char* t2 = t1 ? static_cast<const char*>(memchr(t1 + 1, '\t', e - t1 - 1)) : nullptr;
        if (t2 && t2 + 3 <= e) {
            wstr name = wide(std::string(t1 + 1, t2 - t1 - 1).c_str());
            RegValue& v = k->values[lower(name)];
            v.name = name;
            v.form = t2[1];
            v.type = v.form == 's' ? 1 : v.form == 'x' ? 2 : v.form == 'm' ? 7 : v.form == 'd' ? 4 : v.form == 'q' ? 11 : 3;
            v.raw = t2 + 3;
            v.rawSize = e - v.raw;
            n++;
        }
        p = e + 1;
    }
    logf("vindu: %d registry values from %s", n, path.c_str());
}

#define SM "\\Registry\\Machine\\SYSTEM\\CurrentControlSet\\"
#define SW "\\Registry\\Machine\\SOFTWARE\\Microsoft\\"
void registryInit() {
    load(hostFile("registry.txt"));
    registrySetDword(SM "Control\\Session Manager", "SafeDllSearchMode", 1);
    registrySetDword(SM "Control\\Lsa", "LsaPid", PID);  // The process has its LSA in itself (guest/sspicli): the providers of keys then ask nobody.
    registrySetString(SM "Control\\Nls\\CodePage", "ACP", "1252");
    registrySetString(SM "Control\\Nls\\CodePage", "OEMCP", "1252");
    registrySetString(SM "Control\\Nls\\CodePage", "1252", "C_1252.NLS");
    registrySetString(SM "Control\\Nls\\Language", "Default", "0409");
    registrySetString(SM "Control\\Nls\\Language", "InstallLanguage", "0409");
    registrySetString(SW "Windows NT\\CurrentVersion", "CurrentBuild", "15063");
    registrySetString(SW "Windows NT\\CurrentVersion", "CurrentVersion", "6.3");
    registrySetString(SW "Windows NT\\CurrentVersion", "SystemRoot", "C:\\Windows");
    registrySet("\\Registry\\User\\S-1-5-21-2702878673-795188819-444038987-2781\\Control Panel\\International", nullptr, 0, nullptr, 0);
    // What a phone's maker writes into it, here what Android says of the phone.
    static const struct { const char *name, *property, *otherwise; } phone[] = {
        {"PhoneManufacturer", "ro.product.manufacturer", "Vindu"}, {"PhoneManufacturerDisplayName", "ro.product.brand", "Vindu"},
        {"PhoneModelName", "ro.product.model", "Phone"}, {"PhoneManufacturerModelName", "ro.product.device", "phone"},
        {"PhoneHardwareRevision", "ro.boot.hardware.revision", "1.0"}, {"PhoneHardwareVariant", "ro.product.name", "phone"},
        {"PhoneFirmwareRevision", "ro.build.version.incremental", "1.0"}, {"PhoneROMVersion", "ro.build.display.id", "1.0"},
        {"PhoneSOCVersion", "ro.board.platform", "arm"}, {"PhoneRadioSoftwareRevision", "gsm.version.baseband", "1.0"},
        {"PhoneRadioHardwareRevision", nullptr, "1.0"}, {"PhoneBootLoaderVersion", "ro.bootloader", "1.0"},
        {"PhoneMobileOperatorName", nullptr, "000-88"}, {"PhoneMobileOperatorDisplayName", "gsm.operator.alpha", "Default"}};
    for (auto& p : phone) {
        char v[PROP_VALUE_MAX] = "";
        if (p.property) __system_property_get(p.property, v);
        registrySetString("\\Registry\\Machine\\SYSTEM\\Platform\\DeviceTargetingInfo", p.name, *v ? v : p.otherwise);
    }
}

bool registryGet(const wstr& key, const wstr& value, std::vector<u8>* data) {
    data->clear();
    RegKey* k = walk(&g_top, key, false);
    if (!k) return false;
    auto it = k->values.find(lower(value));
    if (it == k->values.end()) return false;
    *data = bytes(it->second);
    return true;
}

static wstr fullName(const RegKey* k) {
    return k == &g_top || !k ? wstr() : fullName(k->parent) + u"\\" + k->name;
}

static u32 openKey(gva handle, const ObjAttr* oa, bool make, gva disposition) {
    wstr p = text(G<UStr>(oa->name));
    Lock l;
    RegKey* k = &g_top;
    if (oa->root) {
        Key* r = as<Key>(oa->root, OT::Key);
        if (!r) return ST_INVALID_HANDLE;
        k = r->k;
    }
    static bool trusted;
    if (!trusted && lower(p).find(u"root") != wstr::npos && lower(fullName(k) + u"\\" + p).find(u"\\systemcertificates\\root") != wstr::npos) {
        trusted = true;
        trustInit();
    }
    bool made = false;
    RegKey* n = walk(k, p, make, &made);
    if (g_trace) logf("  key %s%s", narrow(oa->root ? fullName(k) + u"\\" + p : p).c_str(), n ? made ? " (made)" : "" : " (absent)");
    if (!n) return ST_NAME_NOT_FOUND;
    if (made) changed(n);
    if (disposition) *G<u32>(disposition) = made ? 1 : 2;
    *G<u32>(handle) = addHandle(new Key(n));
    return ST_OK;
}
SYS(NtOpenKey) { return openKey(a[0], G<ObjAttr>(a[2]), false, 0); }
SYS(NtOpenKeyEx) { return openKey(a[0], G<ObjAttr>(a[2]), false, 0); }
SYS(NtCreateKey) { return openKey(a[0], G<ObjAttr>(a[2]), true, a[6]); }

static u32 giveValue(RegValue& v, u32 cls, u8* o, u32 room, gva lenAt) {
    bytes(v);
    u32 nb = v.name.size() * 2, db = v.data.size(), need;
    u32* d = reinterpret_cast<u32*>(o);
    switch (cls) {
    case 0:
        need = 12 + nb;
        if (lenAt) *G<u32>(lenAt) = need;
        if (room < 12) return ST_BUFFER_TOO_SMALL;
        d[0] = 0, d[1] = v.type, d[2] = nb;
        memcpy(o + 12, v.name.data(), std::min(nb, room - 12));
        break;
    case 1: case 3: {
        u32 at = (20 + nb + 7) & ~7u;
        need = at + db;
        if (lenAt) *G<u32>(lenAt) = need;
        if (room < 20) return ST_BUFFER_TOO_SMALL;
        d[0] = 0, d[1] = v.type, d[2] = at, d[3] = db, d[4] = nb;
        memcpy(o + 20, v.name.data(), std::min(nb, room - 20));
        if (room > at) memcpy(o + at, v.data.data(), std::min(db, room - at));
        break;
    }
    case 2:
        need = 12 + db;
        if (lenAt) *G<u32>(lenAt) = need;
        if (room < 12) return ST_BUFFER_TOO_SMALL;
        d[0] = 0, d[1] = v.type, d[2] = db;
        memcpy(o + 12, v.data.data(), std::min(db, room - 12));
        break;
    case 4:
        need = 8 + db;
        if (lenAt) *G<u32>(lenAt) = need;
        if (room < 8) return ST_BUFFER_TOO_SMALL;
        d[0] = v.type, d[1] = db;
        memcpy(o + 8, v.data.data(), std::min(db, room - 8));
        break;
    default: return ST_INVALID_PARAMETER;
    }
    return room < need ? ST_BUFFER_OVERFLOW : ST_OK;
}

SYS(NtQueryValueKey) {
    wstr n = text(G<UStr>(a[1]));
    Lock l;
    Key* k = as<Key>(a[0], OT::Key);
    if (!k) return ST_INVALID_HANDLE;
    auto it = k->k->values.find(lower(n));
    if (g_trace) logf("  value %s%s", narrow(n).c_str(), it == k->k->values.end() ? " (absent)" : "");
    if (it == k->k->values.end()) return ST_NAME_NOT_FOUND;
    return giveValue(it->second, a[2], G<u8>(a[3]), a[4], a[5]);
}
SYS(NtQueryMultipleValueKey) {  // key, entries {*name, size, offset, type}, their count, buffer, *size, *needed
    struct Entry { gva name; u32 size, offset, type; };
    std::vector<wstr> names;
    Entry* e = G<Entry>(a[1]);
    for (u32 i = 0; i < a[2]; i++) names.push_back(lower(text(G<UStr>(e[i].name))));
    Lock l;
    Key* k = as<Key>(a[0], OT::Key);
    if (!k) return ST_INVALID_HANDLE;
    u32 at = 0, room = *G<u32>(a[4]);
    for (u32 i = 0; i < a[2]; i++) {
        auto it = k->k->values.find(names[i]);
        if (it == k->k->values.end()) return ST_NAME_NOT_FOUND;
        auto& d = bytes(it->second);
        at = (at + 3) & ~3u;
        if (at + d.size() <= room && !d.empty()) memcpy(G<u8>(a[3]) + at, d.data(), d.size());
        e[i].size = d.size();
        e[i].offset = at;
        e[i].type = it->second.type;
        at += d.size();
    }
    *G<u32>(a[4]) = at;
    if (a[5]) *G<u32>(a[5]) = at;
    return at > room ? 0x80000005 : ST_OK;
}
SYS(NtEnumerateValueKey) {
    Lock l;
    Key* k = as<Key>(a[0], OT::Key);
    if (!k) return ST_INVALID_HANDLE;
    u32 i = a[1];
    if (i >= k->k->values.size()) return ST_NO_MORE_ENTRIES;
    return giveValue(std::next(k->k->values.begin(), i)->second, a[2], G<u8>(a[3]), a[4], a[5]);
}

static u32 giveKey(RegKey* k, u32 cls, u8* o, u32 room, gva lenAt) {
    u32 nb = k->name.size() * 2, need;
    u32* d = reinterpret_cast<u32*>(o);
    u32 maxKey = 0, maxName = 0, maxData = 0;
    if (cls == 2 || cls == 4)
        for (auto& x : k->keys) maxKey = std::max<u32>(maxKey, x.second->name.size() * 2);
    if (cls == 2 || cls == 4)
        for (auto& x : k->values)
        maxName = std::max<u32>(maxName, x.second.name.size() * 2), maxData = std::max<u32>(maxData, bytes(x.second).size());
    auto give = [&](u32 head, const void* s, u32 n) {
        need = head + n;
        if (lenAt) *G<u32>(lenAt) = need;
        if (room < head) return ST_BUFFER_TOO_SMALL;
        memset(o, 0, head);
        memcpy(o + head, s, std::min(n, room - head));
        return room < need ? ST_BUFFER_OVERFLOW : ST_OK;
    };
    u32 st;
    switch (cls) {
    case 0:
        st = give(16, k->name.data(), nb);
        if (st != ST_BUFFER_TOO_SMALL) d[3] = nb;
        return st;
    case 1:
        st = give(24, k->name.data(), nb);
        if (st != ST_BUFFER_TOO_SMALL) d[3] = ~0u, d[5] = nb;
        return st;
    case 2:
        st = give(44, "", 0);
        if (st != ST_BUFFER_TOO_SMALL)
            d[3] = ~0u, d[5] = k->keys.size(), d[6] = maxKey, d[8] = k->values.size(), d[9] = maxName, d[10] = maxData;
        return st;
    case 3: {
        wstr n = fullName(k);
        st = give(4, n.data(), n.size() * 2);
        if (st != ST_BUFFER_TOO_SMALL) d[0] = n.size() * 2;
        return st;
    }
    case 4:
        st = give(36, "", 0);
        if (st != ST_BUFFER_TOO_SMALL)
            d[3] = k->keys.size(), d[4] = maxKey, d[5] = k->values.size(), d[6] = maxName, d[7] = maxData, d[8] = nb;
        return st;
    case 7:
        st = give(4, "", 0);
        return st;
    }
    logf("vindu: a key's information class %u", cls);
    return ST_INVALID_PARAMETER;
}
SYS(NtQueryKey) {
    Lock l;
    Key* k = as<Key>(a[0], OT::Key);
    return k ? giveKey(k->k, a[1], G<u8>(a[2]), a[3], a[4]) : ST_INVALID_HANDLE;
}
SYS(NtEnumerateKey) {
    Lock l;
    Key* k = as<Key>(a[0], OT::Key);
    if (!k) return ST_INVALID_HANDLE;
    if (a[1] >= k->k->keys.size()) return ST_NO_MORE_ENTRIES;
    return giveKey(std::next(k->k->keys.begin(), a[1])->second, a[2], G<u8>(a[3]), a[4], a[5]);
}
SYS(NtSetValueKey) {
    wstr n = text(G<UStr>(a[1]));
    Lock l;
    Key* k = as<Key>(a[0], OT::Key);
    if (!k) return ST_INVALID_HANDLE;
    RegValue v;
    v.name = n;
    v.type = a[3];
    if (a[5]) v.data.assign(G<u8>(a[4]), G<u8>(a[4]) + a[5]);
    k->k->values[lower(n)] = v;
    changed(k->k);
    return ST_OK;
}
SYS(NtDeleteValueKey) {
    wstr n = text(G<UStr>(a[1]));
    Lock l;
    Key* k = as<Key>(a[0], OT::Key);
    if (!k) return ST_INVALID_HANDLE;
    if (!k->k->values.erase(lower(n))) return ST_NAME_NOT_FOUND;
    changed(k->k);
    return ST_OK;
}
SYS(NtDeleteKey) {
    Lock l;
    Key* k = as<Key>(a[0], OT::Key);
    if (!k) return ST_INVALID_HANDLE;
    if (!k->k->keys.empty() || !k->k->parent) return ST_CANNOT_DELETE;
    changed(k->k);
    k->k->parent->keys.erase(lower(k->k->name));
    k->k->parent = nullptr;  // the node stays for the handles that have it
    k->k->dead = true;
    return ST_OK;
}
SYS(NtFlushKey) {
    hivesSave();
    return ST_OK;
}

// ---- the hives' files: "VINDUREG", then a key: its values {name, type, data} and its keys {name, key}, each list after its count ----
static void put(std::vector<u8>* o, u32 n) { o->insert(o->end(), reinterpret_cast<u8*>(&n), reinterpret_cast<u8*>(&n) + 4); }
static void put(std::vector<u8>* o, const void* d, u32 n) {
    put(o, n);
    o->insert(o->end(), static_cast<const u8*>(d), static_cast<const u8*>(d) + n);
}
static void putKey(std::vector<u8>* o, RegKey* k) {
    put(o, k->values.size());
    for (auto& v : k->values) {
        put(o, v.second.name.data(), v.second.name.size() * 2);
        put(o, v.second.type);
        auto& d = bytes(v.second);
        put(o, d.data(), d.size());
    }
    put(o, k->keys.size());
    for (auto& x : k->keys) {
        put(o, x.second->name.data(), x.second->name.size() * 2);
        putKey(o, x.second);
    }
}
struct Reading {
    const std::vector<u8>& d;
    size_t at;
    bool bad = false;
    u32 number() {
        u32 n = 0;
        if (d.size() - at < 4) bad = true;
        else memcpy(&n, &d[at], 4), at += 4;
        return n;
    }
    std::vector<u8> piece() {
        u32 n = number();
        if (bad || d.size() - at < n) {
            bad = true;
            return {};
        }
        at += n;
        return std::vector<u8>(d.begin() + (at - n), d.begin() + at);
    }
    wstr name() {
        std::vector<u8> b = piece();
        return wstr(reinterpret_cast<const char16_t*>(b.data()), b.size() / 2);
    }
    void key(RegKey* k, int deep) {
        if (deep > 512) bad = true;
        for (u32 n = number(); n && !bad; n--) {
            RegValue v;
            v.name = name();
            v.type = number();
            v.data = piece();
            if (!bad) k->values[lower(v.name)] = v;
        }
        for (u32 n = bad ? 0 : number(); n && !bad; n--) {
            RegKey* c = new RegKey;
            c->name = name();
            c->parent = k;
            k->keys[lower(c->name)] = c;
            key(c, deep + 1);
        }
    }
};
static const char MAGIC[] = "VINDUREG";

void hivesSave() {
    static pthread_mutex_t one = PTHREAD_MUTEX_INITIALIZER;  // (one writer at a time, and nobody's call waits for the disk)
    pthread_mutex_lock(&one);
    std::vector<std::pair<std::string, std::vector<u8>>> files;
    {
        Lock l;
        for (Hive& h : g_hives) {
            if (!h.changed) continue;
            h.changed = false;
            files.emplace_back(h.file, std::vector<u8>(MAGIC, MAGIC + 8));
            putKey(&files.back().second, h.top);
        }
    }
    for (auto& f : files) {  // whole or not at all: under another name first
        std::string next = f.first + ".new";
        int fd = open(next.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0660);
        bool ok = fd >= 0 && write(fd, f.second.data(), f.second.size()) == static_cast<ssize_t>(f.second.size());
        if (fd >= 0) close(fd);
        if (!ok || rename(next.c_str(), f.first.c_str())) logf("vindu: the settings are not written to %s", f.first.c_str());
    }
    pthread_mutex_unlock(&one);
}
static void* saver(void*) {
    for (;;) {
        pthread_mutex_lock(&g_lock);
        auto any = [] {
            for (Hive& h : g_hives)
                if (h.changed) return true;
            return false;
        };
        while (!any()) pthread_cond_wait(&g_hiveChanged, &g_lock);
        pthread_mutex_unlock(&g_lock);
        usleep(300000);  // what comes together is written together
        hivesSave();
    }
    return nullptr;
}

SYS(NtLoadKeyEx) {  // the key's name, the file, flags, trust key, event, access, *handle, io status
    if (!(a[2] & 0x10) || !a[6]) return ST_NOT_SUPPORTED;  // REG_APP_HIVE: the others are the system's
    std::string host, place;
    wstr nt, name = text(G<UStr>(G<ObjAttr>(a[0])->name));
    bool parent = false;
    Lock l;
    bool there = hostPath(G<ObjAttr>(a[1]), &host, &nt, &parent, nullptr, &place);
    if (g_trace) logf("  hive %s of %s%s", narrow(name).c_str(), narrow(nt).c_str(), there ? "" : " (made)");
    if (!there && !parent) return ST_PATH_NOT_FOUND;
    for (Hive& h : g_hives) {
        if (h.file != place) continue;
        if (!there && !h.changed) h.top->keys.clear(), h.top->values.clear(), h.changed = true;  // it was deleted meanwhile
        *G<u32>(a[6]) = addHandle(new Key(h.top));
        return ST_OK;
    }
    RegKey* k = new RegKey;
    if (there) {
        u64 from, size;
        int fd = hostOpen(host, O_RDONLY, &from, &size);
        std::vector<u8> d(fd >= 0 ? size : 0);
        bool ok = fd >= 0 && pread64(fd, d.data(), d.size(), from) == static_cast<ssize_t>(d.size());
        if (fd >= 0) close(fd);
        Reading r{d, 8};
        if (ok && !d.empty()) {
            if (d.size() < 8 || memcmp(d.data(), MAGIC, 8)) r.bad = true;
            else r.key(k, 0);
        }
        if (!ok || r.bad) return 0xC000014C;  // STATUS_REGISTRY_CORRUPT
    }
    size_t cut = name.rfind(u'\\');
    k->name = name.substr(cut == wstr::npos ? 0 : cut + 1);  // a name of its own, reached by the handle only
    if (g_hives.empty()) {
        pthread_t t;
        pthread_create(&t, nullptr, saver, nullptr);
        pthread_detach(t);
    }
    g_hives.push_back(Hive{place, k});
    if (!there) changed(k);
    *G<u32>(a[6]) = addHandle(new Key(k));
    return ST_OK;
}
SYS(NtSetInformationKey) { return ST_OK; }
SYS(NtNotifyChangeKey) { return ST_PENDING; }
SYS(NtNotifyChangeMultipleKeys) { return ST_PENDING; }
