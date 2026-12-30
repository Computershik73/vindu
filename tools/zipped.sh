#!/usr/bin/env bash
# The app of tools/app.sh as it will be on a phone: Windows' files in one archive, the app's in another, and an empty folder to write to.
# SCRIPT is what tools/host.py does to it ("8:tap:360,290 9:shot:after 10:end").
# build/system.img and build/probe.zip are made by tools/image.py. The log is build/run.log, what is shown is in build/frames.
cd "$(dirname "$0")/.."
eval "$(sed -n '/^D=/,/^E=/p' tools/app.sh)"
W=/mnt/c$(pwd | sed 's#^/c##'); L=${LIMIT:-25}
export MSYS_NO_PATHCONV=1
: > build/run.log
timeout $((L + 20)) wsl.exe -e bash -c 'W=$1; L=$2; SCRIPT=$3; shift 3; cd ~/vindu && cp -u "$W/build/bin/vindu-run" "$W/build/system.img" "$W/build/probe.zip" "$W/tools/host.py" . && rm -rf root2 frames && mkdir -p root2 frames
python3 host.py frames "$SCRIPT" unshare -Urpf --kill-child timeout "$L" qemu-arm -cpu max ./vindu-run --host 3 --root root2 --zip system.img "" "" --zip probe.zip "" Programs/WindowsApps/Probe "$@"
echo "exit $?"; rm -f "$W"/build/frames/*.bmp; cp frames/*.bmp "$W/build/frames/"; find root2 | head -60' vindu "$W" "$L" "${SCRIPT:-16:shot:last 17:end}" "$@" --package "$FULL!App!$E" "C:\\Programs\\WindowsApps\\Probe\\$X" "-ServerName:App.AppXvindu.mca" >> build/run.log 2>&1
