#!/usr/bin/env python3
"""Marks for every basic block of whole DLLs (functions as .pdata has them), for tools/birth.sh: python tools/birth.py <dll>..."""
import os, struct, sys
import capstone
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from survey import PE
R = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..")
D = os.path.join(R, "build", "root", "Windows", "System32")
COND = ("beq", "bne", "bhs", "blo", "bmi", "bpl", "bvs", "bvc", "bhi", "bls", "bge", "blt", "bgt", "ble")


def functions(pe):
    rva, size = pe.dirs[3]
    o = pe.off(rva)
    for i in range(size // 8):
        at, u = struct.unpack_from("<II", pe.d, o + 8 * i)
        n = (u >> 2 & 0x7FF) * 2 if u & 3 else (struct.unpack_from("<I", pe.d, pe.off(u))[0] & 0x3FFFF) * 2
        yield at & ~1, n


def blocks(pe):
    md = capstone.Cs(capstone.CS_ARCH_ARM, capstone.CS_MODE_THUMB)
    out = []
    for at, size in functions(pe):
        code, pos = pe.d[pe.off(at):pe.off(at) + size], 0
        known, starts, data, after, it = set(), {at}, set(), False, 0
        while pos < len(code):
            n = 0
            for a, sz, m, o in md.disasm_lite(code[pos:], at + pos):
                pos += sz
                n += 1
                if not it:
                    known.add(a)
                it = max(0, it - 1)
                if m.startswith("it"):
                    it = len(m) - 1
                if after:
                    starts.add(a)
                m = m.split(".")[0]
                after = m in COND or m in ("cbz", "cbnz", "b", "bl", "blx")
                if after and m not in ("bl", "blx"):
                    starts.add(int(o[o.rindex("#") + 1:], 0))
                if "[pc, #" in o:
                    lit = ((a + 4) & ~3) + int(o[o.index("[pc, #") + 6:o.index("]")], 0)
                    data.update(range(lit, lit + 4))
                if m in ("tbb", "tbh") and "[pc" in o:  # the table is right behind, up to the nearest of its targets
                    w, t, end = (1 if m == "tbb" else 2), pos, len(code)
                    while t < end and t + w <= len(code):
                        target = pos + 2 * int.from_bytes(code[t:t + w], "little")
                        starts.add(at + target)
                        end = min(end, target)
                        t += w
                    pos = end
                    break
            else:
                if pos < len(code):
                    pos += 2
                if not n:
                    continue
        out += [s for s in starts & known if s not in data]
    return sorted(set(out))


for dll in sys.argv[1:] if __name__ == "__main__" else []:
    p = dll if os.path.exists(dll) else next(os.path.join(D, x) for x in os.listdir(D) if x.lower() == dll.lower() + ".dll")
    c = os.path.join(R, "build", "blocks", os.path.basename(p).lower() + ".txt")
    if not os.path.exists(c) or os.path.getmtime(c) < os.path.getmtime(p) or os.path.getmtime(c) < os.path.getmtime(__file__):
        os.makedirs(os.path.dirname(c), exist_ok=True)
        with open(c, "w", newline="\n") as f:
            f.writelines("%s %x\n" % (os.path.basename(p).lower(), s) for s in blocks(PE(open(p, "rb").read())))
    sys.stdout.write(open(c).read())
