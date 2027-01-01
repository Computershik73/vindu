// Files that are read where they lie in a ZIP: the system's in an image of Vindu's, an app's in its APK. A folder of an archive is laid
// under one of C:; what a program writes goes to the real folder (g_root) and is found there first.
//
// What is packed there (on a phone without the room for it all unpacked) is unpacked when somebody first opens it. It stays in g_packed for the next
// start as long as the phone keeps more free room than Android wants to have; what is unpacked then has no name any more and is gone once it is closed.
//
// A file of an archive has a "host name" that begins with the byte 1, and hostOpen, hostStat know both kinds.
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <unistd.h>
#include <zlib.h>

#include <map>

#include "nt.h"

namespace {
struct Archive { int fd; time_t time; u64 base; };  // base: where it begins in its file
std::vector<Archive> g_archives;
}  // namespace
struct Node {
    std::string name;
    std::map<std::string, Node*> kids;  // by the names in small letters
    int archive = -1;                   // -1: a folder
    u32 head = 0, size = 0, number = 0;
    bool packed = false;                // is to be unpacked before it can be read: length bytes in the archive
    u32 method = 0, length = 0, sum = 0;
};
std::string g_packed;  // --packed: where what was unpacked is kept
static Node g_top;
static u32 g_numbers;

static std::string small(const std::string& s) { return narrow(lower(wide(s.c_str()))); }
static Node* kid(Node* n, const std::string& name) {
    Node*& k = n->kids[small(name)];
    if (!k) {
        k = new Node;
        k->name = name;
        k->number = ++g_numbers;
    }
    return k;
}

// What of the archive begins with prefix comes to the folder "to" ("Windows/System32"; empty: C: itself).
// The file: a name, or an open one, "fd:5"; or a part of one, "part:8192,1000:<name>", "fd:5@8192,1000": where it begins and how long it is.
bool addArchive(const char* file, const std::string& prefix, const std::string& to) {
    const char *part = nullptr, *name = file;
    if (!strncmp(file, "part:", 5) && (name = strchr(file + 5, ':'))) part = file + 5, name++;
    else if (!strncmp(file, "fd:", 3) && (part = strchr(file, '@'))) part++;
    if (!name) return false;
    int fd = !strncmp(file, "fd:", 3) ? atoi(file + 3) : open(name, O_RDONLY | O_CLOEXEC);
    struct stat st;
    if (fd < 0 || fstat(fd, &st)) return false;
    u64 base = 0;
    if (part) {
        char* comma;
        base = strtoull(part, &comma, 10);
        if (*comma == ',') st.st_size = strtoull(comma + 1, nullptr, 10);
    }
    // The end's record, then the list of files that it tells of.
    std::vector<u8> b(std::min<u64>(st.st_size, 65557));
    if (pread64(fd, b.data(), b.size(), base + st.st_size - b.size()) != static_cast<ssize_t>(b.size())) return false;
    auto u4 = [](const u8* p) { u32 v; memcpy(&v, p, 4); return v; };
    auto u2 = [](const u8* p) { u16 v; memcpy(&v, p, 2); return v; };
    int end = static_cast<int>(b.size()) - 22;
    while (end >= 0 && u4(&b[end]) != 0x06054B50) end--;
    if (end < 0) return false;
    u32 count = u2(&b[end + 10]), size = u4(&b[end + 12]), at = u4(&b[end + 16]);
    std::vector<u8> list(size);
    if (pread64(fd, list.data(), size, base + at) != static_cast<ssize_t>(size)) return false;
    Node* top = &g_top;
    auto walk = [](Node* n, const std::string& path, bool all) {  // makes the folders on the way
        size_t i = 0;
        while (i < path.size()) {
            size_t e = path.find('/', i);
            if (e == std::string::npos) {
                if (!all) break;
                e = path.size();
            }
            if (e > i) n = kid(n, path.substr(i, e - i));
            i = e + 1;
        }
        return n;
    };
    top = walk(top, to, true);
    int id = g_archives.size();
    g_archives.push_back({fd, st.st_mtime, base});
    u32 strange = 0;
    for (u32 i = 0, p = 0; i < count && p + 46 <= size && u4(&list[p]) == 0x02014B50; i++) {
        u32 n = u2(&list[p + 28]), next = p + 46 + n + u2(&list[p + 30]) + u2(&list[p + 32]);
        if (p + 46 + n > size) break;
        std::string name(reinterpret_cast<char*>(&list[p + 46]), n);
        if (name.compare(0, prefix.size(), prefix) == 0 && name.size() > prefix.size()) {
            name = name.substr(prefix.size());
            Node* d = walk(top, name, false);
            if (name.back() != '/') {
                u32 method = u2(&list[p + 10]);
                if (method && method != 8) {
                    strange++;
                } else {
                    Node* f = kid(d, name.substr(name.rfind('/') + 1));
                    f->archive = id;
                    f->head = u4(&list[p + 42]);
                    f->size = u4(&list[p + 24]);
                    f->method = method, f->length = u4(&list[p + 20]), f->sum = u4(&list[p + 16]);
                    f->packed = method || (base && f->size >= 4096);  // (in the middle of a file it may not begin at a page, and then cannot be mapped)
                }
            }
        }
        p = next;
    }
    if (strange) logf("vindu: %u files of %s are packed in a way that is not known here", strange, file);
    return true;
}

Node* archiveTop() { return g_archives.empty() ? nullptr : &g_top; }
Node* archiveFind(Node* n, const std::string& name) {
    if (!n) return nullptr;
    auto it = n->kids.find(small(name));
    return it == n->kids.end() ? nullptr : it->second;
}
const std::string& archiveName(const Node* n) { return n->name; }
bool archiveIsFolder(const Node* n) { return n->archive < 0; }
std::string archiveHost(const Node* n) {
    char b[24];
    snprintf(b, sizeof b, "\1%p", static_cast<const void*>(n));
    return b;
}
void archiveList(const Node* n, std::vector<std::string>* names) {
    for (auto& k : n->kids) names->push_back(k.second->name);
}
static const Node* nodeOf(const std::string& host) {
    return host.empty() || host[0] != 1 ? nullptr : reinterpret_cast<const Node*>(strtoul(host.c_str() + 1, nullptr, 16));
}

static pthread_mutex_t g_unpacking = PTHREAD_MUTEX_INITIALIZER;
// Files without a name that are open a little longer than they are wanted: a library is opened three times before it is in memory.
struct Loose { const Node* of; int fd; time_t used; };
static std::vector<Loose> g_loose;
static time_t seconds() {
    timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec;
}
static void* closeLoose(void*) {
    for (bool more = true; more;) {
        sleep(2);
        pthread_mutex_lock(&g_unpacking);
        for (size_t i = g_loose.size(); i--;)
            if (seconds() - g_loose[i].used >= 3) close(g_loose[i].fd), g_loose.erase(g_loose.begin() + i);
        more = !g_loose.empty();
        pthread_mutex_unlock(&g_unpacking);
    }
    return nullptr;
}
static void keepLoose(const Node* n, int fd) {
    if (g_loose.empty()) {
        pthread_t t;
        if (pthread_create(&t, nullptr, closeLoose, nullptr)) return;
        pthread_detach(t);
    }
    int more = fcntl(fd, F_DUPFD_CLOEXEC, 3);
    if (more >= 0) g_loose.push_back({n, more, seconds()});
}
// Whether the phone has the room to keep so much for the next time. Android calls it low below 500 MB, or a tenth of a small disk.
static bool roomFor(u32 size) {
    struct statvfs v;
    if (statvfs(g_packed.c_str(), &v)) return false;
    u64 all = static_cast<u64>(v.f_blocks) * v.f_frsize, free = static_cast<u64>(v.f_bavail) * v.f_frsize;
    return free > std::min<u64>(500u << 20, all / 10) + (32u << 20) + size;
}

// The unpacked file of a packed one, made if it is not there yet: named by what is in it, so that two archives may share one.
static int unpacked(const Node* n, u64 from) {
    for (Loose& l : g_loose)
        if (l.of == n) return l.used = seconds(), fcntl(l.fd, F_DUPFD_CLOEXEC, 3);
    char name[32];
    snprintf(name, sizeof name, "/%08x-%x", n->sum, n->size);
    std::string path = g_packed + name, made = path + "." + std::to_string(gettid());
    struct stat st;
    int fd = open(path.c_str(), O_RDONLY | O_CLOEXEC);
    if (fd >= 0 && !fstat(fd, &st) && st.st_size == n->size) return fd;
    if (fd >= 0) close(fd);
    mkdir(g_packed.c_str(), 0700);
    bool keep = roomFor(n->size);
    int out = open(made.c_str(), O_RDWR | O_CREAT | O_TRUNC | O_CLOEXEC, 0600), in = g_archives[n->archive].fd;
    if (out < 0) { logf("vindu: %s cannot be unpacked into %s: %s", n->name.c_str(), g_packed.c_str(), strerror(errno)); return -1; }
    const u32 ROOM = 1 << 18;
    std::vector<u8> a(ROOM), b(ROOM);
    z_stream z{};
    bool good = !n->method || inflateInit2(&z, -15) == Z_OK, ended = !n->method;
    u32 left = n->length, wrote = 0, sum = crc32(0, nullptr, 0);
    while (good && left) {
        u32 k = std::min(left, ROOM);
        good = pread64(in, a.data(), k, from) == static_cast<ssize_t>(k);
        from += k, left -= k;
        if (!good) break;
        z.next_in = a.data(), z.avail_in = k;
        do {
            u32 got = k;
            const u8* p = a.data();
            if (n->method) {
                z.next_out = b.data(), z.avail_out = ROOM;
                int r = inflate(&z, Z_NO_FLUSH);
                good = r == Z_OK || r == Z_STREAM_END || r == Z_BUF_ERROR;
                ended |= r == Z_STREAM_END;
                got = ROOM - z.avail_out, p = b.data();
            } else z.avail_in = 0;
            sum = crc32(sum, p, got), wrote += got;
            good = good && write(out, p, got) == static_cast<ssize_t>(got);
        } while (good && !ended && n->method && !z.avail_out);
    }
    if (n->method) inflateEnd(&z);
    good = good && ended && wrote == n->size && sum == n->sum;
    if (!good || (keep ? rename(made.c_str(), path.c_str()) : unlink(made.c_str()))) {
        logf("vindu: %s cannot be unpacked: %s", n->name.c_str(), good || errno == ENOSPC ? strerror(errno) : "it is damaged");
        close(out), unlink(made.c_str());
        errno = EIO;
        return -1;
    }
    if (!keep) keepLoose(n, out);
    return out;
}

int hostOpen(const std::string& host, int flags, u64* base, u64* size) {
    *base = 0;
    if (const Node* n = nodeOf(host)) {
        if (n->archive < 0) { errno = EISDIR; return -1; }
        if ((flags & O_ACCMODE) != O_RDONLY) { errno = EACCES; return -1; }
        u8 h[30];
        int from = g_archives[n->archive].fd;
        u64 head = g_archives[n->archive].base + n->head;
        if (pread64(from, h, 30, head) != 30) return -1;
        *base = head + 30 + (h[26] | h[27] << 8) + (h[28] | h[29] << 8);
        *size = n->size;
        if (n->packed) {
            pthread_mutex_lock(&g_unpacking);
            int fd = unpacked(n, *base);
            pthread_mutex_unlock(&g_unpacking);
            *base = 0;
            return fd;
        }
        return fcntl(from, F_DUPFD_CLOEXEC, 3);
    }
    int fd = open(host.c_str(), flags | O_CLOEXEC, 0660);
    struct stat st;
    if (fd >= 0 && !fstat(fd, &st)) *size = st.st_size;
    return fd;
}
bool hostStat(const std::string& host, struct stat* st) {
    const Node* n = nodeOf(host);
    if (!n) return !stat(host.c_str(), st);
    memset(st, 0, sizeof *st);
    st->st_mode = n->archive < 0 ? S_IFDIR | 0555 : S_IFREG | 0444;
    st->st_size = n->size;
    st->st_ino = 0x40000000u + n->number;
    st->st_mtime = st->st_atime = st->st_ctime = n->archive < 0 ? 0 : g_archives[n->archive].time;
    return true;
}
// A file of C: by its name in the system's own spelling; empty when there is none.
std::string hostFile(const std::string& path) {
    std::string real = g_root + "/" + path;
    if (!access(real.c_str(), R_OK)) return real;
    Node* n = archiveTop();
    for (size_t i = 0; n && i < path.size();) {
        size_t e = std::min(path.find('/', i), path.size());
        n = archiveFind(n, path.substr(i, e - i));
        i = e + 1;
    }
    return n ? archiveHost(n) : "";
}
std::vector<std::string> hostList(const std::string& folder) {  // of C:, the real one and the archives'
    std::vector<std::string> all;
    Node* n = archiveTop();
    for (size_t i = 0; n && i < folder.size();) {
        size_t e = std::min(folder.find('/', i), folder.size());
        n = archiveFind(n, folder.substr(i, e - i));
        i = e + 1;
    }
    if (n) archiveList(n, &all);
    if (DIR* d = opendir((g_root + "/" + folder).c_str())) {
        while (dirent* e = readdir(d))
            if (e->d_name[0] != '.') all.push_back(e->d_name);
        closedir(d);
    }
    return all;
}
