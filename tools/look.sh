#!/usr/bin/env bash
# tools/go.sh, then its events from a pattern on and the stack of what ended it: tools/look.sh <pattern> [options of vindu-run]
cd "$(dirname "$0")/.."
P=$1; shift
bash tools/go.sh 400 "$@" > build/go.txt
grep -v "^    from" build/go.txt | sed -n "/$P/,\$p" | tail -"${N:-40}" | sed 's/essions.0.[a-zA-Z]*.[sS]-1-15-2-[0-9-]*/…/' | cut -c1-170
grep -A34 "hard error" build/go.txt | grep "^    from\|^\[" | head -"${S:-20}" | cut -c1-110
