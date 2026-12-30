#!/usr/bin/env bash
# Where a value (an error, most often) first comes up in a register while the app of tools/app.sh runs:
#   tools/birth.sh <hex value> <dll>...   the first blocks of code that are entered with it in r0-r7
cd "$(dirname "$0")/.."
V=$1; shift
python tools/birth.py "$@" | tr -d '\r' > build/marks.txt
bash tools/app.sh --snaps --dump "${DUMP:-14}" --marks ${AFTER:+--at-after "$AFTER"} --at-value "$V" ${OPTS:-} > /dev/null
tr -d '\0' < build/run.log | grep -E "^\[[0-9a-f]+\] at " | head -"${N:-12}" | cut -c1-140
