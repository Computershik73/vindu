// Files: the phone's C: is a folder here, and names are looked up without regard to case.
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <strings.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <unistd.h>

#include <algorithm>
#include <map>

#include "nt.h"

std::string g_root;

static void dropLocks(File* f);
File::~File() {
    dropLocks(this);
    if (fd > 2) close(fd);
    if (deleteOnClose) dir ? rmdir(host.c_str()) : unlink(host.c_str());
}
Section::~Section() {
    if (fd >= 0) close(fd);
}

static u32 fromErrno(int e) {
    switch (e) {
    case ENOENT: return ST_NAME_NOT_FOUND;
    case ENOTDIR: return ST_PATH_NOT_FOUND;
    case EEXIST: return ST_NAME_COLLISION;
    case EISDIR: return ST_FILE_IS_A_DIRECTORY;
    case ENOTEMPTY: return 0xC0000101;
    case ENOSPC: return 0xC000007F;
    case EMFILE: case ENFILE: return ST_INSUFFICIENT_RESOURCES;
    }
    return ST_ACCESS_DENIED;
}

static bool findInDir(const std::string& dir, const std::string& name, std::string* real) {
    struct stat st;
    if (!lstat((dir + "/" + name).c_str(), &st)) {
        *real = name;
        return true;
    }
    DIR* d = opendir(dir.c_str());
    if (!d) return false;
    std::string want = narrow(lower(wide(name.c_str())));
    bool found = false;
    while (dirent* e = readdir(d))
        if (narrow(lower(wide(e->d_name))) == want) {
            *real = e->d_name;
            found = true;
            break;
        }
    closedir(d);
    return found;
}

void makeFolder(const std::string& path) {
    std::string at = g_root;
    for (size_t i = 0; i < path.size();) {
        size_t e = std::min(path.find('/', i), path.size());
        std::string name = path.substr(i, e - i), real;
        if (!findInDir(at, name, &real)) mkdir((at + "/" + (real = name)).c_str(), 0770);
        at += "/" + real;
        i = e + 1;
    }
}

static bool startsWith(const wstr& s, const wstr& lowPrefix) {
    return s.size() >= lowPrefix.size() && lower(s.substr(0, lowPrefix.size())) == lowPrefix;
}

// The guest's name of a file to this device's. False: no such file; *parentExists then says whether one can be made.
bool hostPath(const ObjAttr* oa, std::string* host, wstr* nt, bool* parentExists, Node** node, std::string* place) {
    wstr p = text(G<UStr>(oa->name));
    if (parentExists) *parentExists = false;
    if (oa->root) {
        File* r = as<File>(oa->root, OT::File);
        if (!r) return false;
        p = p.empty() ? r->nt : r->nt + (r->nt.back() == u'\\' ? u"" : u"\\") + p;
    } else {
        static const wstr prefixes[] = {u"\\??\\c:", u"\\dosdevices\\c:", u"\\??\\global\\c:", u"\\device\\harddiskvolume1",
                                        u"\\??\\\\?\\c:", u"\\??\\harddiskvolume1"};
        bool ok = false;
        for (const wstr& x : prefixes)
            if (startsWith(p, x)) {
                p = p.substr(x.size());
                ok = true;
                break;
            }
        if (!ok && startsWith(p, u"\\systemroot")) {
            p = u"\\Windows" + p.substr(11);
            ok = true;
        }
        if (!ok) return false;
        if (p.empty()) p = u"\\";
    }
    std::string at = g_root;
    Node* n = archiveTop();
    bool exists = true;  // the real folder; "there" is it or the archive's
    wstr full;
    size_t i = 0;
    bool there = true;
    while (i < p.size()) {
        while (i < p.size() && p[i] == u'\\') i++;
        size_t e = p.find(u'\\', i);
        if (e == wstr::npos) e = p.size();
        if (e == i) break;
        wstr part = p.substr(i, e - i);
        i = e;
        if (part == u".") continue;
        if (part == u"..") return false;
        std::string real, name = narrow(part);
        full += u"\\" + part;
        // rpcss.dll is two services, each in a process of its own, with one set of variables: here one of them is a second image.
        if (there && lower(part) == u"dcomlaunch.dll") name = "rpcss.dll";
        n = there ? archiveFind(n, name) : nullptr;
        exists = exists && findInDir(at, name, &real);
        if (exists) {
            at += "/" + real;
        } else if (n) {
            at += "/" + archiveName(n);
        } else {
            bool lastPart = p.find_first_not_of(u'\\', i) == wstr::npos;
            if (parentExists) *parentExists = there && lastPart;
            there = false;
            at += "/" + name;
        }
    }
    *host = !exists && n ? archiveHost(n) : at;
    if (node) *node = n && archiveIsFolder(n) ? n : nullptr;
    if (place) *place = at;
    *nt = full.empty() ? wstr(u"\\") : full;
    return there;
}

static void setTimes(u8* o, const struct stat& s) {  // four FILETIMEs: creation, access, write, change
    auto t = [](time_t sec, long ns) { return (static_cast<u64>(sec) + 11644473600ull) * 10000000ull + ns / 100; };
    u64 v[4] = {t(s.st_mtime, 0), t(s.st_atime, 0), t(s.st_mtime, 0), t(s.st_ctime, 0)};
    memcpy(o, v, 32);
}
static u32 attributes(const struct stat& s) { return S_ISDIR(s.st_mode) ? 0x10 : 0x20; }

// Devices that are no files: what a program asks of them comes to NtDeviceIoControlFile.
static File* openDevice(const ObjAttr* oa) {
    static const char16_t* const names[] = {u"\\device\\cng", u"\\device\\ksecdd", u"\\device\\deviceapi", u"\\??\\nul", u"\\device\\null"};
    wstr n = objectName(oa);
    for (const char16_t* x : names)
        if (n == x || (n.size() > wstr(x).size() && n.compare(0, wstr(x).size(), x) == 0 && n[wstr(x).size()] == u'\\')) {
            File* f = new File;
            f->device = true;
            f->nt = n;
            f->fd = open(n == u"\\device\\cng" || n == u"\\device\\ksecdd" ? "/dev/urandom" : "/dev/null", O_RDWR | O_CLOEXEC);
            return f;
        }
    return nullptr;
}

static u32 openFile(gva handle, u32 access, gva oaAt, gva iosb, u32 disposition, u32 options, gva ea = 0, u32 eaLength = 0) {
    const ObjAttr* oa = G<ObjAttr>(oaAt);
    std::string host;
    wstr nt;
    bool parent = false;
    Lock l;
    wstr name = objectName(oa);
    if (!name.compare(0, 11, u"\\device\\afd") && (name.size() == 11 || name[11] == u'\\')) {
        u32 st;
        File* s = socketOpen(name, ea, eaLength, &st);
        if (s) *G<u32>(handle) = addHandle(s);
        *G<IoStatus>(iosb) = IoStatus{st, 0};
        return st;
    }
    if (File* d = openDevice(oa)) {
        *G<u32>(handle) = addHandle(d);
        *G<IoStatus>(iosb) = IoStatus{ST_OK, 1};
        return ST_OK;
    }
    Node* node = nullptr;
    std::string place;
    bool there = hostPath(oa, &host, &nt, &parent, &node, &place);
    if (host.empty()) {
        if (g_trace || g_snaps) logf("vindu: no such device: %s", narrow(G<UStr>(oa->name)).c_str());
        return ST_NAME_NOT_FOUND;
    }
    if (g_trace) logf("  file %s%s", narrow(nt).c_str(), there ? "" : " (absent)");
    // FILE_SUPERSEDE 0, OPEN 1, CREATE 2, OPEN_IF 3, OVERWRITE 4, OVERWRITE_IF 5
    if (there && disposition == 2) return ST_NAME_COLLISION;
    if (!there && (disposition == 1 || disposition == 4)) return parent ? ST_NAME_NOT_FOUND : ST_PATH_NOT_FOUND;
    if (!there && !parent) return ST_PATH_NOT_FOUND;
    bool wantDir = options & 1, wantFile = options & 0x40;
    bool w = access & (0x40000000 | 0x10000000 | 2 | 4), cut = there && (disposition == 0 || disposition >= 4);
    if (!there || ((w || cut) && host[0] == 1)) {  // the folder may be in an archive only, and what is written to must not be
        for (size_t i = g_root.size() + 1; (i = place.find('/', i)) != std::string::npos; i++) mkdir(place.substr(0, i).c_str(), 0770);
        if (there && !node) {
            u64 base, size;
            int from = hostOpen(host, O_RDONLY, &base, &size), to = open(place.c_str(), O_WRONLY | O_CREAT | O_CLOEXEC, 0660);
            std::vector<u8> b(65536);
            for (u64 done = 0; from >= 0 && to >= 0 && done < size && !cut;) {
                ssize_t n = pread64(from, b.data(), std::min<u64>(b.size(), size - done), base + done);
                if (n <= 0 || write(to, b.data(), n) != n) break;
                done += n;
            }
            if (from >= 0) close(from);
            if (to >= 0) close(to);
            host = place;
        }
    }
    File* f = new File;
    f->host = host;
    f->nt = nt;
    f->node = node;
    struct stat st;
    if (!there && wantDir) {
        if (mkdir(host.c_str(), 0770)) {
            unref(f);
            return fromErrno(errno);
        }
        there = true;
        G<IoStatus>(iosb)->info = 2;
    } else {
        G<IoStatus>(iosb)->info = there ? (disposition == 0 || disposition >= 4 ? 3 : 1) : 2;
    }
    if (there && hostStat(host, &st) && S_ISDIR(st.st_mode)) {
        if (wantFile) {
            unref(f);
            return ST_FILE_IS_A_DIRECTORY;
        }
        f->dir = true;
    } else {
        if (there && wantDir) {
            unref(f);
            return ST_NOT_A_DIRECTORY;
        }
        f->fixed = host[0] == 1;
        f->fd = hostOpen(host, (w ? O_RDWR : O_RDONLY) | (there ? 0 : O_CREAT) | (cut ? O_TRUNC : 0), &f->base, &f->size);
        if (f->fd < 0) {
            u32 e = fromErrno(errno);
            unref(f);
            return e;
        }
        f->append = (access & 4) && !(access & 2);
    }
    f->sync = options & 0x30;
    f->deleteOnClose = options & 0x1000;
    G<IoStatus>(iosb)->status = ST_OK;
    *G<u32>(handle) = addHandle(f);
    return ST_OK;
}

SYS(NtCreateFile) { return openFile(a[0], a[1], a[2], a[3], a[7], a[8], a[9], a[10]); }
SYS(NtOpenFile) { return openFile(a[0], a[1], a[2], a[3], 1, a[5]); }

u32 cngControl(const u8* in, u32 inLen, u8* out, u32 room, u32* used);

static u32 finishIo(Args a, File* f, u32 status, u32 done) {
    IoStatus* io = G<IoStatus>(a[4]);
    io->status = status;
    io->info = done;
    if (a[1])
        if (Event* e = as<Event>(a[1], OT::Event)) e->set = true, signalObj(e);
    if (a[2] && status < 0xC0000000) queueApc(a.t, Apc{a[2], a[3], a[4], 0});
    if (f->port && a[3] && !a[2] && status < 0xC0000000) {
        post(f->port, Completion{f->portKey, a[3], status, done});
        return f->sync ? status : ST_PENDING;
    }
    return status;
}

SYS(NtReadFile) {
    Lock l;
    File* f = as<File>(a[0], OT::File);
    if (!f) return ST_INVALID_HANDLE;
    if (f->dir) return ST_INVALID_DEVICE_REQUEST;
    if (f->socket) return socketRead(a, f, false);
    const i64* off = a[7] ? G<i64>(a[7]) : nullptr;
    if (f->console) {
        ssize_t n = read(f->fd, G<void>(a[5]), a[6]);
        return finishIo(a, f, n > 0 ? ST_OK : ST_END_OF_FILE, n > 0 ? n : 0);
    }
    u64 at = off && *off >= 0 ? *off : f->pos;
    ssize_t n = f->fixed ? at >= f->size ? 0 : pread64(f->fd, G<void>(a[5]), std::min<u64>(a[6], f->size - at), f->base + at) : pread64(f->fd, G<void>(a[5]), a[6], at);
    if (n < 0) return errno == EFAULT ? ST_ACCESS_VIOLATION : ST_ACCESS_DENIED;
    f->pos = at + n;
    return finishIo(a, f, n || !a[6] ? ST_OK : ST_END_OF_FILE, n);
}

SYS(NtWriteFile) {
    Lock l;
    File* f = as<File>(a[0], OT::File);
    if (!f) return ST_INVALID_HANDLE;
    if (f->socket) return socketRead(a, f, true);
    const i64* off = a[7] ? G<i64>(a[7]) : nullptr;
    if (f->console) {
        ssize_t n = write(f->fd, G<void>(a[5]), a[6]);
        return finishIo(a, f, n >= 0 ? ST_OK : ST_ACCESS_DENIED, n > 0 ? n : 0);
    }
    u64 at = f->pos;
    if (off && *off >= 0) at = *off;
    if (f->append || (off && *off == -1)) at = lseek64(f->fd, 0, SEEK_END);
    ssize_t n = pwrite64(f->fd, G<void>(a[5]), a[6], at);
    if (n < 0) return errno == EFAULT ? ST_ACCESS_VIOLATION : errno == ENOSPC ? 0xC000007F : ST_ACCESS_DENIED;
    f->pos = at + n;
    return finishIo(a, f, ST_OK, n);
}

SYS(NtFlushBuffersFile) {
    G<IoStatus>(a[1])->status = ST_OK;
    return ST_OK;
}

static u32 statOf(const ObjAttr* oa, struct stat* st) {
    std::string host;
    wstr nt;
    bool parent;
    Lock l;
    bool there = hostPath(oa, &host, &nt, &parent);
    if (g_trace) logf("  file %s%s", narrow(G<UStr>(oa->name)).c_str(), there ? "" : " (absent)");
    if (!there) return parent || host.empty() ? ST_NAME_NOT_FOUND : ST_PATH_NOT_FOUND;
    return hostStat(host, st) ? ST_OK : fromErrno(errno);
}

static void networkOpen(u8* o, const struct stat& st) {
    setTimes(o, st);
    u64 v[2] = {(static_cast<u64>(st.st_size) + 4095) & ~4095ull, S_ISDIR(st.st_mode) ? 0 : static_cast<u64>(st.st_size)};
    memcpy(o + 32, v, 16);
    u32 at[2] = {attributes(st), 0};
    memcpy(o + 48, at, 8);
}

SYS(NtQueryAttributesFile) {
    struct stat st;
    u32 e = statOf(G<ObjAttr>(a[0]), &st);
    if (e) return e;
    setTimes(G<u8>(a[1]), st);
    G<u32>(a[1])[8] = attributes(st);
    G<u32>(a[1])[9] = 0;
    return ST_OK;
}
SYS(NtQueryFullAttributesFile) {
    struct stat st;
    u32 e = statOf(G<ObjAttr>(a[0]), &st);
    if (!e) networkOpen(G<u8>(a[1]), st);
    return e;
}

SYS(NtQueryInformationFile) {
    Lock l;
    File* f = as<File>(a[0], OT::File);
    if (!f) return ST_INVALID_HANDLE;
    u8* o = G<u8>(a[2]);
    u32 room = a[3], cls = a[4], used = 0, st = ST_OK;
    struct stat s;
    memset(&s, 0, sizeof s);
    if (f->fd >= 0 && !f->fixed ? fstat(f->fd, &s) != 0 : !hostStat(f->host, &s)) return ST_ACCESS_DENIED;
    auto need = [&](u32 n) { return used = n, room >= n; };
    u64 size = f->dir ? 0 : s.st_size, alloc = (size + 4095) & ~4095ull;
    u32 nameLen = f->nt.size() * 2;
    auto putName = [&](u32 at) {
        *reinterpret_cast<u32*>(o + at) = nameLen;
        u32 n = std::min(nameLen, room - at - 4);
        memcpy(o + at + 4, f->nt.data(), n);
        used = at + 4 + n;
        if (n < nameLen) st = ST_BUFFER_OVERFLOW;
    };
    u64* q = reinterpret_cast<u64*>(o);
    u32* d = reinterpret_cast<u32*>(o);
    switch (cls) {
    case 4:  // Basic
        if (!need(40)) return ST_LENGTH_MISMATCH;
        setTimes(o, s);
        d[8] = attributes(s);
        d[9] = 0;
        break;
    case 5:  // Standard
        if (!need(24)) return ST_LENGTH_MISMATCH;
        q[0] = alloc;
        q[1] = size;
        d[4] = 1;
        d[5] = f->dir ? 0x100 : 0;
        break;
    case 6:  // Internal: the file's number
        if (!need(8)) return ST_LENGTH_MISMATCH;
        q[0] = s.st_ino;
        break;
    case 7: case 8: case 16: case 17:  // Ea, Access, Mode, Alignment
        if (!need(4)) return ST_LENGTH_MISMATCH;
        d[0] = cls == 8 ? 0x1F01FF : cls == 16 ? 0x20 : 0;
        break;
    case 9: case 48:  // Name, NormalizedName
        if (room < 8) return ST_LENGTH_MISMATCH;
        putName(0);
        break;
    case 14:  // Position
        if (!need(8)) return ST_LENGTH_MISMATCH;
        q[0] = f->pos;
        break;
    case 18:  // All
        if (room < 104) return ST_LENGTH_MISMATCH;
        memset(o, 0, 104);
        setTimes(o, s);
        d[8] = attributes(s);
        q[5] = alloc;
        q[6] = size;
        d[14] = 1;
        o[61] = f->dir;
        q[8] = s.st_ino;
        d[19] = 0x1F01FF;
        q[10] = f->pos;
        putName(96);
        break;
    case 34:  // NetworkOpen
        if (!need(56)) return ST_LENGTH_MISMATCH;
        networkOpen(o, s);
        break;
    case 35:  // AttributeTag
        if (!need(8)) return ST_LENGTH_MISMATCH;
        d[0] = attributes(s);
        d[1] = 0;
        break;
    case 54:  // IsRemoteDevice
        if (!need(1)) return ST_LENGTH_MISMATCH;
        o[0] = 0;
        break;
    case 59:  // Id: volume serial and 128 bits
        if (!need(24)) return ST_LENGTH_MISMATCH;
        q[0] = 0x56494E44;
        q[1] = s.st_ino;
        q[2] = s.st_dev;
        break;
    default:
        logf("vindu: NtQueryInformationFile class %u", cls);
        return ST_INVALID_INFO_CLASS;
    }
    G<IoStatus>(a[1])->status = st;
    G<IoStatus>(a[1])->info = used;
    return st;
}

SYS(NtSetInformationFile) {
    Lock l;
    File* f = as<File>(a[0], OT::File);
    if (!f) return ST_INVALID_HANDLE;
    const u8* p = G<u8>(a[2]);
    u32 st = ST_OK;
    switch (a[4]) {
    case 4: break;  // times and attributes: nobody has missed them yet
    case 10: case 65: {  // Rename {replace, root, length, name}
        std::string host;
        wstr nt;
        bool parent;
        UStr n;
        n.len = n.max = *reinterpret_cast<const u32*>(p + 8);
        n.buf = a[2] + 12;
        ObjAttr oa{};
        oa.root = *reinterpret_cast<const u32*>(p + 4);
        oa.name = H(&n);
        bool there = hostPath(&oa, &host, &nt, &parent);
        if (there && !p[0]) st = ST_NAME_COLLISION;
        else if (!there && !parent) st = ST_PATH_NOT_FOUND;
        else if (rename(f->host.c_str(), host.c_str())) st = fromErrno(errno);
        else f->host = host, f->nt = nt;
        break;
    }
    case 13: f->deleteOnClose = p[0]; break;
    case 64: f->deleteOnClose = p[0] & 1; break;
    case 14: memcpy(&f->pos, p, 8); break;
    case 19: break;
    case 20: {
        u64 n;
        memcpy(&n, p, 8);
        if (ftruncate64(f->fd, n)) st = fromErrno(errno);
        break;
    }
    case 30: {  // Completion {port, key}
        const u32* c = G<u32>(a[2]);
        f->port = as<IoPort>(c[0], OT::IoPort);
        f->portKey = c[1];
        if (!f->port) return ST_INVALID_HANDLE;
        ref(f->port);
        break;
    }
    case 41: if (f->socket) socketModes(f, *G<u32>(a[2])); break;
    case 43: break;
    default:
        logf("vindu: NtSetInformationFile class %u", a[4]);
        return ST_INVALID_INFO_CLASS;
    }
    G<IoStatus>(a[1])->status = st;
    G<IoStatus>(a[1])->info = 0;
    return st;
}

SYS(NtQueryVolumeInformationFile) {
    Lock l;
    File* f = as<File>(a[0], OT::File);
    if (!f) return ST_INVALID_HANDLE;
    u8* o = G<u8>(a[2]);
    u32* d = G<u32>(a[2]);
    u64* q = G<u64>(a[2]);
    u32 used = 0;
    struct statvfs v;
    memset(&v, 0, sizeof v);
    statvfs(g_root.c_str(), &v);
    switch (a[4]) {
    case 1: {  // Volume
        memset(o, 0, 18);
        d[2] = 0x56494E44;
        used = 18;
        break;
    }
    case 3:
        q[0] = v.f_blocks;
        q[1] = v.f_bavail;
        d[4] = v.f_frsize / 512;
        d[5] = 512;
        used = 24;
        break;
    case 4:
        d[0] = f->console ? 0x50 : 7;  // a console, a disk
        d[1] = f->console ? 0 : 0x20020;
        used = 8;
        break;
    case 5:
        d[0] = 0x00C700FF & ~0x40000u;
        d[1] = 255;
        d[2] = 8;
        memcpy(o + 12, u"NTFS", 8);
        used = 20;
        break;
    case 7:
        q[0] = v.f_blocks;
        q[1] = q[2] = v.f_bavail;
        d[6] = v.f_frsize / 512;
        d[7] = 512;
        used = 32;
        break;
    default:
        logf("vindu: NtQueryVolumeInformationFile class %u", a[4]);
        return ST_INVALID_INFO_CLASS;
    }
    G<IoStatus>(a[1])->status = ST_OK;
    G<IoStatus>(a[1])->info = used;
    return ST_OK;
}

static bool matches(const char16_t* p, const char16_t* s) {  // *, ?, and FsRtl's <, >, "
    for (; *p; p++, s++) {
        if (*p == u'*' || *p == u'<') {
            while (*p == u'*' || *p == u'<') p++;
            if (!*p) return true;
            for (; *s; s++)
                if (matches(p, s)) return true;
            return matches(p, s);
        }
        if (*p == u'"' ? (*s != u'.' && *s) : (*p != u'?' && *p != u'>' && *p != *s)) return false;
        if (!*s) return *p == u'"' || *p == u'>' ? matches(p + 1, s) : false;
    }
    return !*s;
}

SYS(NtQueryDirectoryFile) {
    Lock l;
    File* f = as<File>(a[0], OT::File);
    if (!f || !f->dir) return f ? ST_INVALID_PARAMETER : ST_INVALID_HANDLE;
    u8* o = G<u8>(a[5]);
    u32 room = a[6], cls = a[7];
    bool single = a[8] & 0xFF, restart = a[10] & 0xFF;
    // Directory 1, FullDirectory 2, BothDirectory 3, Names 12, IdBoth 37, IdFull 38
    u32 nameAt = cls == 1 ? 64 : cls == 2 ? 68 : cls == 3 ? 94 : cls == 12 ? 12 : cls == 37 ? 104 : cls == 38 ? 80 : 0;
    if (!nameAt) {
        logf("vindu: NtQueryDirectoryFile class %u", cls);
        return ST_INVALID_INFO_CLASS;
    }
    if (!f->listed || restart) {
        wstr pat = a[9] ? lower(text(G<UStr>(a[9]))) : wstr();
        f->list.clear();
        f->next = 0;
        f->listed = true;
        std::vector<std::string> all;
        if (f->node) {
            archiveList(f->node, &all);
            all.push_back(".");
            all.push_back("..");
        }
        if (DIR* d = f->host[0] == 1 ? nullptr : opendir(f->host.c_str())) {
            while (dirent* e = readdir(d)) all.push_back(e->d_name);
            closedir(d);
        }
        std::map<std::string, std::string> once;  // what is in both is one
        for (const std::string& n : all) {
            wstr w = lower(wide(n.c_str()));
            if (pat.empty() || pat == u"*" || matches(pat.c_str(), w.c_str())) once.emplace(narrow(w), n);
        }
        for (auto& n : once) f->list.push_back(n.second);
        if (f->list.empty()) return ST_NO_SUCH_FILE;
    }
    if (f->next >= f->list.size()) return ST_NO_MORE_FILES;
    u32 used = 0, last = ~0u;
    while (f->next < f->list.size()) {
        const std::string& n = f->list[f->next];
        wstr w = wide(n.c_str());
        u32 at = (used + 7) & ~7u, bytes = w.size() * 2;
        if (at + nameAt + bytes > room) {
            if (last == ~0u) return ST_BUFFER_OVERFLOW;
            break;
        }
        u8* e = o + at;
        memset(e, 0, nameAt);
        *reinterpret_cast<u32*>(e + 4) = f->next + 1;
        if (cls == 12) {
            *reinterpret_cast<u32*>(e + 8) = bytes;
        } else {
            struct stat s;
            memset(&s, 0, sizeof s);
            Node* k = archiveFind(f->node, n);
            if ((f->host[0] == 1 || !hostStat(f->host + "/" + n, &s)) && !(k && hostStat(archiveHost(k), &s))) s.st_mode = S_IFDIR;
            setTimes(e + 8, s);
            u64 size = S_ISDIR(s.st_mode) ? 0 : s.st_size, alloc = (size + 4095) & ~4095ull, id = s.st_ino;
            memcpy(e + 40, &size, 8);
            memcpy(e + 48, &alloc, 8);
            *reinterpret_cast<u32*>(e + 56) = attributes(s);
            *reinterpret_cast<u32*>(e + 60) = bytes;
            if (cls == 37) memcpy(e + 96, &id, 8);
            if (cls == 38) memcpy(e + 72, &id, 8);
        }
        memcpy(e + nameAt, w.data(), bytes);
        if (last != ~0u) *reinterpret_cast<u32*>(o + last) = at - last;
        last = at;
        used = at + nameAt + bytes;
        f->next++;
        if (single) break;
    }
    G<IoStatus>(a[4])->status = ST_OK;
    G<IoStatus>(a[4])->info = used;
    return ST_OK;
}

// Locks on parts of a file, between the handles of this process: a database is opened by several connections at once.
struct FileLock { File* owner; std::string host; u64 from, to; u32 key; bool alone; };
static std::vector<FileLock> g_fileLocks;
static pthread_cond_t g_unlocked = PTHREAD_COND_INITIALIZER;
static void dropLocks(File* f) {  // g_lock held
    size_t n = g_fileLocks.size();
    g_fileLocks.erase(std::remove_if(g_fileLocks.begin(), g_fileLocks.end(), [&](const FileLock& l) { return l.owner == f; }), g_fileLocks.end());
    if (g_fileLocks.size() != n) pthread_cond_broadcast(&g_unlocked);
}
SYS(NtLockFile) {  // file, event, apc, context, iosb, *offset, *length, key, fail at once, exclusive
    Lock l;
    File* f = as<File>(a[0], OT::File);
    if (!f || f->dir) return f ? ST_INVALID_PARAMETER : ST_INVALID_HANDLE;
    FileLock n{f, f->host, *G<u64>(a[5]), *G<u64>(a[5]) + *G<u64>(a[6]), a[7], (a[9] & 1) != 0};
    ref(f);
    u32 st = ST_OK;
    for (;;) {
        bool taken = false;
        for (const FileLock& x : g_fileLocks)
            taken |= x.host == n.host && x.from < n.to && n.from < x.to && (x.alone || n.alone);
        if (!taken) {
            g_fileLocks.push_back(n);
            break;
        }
        if (a[8] & 1) {
            st = 0xC0000055;  // STATUS_LOCK_NOT_GRANTED
            break;
        }
        pthread_cond_wait(&g_unlocked, &g_lock);
    }
    unref(f);
    return finishIo(a, f, st, 0);
}
SYS(NtUnlockFile) {  // file, iosb, *offset, *length, key
    Lock l;
    File* f = as<File>(a[0], OT::File);
    if (!f) return ST_INVALID_HANDLE;
    u64 from = *G<u64>(a[2]), to = from + *G<u64>(a[3]);
    for (size_t i = 0; i < g_fileLocks.size(); i++) {
        const FileLock& x = g_fileLocks[i];
        if (x.owner != f || x.from != from || x.to != to || x.key != a[4]) continue;
        g_fileLocks.erase(g_fileLocks.begin() + i);
        pthread_cond_broadcast(&g_unlocked);
        *G<IoStatus>(a[1]) = IoStatus{ST_OK, 0};
        return ST_OK;
    }
    return 0xC000007E;  // STATUS_RANGE_NOT_LOCKED
}
SYS(NtNotifyChangeDirectoryFile) { return ST_PENDING; }  // nothing changes behind the program's back

SYS(NtDeleteFile) {
    std::string host;
    wstr nt;
    Lock l;
    if (!hostPath(G<ObjAttr>(a[0]), &host, &nt, nullptr)) return ST_NAME_NOT_FOUND;
    return unlink(host.c_str()) && rmdir(host.c_str()) ? fromErrno(errno) : ST_OK;
}

SYS(NtDeviceIoControlFile) {  // file, event, apc, context, status, code, in, its size, out, its size
    Lock l;
    File* f = as<File>(a[0], OT::File);
    if (!f) return ST_INVALID_HANDLE;
    if (f->socket) return socketControl(a, f);
    IoStatus* io = G<IoStatus>(a[4]);
    if (f->device && (a[5] == 0x390008 || a[5] == 0x390004)) {  // IOCTL_KSEC_RANDOM_FILL_BUFFER, _RNG
        for (u32 at = 0; at < a[9];) {
            ssize_t n = read(f->fd, G<u8>(a[8]) + at, a[9] - at);
            if (n <= 0) return ST_ACCESS_DENIED;
            at += n;
        }
        *io = IoStatus{ST_OK, a[9]};
        return ST_OK;
    }
    if (f->device && a[5] == 0x390400) {  // IOCTL_KSEC_IPC..: the configuration of CNG
        u32 used, st = cngControl(G<u8>(a[6]), a[7], G<u8>(a[8]), a[9], &used);
        *io = IoStatus{st, used};
        return st;
    }
    logf("vindu: %s: device control %08x, %u bytes in, %u out", narrow(f->nt).c_str(), a[5], a[7], a[9]);
    return ST_INVALID_DEVICE_REQUEST;
}
SYS(NtFsControlFile) { return ST_INVALID_DEVICE_REQUEST; }
SYS(NtCancelIoFile) {
    Lock l;
    if (File* f = as<File>(a[0], OT::File)) if (f->socket) socketCancel(f, 0);
    G<IoStatus>(a[1])->status = ST_OK;
    return ST_OK;
}
SYS(NtCancelIoFileEx) {
    Lock l;
    if (File* f = as<File>(a[0], OT::File))
        if (f->socket) {
            u32 st = socketCancel(f, a[1]);
            *G<IoStatus>(a[2]) = IoStatus{st, 0};
            return st;
        }
    G<IoStatus>(a[2])->status = ST_OK;
    return ST_NOT_FOUND;
}

// ---- sections ----

bool plainSection(Section* s, u64 size) {  // of memory, not of a file
    s->size = (size + 4095) & ~4095ull;
    s->fd = syscall(385 /* memfd_create */, "section", 1u);
    if (s->fd < 0) {  // a kernel before 3.17
        std::string name = g_root + "/section-XXXXXX";
        s->fd = mkstemp(&name[0]);
        if (s->fd >= 0) unlink(name.c_str());
    }
    return s->fd >= 0 && !ftruncate64(s->fd, s->size);
}
SYS(NtCreateSection) {  // handle, access, attributes, size, protection, SEC_ flags, file
    Lock l;
    const i64* want = a[3] ? G<i64>(a[3]) : nullptr;
    u32 flags = a[5];
    Section* s = new Section;
    s->prot = a[4];
    if (a[6]) {
        File* f = as<File>(a[6], OT::File);
        if (!f || f->fd < 0) {
            unref(s);
            return f ? 0xC0000020 : ST_INVALID_HANDLE;
        }
        s->host = f->host;
        s->nt = f->nt;
        struct stat st;
        fstat(f->fd, &st);
        if (f->fixed) st.st_size = f->size;
        if (flags & MEM_IMAGE_) {
            Image i;
            u32 e = imageInfo(f->fd, &i, f->base);
            if (e) {
                unref(s);
                return e;
            }
            s->image = true;
            s->size = i.size;
        } else {
            if (!st.st_size && !(want && *want)) {
                unref(s);
                return 0xC000011E;  // STATUS_MAPPED_FILE_SIZE_ZERO
            }
            s->fd = dup(f->fd);
            s->base = f->base;
            s->size = want && *want ? *want : st.st_size;
            if (static_cast<u64>(st.st_size) < s->size && (s->prot & (PG_RW | PG_RWX)) && ftruncate64(s->fd, s->size)) {
                unref(s);
                return ST_SECTION_PROTECTION;
            }
        }
    } else {
        if (!want || *want <= 0) {
            unref(s);
            return ST_INVALID_PARAMETER;
        }
        if (!plainSection(s, *want)) {
            unref(s);
            return ST_NO_MEMORY;
        }
    }
    *G<u32>(a[0]) = addHandle(s);
    return ST_OK;
}

SYS(NtQuerySection) {
    Lock l;
    Section* s = as<Section>(a[0], OT::Section);
    if (!s) return ST_INVALID_HANDLE;
    u32* o = G<u32>(a[2]);
    if (a[1] == 0) {
        o[0] = 0;
        o[1] = s->image ? 0x1000000 : 0x8000000;
        memcpy(o + 2, &s->size, 8);
        if (a[4]) *G<u32>(a[4]) = 16;
        return ST_OK;
    }
    if (a[1] == 1 && s->image) {
        Image i;
        u64 base, size;
        int fd = hostOpen(s->host, O_RDONLY, &base, &size);
        imageInfo(fd, &i, base);
        close(fd);
        memset(o, 0, 48);
        o[0] = i.preferred + i.entry;
        o[2] = i.stackReserve;
        o[3] = i.stackCommit;
        o[4] = i.subsystem;
        o[5] = i.subMajor << 16 | i.subMinor;
        o[7] = i.characteristics | i.dllCharacteristics << 16;
        o[8] = i.machine | 1u << 16 | (i.managed ? 1u << 24 : 0);
        o[10] = i.size;
        o[11] = i.checksum;
        if (a[4]) *G<u32>(a[4]) = 48;
        return ST_OK;
    }
    return ST_INVALID_INFO_CLASS;
}

SYS(NtMapViewOfSection) {  // section, process, *base, zero bits, commit, *offset, *size, inherit, type, protection
    Lock l;
    Section* s = as<Section>(a[0], OT::Section);
    if (!s) return ST_INVALID_HANDLE;
    u32* base = G<u32>(a[2]);
    u32* size = G<u32>(a[6]);
    if (s->fixed) {
        *base = s->fixed;
        *size = s->size;
        return ST_OK;
    }
    if (s->image) {
        Image i;
        u32 e = mapImage(s->host, s->nt, &i);
        if (e) return e;
        *base = i.base;
        *size = i.size;
        return ST_OK;
    }
    u64 off = a[5] ? *G<u64>(a[5]) : 0;
    if (off & 0xFFFF) return 0xC0000220;  // STATUS_MAPPED_ALIGNMENT
    if (off >= s->size) return 0xC000001F;
    u32 n = *size ? *size : static_cast<u32>(s->size - off);
    n = (n + 4095) & ~4095u;
    u32 prot = a[9];
    gva at = vmReserve(*base, n, prot, MEM_MAPPED_, true, *base != 0);
    if (!at) return *base ? ST_CONFLICTING_ADDRESSES : ST_NO_MEMORY;
    int hp = (prot & 0xFF) == PG_NOACCESS ? PROT_NONE
             : (prot & (PG_RW | PG_WC)) ? PROT_READ | PROT_WRITE
             : (prot & (PG_RWX | PG_XWC)) ? PROT_READ | PROT_WRITE | PROT_EXEC
             : (prot & (PG_RX | PG_X)) ? PROT_READ | PROT_EXEC : PROT_READ;
    int fl = (prot & (PG_WC | PG_XWC)) ? MAP_PRIVATE : MAP_SHARED;
    if (s->base & 4095) {  // a small file of an archive lies anywhere: its bytes are copied
        if (mprotect(G<void>(at), n, PROT_READ | PROT_WRITE) || pread64(s->fd, G<void>(at), std::min<u64>(n, s->size - off), s->base + off) < 0 || mprotect(G<void>(at), n, hp)) {
            vmRelease(at);
            return ST_SECTION_PROTECTION;
        }
    } else if (mmap64(G<void>(at), n, hp, fl | MAP_FIXED, s->fd, s->base + off) == MAP_FAILED) {
        vmRelease(at);
        return ST_SECTION_PROTECTION;
    }
    if (!s->nt.empty()) vmFind(at)->file = s->nt;
    *base = at;
    *size = n;
    return ST_OK;
}

static u32 unmap(gva at) {
    Lock l;
    Region* r = vmFind(at);
    if (!r || r->type == MEM_PRIVATE_) return ST_NOT_MAPPED_VIEW;
    return vmRelease(r->base);
}
SYS(NtUnmapViewOfSection) { return unmap(a[1]); }
SYS(NtUnmapViewOfSectionEx) { return unmap(a[1]); }
SYS(NtFlushVirtualMemory) { return ST_OK; }
SYS(NtExtendSection) { return ST_NOT_SUPPORTED; }
SYS(NtOpenSection) {
    Lock l;
    wstr n = objectName(G<ObjAttr>(a[2]));
    Obj* o = findNamed(n);
    if (g_trace) logf("  section %s%s", narrow(n).c_str(), o ? "" : " (absent)");
    if (!o || o->type != OT::Section) return ST_NAME_NOT_FOUND;
    ref(o);
    *G<u32>(a[0]) = addHandle(o);
    return ST_OK;
}
