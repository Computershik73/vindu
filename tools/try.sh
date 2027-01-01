#!/usr/bin/env bash
# An app from its package to its screen, the way of a phone: converted to an APK, run out of it with tools/host.py for Android.
# For the marks of tools/birth.py and path.py: python tools/birth.py <dll>... > build/marks.txt, then the options --at marks.txt ...
#   tools/try.sh <package.appx or .appxbundle> [options of vindu-run]      SCRIPT="14:shot:last 14.5:end" LIMIT=20
# PACKED=300: as on a phone with little room: both archives packed, and a disk of 300 MB for what is unpacked on the way.
# The log is build/try/<name>.log, its pictures are build/try/<name>-<shot>.png.
cd "$(dirname "$0")/.."
P=$1; shift
[ -f "$P" ] || { echo "there is no such package: $P"; exit 1; }
N=$(basename "$P" | sed 's/\.[^.]*$//' | tr -c 'A-Za-z0-9.\n' '_' | cut -c1-40)
D=build/try; mkdir -p $D; [ -n "$N" ] || exit 1
JAVA="${JAVA_HOME_8:-/c/Program Files/Java/jdk1.8.0_202}/bin/java"
[ -d build/convert/classes ] || { mkdir -p build/convert/classes; "${JAVA%java}javac" -encoding UTF-8 -nowarn -d build/convert/classes $(find converter/src converter/pc -name "*.java"); }
rm -rf "$D/$N"; mkdir -p "$D/$N"
"$JAVA" -cp build/convert/classes app.vindu.convert.Cli ${PACKED:+-packed} -o "$D/$N" "$P" > "$D/$N.log" 2>&1
A=$(ls "$D/$N"/*.apk 2>/dev/null | head -1); [ -n "$A" ] || { echo "$N: $(tail -1 "$D/$N.log")"; rm -rf "$D/$N"; exit 1; }
cp "$A" "$D/last.apk"; mv "$A" "$D/$N.apk"; rm -rf "$D/$N"
g() { unzip -p "$D/$N.apk" assets/vindu.properties | tr -d '\r' | sed -n "s/^$1=//p" | head -1; }
FULL=$(g fullName); EXE=$(g executable | tr / '\\'); L=${LIMIT:-20}
bash tools/image.sh; S=system.img; [ -z "${PACKED:-}" ] || S=vindu-system.zip; [ -f build/marks.txt ] || : > build/marks.txt
W=/mnt/c$(pwd | sed 's#^/c##')
export MSYS_NO_PATHCONV=1
timeout $((L + 25)) wsl.exe -e bash -c 'W=$1; N=$2; L=$3; SCRIPT=$4; FULL=$5; S=$6; export PACKED=$7; shift 7; cd ~/vindu && flock copy.lock cp -u "$W/build/bin/vindu-run" "$W/build/$S" "$W/build/marks.txt" "$W/tools/host.py" . && T=try-$N && rm -rf "$T" && mkdir -p "$T/c" "$T/frames" "$T/packed" && mv "$W/build/try/$N.apk" "$T/app.apk"
python3 host.py "$T/frames" "$SCRIPT" unshare -Urmpf --kill-child bash -c '"'"'[ -z "$PACKED" ] || mount -t tmpfs -o "size=${PACKED}m" none "$0"; "$@"; r=$?; [ -z "$PACKED" ] || df -m "$0" | tail -1 | sed "s/^/left of the small disk: /"; exit $r'"'"' "$T/packed" timeout "$L" qemu-arm -cpu max ./vindu-run --host 3 --root "$T/c" --packed "$T/packed" --zip $S "" "" --zip "$T/app.apk" assets/app/ "Programs/WindowsApps/$FULL" --dump $((L - 1)) "$@"
for f in "$T"/frames/*.bmp; do [ -f "$f" ] && cp "$f" "$W/build/try/$N-$(basename "$f")"; done; [ ! -f "$T/frames/sound.wav" ] || cp "$T/frames/sound.wav" "$W/build/try/$N.wav"; rm -rf "$T"' vindu "$W" "$N" "$L" "${SCRIPT:-15:shot:last 15.5:end}" "$FULL" "$S" "${PACKED:-}" "$@" --package "$FULL!$(g appId)!$(g entryPoint)" "C:\\Programs\\WindowsApps\\$FULL\\$EXE" "-ServerName:App.AppXvindu.mca" >> "$D/$N.log" 2>&1
python - "$D/$N" <<'PY'
import glob, os, sys
from PIL import Image
for f in glob.glob(glob.escape(sys.argv[1]) + "-*.bmp"):
    Image.open(f).convert("RGB").save(f[:-4] + ".png"); os.remove(f)
PY
echo "$N: $(tr -d '\0' < "$D/$N.log" | grep -ac '^host: picture') pictures; $(tr -d '\0' < "$D/$N.log" | grep -a 'fail fast\|ended with\|nobody took\|a fault outside\|which is not here\|cannot be' | tail -4 | cut -c1-140 | tr '\n' ';')"
