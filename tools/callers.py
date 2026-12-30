"""Who calls a function (bl, b.w): python tools/callers.py <dll> <0xRVA>..."""
import os, struct, sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from survey import PE
from birth import functions
f = sys.argv[1]
if not os.path.exists(f):
    f = os.path.join(os.path.dirname(os.path.abspath(__file__)), "../build/root/Windows/System32", f if f.lower().endswith(".dll") else f + ".dll")
p = PE(open(f, "rb").read())
want = {int(a, 0) & ~1 for a in sys.argv[2:]}
fs = sorted(functions(p))
for at, n in fs:
    code = p.d[p.off(at):p.off(at) + n + 2]
    w = struct.unpack("<%dH" % (len(code) // 2), code[:len(code) & ~1])
    for i in range(len(w) - 1):
        a, b = w[i], w[i + 1]
        if a & 0xF800 == 0xF000 and b & 0x9000 == 0x9000:
            s, j1, j2 = a >> 10 & 1, b >> 13 & 1, b >> 11 & 1
            v = (s << 24 | (~(j1 ^ s) & 1) << 23 | (~(j2 ^ s) & 1) << 22 | (a & 0x3FF) << 12 | (b & 0x7FF) << 1) - (s << 25)
            if at + 2 * i + 4 + v in want:
                print("%x calls %x, in %x (%x bytes)" % (at + 2 * i, at + 2 * i + 4 + v, at, n))
