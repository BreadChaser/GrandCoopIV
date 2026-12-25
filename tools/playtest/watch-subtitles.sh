#!/usr/bin/env bash
# watch-subtitles.sh KEY [SHOTS]: wait (30 s) for the Host dialogue line KEY (e.g. LJ1_DA), then photograph both
# screens about twice a second. Writes captures/subtitles.png: the subtitle strips, Host left, Partner right.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd); export GCIV_RIG=${GCIV_RIG:-/home/tony/.cache/agent-scratch/grand-coop-iv/rig}
key=${1:?line key}; shots=${2:-26}; log="$GCIV_RIG/raw/host-plugin.log"; from=$(stat -c %s "$log")
for _ in $(seq 1 150); do tail -c "+$from" "$log" | grep -q "relaying" && tail -c "+$from" "$log" | grep -q "l0='$key'" && break; sleep 0.2; done
rm -f "$GCIV_RIG"/captures/look-sub-*.jpg
for i in $(seq -w 1 "$shots"); do bash "$here/rig.sh" look "sub-$i" > /dev/null; done
python3 - "$GCIV_RIG" <<'PY'
import glob, os, sys, time
from PIL import Image, ImageDraw
root = sys.argv[1]
files = sorted(glob.glob(f"{root}/captures/look-sub-*.jpg"))
sheet = Image.new("RGB", (1440, 66 * len(files)))
for i, f in enumerate(files):
    t = os.path.getmtime(f)
    sheet.paste(Image.open(f).crop((40, 440, 1560, 490)).resize((1440, 48)), (0, 66 * i + 16))
    ImageDraw.Draw(sheet).text((4, 66 * i + 2), time.strftime("%H:%M:%S", time.localtime(t)) + f".{int(t * 10) % 10}", fill="yellow")
sheet.save(f"{root}/captures/subtitles.png")
PY
for f in host partner; do grep "ConversationSync" "$GCIV_RIG/raw/$f-plugin.log" | tail -n 12 | sed -E "s/ConversationSync: //; s/\(.*l0=/ l0=/" | cut -c1-80; done
