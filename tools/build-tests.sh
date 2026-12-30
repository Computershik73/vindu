#!/usr/bin/env bash
# Builds the Windows test programs of tests/win for ARM with Visual Studio's compiler: build/tests/*.exe     tools/build-tests.sh [name]...
set -euo pipefail
cd "$(dirname "$0")/.."
export MSYS_NO_PATHCONV=1 MSYS2_ARG_CONV_EXCL='*'
VC=$(ls -d "/c/Program Files/Microsoft Visual Studio/2022/"*/VC/Tools/MSVC/14.44* | tail -1)
KIT="C:/Program Files (x86)/Windows Kits/10"
W=$(cygpath -m "$VC")
INC=(/I"$W/include" /I"$KIT/Include/10.0.22621.0/um" /I"$KIT/Include/10.0.22621.0/shared" /I"$KIT/Include/10.0.22621.0/ucrt" /I"$KIT/Include/10.0.22621.0/winrt")
"$VC/bin/Hostx64/arm/lib.exe" /nologo /machine:arm /def:tests/win/ntdll-seh.def /out:build/tests/ntdll-seh.lib >/dev/null
"$VC/bin/Hostx64/arm/lib.exe" /nologo /machine:arm /def:tests/win/wininet.def /out:build/tests/wininet.lib >/dev/null
for f in tests/win/*.c tests/win/*.cpp; do
    [ -f "$f" ] || continue
    n=$(basename "${f%.*}")
    [ $# = 0 ] || [[ " $* " == *" $n "* ]] || continue
    "$VC/bin/Hostx64/arm/cl.exe" /nologo /c /O2 /GS- /W3 /D_ARM_WINAPI_PARTITION_DESKTOP_SDK_AVAILABLE=1 $([[ $f == *.cpp ]] && echo /GR-) "${INC[@]}" "$f" /Fo"build/tests/$n.obj" 2>&1 | grep -v "^$n" || true
    "$VC/bin/Hostx64/arm/link.exe" /nologo /machine:arm /subsystem:console /entry:start /nodefaultlib /out:"build/tests/$n.exe" "build/tests/$n.obj" \
        /libpath:"$KIT/Lib/10.0.15063.0/um/arm" /libpath:"$W/lib/arm" onecore.lib ws2_32.lib iphlpapi.lib build/tests/wininet.lib mfplat.lib mfreadwrite.lib build/tests/ntdll-seh.lib
done
[ $# != 0 ] || ls -la build/tests/*.exe
