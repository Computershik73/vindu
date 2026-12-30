"""Which functions of a DLL refer to some bytes in it (a GUID, a text): python tools/users.py <dll> <{guid} or text>"""
import os, struct, sys, uuid
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from survey import PE
from birth import functions


def places(d, what):
    i = d.find(what)
    while i >= 0:
        yield i
        i = d.find(what, i + 1)


def main():
    f, what = sys.argv[1], sys.argv[2]
    if not os.path.exists(f):
        f = os.path.join(os.path.dirname(os.path.abspath(__file__)), "../build/root/Windows/System32", f if f.lower().endswith(".dll") else f + ".dll")
    p = PE(open(f, "rb").read())
    d = p.d
    h = struct.unpack_from("<I", d, 0x3C)[0]
    base, size = struct.unpack_from("<I", d, h + 24 + 28)[0], struct.unpack_from("<I", d, h + 24 + 56)[0]
    pages = {}
    for v in range(0, size, 0x200):
        try:
            pages[p.off(v) // 0x200] = v
        except ValueError:
            pass
    rva = lambda o: pages.get(o // 0x200, -o) + o % 0x200
    fs = sorted(functions(p))
    whose = lambda a: max((x for x in fs if x[0] <= a), default=(0, 0))
    whats = [uuid.UUID(what).bytes_le] if what.startswith("{") else [what.encode("utf-16-le"), what.encode()]
    for w in whats:
        for o in places(d, w):
            a = base + rva(o)
            print("at %x" % (a - base))
            hits = [rva(i) for i in places(d, struct.pack("<I", a))]
            for r in range(15):  # movw r, low
                imm = a & 0xFFFF
                hits += [rva(i) for i in places(d, struct.pack("<HH", 0xF240 | (imm >> 11 & 1) << 10 | imm >> 12, (imm >> 8 & 7) << 12 | r << 8 | imm & 0xFF)) if not i & 1]
            for x in sorted(hits):
                at, n = whose(x)
                print("  %x, function %x, %x bytes" % (x, at, n))


main()
