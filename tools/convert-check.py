#!/usr/bin/env python3
"""Converts many packages, has Google's apksig check each APK and removes it: python tools/convert-check.py [-only file.txt] <folder>...

Four Java processes, and no package above 60 MB, so that it is done in about a minute.
"""
import os, re, subprocess, sys, tempfile, time
from concurrent.futures import ThreadPoolExecutor
APKSIG = os.environ.get("APKSIG", "C:/Users/User/Documents/build-tools/29.0.3/lib/apksigner.jar")
sys.stdout.reconfigure(encoding="utf-8")
args = sys.argv[1:]
only = None
if args[0] == "-only":
    only = {l.strip().lower() for l in open(args[1], encoding="utf-8")}
    args = args[2:]
files = {}
for d in args:
    for f in os.listdir(d):
        p = os.path.join(d, f)
        if f.lower().endswith((".appx", ".appxbundle")) and os.path.getsize(p) < 60 << 20 and (only is None or f.lower() in only):
            files[re.sub(r" \(\d+\)(?=\.)", "", f.lower())] = p
todo = sorted(files.values(), key=os.path.getsize)


def run(part):
    if not part:
        return ""
    with tempfile.TemporaryDirectory(dir="build/convert") as out:
        r = subprocess.run(["java", "-Xmx700m", "-cp", "build/convert/classes" + os.pathsep + APKSIG, "app.vindu.convert.Cli", "-check",
                            "-lang", "ru", "-o", out] + part, capture_output=True)
        return r.stdout.decode("utf-8", "replace") + r.stderr.decode("utf-8", "replace")


t = time.time()
with ThreadPoolExecutor(4) as ex:
    text = "\n".join(ex.map(run, [todo[i::4] for i in range(4)]))
open("build/convert/report.txt", "w", encoding="utf-8", newline="\n").write(text)
lines = [l.split("\t") for l in text.splitlines()]
kinds = {k: [l for l in lines if l[0] == k] for k in ("ok", "no", "ERROR")}
print("%d packages in %.0f s: %d made, %d refused, %d errors" % (len(todo), time.time() - t, len(kinds["ok"]), len(kinds["no"]), len(kinds["ERROR"])))
for l in kinds["ERROR"]:
    print("  ERROR", *l[1:])
for l in kinds["no"]:
    if "library" not in l[2]:
        print("  no", *l[1:])
print("  names guessed:", ", ".join(l[3] for l in kinds["ok"] if "(guessed)" in l[3]) or "none")
sys.exit(bool(kinds["ERROR"]))
