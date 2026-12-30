#!/usr/bin/env bash
# build/system.img again out of build/root and build/frameworks (tools/make-root.py, registry.py, frameworks.py), when something in them is newer (a folder is, once a file has come into it: those keep their old dates)
cd "$(dirname "$0")/.."
mkdir -p build/frameworks; [ -f build/frameworks.stamp ] || touch build/frameworks.stamp
[ -f build/system.img ] && [ -z "$(find build/root/Windows build/root/registry.txt build/frameworks.stamp -newer build/system.img | head -1)" ] ||
    python tools/image.py build/system.img build/root=Windows,registry.txt build/frameworks
