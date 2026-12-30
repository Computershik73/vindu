#!/usr/bin/env python3
"""Where a DLL's code touches a field: python tools/field.py <dll> <0xoffset> [str]"""
import os, sys
import capstone
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from survey import PE
from birth import functions, D
p = sys.argv[1] if os.path.exists(sys.argv[1]) else next(os.path.join(D, x) for x in os.listdir(D) if x.lower() == sys.argv[1].lower() + ".dll")
pe = PE(open(p, "rb").read())
md = capstone.Cs(capstone.CS_ARCH_ARM, capstone.CS_MODE_THUMB)
md.skipdata = True
want = "#0x%x]" % int(sys.argv[2], 0)
for at, n in functions(pe):
    for a, _, m, o in md.disasm_lite(pe.d[pe.off(at):pe.off(at) + n], at):
        if want in o and "[pc" not in o and "[sp" not in o and (len(sys.argv) < 4 or m.startswith(sys.argv[3])):
            print("%x in %x+%x: %s %s" % (a, at, n, m, o))
        elif m.startswith("add") and o.endswith("#0x%x" % int(sys.argv[2], 0)) and "sp" not in o:
            print("%x in %x+%x: %s %s" % (a, at, n, m, o))
