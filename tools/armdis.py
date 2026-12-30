#!/usr/bin/env python3
"""Disassemble a function of an ARM Windows DLL by export name or RVA, with calls and literals named.

    python -I tools/armdis.py <dll> <export or 0xRVA> [bytes]
"""
import os, struct, sys
import capstone
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from survey import PE


def exports(pe):
    rva = pe.dirs[0][0]
    if not rva:
        return {}
    o = pe.off(rva)
    nf, nn, af, an, ao = struct.unpack_from("<IIIII", pe.d, o + 20)
    f = struct.unpack_from("<%dI" % nf, pe.d, pe.off(af))
    n = struct.unpack_from("<%dI" % nn, pe.d, pe.off(an))
    q = struct.unpack_from("<%dH" % nn, pe.d, pe.off(ao))
    return {pe.cstr(n[i]): f[q[i]] for i in range(nn)}


def main():
    pe = PE(open(sys.argv[1], "rb").read())
    ex = exports(pe)
    names = {}
    for n, r in ex.items():
        names.setdefault(r & ~1, n)
    # import address table: rva -> name
    rva = pe.dirs[1][0]
    if rva:
        o = pe.off(rva)
        while True:
            ilt, _, _, name, iat = struct.unpack_from("<IIIII", pe.d, o)
            if not name:
                break
            for i, f in enumerate(pe._thunks(ilt or iat)):
                names[iat + 4 * i] = pe.cstr(name) + "!" + f
            o += 20
    at = ex[sys.argv[2]] if sys.argv[2] in ex else int(sys.argv[2], 0)
    at &= ~1
    size = int(sys.argv[3], 0) if len(sys.argv) > 3 else 96
    md = capstone.Cs(capstone.CS_ARCH_ARM, capstone.CS_MODE_THUMB)
    md.skipdata = True
    code = pe.d[pe.off(at):pe.off(at) + size]
    mov = {}
    for i in md.disasm(code, at):
        note = ""
        ops = i.op_str
        if i.mnemonic in ("bl", "blx", "b", "b.w") and ops.startswith("#"):
            t = int(ops[1:], 0)
            note = names.get(t & ~1, "")
        elif "[pc" in ops and "#" in ops:
            lit = ((i.address + 4) & ~3) + int(ops[ops.index("#") + 1:ops.index("]")], 0)
            try:
                v = struct.unpack_from("<I", pe.d, pe.off(lit))[0]
                note = "=%#x" % v
                if pe.base <= v < pe.base + (1 << 26):
                    note += " rva %#x %s" % (v - pe.base, names.get((v - pe.base) & ~1, ""))
            except (ValueError, struct.error):
                pass
        elif i.mnemonic in ("movw", "mov.w", "movt", "mov"):
            p = ops.split(", #")
            if len(p) == 2:
                v = int(p[1], 0)
                if i.mnemonic == "movt":
                    v = v << 16 | mov.get(p[0], 0)
                    if pe.base <= v < pe.base + (1 << 26):
                        note = "rva %#x %s" % (v - pe.base, names.get((v - pe.base) & ~1, ""))
                mov[p[0]] = v
        print("%8x  %-8s %-34s %s" % (i.address, i.mnemonic, ops, note))


if __name__ == "__main__":
    main()
