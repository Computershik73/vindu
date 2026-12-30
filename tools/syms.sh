#!/usr/bin/env bash
# names of the desktop build's functions, from the symbols that are on this PC already: tools/syms.sh <dll> <pattern of cdb's x>
cd "$(dirname "$0")/.."
unset _NT_SYMBOL_PATH
D=$(find "/c/ProgramData/dbg/sym/$1" -type f -name "*.dll" | head -1)
M=$(basename "$1" .dll | tr '.' '_')
F=build/sym-$M-$(echo "$2" | tr -c 'A-Za-z0-9\n' '_').txt
[ -f "$F" ] || timeout 90 "/c/Program Files (x86)/Windows Kits/10/Debuggers/x64/cdb.exe" -z "$(cygpath -w "$D")" -y 'C:\ProgramData\dbg\sym' -c "x /n $M!$2; q" > "$F" 2>&1
grep -oE "$M!.*" "$F" | sed "s/^$M!//; s/ = .*//" | sort -u
