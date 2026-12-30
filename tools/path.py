#!/usr/bin/env python3
"""The starts of the basic blocks of pieces of DLLs, for vindu-run --at: python tools/path.py <dll> <0xRVA> <bytes> [<dll> <0xRVA> <bytes>...]"""
import os, sys
import capstone
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from survey import PE
R = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..")

if sys.argv[1] == "--all":  # every function of these DLLs
    from birth import functions
    d = os.path.join(R, "build", "root", "Windows", "System32")
    for dll in sys.argv[2:]:
        p = next(os.path.join(d, x) for x in os.listdir(d) if x.lower() == dll.lower() + ".dll")
        pe = PE(open(p, "rb").read())
        for at, _ in functions(pe):
            h = int.from_bytes(pe.d[pe.off(at):pe.off(at) + 2], "little")
            if h == 0xE92D or h & 0xFE00 == 0xB400:
                print(os.path.basename(p).lower(), "%x" % at)
    sys.exit()

if "!" in sys.argv[1]:  # <dll>!<export or 0xRVA>...: the calls of these functions
    from armdis import exports
    for a in sys.argv[1:]:
        dll, f = a.split("!")
        d = os.path.join(R, "build", "root", "Windows", "System32")
        p = next(os.path.join(d, x) for x in os.listdir(d) if x.lower() == dll.lower() + ".dll")
        print(os.path.basename(p).lower(), "%x" % (int(f, 0) if f.startswith("0x") else exports(PE(open(p, "rb").read()))[f] & ~1))
    sys.exit()

for k in range(1, len(sys.argv) - 2, 3):
    dll, at, size = sys.argv[k].lower(), int(sys.argv[k + 1], 0) & ~1, int(sys.argv[k + 2], 0)
    d = os.path.join(R, "build", "root", "Windows", "System32")
    p = next((os.path.join(d, f) for f in os.listdir(d) if f.lower() in (dll, dll + ".dll")))
    pe = PE(open(p, "rb").read())
    md = capstone.Cs(capstone.CS_ARCH_ARM, capstone.CS_MODE_THUMB)
    md.skipdata = True
    known, starts, after, data = set(), set(), False, set()
    for i in md.disasm(pe.d[pe.off(at):pe.off(at) + size], at):
        known.add(i.address)
        if after:
            starts.add(i.address)
        m, o = i.mnemonic, i.op_str
        if "[pc, #" in o:  # what it loads is data among the code
            lit = ((i.address + 4) & ~3) + int(o[o.index("#") + 1:o.index("]")], 0)
            data.update(range(lit, lit + 4))
        jump = m[0] == "b" and "#" in o and not m.startswith(("bl", "bic", "bf")) or m in ("ble", "blt", "blo", "bls", "ble.w", "blt.w", "blo.w", "bls.w") or m in ("cbz", "cbnz")
        if jump:
            starts.add(int(o[o.rindex("#") + 1:], 0))
        after = jump
    for s in sorted((starts & known) - data):
        print(os.path.basename(p).lower(), "%x" % s)
