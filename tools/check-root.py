#!/usr/bin/env python3
"""Does every DLL of the root find what it imports, with Vindu's own DLLs and API sets as they are? python tools/check-root.py [root]"""
import os, re, sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from survey import PE
from armdis import exports
from imports import apisets

R = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..")
root = sys.argv[1] if len(sys.argv) > 1 else os.path.join(R, "build", "root")
S = os.path.join(root, "Windows", "System32")
sets = {k: (v[-1] if v else "") for k, v in apisets(os.path.join(S, "apisetschema.dll")).items()}
for m in re.finditer(r'\{u"([ae][^"]+)", u"([^"]+)"\}', open(os.path.join(R, "core", "nt", "process.cpp"), encoding="utf-8").read()):
    sets[m[1]] = m[2]
have = {}
for d in (os.path.join(S, "forwarders"), S):
    if os.path.isdir(d):
        for f in os.listdir(d):
            if f.lower().endswith((".dll", ".drv")):
                have[f.lower()] = os.path.join(d, f)
names = {}


def of(dll):
    if dll not in names:
        try:
            names[dll] = set(exports(PE(open(have[dll], "rb").read())))
        except Exception:
            names[dll] = None
    return names[dll]


bad = 0
for f, p in sorted(have.items()):
    try:
        imp = PE(open(p, "rb").read()).imports()
    except Exception:
        continue
    for d, fs in imp.items():
        d = d.lower()
        t = d
        if d.startswith(("api-", "ext-")):
            t = sets.get(re.sub(r"-\d+\.dll$", "", d), "").lower()
            if not t:
                continue  # an extension this Windows does not have: the caller asks first
        if t not in have:
            print("%-34s wants %s%s" % (f, t, " for " + d if t != d else ""))
            bad += 1
            continue
        n = of(t)
        miss = [x for x in fs if n is not None and not x.startswith("#") and x not in n]
        if miss:
            print("%-34s wants of %s (%s): %s" % (f, t, d, " ".join(miss)))
            bad += 1
print("%d DLLs, %d wants unmet" % (len(have), bad))
