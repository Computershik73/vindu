// Files that are read where they lie in a ZIP: the system's in an image of Vindu's, an app's in its APK. A folder of an archive is laid
// under one of C:; what a program writes goes to the real folder (g_root) and is found there first.
//
// A file of an archive has a "host name" that begins with the byte 1, and hostOpen, hostStat know both kinds.
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#include <map>

#include "nt.h"

namespace {
struct Archive { int fd; time_t time; };
std::vector<Archive> g_archives;
}  // namespace
struct Node {
    std::string name;
    std::map<std::string, Node*> kids;  // by the names in small letters
    int archive = -1;                   // -1: a folder
    u32 head = 0, size = 0, number = 0;
};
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
bool addArchive(const char* file, const std::string& prefix, const std::string& to) {
    int fd = !strncmp(file, "fd:", 3) ? atoi(file + 3) : open(file, O_RDONLY | O_CLOEXEC);
    struct stat st;
    if (fd < 0 || fstat(fd, &st)) return false;
    // The end's record, then the list of files that it tells of.
    std::vector<u8> b(std::min<u64>(st.st_size, 65557));
    if (pread64(fd, b.data(), b.size(), st.st_size - b.size()) != static_cast<ssize_t>(b.size())) return false;
    auto u4 = [](const u8* p) { u32 v; memcpy(&v, p, 4); return v; };
    auto u2 = [](const u8* p) { u16 v; memcpy(&v, p, 2); return v; };
    int end = static_cast<int>(b.size()) - 22;
    while (end >= 0 && u4(&b[end]) != 0x06054B50) end--;
    if (end < 0) return false;
    u32 count = u2(&b[end + 10]), size = u4(&b[end + 12]), at = u4(&b[end + 16]);
    std::vector<u8> list(size);
    if (pread64(fd, list.data(), size, at) != static_cast<ssize_t>(size)) return false;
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
    g_archives.push_back({fd, st.st_mtime});
    u32 packed = 0;
    for (u32 i = 0, p = 0; i < count && p + 46 <= size && u4(&list[p]) == 0x02014B50; i++) {
        u32 n = u2(&list[p + 28]), next = p + 46 + n + u2(&list[p + 30]) + u2(&list[p + 32]);
        if (p + 46 + n > size) break;
        std::string name(reinterpret_cast<char*>(&list[p + 46]), n);
        if (name.compare(0, prefix.size(), prefix) == 0 && name.size() > prefix.size()) {
            name = name.substr(prefix.size());
            Node* d = walk(top, name, false);
            if (name.back() != '/') {
                if (u2(&list[p + 10])) {
                    packed++;  // only what is stored can be read in place
                } else {
                    Node* f = kid(d, name.substr(name.rfind('/') + 1));
                    f->archive = id;
                    f->head = u4(&list[p + 42]);
                    f->size = u4(&list[p + 24]);
                }
            }
        }
        p = next;
    }
    if (packed) logf("vindu: %u files of %s are packed and are left out", packed, file);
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

int hostOpen(const std::string& host, int flags, u64* base, u64* size) {
    *base = 0;
    if (const Node* n = nodeOf(host)) {
        if (n->archive < 0) { errno = EISDIR; return -1; }
        if ((flags & O_ACCMODE) != O_RDONLY) { errno = EACCES; return -1; }
        u8 h[30];
        int from = g_archives[n->archive].fd;
        if (pread64(from, h, 30, n->head) != 30) return -1;
        *base = static_cast<u64>(n->head) + 30 + (h[26] | h[27] << 8) + (h[28] | h[29] << 8);
        *size = n->size;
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
