#!/usr/bin/env python3
"""What real Windows phone packages are made of.

Reads .appx/.appxbundle/.xap files without unpacking them to disk and says, for each app: which Windows it is for,
what its code is (native ARM, .NET Native, IL), what draws its interface, which DLLs and functions it imports and which
WinRT types it names. The totals say what the runtime has to have first.

    python -I tools/survey.py --out survey.json <folder or package>...
"""
import argparse
import collections
import io
import json
import os
import re
import struct
import sys
import time
import zipfile
from concurrent.futures import ProcessPoolExecutor, as_completed

MACHINES = {0x1C0: "arm", 0x1C2: "arm", 0x1C4: "arm", 0x14C: "x86", 0x8664: "x64", 0xAA64: "arm64"}
WINRT_NAME = re.compile(rb"(?:W\0i\0n\0d\0o\0w\0s\0\.\0)(?:[A-Za-z0-9_.]\0){3,120}")
FRAMEWORK_FILES = re.compile(
    r"^(clrcompression|mrt100_app|sharedlibrary|system\.|microsoft\.(csharp|visualbasic|win32)|mscorlib|netstandard|"
    r"windowsbase|coreclr|clrjit|ucrtbased|vcruntime|msvcp|vccorlib|concrt)", re.I)


class PE:
    def __init__(self, data):
        self.d = data
        if data[:2] != b"MZ":
            raise ValueError("not a PE")
        pe = struct.unpack_from("<I", data, 0x3C)[0]
        if data[pe:pe + 4] != b"PE\0\0":
            raise ValueError("not a PE")
        machine, nsec, _, _, _, optsize, self.flags = struct.unpack_from("<HHIIIHH", data, pe + 4)
        self.machine = MACHINES.get(machine, hex(machine))
        opt = pe + 24
        self.plus = struct.unpack_from("<H", data, opt)[0] == 0x20B
        dirs = opt + (112 if self.plus else 96)
        count = min(16, struct.unpack_from("<I", data, dirs - 4)[0])
        self.dirs = [struct.unpack_from("<II", data, dirs + 8 * i) for i in range(count)]
        self.dirs += [(0, 0)] * (16 - len(self.dirs))
        self.base = struct.unpack_from("<Q" if self.plus else "<I", data, opt + (24 if self.plus else 28))[0]
        self.secs = []
        for i in range(nsec):
            o = opt + optsize + 40 * i
            vs, va, rs, rp = struct.unpack_from("<IIII", data, o + 8)
            self.secs.append((va, max(vs, rs), rp, rs))

    def off(self, rva):
        for va, vs, rp, rs in self.secs:
            if va <= rva < va + vs and rva - va < rs:
                return rp + rva - va
        raise ValueError("rva")

    def cstr(self, rva):
        o = self.off(rva)
        return self.d[o:self.d.index(b"\0", o)].decode("latin-1")

    def _thunks(self, rva):
        size, high = (8, 1 << 63) if self.plus else (4, 1 << 31)
        o = self.off(rva)
        while True:
            v = int.from_bytes(self.d[o:o + size], "little")
            if not v:
                return
            yield "#%d" % (v & 0xFFFF) if v & high else self.cstr((v & 0x7FFFFFFF) + 2)
            o += size

    def imports(self):
        out = {}
        for which, step in ((1, 20), (13, 32)):
            rva = self.dirs[which][0]
            if not rva:
                continue
            o = self.off(rva)
            while True:
                if which == 1:
                    names, _, _, name, first = struct.unpack_from("<IIIII", self.d, o)
                    names = names or first
                else:
                    _, name, _, _, names = struct.unpack_from("<IIIII", self.d, o)
                if not name:
                    break
                try:
                    out.setdefault(self.cstr(name).lower(), []).extend(self._thunks(names))
                except (ValueError, IndexError, struct.error):
                    pass
                o += step
        return out

    def typerefs(self):
        """Namespace.Name of every type that IL metadata refers to outside its own module."""
        rva = self.dirs[14][0]
        if not rva:
            return None
        meta = self.off(struct.unpack_from("<I", self.d, self.off(rva) + 8)[0])
        vlen = struct.unpack_from("<I", self.d, meta + 12)[0]
        p = meta + 16 + vlen
        n = struct.unpack_from("<H", self.d, p + 2)[0]
        p += 4
        streams = {}
        for _ in range(n):
            o, s = struct.unpack_from("<II", self.d, p)
            e = self.d.index(b"\0", p + 8)
            streams[self.d[p + 8:e]] = (meta + o, s)
            p = p + 8 + ((e - p - 8) // 4 + 1) * 4
        t = streams.get(b"#~") or streams.get(b"#-")
        strings = streams[b"#Strings"][0]
        t = t[0]
        heaps = self.d[t + 6]
        valid = struct.unpack_from("<Q", self.d, t + 8)[0]
        rows, q = {}, t + 24
        for i in range(64):
            if valid >> i & 1:
                rows[i] = struct.unpack_from("<I", self.d, q)[0]
                q += 4
        ss = 4 if heaps & 1 else 2
        gs = 4 if heaps & 2 else 2
        q += rows.get(0, 0) * (2 + ss + 3 * gs)
        rs = 4 if max(rows.get(k, 0) for k in (0, 0x1A, 0x23, 1)) >= 1 << 14 else 2
        got = set()
        for _ in range(rows.get(1, 0)):
            name = int.from_bytes(self.d[q + rs:q + rs + ss], "little")
            ns = int.from_bytes(self.d[q + rs + ss:q + rs + 2 * ss], "little")
            q += rs + 2 * ss
            a, b = strings + ns, strings + name
            space = self.d[a:self.d.index(b"\0", a)].decode("utf-8", "replace")
            if space:
                got.add(space + "." + self.d[b:self.d.index(b"\0", b)].decode("utf-8", "replace"))
        return got


def attr(text, pattern):
    m = re.search(pattern, text, re.S)
    return m.group(1) if m else ""


def read_text(z, name):
    raw = z.read(name)
    if raw[:2] in (b"\xff\xfe", b"\xfe\xff"):
        return raw.decode("utf-16", "replace")
    return raw.decode("utf-8-sig", "replace")


def pick_from_bundle(z):
    best = None
    for i in z.infolist():
        if i.filename.lower().endswith(".appx") and "/" not in i.filename:
            low = i.filename.lower()
            if re.search(r"language-|scale-|dxfeaturelevel-", low):
                continue
            score = (("arm" in low and "arm64" not in low) * 2 + ("neutral" in low or "anycpu" in low), i.file_size)
            if best is None or score > best[0]:
                best = (score, i)
    return best[1] if best else None


def survey(path):
    r = {"file": os.path.basename(path), "size": os.path.getsize(path)}
    try:
        z = zipfile.ZipFile(path)
        names = {n.lower(): n for n in z.namelist()}
        if "appxmetadata/appxbundlemanifest.xml" in names:
            inner = pick_from_bundle(z)
            if inner is None:
                return dict(r, error="bundle without an app package")
            z = zipfile.ZipFile(io.BytesIO(z.read(inner)))
            names = {n.lower(): n for n in z.namelist()}
        if "appxmanifest.xml" in names:
            m = read_text(z, names["appxmanifest.xml"])
            r["name"] = attr(m, r'<Identity[^>]*?\bName="([^"]+)"')
            r["version"] = attr(m, r'<Identity[^>]*?\bVersion="([^"]+)"')
            r["arch"] = attr(m, r'<Identity[^>]*?\bProcessorArchitecture="([^"]+)"') or "neutral"
            fam = re.findall(r'<TargetDeviceFamily[^>]*?\bName="([^"]+)"[^>]*?MinVersion="([^"]+)"', m)
            r["target"] = "W10" if fam else "WP8.1"
            r["min"] = fam[0][1] if fam else attr(m, r"<OSMinVersion>([^<]+)")
            r["framework"] = bool(re.search(r"<Framework>\s*true", m))
            r["exe"] = attr(m, r'<Application[^>]*?\bExecutable="([^"]+)"')
            r["entry"] = attr(m, r'<Application[^>]*?\bEntryPoint="([^"]+)"')
            r["html"] = bool(re.search(r"<Application[^>]*?\bStartPage=", m))
            r["deps"] = re.findall(r'<PackageDependency[^>]*?\bName="([^"]+)"', m)
            r["caps"] = re.findall(r'<(?:\w+:)?(?:Device)?Capability[^>]*?\bName="([^"]+)"', m)
        elif "wmappmanifest.xml" in names:
            m = read_text(z, names["wmappmanifest.xml"])
            v = attr(m, r'AppPlatformVersion="([^"]+)"')
            r["target"] = "WP7" if v.startswith("7") else "WP" + v + " Silverlight"
            r["name"] = attr(m, r'<App\b[^>]*?\bTitle="([^"]+)"')
            r["version"] = attr(m, r'<App\b[^>]*?\bVersion="([^"]+)"')
            r["runtime"] = attr(m, r'<App\b[^>]*?\bRuntimeType="([^"]+)"')
            r["arch"], r["framework"], r["html"], r["exe"], r["deps"] = "neutral", False, False, "", []
        else:
            return dict(r, error="no manifest")
        if r["framework"]:
            return dict(r, code="framework")

        imports, types, machines, il, native = {}, set(), collections.Counter(), 0, 0
        budget = 260 << 20
        for i in sorted(z.infolist(), key=lambda i: i.file_size):
            if not i.filename.lower().endswith((".exe", ".dll", ".winmd")) or i.file_size > budget:
                continue
            budget -= i.file_size
            data = z.read(i)
            try:
                pe = PE(data)
            except (ValueError, struct.error, IndexError):
                continue
            base = i.filename.rsplit("/", 1)[-1]
            try:
                refs = pe.typerefs()
            except (ValueError, struct.error, IndexError, KeyError, TypeError):
                refs = set()
            if refs is not None:
                if not FRAMEWORK_FILES.match(base) and not base.lower().endswith(".winmd"):
                    il += 1
                    types |= {t for t in refs if t.startswith(("Windows.", "Microsoft.Phone", "Microsoft.Xna",
                                                               "System.Windows"))}
                continue
            machines[pe.machine] += 1
            native += 1
            for dll, funcs in pe.imports().items():
                imports.setdefault(dll, set()).update(funcs)
            if not FRAMEWORK_FILES.match(base):
                types |= {s.decode("utf-16-le").rstrip(".") for s in WINRT_NAME.findall(data)}
        r["machines"] = dict(machines)
        r["imports"] = {k: sorted(v) for k, v in imports.items()}
        r["types"] = sorted(types)
        own = {n.rsplit("/", 1)[-1] for n in names}
        if any("mrt100" in d for d in imports) or any(d.startswith("Microsoft.NET.Native.Runtime") for d in r["deps"]):
            r["code"] = ".NET Native"
        elif il and native and r["target"] == "W10":
            r["code"] = "CoreCLR IL + native" if native > 2 else "CoreCLR IL"
        elif il:
            r["code"] = "IL + native" if native else "IL"
        elif native:
            r["code"] = "native"
        else:
            r["code"] = "HTML" if r["html"] else "none"
        ui = set()
        if r["html"]:
            ui.add("HTML")
        if any(t.startswith("Windows.UI.Xaml") for t in types) or any(n.endswith(".xbf") for n in own):
            ui.add("XAML")
        if r["target"].endswith("Silverlight") or r["target"] == "WP7":
            ui.add("XNA" if any(t.startswith("Microsoft.Xna.Framework.Graphics") for t in types) else "Silverlight")
        if "d3d11.dll" in imports:
            ui.add("D3D11")
        if any("unityplayer" in n for n in own):
            ui.add("Unity")
        r["ui"] = sorted(ui)
        return r
    except Exception as e:  # a damaged or encrypted package is a line of the report, not the end of it
        return dict(r, error="%s: %s" % (type(e).__name__, str(e)[:80]))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("paths", nargs="+")
    ap.add_argument("--out")
    ap.add_argument("--max-mb", type=int, default=90)
    ap.add_argument("--seconds", type=int, default=50, help="stop taking new packages after this long")
    ap.add_argument("--jobs", type=int, default=6)
    a = ap.parse_args()
    files = {}
    for p in a.paths:
        found = [p] if os.path.isfile(p) else [os.path.join(p, f) for f in os.listdir(p)]
        for f in found:
            if f.lower().endswith((".appx", ".appxbundle", ".xap")) and os.path.getsize(f) <= a.max_mb << 20:
                key = re.sub(r" \(\d+\)(?=\.)", "", os.path.basename(f).lower())
                files[key] = f
    todo = sorted(files.values(), key=os.path.getsize)
    done, t0 = [], time.time()
    with ProcessPoolExecutor(a.jobs) as ex:
        fs = [ex.submit(survey, f) for f in todo]
        for f in as_completed(fs):
            if not f.cancelled():
                done.append(f.result())
            if time.time() - t0 > a.seconds:
                for g in fs:
                    g.cancel()
    if a.out:
        with open(a.out, "w", encoding="utf-8", newline="\n") as f:
            json.dump(done, f, ensure_ascii=False, indent=0)
    apps = {}
    for r in done:
        if "code" in r and r["code"] != "framework":
            apps[(r["name"], r["target"])] = r
    apps = list(apps.values())
    print("%d packages, %d read, %d distinct apps, %d errors, %.0f s" % (
        len(todo), len(done), len(apps), sum("error" in r for r in done), time.time() - t0))
    for title, key in (("target", lambda r: r["target"]), ("target / code", lambda r: r["target"] + " / " + r["code"]),
                       ("target / ui", lambda r: r["target"] + " / " + "+".join(r["ui"]))):
        print("\n==", title)
        for k, n in collections.Counter(map(key, apps)).most_common(24):
            print("%5d  %s" % (n, k))
    print("\n== errors")
    for k, n in collections.Counter(r["error"] for r in done if "error" in r).most_common(8):
        print("%5d  %s" % (n, k))


if __name__ == "__main__":
    sys.stdout.reconfigure(encoding="utf-8")
    main()
