#!/usr/bin/env python3
"""rig.sh look: both screens side by side plus only the log lines written since the last look."""
import os
import re
import subprocess
import sys
import time
from pathlib import Path

from PIL import Image

root, here = Path(os.environ["GCIV_RIG"]), Path(__file__).resolve().parent
label = sys.argv[1] if len(sys.argv) > 1 else time.strftime("%H%M%S")
QUIET = re.compile(r"Motion:|CarMotion:|MyCar:|SYNC DIFF|\bST2? |T:(PED|VEH|BLP|STAT)|TELEMETRY|LOG \d/\d")

shots = []
for role in ("MissionHost", "MissionPartner"):
    path = root / "captures" / f"{role}-look.png"
    path.unlink(missing_ok=True)
    subprocess.run(["bash", str(here / "rig.sh"), "shot", role, "look"], check=True, stdout=subprocess.DEVNULL)
    shots.append(path)
out = root / "captures" / f"look-{label}.jpg"
sheet = Image.new("RGB", (1600, 500))
for i, path in enumerate(shots):
    for _ in range(40):
        try:
            sheet.paste(Image.open(path).convert("RGB").resize((800, 500)), (800 * i, 0))
            break
        except (OSError, SyntaxError):
            time.sleep(0.1)
sheet.save(out, quality=80)
print(f"{out}  (left Host, right Partner)")
for name in ("host-plugin", "partner-plugin", "server"):
    log, mark = root / "raw" / f"{name}.log", root / "raw" / f".{name}.seen"
    data = log.read_bytes()
    start = int(mark.read_text()) if mark.exists() else 0
    mark.write_text(str(len(data)))
    text = data[start if start <= len(data) else 0:].decode("utf-8", "replace")
    lines = [l[:220] for l in text.splitlines() if l and not QUIET.search(l)]
    print(f"--- {name} ({len(lines)} new)", *lines[-14:], sep="\n")
