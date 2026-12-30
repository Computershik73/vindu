#!/usr/bin/env bash
# tools/try.sh for many packages, a few at a time: tools/tryall.sh <list of packages, one a line> [at once]
# Says how each went and puts their pictures on one sheet, build/try/sheet.png.
cd "$(dirname "$0")/.."
export LIMIT=${LIMIT:-34} SCRIPT="${SCRIPT:-30:shot:last 30.5:end}"
bash tools/image.sh >/dev/null
MSYS_NO_PATHCONV=1 wsl.exe -e bash -c 'cp -u "$1/build/bin/vindu-run" "$1/build/system.img" "$1/build/marks.txt" "$1/tools/host.py" ~/vindu/' vindu "/mnt/c$(pwd | sed 's#^/c##')" 2>/dev/null
rm -f build/try/results.txt
tr -d '\r' < "$1" | xargs -d '\n' -P "${2:-4}" -I{} bash -c 'timeout 90 bash tools/try.sh "$1" --snaps 2>/dev/null | tail -1 >> build/try/results.txt' try {}
sort build/try/results.txt
python - <<'PY'
import os
from PIL import Image, ImageDraw
names = [l.split(":")[0] for l in sorted(open("build/try/results.txt", encoding="utf-8", errors="replace")) if ":" in l]
have = [(n, "build/try/%s-last.png" % n) for n in names if os.path.exists("build/try/%s-last.png" % n)]
W, H, C = 240, 427, 6
sheet = Image.new("RGB", (W * C + 6 * (C - 1), max(1, (len(have) + C - 1) // C) * (H + 20)), (60, 60, 60))
for i, (n, f) in enumerate(have):
    x, y = i % C * (W + 6), i // C * (H + 20)
    ImageDraw.Draw(sheet).text((x + 2, y + 4), n[:38], fill=(255, 255, 255))
    sheet.paste(Image.open(f).resize((W, H)), (x, y + 18))
sheet.save("build/try/sheet.png")
PY
