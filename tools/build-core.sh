#!/usr/bin/env bash
# Builds core/nt for Android's armeabi-v7a: build/bin/vindu-run, a static program that runs on a phone (adb shell) and
# under qemu-arm alike.
set -euo pipefail
cd "$(dirname "$0")/.."
NDK=${ANDROID_NDK:-/c/Users/User/Documents/android-ndk-r21e}
BIN=$NDK/toolchains/llvm/prebuilt/windows-x86_64/bin
CXX="$BIN/clang++.exe --target=armv7a-linux-androideabi21"
CC="$BIN/clang.exe --target=armv7a-linux-androideabi21"
OUT=build/obj/nt-armv7
mkdir -p "$OUT" build/bin
FLAGS="-std=c++17 -O2 -g -mthumb -march=armv7-a -mfpu=neon -Wall -Wextra -Wno-missing-field-initializers -fno-exceptions -fno-rtti -fno-strict-aliasing -funwind-tables"
pids=()
for f in core/nt/*.cpp core/nt/cpu_arm.S; do
    o=$OUT/$(basename "$f").o
    if [ ! -f "$o" ] || [ "$f" -nt "$o" ] || [ core/nt/nt.h -nt "$o" ] || [ core/nt/host.h -nt "$o" ] || [ core/nt/compose.h -nt "$o" ]; then
        case $f in
        *.S) $CC -g -c "$f" -o "$o" & ;;
        *) $CXX $FLAGS -c "$f" -o "$o" & ;;
        esac
        pids+=($!)
        if [ ${#pids[@]} -ge 4 ]; then wait "${pids[0]}"; pids=("${pids[@]:1}"); fi
    fi
done
for p in "${pids[@]:-}"; do [ -z "$p" ] || wait "$p"; done
# Linked high, so that the first 2 GB stay the guest's
$CXX -static -static-libstdc++ -Wl,-Ttext-segment=0xA0000000 "$OUT"/*.o -lz -o build/bin/vindu-run
ls -la build/bin/vindu-run
