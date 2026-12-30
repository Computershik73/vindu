#!/usr/bin/env bash
# build what changed, start the app of tools/app.sh and show only what it stops at: tools/go.sh [lines] [options of vindu-run]
cd "$(dirname "$0")/.."
N=${1:-24}; shift
bash tools/build-core.sh 2>&1 | grep -E "error|warning: |undefined" | head >&2
bash tools/app.sh --snaps --dump "${DUMP:-12}" "$@" > /dev/null
tr -d '\0' < build/run.log | grep -vE "^wsl|registry values|system calls of the module|SystemDllInitBlock|DllMain of (mozglue|libGLESv2|MSVCP140|VCRUNTIME140|ucrtbase).*: 0|^dbg: .*(Ldr|ENTER|RETURN)|^$" | tail -"$N" | cut -c1-"${COL:-200}"
