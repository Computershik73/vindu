#!/usr/bin/env python3
"""The registry of a Windows 10 Mobile image out of its packages' manifests: <root>/registry.txt for core/nt/registry.cpp.

    python tools/registry.py [--all] <folder with the .cab files> <root>

Without --all, only what programs ask for: classes and interfaces, WinRT, the system's settings.
"""
import collections, glob, html, os, re, subprocess, sys, tempfile
from concurrent.futures import ThreadPoolExecutor

SEVEN = os.environ.get("SEVENZIP", r"C:\Program Files\7-Zip\7z.exe")
CABS = ("microsoft.mobilecore.prod.mainos.cbs_", "microsoft.mainos.production.cbs_", "microsoft.release_production.mainos.cbs_",
        "microsoft.ms_standard_feature_1.mainos.cbs_", "microsoft.mainos.production_lang_en-us.cbs_")
KEEP = re.compile(r"^(software\\classes\\(clsid|interface|activatableclasses|appid|typelib|local settings)|"
                  r"software\\microsoft\\(windowsruntime|ole|rpc|com3|cryptography|windows nt\\currentversion(?!\\(fontlink|perflib))|"
                  r"direct3d|directx|windows\\(dwm|currentversion\\(appmodel|explorer\\(knownfolder|folderdescriptions)|internet settings|themes|"
                  r"appx|quirks))|avalon|xaml|silverlight|\.netframework|mscoree)|"
                  r"system\\currentcontrolset\\control\\(nls|session manager|onecore|productoptions|filesystem|computername|timezoneinformation|"
                  r"deviceguid|graphicsdrivers|mui|safeboot|srp|lsa|cryptography|ci)|"
                  r"system\\currentcontrolset\\services\\(tcpip|winsock|winsock2|crypt32|ldap|coremessagingregistrar|rpceptmapper|rpcss|statserepository|staterepository))", re.I)
MACROS = {"runtime.system32": r"C:\Windows\System32", "runtime.windows": r"C:\Windows", "runtime.systemroot": r"C:\Windows",
          "runtime.programfiles": r"C:\Program Files", "runtime.commonfiles": r"C:\Program Files\Common Files", "runtime.systemdrive": "C:",
          "runtime.programdata": r"C:\ProgramData", "runtime.drivers": r"C:\Windows\System32\drivers", "runtime.inf": r"C:\Windows\INF",
          "runtime.fonts": r"C:\Windows\Fonts", "runtime.bootdrive": "C:"}


def expand(s):
    return re.sub(r"\$\(([\w.]+)\)", lambda m: MACROS.get(m[1].lower(), m[0]), html.unescape(s))


def main():
    args = [a for a in sys.argv[1:] if a != "--all"]
    everything = "--all" in sys.argv
    src, root = args
    values, keys = {}, set()
    with tempfile.TemporaryDirectory(dir="build") as tmp:
        cabs = [os.path.join(src, f) for p in CABS for f in sorted(os.listdir(src)) if f.lower().startswith(p) and f.lower().endswith(".cab")]
        with ThreadPoolExecutor(4) as ex:
            list(ex.map(lambda i: subprocess.run([SEVEN, "e", "-y", "-bd", "-o" + os.path.join(tmp, str(i)), cabs[i], "*.manifest"],
                                                 capture_output=True), range(len(cabs))))
        for m in sorted(glob.glob(os.path.join(tmp, "*", "*.manifest"))):
            text = open(m, encoding="utf-8", errors="replace").read()
            for k in re.finditer(r'<registryKey keyName="([^"]*)"\s*(?:/>|>(.*?)</registryKey>)', text, re.S):
                name = expand(k[1]).strip("\\")
                hive, _, rest = name.partition("\\")
                if hive.upper() == "HKEY_CLASSES_ROOT":
                    hive, rest = "HKEY_LOCAL_MACHINE", "SOFTWARE\\Classes\\" + rest
                if hive.upper() != "HKEY_LOCAL_MACHINE" or not (everything or KEEP.match(rest)):
                    continue
                rest = re.sub(r"(?i)^software", "SOFTWARE", re.sub(r"(?i)^system\\", r"SYSTEM\\", rest))
                key = "\\Registry\\Machine\\" + rest
                keys.add(key)
                for v in re.finditer(r"<registryValue\s([^>]*?)/?>", k[2] or ""):
                    a = dict(re.findall(r'(\w+)="([^"]*)"', v[1]))
                    n, d, t = expand(a.get("name", "")), a.get("value", ""), a.get("valueType", "REG_SZ")
                    if t == "REG_DWORD":
                        out = "d\t" + (d or "0")
                    elif t in ("REG_SZ", "REG_EXPAND_SZ"):
                        out = ("s\t" if t == "REG_SZ" else "x\t") + expand(d)
                    elif t == "REG_MULTI_SZ":
                        d = expand(d)
                        out = "m\t" + ("|".join(re.findall(r'"((?:[^"\\]|\\.)*)"', d)) if d.startswith('"') else d)
                    elif t in ("REG_BINARY", "REG_NONE"):
                        out = "b\t" + d
                    elif t == "REG_QWORD":
                        out = "q\t" + bytes.fromhex(d[2:].rjust(16, "0"))[::-1].hex() if d.lower().startswith("0x") else "q\t" + d
                    else:
                        continue
                    if "\n" not in out and "\r" not in out and "\t" not in n:
                        values[(key, n)] = out
    named = {k for k, _ in values}
    path = os.path.join(root, "registry.txt")
    with open(path, "w", encoding="utf-8", newline="\n") as f:
        for k in sorted(keys - named):
            f.write(k + "\n")
        for (k, n), v in sorted(values.items()):
            f.write("%s\t%s\t%s\n" % (k, n, v))
    print("%d keys, %d values, %.1f MB in %s" % (len(keys), len(values), os.path.getsize(path) / 1e6, path))
    top = collections.Counter("\\".join(k.split("\\")[3:6]) for k in keys)
    print(", ".join("%s: %d" % x for x in top.most_common(12)))


if __name__ == "__main__":
    main()
