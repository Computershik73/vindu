// Whom Windows' programs trust: the authorities that the phone itself trusts. Android keeps each in a file, and crypt32.dll finds them in the registry,
// in the machine's store "Root", when somebody first looks there. (Windows would fetch those it lacks from Microsoft, by a service that is not here.)
#include <dirent.h>
#include <stdio.h>
#include <string.h>

#include "nt.h"

static void sha1(const u8* p, size_t n, u8* out) {
    u32 h[5] = {0x67452301, 0xEFCDAB89, 0x98BADCFE, 0x10325476, 0xC3D2E1F0};
    std::vector<u8> m(p, p + n);
    m.push_back(0x80);
    while (m.size() % 64 != 56) m.push_back(0);
    for (int i = 7; i >= 0; i--) m.push_back(static_cast<u8>(static_cast<u64>(n) * 8 >> i * 8));
    auto turn = [](u32 v, int k) { return v << k | v >> (32 - k); };
    for (size_t at = 0; at < m.size(); at += 64) {
        u32 w[80], a = h[0], b = h[1], c = h[2], d = h[3], e = h[4];
        for (int i = 0; i < 16; i++) w[i] = m[at + i * 4] << 24 | m[at + i * 4 + 1] << 16 | m[at + i * 4 + 2] << 8 | m[at + i * 4 + 3];
        for (int i = 16; i < 80; i++) w[i] = turn(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
        for (int i = 0; i < 80; i++) {
            u32 f = i < 20 ? (b & c) | (~b & d) : i < 40 ? b ^ c ^ d : i < 60 ? (b & c) | (b & d) | (c & d) : b ^ c ^ d;
            u32 t = turn(a, 5) + f + e + w[i] + (i < 20 ? 0x5A827999 : i < 40 ? 0x6ED9EBA1 : i < 60 ? 0x8F1BBCDC : 0xCA62C1D6);
            e = d, d = c, c = turn(b, 30), b = a, a = t;
        }
        h[0] += a, h[1] += b, h[2] += c, h[3] += d, h[4] += e;
    }
    for (int i = 0; i < 20; i++) out[i] = static_cast<u8>(h[i / 4] >> (24 - i % 4 * 8));
}

static int fromText(const std::string& path) {  // every certificate of a file, between its BEGIN and its END
    std::string s;
    FILE* f = fopen(path.c_str(), "re");
    if (!f) return 0;
    char part[16384];
    for (size_t n; (n = fread(part, 1, sizeof part, f)) > 0;) s.append(part, n);
    fclose(f);
    static const char BEGIN[] = "-----BEGIN CERTIFICATE-----";
    int found = 0;
    for (size_t at = 0; (at = s.find(BEGIN, at)) != std::string::npos;) {
        at += sizeof BEGIN - 1;
        size_t end = s.find("-----END", at);
        if (end == std::string::npos) break;
        // As the registry has it: things known of the certificate, {what, 1, length, itself}..., and 32 is the certificate.
        std::vector<u8> blob(12);
        u32 bits = 0, have = 0;
        for (; at < end; at++) {
            char c = s[at];
            int v = c >= 'A' && c <= 'Z' ? c - 'A' : c >= 'a' && c <= 'z' ? c - 'a' + 26 : c >= '0' && c <= '9' ? c - '0' + 52 : c == '+' ? 62 : c == '/' ? 63 : -1;
            if (v < 0) continue;
            bits = bits << 6 | v, have += 6;
            if (have >= 8) have -= 8, blob.push_back(static_cast<u8>(bits >> have));
        }
        const u32 head[3] = {32, 1, static_cast<u32>(blob.size() - 12)};
        if (head[2] < 64) continue;
        memcpy(blob.data(), head, 12);
        u8 h[20];
        sha1(&blob[12], head[2], h);
        char name[41];
        for (int i = 0; i < 20; i++) snprintf(name + i * 2, 3, "%02X", h[i]);
        registrySet((std::string("\\Registry\\Machine\\SOFTWARE\\Microsoft\\SystemCertificates\\ROOT\\Certificates\\") + name).c_str(), "Blob", 3, blob.data(), blob.size());
        found++;
    }
    return found;
}

void trustInit() {
    int n = 0;
    for (const char* dir : {"/apex/com.android.conscrypt/cacerts", "/system/etc/security/cacerts"}) {
        DIR* d = opendir(dir);
        if (!d) continue;
        while (dirent* e = readdir(d))
            if (e->d_name[0] != '.') n += fromText(std::string(dir) + "/" + e->d_name);
        closedir(d);
        if (n) break;  // (the first is the newer one, which Google's updates renew)
    }
    if (!n) n = fromText("/etc/ssl/certs/ca-certificates.crt");  // a computer's, for the tests
    logf("vindu: %d authorities are trusted here", n);
}
