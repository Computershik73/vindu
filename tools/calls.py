"""Where a DLL calls an import, with the code around: python tools/calls.py <dll> <name or #ordinal, or a part of dll!name>... [-n before]"""
import os, struct, sys
import capstone
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from survey import PE
from birth import functions


def slots(p):
    """The import address table: {rva: "dll!name"}, delayed ones too."""
    d, out = p.d, {}
    h = struct.unpack_from("<I", d, 0x3C)[0]
    for index, delay in ((1, False), (13, True)):
        rva = struct.unpack_from("<I", d, h + 24 + 96 + index * 8)[0]
        o = p.off(rva) if rva else None
        while o is not None:
            if delay:
                f = struct.unpack_from("<8I", d, o); o += 32; name, iat, names = f[1], f[3], f[4]
            else:
                f = struct.unpack_from("<5I", d, o); o += 20; name, iat, names = f[3], f[4], f[0]
            if not name:
                break
            dll, i = d[p.off(name):].split(b"\0")[0].decode(), 0
            while True:
                t = struct.unpack_from("<I", d, p.off(names) + 4 * i)[0]
                if not t:
                    break
                out[iat + 4 * i] = dll + "!" + (d[p.off(t) + 2:p.off(t) + 200].split(b"\0")[0].decode() if t < 0x80000000 else "#%d" % (t & 0xFFFF))
                i += 1
    return out


def main():
    a = sys.argv[1:]
    before = 14
    if "-n" in a:
        i = a.index("-n"); before = int(a[i + 1]); del a[i:i + 2]
    f = a[0]
    if not os.path.exists(f):
        f = os.path.join(os.path.dirname(os.path.abspath(__file__)), "../build/root/Windows/System32", f if f.lower().endswith(".dll") else f + ".dll")
    p = PE(open(f, "rb").read())
    d = p.d
    h = struct.unpack_from("<I", d, 0x3C)[0]
    base = struct.unpack_from("<I", d, h + 24 + 28)[0]
    want = {k: v for k, v in slots(p).items() if any(x.lower() == v.split("!")[1].lower() or x.lower() in v.lower() and "!" in x for x in a[1:])}
    md = capstone.Cs(capstone.CS_ARCH_ARM, capstone.CS_MODE_THUMB)
    md.skipdata = True
    for at, n in functions(p):
        ins, low = list(md.disasm(d[p.off(at):p.off(at) + n], at)), {}
        for i, x in enumerate(ins):
            v = None
            if x.mnemonic == "movw" and ", #" in x.op_str:
                r, imm = x.op_str.split(", #"); low[r] = int(imm, 0)
            elif x.mnemonic == "movt":
                r, imm = x.op_str.split(", #"); v = (int(imm, 0) << 16 | low.get(r, 0)) - base
            elif x.mnemonic.startswith("ldr") and "[pc, #" in x.op_str:
                try:
                    v = struct.unpack_from("<I", d, p.off(((x.address + 4) & ~3) + int(x.op_str.split("#")[1].rstrip("]"), 0)))[0] - base
                except (ValueError, struct.error):
                    pass
            if v in want:
                print("%s: %x in %x (%x bytes)\n   %s\n" % (want[v], x.address, at, n, "; ".join("%s %s" % (y.mnemonic, y.op_str) for y in ins[max(0, i - before):i + before + 6])))


if __name__ == "__main__":
    main()
