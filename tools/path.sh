#!/usr/bin/env bash
# Or every call of functions: tools/path.sh <dll>!<export or 0xRVA>... (OPTS=--at-stacks: with their stacks)
#   tools/path.sh --all <dll>...   every call of every function of them
# Which way a function goes while the app of tools/app.sh runs: tools/path.sh <dll> <0xRVA> <bytes> [another piece...]; the log is build/run.log
cd "$(dirname "$0")/.."
python tools/path.py "$@" | tr -d '\r' > build/marks.txt
bash tools/app.sh --snaps --dump "${DUMP:-12}" --marks ${AFTER:+--at-after "$AFTER"} ${OPTS:-} > /dev/null
tr -d '\0' < build/run.log | grep -E "^\[[0-9a-f]+\] (at |[^ ]+\.dll[!+][^ ]* \([0-9a-f]+\)\()|^    from|vindurt" | cut -c1-150
