// The file of an app's passwords (guest/vindurt/vault.cpp, Windows' PasswordVault). On Windows the vault's service writes it, under a key of the
// user's; here whoever shows the program seals it: on a phone with a key that Android's key store keeps and gives to nobody (runtime/Keep.java).
#include <fcntl.h>
#include <unistd.h>

#include "host.h"
#include "nt.h"

std::string g_vaultFile;  // package.cpp: where it is, in the app's own folder
static const u32 MOST = 60000;
struct Head { char name[4]; u32 sealed; };  // VNDV; 0 the passwords as they are (nobody shows the program: a developer's own run), 1 sealed

static void wipe(std::vector<u8>& v) {
    volatile u8* p = v.data();
    for (size_t i = 0; i < v.size(); i++) p[i] = 0;
}
static bool readAll(const std::string& path, std::vector<u8>* v) {
    int fd = open(path.c_str(), O_RDONLY | O_CLOEXEC);
    if (fd < 0) return false;
    v->resize(MOST + 4096);
    ssize_t n = read(fd, v->data(), v->size());
    close(fd);
    v->resize(std::max<ssize_t>(n, 0));
    return n >= static_cast<ssize_t>(sizeof(Head)) && !memcmp(v->data(), "VNDV", 4);
}
static bool writeAll(const std::string& path, const Head& h, const std::vector<u8>& v) {  // the old one stays until the new one is whole
    std::string made = path + ".new";
    int fd = open(made.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
    if (fd < 0) return false;
    bool good = write(fd, &h, sizeof h) == sizeof h && write(fd, v.data(), v.size()) == static_cast<ssize_t>(v.size()) && !fsync(fd);
    close(fd);
    if (good && !rename(made.c_str(), path.c_str())) return true;
    unlink(made.c_str());
    return false;
}

SYS(NtVinduVault) {  // 0 read, 1 write; the passwords, their size or the room for them, *how many bytes there are
    static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
    if (g_vaultFile.empty()) return ST_NOT_SUPPORTED;
    std::vector<u8> plain, kept;
    u32 st = ST_OK;
    pthread_mutex_lock(&lock);
    if (a[0] == 0) {
        *G<u32>(a[3]) = 0;
        if (!readAll(g_vaultFile, &kept)) st = ST_NOT_FOUND;
        else {
            Head h;
            memcpy(&h, kept.data(), sizeof h);
            kept.erase(kept.begin(), kept.begin() + sizeof h);
            if (!h.sealed) plain.swap(kept);
            else if (linkSeal(false, kept, &plain) != SEAL_DONE) {
                logf("vindu: the app's passwords cannot be opened: their key is gone, or there is nobody who has it");
                st = ST_NOT_FOUND;
            }
            if (!st && plain.size() > a[2]) st = ST_BUFFER_TOO_SMALL;
            if (!st) memcpy(G<void>(a[1]), plain.data(), plain.size()), *G<u32>(a[3]) = plain.size();
        }
    } else if (a[2] > MOST) st = ST_BUFFER_TOO_SMALL;
    else {
        plain.assign(G<u8>(a[1]), G<u8>(a[1]) + a[2]);
        int how = linkSeal(true, plain, &kept);
        if (how == SEAL_NOBODY) st = writeAll(g_vaultFile, Head{{'V', 'N', 'D', 'V'}, 0}, plain) ? ST_OK : ST_ACCESS_DENIED;
        else if (how == SEAL_DONE) st = writeAll(g_vaultFile, Head{{'V', 'N', 'D', 'V'}, 1}, kept) ? ST_OK : ST_ACCESS_DENIED;
        else {  // A phone that cannot seal gets no passwords to keep. The app has them until it ends, and what was kept before is not true any more.
            logf("vindu: the app's passwords cannot be sealed, and are forgotten when it ends");
            unlink(g_vaultFile.c_str());
        }
    }
    pthread_mutex_unlock(&lock);
    wipe(plain);
    return st;
}
