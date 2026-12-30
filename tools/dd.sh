#!/usr/bin/env bash
# compact disassembly, several instructions a line: tools/dd.sh <dll name in the root> <export or 0xRVA> [bytes]
cd "$(dirname "$0")/.."
f=$1; [ -f "$f" ] || f=build/root/Windows/System32/$1; [ -f "$f" ] || f=$1.dll; [ -f "$f" ] || f=build/root/Windows/System32/$1.dll
python tools/armdis.py "$f" "$2" "${3:-160}" | grep -vE "movs +r0, r0 *$|nop" | sed 's/  */ /g; s/^ //; s/ $//; s/mrc p15, #0, \(r[0-9]*\), c13, c0, #2/\1=TEB/' | paste -sd';' | sed 's/;/; /g' | fold -s -w "${W:-220}"
