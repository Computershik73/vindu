#!/usr/bin/env python3
"""A .def and stubs for a DLL of Vindu's that stands for one of Windows': every name the original exports is there, and one
that is not written yet says so in the log when it is called.

    python tools/make-def.py <original.dll> <source.c>... -o <build/guest/name>   writes name.def and name-stubs.c
"""
import os, re, struct, sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from survey import PE
from armdis import exports

out = sys.argv[sys.argv.index("-o") + 1]


def named_ordinals(pe, base):
    o = pe.off(pe.dirs[0][0])
    nf, nn, af, an, ao = struct.unpack_from("<5I", pe.d, o + 20)
    return {base + x for x in struct.unpack_from("<%dH" % nn, pe.d, pe.off(ao))}


if not os.path.exists(sys.argv[1]):  # a DLL of Vindu's alone: guest/<name>/<name>.def has its exports
    own = os.path.join("guest", os.path.basename(out), os.path.basename(out) + ".def")
    open(out + ".def", "w", newline="\n").write(open(own).read() + "".join(n + "\n" for n in ("NtVinduLog", "NtVinduScreen", "NtVinduInput", "NtVinduPresent", "NtVinduAppId", "NtVinduTell", "NtVinduSound", "NtVinduResolve", "NtVinduNet", "NtVinduVault")))
    open(out + "-stubs.c", "w").write("")
    sys.exit()
orig = PE(open(sys.argv[1], "rb").read())
src = "\n".join(open(f, encoding="utf-8").read() for f in sys.argv[2:sys.argv.index("-o")])
names = exports(orig)
o = orig.off(orig.dirs[0][0])
base, nf, nn, af, an, ao = struct.unpack_from("<6I", orig.d, o + 16)
funcs = struct.unpack_from("<%dI" % nf, orig.d, orig.off(af))
named = set(struct.unpack_from("<%dH" % nn, orig.d, orig.off(ao)))
# others may ask for a named one by its number, too
number = {orig.cstr(struct.unpack_from("<I", orig.d, orig.off(an) + 4 * i)[0]): base + struct.unpack_from("<H", orig.d, orig.off(ao) + 2 * i)[0] for i in range(nn)}
at = lambda n: " @%d" % number[n] if n in number else ""
have = {m[1] for l in src.splitlines() for m in re.finditer(r"\b(?:WINAPI|STDAPICALLTYPE|NTAPI)\s+(\w+)\s*\(", l) if not l.startswith("static")}
lib = os.path.basename(out)
defs, stubs = [], []
if os.path.exists(os.path.join("guest", lib, "forward")):  # what is not ours is the original's, which stands beside with a 0 in its name
    import shutil
    other = lib[:7] + "0"
    shutil.copy(sys.argv[1], os.path.join("build", "root", "Windows", "System32", other + ".dll"))
    with open(out + "-other.def", "w", newline="\n") as f:  # the linker wants to have seen what is passed on
        f.write("LIBRARY %s.dll\nEXPORTS\n" % other)
        f.write("".join(n + "\n" for n in sorted(names) if n not in have))
        f.write("".join("ord%d @%d NONAME\n" % (base + i, base + i) for i, x in enumerate(funcs) if x and base + i not in named_ordinals(orig, base)))
    with open(out + ".def", "w", newline="\n") as f:
        f.write("LIBRARY %s.dll\nEXPORTS\n" % lib)
        for n in sorted(set(names) | {h for h in have if h != "DllMain" and not h.startswith("NtVindu")}):
            f.write("%s\n" % n if n in have else "%s = %s.%s%s\n" % (n, other, n, " PRIVATE" if n.startswith("Dll") else ""))
        for i, x in enumerate(funcs):
            if x and base + i not in named_ordinals(orig, base):
                f.write("ord%d = %s.#%d @%d NONAME\n" % (base + i, other, base + i, base + i))
        f.write("".join(n + "\n" for n in ("NtVinduLog", "NtVinduScreen", "NtVinduInput", "NtVinduPresent", "NtVinduAppId", "NtVinduTell", "NtVinduSound", "NtVinduResolve", "NtVinduNet", "NtVinduVault")))
    open(out + "-stubs.c", "w").write("")
    sys.exit()
for n in sorted(set(names) | {h for h in have if h != "DllMain"}):
    if n in have:
        if not n.startswith(("Nt", "ord_")):  # what we call of ntdll's; and those that have a number for a name, which come below
            defs.append(n + at(n))
    elif re.match(r"^\w+$", n) and not n.startswith("Dll"):
        defs.append("%s = stub_%s%s" % (n, n, at(n)))
        stubs.append('void *stub_%s(void) { return missing("%s"); }' % (n, n))
    elif re.match(r"^\w+$", n):
        defs.append("%s = stub_%s%s PRIVATE" % (n, n, at(n)))
        stubs.append('void *stub_%s(void) { return missing("%s"); }' % (n, n))
for i, f in enumerate(funcs):
    if f and i not in named:
        k = base + i
        fn = "ord_%d" % k
        defs.append("%s @%d NONAME" % (fn if fn in have else "%s = stub_%s" % (fn, fn), k))
        if fn not in have:
            stubs.append('void *stub_%s(void) { return missing("#%d"); }' % (fn, k))
defs += ["NtVinduLog", "NtVinduScreen", "NtVinduInput", "NtVinduPresent", "NtVinduAppId", "NtVinduTell", "NtVinduSound", "NtVinduResolve", "NtVinduNet", "NtVinduVault"]
open(out + ".def", "w", newline="\n").write("LIBRARY %s.dll\nEXPORTS\n" % lib + "\n".join(defs) + "\n")
open(out + "-stubs.c", "w", newline="\n").write("void *__stdcall missing(const char *);\n" + "\n".join(stubs) + "\n")
print("%s: %d written, %d stubs" % (lib, sum("stub_" not in d for d in defs) - 9, len(stubs)))
