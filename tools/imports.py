#!/usr/bin/env python3
"""Which imports of a program the system folder can give, through the API sets: python tools/imports.py <exe> <System32> [-a]"""
import os, struct, sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from survey import PE
from armdis import exports


def apisets(path):
    pe = PE(open(path, "rb").read())
    o = struct.unpack_from("<I", pe.d, 0x3C)[0]
    n, opt = struct.unpack_from("<H", pe.d, o + 6)[0], struct.unpack_from("<H", pe.d, o + 20)[0]
    for i in range(n):
        s = o + 24 + opt + 40 * i
        if pe.d[s:s + 7] == b".apiset":
            b = struct.unpack_from("<I", pe.d, s + 20)[0]
    d = pe.d[b:]
    ver, size, flags, count, ents, hsh, factor = struct.unpack_from("<7I", d, 0)
    out = {}
    for i in range(count):
        fl, no, nl, hl, vo, vc = struct.unpack_from("<6I", d, ents + 24 * i)
        hosts = []
        for k in range(vc):
            _, ino, inl, vo2, vl = struct.unpack_from("<5I", d, vo + 20 * k)
            hosts.append(d[vo2:vo2 + vl].decode("utf-16-le"))
        out[d[no:no + hl].decode("utf-16-le").lower()] = [h for h in hosts if h]
    return out


def main():
    root = sys.argv[2]
    sets = apisets(os.path.join(root, "apisetschema.dll"))
    have = {f.lower(): os.path.join(root, f) for f in os.listdir(root)}
    cache = {}
    bad = 0
    for dll, funcs in sorted(PE(open(sys.argv[1], "rb").read()).imports().items()):
        host = dll
        if dll.startswith(("api-", "ext-")):
            h = sets.get(dll[:-4].rsplit("-", 1)[0])
            host = h[-1].lower() if h else None
        if not host or host not in have:
            print("%s -> %s: NOT THERE (%d functions)" % (dll, host, len(funcs)))
            bad += 1
            continue
        if host not in cache:
            cache[host] = exports(PE(open(have[host], "rb").read()))
        miss = [f for f in funcs if f not in cache[host] and not f.startswith("#")]
        if miss:
            bad += 1
        if miss or "-a" in sys.argv:
            print("%s -> %s: %s" % (dll, host, "missing " + ", ".join(miss) if miss else "all %d" % len(funcs)))
    print("bad: %d" % bad)


if __name__ == "__main__":
    main()
