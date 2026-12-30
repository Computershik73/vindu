#!/usr/bin/env python3
"""Where an ARM Windows DLL calls an import or an own export: python tools/xref.py <dll> <name>..."""
import bisect, struct, sys, os
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from survey import PE
from armdis import exports

pe = PE(open(sys.argv[1], "rb").read())
ex = exports(pe)
starts = sorted((r & ~1, n) for n, r in ex.items() if r & 1)
iat = {}
rva = pe.dirs[1][0]
o = pe.off(rva) if rva else 0
while rva:
    ilt, _, _, name, first = struct.unpack_from("<IIIII", pe.d, o)
    if not name:
        break
    for i, f in enumerate(pe._thunks(ilt or first)):
        iat[f] = first + 4 * i
    o += 20
want = {}
for n in sys.argv[2:]:
    if n in iat:
        want[pe.base + iat[n]] = n
    if n in ex:
        want[ex[n] & ~1] = n
    if n.startswith("0x"):
        want[int(n, 0) & ~1] = n


def near(r):
    i = bisect.bisect(starts, (r, "~")) - 1
    return "%s+%x" % (starts[i][1], r - starts[i][0]) if i >= 0 else "?"


def jump(at, a, b):
    """where a branch other than BL goes"""
    if a & 0xF800 == 0xF000 and b & 0xD000 == 0x8000 and (a >> 6 & 15) < 14:  # B<c>.W
        off = (a >> 10 & 1) << 20 | (b >> 11 & 1) << 19 | (b >> 13 & 1) << 18 | (a & 0x3F) << 12 | (b & 0x7FF) << 1
        return at + 4 + off - (1 << 21 if off >> 20 else 0)
    if a & 0xF000 == 0xD000 and (a >> 8 & 15) < 14:  # B<c>
        return at + 4 + ((a & 0xFF) << 1) - (512 if a & 0x80 else 0)
    if a & 0xF800 == 0xE000:  # B
        return at + 4 + ((a & 0x7FF) << 1) - (4096 if a & 0x400 else 0)
    if a & 0xF500 == 0xB100:  # CBZ, CBNZ
        return at + 4 + ((a >> 9 & 1) << 6 | (a >> 3 & 31) << 1)


va, vs, rp, rs = pe.secs[0]
code = pe.d[rp:rp + rs]
for i in range(0, len(code) - 4, 2):
    a, b = struct.unpack_from("<HH", code, i)
    at = va + i
    if a & 0xF800 == 0xF000 and b & 0xD000 in (0xD000, 0x9000):  # BL, B.W
        s = a >> 10 & 1
        j1, j2 = b >> 13 & 1, b >> 11 & 1
        off = (s << 24) | ((j1 ^ s ^ 1) << 23) | ((j2 ^ s ^ 1) << 22) | (a & 0x3FF) << 12 | (b & 0x7FF) << 1
        if s:
            off -= 1 << 25
        t = at + 4 + off
        if t in want:
            print("%8x  bl  %-34s in %s" % (at, want[t], near(at)))
    elif jump(at, a, b) in want:
        print("%8x  b   %-34s in %s" % (at, want[jump(at, a, b)], near(at)))
    elif a & 0xF800 == 0x4800 or a & 0xFF7F == 0xF85F:  # LDR literal
        imm = (a & 0xFF) * 4 if a & 0xF800 == 0x4800 else (b & 0xFFF) * (1 if a & 0x80 else -1)
        t = ((at + 4) & ~3) + imm - va
        if 0 <= t < len(code) - 4:
            v = struct.unpack_from("<I", code, t)[0]
            if v in want or (v - pe.base) & ~1 in want:
                print("%8x  ldr %-34s in %s" % (at, want.get(v) or want[(v - pe.base) & ~1], near(at)))
    elif a & 0xFBF0 == 0xF240 and i + 8 <= len(code):  # MOVW + MOVT
        c, d = struct.unpack_from("<HH", code, i + 4)
        if c & 0xFBF0 == 0xF2C0:
            im = lambda x, y: (x & 15) << 12 | (x >> 10 & 1) << 11 | (y >> 12 & 7) << 8 | y & 255
            v = im(a, b) | im(c, d) << 16
            if v in want or (v - pe.base) & ~1 in want:
                print("%8x  mov %-34s in %s" % (at, want.get(v) or want[(v - pe.base) & ~1], near(at)))
