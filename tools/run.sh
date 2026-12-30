#!/usr/bin/env bash
# Runs a Windows program in vindu-run under qemu-arm (WSL): tools/run.sh [-t|-tt] [-s call] <program.exe on this PC, or 'C:\path' in the root> [arguments]
# In a process namespace of its own: a 32-bit bionic refuses to start with a pid above 65535, which WSL has.
set -euo pipefail
cd "$(dirname "$0")/.."
T=(); while [[ ${1:-} == -* ]]; do if [[ $1 == --marks ]]; then T+=(--at vindu/marks.txt); shift; continue; fi; T+=("$1"); [[ $1 != -s && $1 != --package && $1 != --dump && $1 != --at && $1 != --at-value && $1 != --at-after && $1 != --frames ]] || { T+=("$2"); shift; }; shift; done
if [[ $1 == C:* ]]; then P=$1; else mkdir -p build/root/Test; cp "$1" build/root/Test/; P="C:\\Test\\$(basename "$1")"; fi; shift
W=/mnt/c$(pwd | sed 's#^/c##')
export MSYS_NO_PATHCONV=1
# The root and the runner are copied to WSL's own disk first: reading them through /mnt/c takes seconds.
L=${LIMIT:-20}
exec timeout $((L + 15)) wsl.exe -e bash -c 'W=$1; L=$2; shift 2; mkdir -p ~/vindu/frames; rm -f ~/vindu/frames/*.bmp
rsync -a --delete --exclude=/section-* "$W/build/root/" ~/vindu/root/ && cp -u "$W/build/bin/vindu-run" ~/vindu/ 
cp -u "$W/build/marks.txt" ~/vindu/ 2>/dev/null; cd ~ &&
exec unshare -Urpf --kill-child timeout "$L" qemu-arm -cpu max ~/vindu/vindu-run --root ~/vindu/root "$@"' vindu "$W" "$L" "${T[@]}" "$P" "$@"
