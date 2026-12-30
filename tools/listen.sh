#!/usr/bin/env bash
# Runs a console program of Windows' with somebody who hears it: tools/listen.sh build/tests/sound.exe [options of vindu-run]     (7 is right; the sound comes to build/try/listen.wav)
#   QUICK=1: only the program and Vindu's own DLLs are copied before it, not whatever else is new in build/root
#   BESIDE=tests/tls-server.py: a server that runs meanwhile
#   PACKAGED=1: as an app, with the services that apps have
cd "$(dirname "$0")/.."
mkdir -p build/root/Test build/try; cp "$1" build/root/Test/
W=/mnt/c$(pwd | sed 's#^/c##'); N=$(basename "$1")
MSYS_NO_PATHCONV=1 timeout ${LIMIT:-60} wsl.exe -e bash -c 'W=$1; N=$2; Q=$3; S=$4; B=$5; shift 5; cd ~/vindu && if [ "$Q" ]; then cp "$W/build/root/Test/$N" root/Test/; for f in "$W"/build/guest/*.dll; do d=$(ls root/Windows/System32 | grep -ix "$(basename "$f")"); [ -n "$d" ] && cp -u "$f" "root/Windows/System32/$d"; done
else flock copy.lock rsync -a --delete --exclude=/section-* "$W/build/root/" root/; fi; flock copy.lock cp -u "$W/build/bin/vindu-run" "$W/tools/host.py" . && L=listen-$N && rm -rf "$L" && mkdir "$L"
[ -z "$B" ] || { python3 "$W/$B" > "$L/beside" 2>&1 & O=$!; for i in $(seq 100); do grep -q listening "$L/beside" && break; sleep 0.1; done; }
python3 host.py "$L" "$S" unshare -Urpf --kill-child timeout ${GUEST:-25} qemu-arm -cpu max ./vindu-run --host 3 --root root "$@" "C:\\Test\\$N"
[ -z "$B" ] || { kill $O; cat "$L/beside"; }
rm -f "$W/build/try/listen.wav"; [ ! -f "$L/sound.wav" ] || cp "$L/sound.wav" "$W/build/try/listen.wav"; rm -rf "$L"' vindu "$W" "$N" "${QUICK:-}" "${SCRIPT:-}" "${BESIDE:-}" "${@:2}" ${PACKAGED:+--package "Vindu.Test_1.0.0.0_arm__abcdefghjkmnp!App!Test.App"} 2>&1 | tr -d '\0'
[ -f build/try/listen.wav ] && python - <<'PY'
import array, wave
f = wave.open("build/try/listen.wav"); a = array.array("h", f.readframes(f.getnframes()))[::2]
up = [i for i in range(1, len(a)) if a[i - 1] < 0 <= a[i]]
print("%.2f s, %d waves, %.2f a second, the loudest %d" % (len(a) / 48000, len(up), 48000 * (len(up) - 1) / max(1, up[-1] - up[0]) if up else 0, max(map(abs, a), default=0)))
PY
