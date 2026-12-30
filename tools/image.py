#!/usr/bin/env python3
"""A ZIP whose files are stored, each from a page's beginning, so that Vindu reads them where they are (core/nt/archive.cpp).

    python tools/image.py <image> <folder>[=<of it>,<of it>...]...      build/system.img build/root=Windows,registry.txt build/frameworks
"""
import os, sys, zipfile


def make(out, *folders):
    count = 0
    with zipfile.ZipFile(out, "w", zipfile.ZIP_STORED) as z:
        for folder in folders:
            root, _, only = folder.partition("=")
            files = []
            for o in only.split(","):
                p = os.path.join(root, o)
                if os.path.isfile(p):
                    files.append(p)
                for d, _, fs in sorted(os.walk(p)):
                    files += [os.path.join(d, f) for f in sorted(fs)]
            for f in files:
                i = zipfile.ZipInfo(os.path.relpath(f, root).replace(os.sep, "/"), (1980, 1, 1, 0, 0, 0))
                at = z.fp.tell() + 30 + len(i.filename.encode())
                extra = -at % 4096
                if 0 < extra < 4:
                    extra += 4096
                if extra:
                    i.extra = b"\x56\x4e" + (extra - 4).to_bytes(2, "little") + bytes(extra - 4)
                with open(f, "rb") as s:
                    z.writestr(i, s.read())
                i.extra = b""  # the list of files at the end needs none
                count += 1
    print("%d files, %.1f MB in %s" % (count, os.path.getsize(out) / 1e6, out))


if __name__ == "__main__":
    make(*sys.argv[1:])
