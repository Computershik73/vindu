#!/usr/bin/env python3
"""The DLLs that others load only when they need them, and that the system folder lacks: python tools/delayed.py <DLL's name or a beginning with *>...
make-root.py takes them as names (it follows ordinary imports alone)."""
import os, struct, sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from survey import PE
from imports import apisets

R = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "build", "root", "Windows", "System32")
sets, have, need = apisets(os.path.join(R, "apisetschema.dll")), {f.lower() for f in os.listdir(R)}, {}
for f in sorted(os.listdir(R)):
    l = f.lower()
    if not l.endswith(".dll") or not any(l == w.lower() + ".dll" or (w.endswith("*") and l.startswith(w[:-1].lower())) for w in sys.argv[1:]):
        continue
    p = PE(open(os.path.join(R, f), "rb").read())
    h = struct.unpack_from("<I", p.d, 0x3C)[0]
    rva = struct.unpack_from("<I", p.d, h + 24 + 96 + 13 * 8)[0]
    o = p.off(rva) if rva else None
    while o is not None:
        a = struct.unpack_from("<8I", p.d, o)
        o += 32
        if not a[1]:
            break
        n = p.cstr(a[1]).lower()
        k = n[:-4] if n.endswith(".dll") else n
        t = [x.lower() for s, v in sets.items() if k == s or k.rsplit("-", 1)[0] == s for x in v] if k.startswith(("api-", "ext-")) else [n]
        for x in t:
            if x not in have:
                need.setdefault(x, []).append(f)
for k, v in sorted(need.items()):
    print(k, *v, file=sys.stderr)
print(*need)
