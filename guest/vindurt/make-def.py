#!/usr/bin/env python3
"""vindurt.def: what vindurt has itself, and everything else of the DLLs whose API sets lead to it, passed on to them."""
import glob, os, re, sys
R = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..")
sys.path.insert(0, os.path.join(R, "tools"))
from survey import PE
from armdis import exports

src = "\n".join(open(f, encoding="utf-8").read() for f in glob.glob(os.path.join(R, "guest", "vindurt", "*.cpp")))
own = {m[1] for l in src.splitlines() for m in re.finditer(r"(?:\bWINAPI|\bSTDAPICALLTYPE|^STDAPI)\s+(\w+)\s*\(", l) if not l.startswith("static")} - {"DllMain"}
lines, done = [], set()
for dll in ("combase", "sechost"):
    p = os.path.join(R, "build", "root", "Windows", "System32", dll + ".dll")
    names = [n for n in sorted(exports(PE(open(p, "rb").read()))) if re.match(r"^\w+$", n) and not n.startswith("Dll")]
    if dll == "combase":
        names = [n for n in names if n.startswith("Ro")]
    open(os.path.join(R, "build", "guest", "all-%s.def" % dll), "w", newline="\n").write("LIBRARY %s.dll\nEXPORTS\n" % dll + "\n".join(names) + "\n")
    for n in names:
        if n not in done:
            done.add(n)
            lines.append(n if n in own else "%s = %s.%s" % (n, dll, n))
lines += [n + (" PRIVATE" if n.startswith("Dll") else "") for n in sorted(own - done)]
open(os.path.join(R, "guest", "vindurt", "vindurt.def"), "w", newline="\n").write("LIBRARY vindurt.dll\nEXPORTS\n" + "\n".join(lines) + "\n")
