#!/usr/bin/env bash
# Builds the core, runs a test with a trace and shows its end, without the lines about what is absent: tools/trace.sh -t|-tt|"" <exe> [lines]
cd "$(dirname "$0")/.."
bash tools/build-core.sh 2>&1 | grep -E "error|warning: |undefined" | head -20
LIMIT=${LIMIT:-20} bash tools/run.sh $1 "$2" > build/run.log 2>&1; e=$?
tr -d '\0' < build/run.log | grep -vE "^wsl|class 107|InformationEx = c00000bb|\(absent\)$|= c0000034|Apphelp|^  value|^  key" | tail -"${3:-40}" | cut -c1-210; echo "exit $e"
