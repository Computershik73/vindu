#!/usr/bin/env python3
"""Unpacks the library packages (Microsoft.NET.Native.*, VCLibs, Microsoft.UI.Xaml ...) that apps for ARM need: the newest of each name.

    python -I tools/frameworks.py <to> <folder with .appx files>...      build/frameworks C:/Users/me/Downloads

They come to <to>/Programs/WindowsApps/<full name>, as on a phone. tools/image.sh puts them into the system image. They are Microsoft's:
like the system files they stay with who has them.
"""
import hashlib, os, re, shutil, subprocess, sys, zipfile

SEVEN = os.environ.get("SEVENZIP", r"C:\Program Files\7-Zip\7z.exe")


def publisher_id(p):
    b = int.from_bytes(hashlib.sha256(p.encode("utf-16-le")).digest()[:8], "big") << 1
    return "".join("0123456789abcdefghjkmnpqrstvwxyz"[b >> 5 * k & 31] for k in range(12, -1, -1))


def main():
    to, found = os.path.join(sys.argv[1], "Programs", "WindowsApps"), {}
    for folder in sys.argv[2:]:
        for f in sorted(os.listdir(folder)):
            p = os.path.join(folder, f)
            if not f.lower().endswith((".appx", ".zip")) or os.path.getsize(p) > 60e6 or not re.match(r"(?i)microsoft\.", f):
                continue
            m = subprocess.run([SEVEN, "e", "-so", p, "AppxManifest.xml"], capture_output=True).stdout.decode("utf-8-sig", "replace")
            i = re.search(r"<Identity\b[^>]*>", m, re.S)
            if not i or not re.search(r"<Framework>\s*true", m, re.I):
                continue
            a = dict(re.findall(r"(\w+)\s*=\s*[\"']([^\"']*)", i[0]))
            if a.get("ProcessorArchitecture", "neutral").lower() != "arm":
                continue
            v = tuple(int(x) for x in a["Version"].split("."))
            if a["Name"] not in found or v > found[a["Name"]][0]:
                found[a["Name"]] = (v, "%s_%s_arm__%s" % (a["Name"], a["Version"], publisher_id(a["Publisher"])), p)
    shutil.rmtree(to, ignore_errors=True)
    for name, (v, full, p) in sorted(found.items()):
        d = os.path.join(to, full)
        os.makedirs(d)
        subprocess.run([SEVEN, "x", "-y", "-bd", "-o" + d, p, "-x!AppxMetadata", "-x!AppxSignature.p7x", "-x!AppxBlockMap.xml", "-x![Content_Types].xml"], capture_output=True)
        size = sum(os.path.getsize(os.path.join(a, x)) for a, _, fs in os.walk(d) for x in fs)
        print("%-90s %.1f MB" % (full, size / 1e6))


main()
open(sys.argv[1].rstrip("/\\") + ".stamp", "w").close()  # (the files keep the dates of their packages)
