#!/usr/bin/env python3
"""Makes the folder that is C: for Vindu out of the owner's own Windows 10 Mobile packages (.cab of an update or an image).

    python tools/make-root.py [--zip vindu-system.zip] <folder with the .cab files> <root> <file or DLL name>...

--zip packs the whole root for the phone, as one image that is read in place (Vindu: Windows system files).

Takes the files named and every DLL they import, through the API sets, and puts each where its package says. Nothing of
Microsoft's is part of Vindu: what is made here stays with who owns the phone and its image.
"""
import collections, os, re, struct, subprocess, sys, zipfile
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from survey import PE
from imports import apisets
import image

SEVEN = os.environ.get("SEVENZIP", r"C:\Program Files\7-Zip\7z.exe")
CABS = ("microsoft.mobilecore.prod.mainos.cbs_", "microsoft.mainos.production.cbs_", "microsoft.release_production.mainos.cbs_",
        "microsoft.ms_standard_feature_1.mainos.cbs_", "microsoft.mainos.production_lang_en-us.cbs_")
BASE = ["ntdll.dll", "kernelbase.dll", "kernel32legacy.dll", "apisetschema.dll", "locale.nls", "l_intl.nls", "c_1252.nls",
        "c_437.nls", "c_1251.nls", "c_866.nls", "sortdefault.nls", "normnfc.nls", "normnfd.nls", "normnfkc.nls", "normnfkd.nls",
        "normidna.nls", "ucrtbase.dll", "msvcrt.dll",
        "winnlsres.dll"]  # the names of the countries and languages (nobody imports it)


def listing(cab):
    cache = os.path.join("build", "cab-lists", os.path.basename(cab) + ".txt")
    if not os.path.exists(cache):
        os.makedirs(os.path.dirname(cache), exist_ok=True)
        out = subprocess.run([SEVEN, "l", "-slt", "-sccUTF-8", cab], capture_output=True).stdout
        with open(cache, "wb") as f:
            f.write(out)
    return re.findall(r"^Path = (.+?)\r?$", open(cache, encoding="utf-8", errors="replace").read(), re.M)[1:]


def main():
    args = sys.argv[1:]
    pack = None
    if args[0] == "--zip":
        pack, args = args[1], args[2:]
    src, root, wanted = args[0], args[1], args[2:]
    index = collections.OrderedDict()
    for prefix in CABS:
        for f in sorted(os.listdir(src)):
            if f.lower().startswith(prefix) and f.lower().endswith(".cab"):
                cab = os.path.join(src, f)
                for p in listing(cab):
                    if "\\" not in p:
                        continue
                    inner = p.split("\\", 1)[1]
                    low = inner.lower()
                    name = low.rsplit("\\", 1)[-1]
                    # a file of System32 itself goes before one of the same name in a folder below it
                    rank = 0 if low == "windows\\system32\\" + name else 1 if not re.search(r"\\(forwarders|downlevel)\\", low) else 2
                    if name not in index or rank < index[name][0]:
                        index[name] = (rank, cab, p, inner)
                    index.setdefault(low, (0, cab, p, inner))
    have, todo, missing = {}, [w.lower() for w in BASE + wanted], set()
    sets = None
    while todo:
        batch = collections.defaultdict(list)
        for n in dict.fromkeys(todo):
            if n in have:
                continue
            if n not in index:
                missing.add(n)
                have[n] = None
                continue
            _, cab, p, inner = index[n]
            parts = inner.split("\\")
            for i, x in enumerate(parts[:-1]):
                parts[i] = {"windows": "Windows", "system32": "System32", "programs": "Programs"}.get(x.lower(), x)
            dst = os.path.join(root, *parts)
            have[n] = dst
            if not os.path.exists(dst):
                batch[cab].append((p, dst))
        for cab, items in batch.items():
            tmp = os.path.join(root, ".unpack")
            os.makedirs(tmp, exist_ok=True)
            lst = os.path.join(tmp, "list.txt")
            with open(lst, "w", encoding="utf-8") as f:
                f.write("\n".join(p for p, _ in items))
            subprocess.run([SEVEN, "x", "-y", "-bd", "-o" + tmp, "-scsUTF-8", cab, "@" + lst], capture_output=True)
            os.remove(lst)
            for p, dst in items:
                got = os.path.join(tmp, *p.split("\\"))
                if not os.path.exists(got):
                    print("cannot be unpacked:", p)
                    continue
                os.makedirs(os.path.dirname(dst), exist_ok=True)
                os.replace(got, dst)
            for d, _, _ in sorted(os.walk(tmp), reverse=True):
                os.rmdir(d)
        if sets is None:
            sets = apisets(have["apisetschema.dll"])
        new = []
        for n in dict.fromkeys(todo):
            f = have.get(n)
            mui = "windows\\system32\\en-us\\" + n + ".mui"  # the texts of it, and for some DLLs more than texts
            if f and mui in index and mui not in have:
                new.append(mui)
            if not f or not f.lower().endswith((".dll", ".exe")) or not os.path.exists(f):
                continue
            try:
                imp = PE(open(f, "rb").read())
                rva, names = imp.dirs[1][0], []
                if rva:
                    o = imp.off(rva)
                    while struct.unpack_from("<I", imp.d, o + 12)[0]:
                        names.append(imp.cstr(struct.unpack_from("<I", imp.d, o + 12)[0]).lower())
                        o += 20
                rva, size = imp.dirs[0]
                if rva:  # an export that is only the name of another DLL's
                    o = imp.off(rva)
                    count, table = struct.unpack_from("<I", imp.d, o + 20)[0], struct.unpack_from("<I", imp.d, o + 28)[0]
                    for x in struct.unpack_from("<%dI" % count, imp.d, imp.off(table)) if count else ():
                        if rva <= x < rva + size:
                            to = imp.cstr(x).rsplit(".", 1)[0].lower()
                            names.append(to if to.endswith(".dll") else to + ".dll")
            except (ValueError, struct.error, IndexError):
                continue
            for dll in dict.fromkeys(names):
                if dll.startswith(("api-", "ext-")):
                    h = sets.get(dll[:-4].rsplit("-", 1)[0])
                    dll = h[-1].lower() if h else dll
                if dll not in have:
                    new.append(dll)
        todo = new
    files = [f for f in have.values() if f and os.path.exists(f)]
    print("%d files, %.1f MB in %s" % (len(files), sum(map(os.path.getsize, files)) / 1e6, root))
    if pack:
        image.make(pack + ".img", root + "=Windows,registry.txt")
        with zipfile.ZipFile(pack, "w", zipfile.ZIP_DEFLATED, compresslevel=9) as z:
            z.write(pack + ".img", "system.img")
        os.remove(pack + ".img")
        print("%s: %.1f MB" % (pack, os.path.getsize(pack) / 1e6))
    if missing:
        print("not in the packages:", ", ".join(sorted(missing)))


if __name__ == "__main__":
    main()
