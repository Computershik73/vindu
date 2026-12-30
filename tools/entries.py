#!/usr/bin/env python3
"""Marks at the beginning of every function of a DLL, for --at: python tools/entries.py <dll> [from] [to] > build/marks.txt"""
import os, sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from survey import PE
from birth import functions

R = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "build", "root", "Windows", "System32")
low, high = (int(x, 16) for x in (sys.argv[2:4] + ["0", "ffffffff"][len(sys.argv) - 2:]))
sys.stdout.reconfigure(newline="\n")
for a, n in sorted(functions(PE(open(os.path.join(R, sys.argv[1] + ".dll"), "rb").read()))):
    if low <= a < high:
        print("%s.dll %x" % (sys.argv[1].lower(), a))
