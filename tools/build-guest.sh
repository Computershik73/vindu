#!/usr/bin/env bash
# Builds Vindu's own Windows DLLs (guest/) for ARM and puts them into build/root in place of Windows' of the same names.
#   tools/build-guest.sh [name]...
set -euo pipefail
cd "$(dirname "$0")/.."
export MSYS_NO_PATHCONV=1 MSYS2_ARG_CONV_EXCL='*'
VC=$(ls -d "/c/Program Files/Microsoft Visual Studio/2022/"*/VC/Tools/MSVC/14.44* | tail -1); W=$(cygpath -m "$VC"); B="$VC/bin/Hostx64/arm"
KIT="C:/Program Files (x86)/Windows Kits/10"; V=10.0.22621.0
INC=(/I"$W/include" /I"$KIT/Include/$V/um" /I"$KIT/Include/$V/shared" /I"$KIT/Include/$V/ucrt" /I"$KIT/Include/$V/winrt")
G=build/guest; R=build/root/Windows/System32
"$B/lib.exe" /nologo /machine:arm /def:guest/ntdll.def /out:$G/vntdll.lib >/dev/null
"$B/lib.exe" /nologo /machine:arm /def:guest/combase.def /out:$G/vcombase.lib >/dev/null
"$B/lib.exe" /nologo /machine:arm /def:guest/gdi32.def /out:$G/vgdi32.lib >/dev/null
python guest/vindurt/make-def.py
for x in combase sechost; do "$B/lib.exe" /nologo /machine:arm /def:$G/all-$x.def /out:$G/all-$x.lib >/dev/null; done
"$B/armasm.exe" -nologo guest/vindu.asm -o $G/vindu.obj
CL=("$B/cl.exe" /nologo /c /O2 /GS- /W3 /wd4100 /wd4047 /wd4024 /wd4273 /Zl /D_CRT_SECURE_NO_WARNINGS /D_ARM_WINAPI_PARTITION_DESKTOP_SDK_AVAILABLE=1 /DUNICODE /D_UNICODE ${TALK:+/DTALKS} "${INC[@]}")
"${CL[@]}" guest/vlog.c /Fo$G/vlog.obj | grep -v "^vlog" || true
for d in ${@:-$(ls guest | grep -v '\.')}; do
    python tools/make-def.py build/original/$d.dll guest/$d/*.c* -o $G/$d
    objs=(); rm -f $G/$d.dll
    [ ! -f guest/$d/forward ] || { "$B/lib.exe" /nologo /machine:arm /def:$G/$d-other.def /out:$G/$d-other.lib >/dev/null; objs+=($G/$d-other.lib); }
    for f in guest/$d/*.c* $G/$d-stubs.c; do
        o=$G/$d-$(basename "${f%.*}").obj
        rm -f "$o"
        ("${CL[@]}" $([[ $f == *.cpp ]] && echo /GR- /std:c++17 /Zc:threadSafeInit-) /wd4996 "$f" /Fo"$o" | grep -vE "^[A-Za-z0-9_-]+\.(c|cpp)" || true) &
        objs+=("$o")
        while [ "$(jobs -rp | wc -l)" -ge 4 ]; do sleep 0.1; done
    done
    wait
    "$B/link.exe" /nologo /dll /machine:arm /subsystem:windows /entry:DllMain /nodefaultlib /def:$G/$d.def /out:$G/$d.dll /map:$G/$d.map "${objs[@]}" $G/vindu.obj $G/vlog.obj \
        $G/vntdll.lib $G/vgdi32.lib $G/vcombase.lib $G/all-combase.lib $G/all-sechost.lib /libpath:"$KIT/Lib/10.0.15063.0/um/arm" onecore.lib mfplat.lib uuid.lib | grep -vE "^ +|Creating|^$" || true
    [ -f $G/$d.dll ] || { echo "$d.dll: NOT BUILT"; exit 1; }
    n=$(ls $R | grep -i "^$d.dll$" || echo $d.dll)
    cp $G/$d.dll "$R/$n"
done
