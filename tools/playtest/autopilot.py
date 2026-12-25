#!/usr/bin/env python3
"""Fast 2-client GTA IV playtest autopilot (deterministic state machine + optional vision model).

Uses tools/playtest/rig.sh to drive MissionHost and MissionPartner at real-time speed
and summarizes multiplayer sync/animation/combat audit telemetry from the rig logs.

Examples:
  # Run fast 2-client multiplayer smoke suite (connect, walk, car/F8, seat swap, combat arena):
  python3 tools/playtest/autopilot.py --mode smoke

  # Play a story mission using fast local vision decisions on llmaster (or any OpenAI-compatible API):
  python3 tools/playtest/autopilot.py --mode mission --steps 30 \
    --api-base http://llmaster:8081/v1 \
    --model Qwen4-35B-A3B-abliterated-UD-Q8_K_XL-Strata
"""
import argparse
import base64
import io
import json
import os
import re
import subprocess
import sys
import time
import urllib.error
import urllib.request
from pathlib import Path
from typing import Dict, List, Optional, Tuple

try:
    from PIL import Image
except ImportError:
    Image = None

RIG_DIR = Path(os.environ.get("GCIV_RIG", "/home/tony/.cache/agent-scratch/grand-coop-iv/rig"))
RIG_SH = Path(__file__).resolve().parent / "rig.sh"

VISION_SYSTEM_PROMPT = """You are a fast, concise gameplay controller for a 2-player GTA IV co-op playtest rig.
You are shown the MissionHost screen (960x600) and recent log lines.
Respond with ONLY a single JSON object choosing the best next action to advance the current story mission:
- {"action":"answer_phone","reason":"..."}  (incoming phone call with Answer/Ignore prompt at bottom right)
- {"action":"press","role":"MissionHost","key":"Return","reason":"..."}  (dismiss prompt, skip cutscene, or confirm menu)
- {"action":"jump_blip","reason":"..."}  (start next contact mission or jump to objective marker)
- {"action":"autodrive","reason":"..."}  (drive to yellow/blue objective blip on roads)
- {"action":"aimshot_both","reason":"..."}  (enemies visible or combat objective; fires head-bone bursts on Host + Partner)
- {"action":"partner_follow","reason":"..."}  (teleport Partner to Host on foot)
- {"action":"partner_ride","reason":"..."}  (Partner hops into Host's car)
- {"action":"walk","role":"MissionHost","key":"w","secs":2.0,"reason":"..."}  (move slightly on foot)
- {"action":"enter_car","role":"MissionHost","reason":"..."}  (press F to enter/exit car)
- {"action":"wait","secs":4,"reason":"..."}  (cutscene playing, autodrive making progress, or loading)
- {"action":"done","reason":"..."}  (mission passed screen shown, or unrecoverable mission failed)
Output valid JSON only, no markdown fences."""


def rig(*args: str, timeout: int = 30) -> str:
    cmd = ["bash", str(RIG_SH), *args]
    res = subprocess.run(cmd, capture_output=True, text=True, timeout=timeout)
    if res.returncode != 0:
        raise RuntimeError(f"rig.sh {' '.join(args)} failed ({res.returncode}): {res.stderr.strip() or res.stdout.strip()}")
    return res.stdout.strip()


def read_log(name: str) -> str:
    p = RIG_DIR / "raw" / name
    if not p.exists():
        return ""
    return p.read_text(encoding="utf-8", errors="replace")


def tail_lines(name: str, n: int = 20) -> List[str]:
    txt = read_log(name)
    return txt.splitlines()[-n:] if txt else []


def wait_for_connect(timeout_sec: int = 240) -> Tuple[bool, str]:
    t0 = time.time()
    while time.time() - t0 < timeout_sec:
        host = read_log("host-plugin.log")
        partner = read_log("partner-plugin.log")
        host_ok = "Welcome" in host or "Role: HOST" in host or "Handshake OK" in host
        partner_ok = "Welcome" in partner or "Role: PARTNER" in partner or "Handshake OK" in partner
        if host_ok and partner_ok:
            return True, f"connected in {time.time() - t0:.1f}s"
        if not (RIG_DIR / "run-active").exists():
            return False, "rig stopped before both clients connected"
        time.sleep(2)
    return False, f"timed out after {timeout_sec}s waiting for both clients to connect"


def encode_screenshot_jpeg(png_path: Path, max_w: int = 640) -> Tuple[str, str]:
    raw = png_path.read_bytes()
    if Image is not None:
        img = Image.open(io.BytesIO(raw)).convert("RGB")
        if img.width > max_w:
            h = int(img.height * (max_w / img.width))
            img = img.resize((max_w, h), Image.Resampling.LANCZOS)
        buf = io.BytesIO()
        img.save(buf, format="JPEG", quality=75)
        return base64.b64encode(buf.getvalue()).decode("ascii"), "image/jpeg"
    return base64.b64encode(raw).decode("ascii"), "image/png"


def take_shot(role: str, label: str, timeout: float = 5.0) -> Path:
    shot_path = Path(rig("shot", role, label))
    # gamescopectl screenshot returns asynchronously before gamescope finishes writing the PNG.
    deadline = time.time() + timeout
    last_sz = -1
    while time.time() < deadline:
        if shot_path.exists():
            sz = shot_path.stat().st_size
            if sz > 1024 and sz == last_sz:
                return shot_path
            last_sz = sz
        time.sleep(0.15)
    if not shot_path.exists():
        raise FileNotFoundError(f"screenshot not written after {timeout}s: {shot_path}")
    return shot_path


def query_vision_decision(
    png_path: Path,
    context_text: str,
    api_base: str,
    model: str,
    api_key: str,
    timeout: int = 25,
) -> Dict:
    b64, mime = encode_screenshot_jpeg(png_path)
    payload = {
        "model": model,
        "temperature": 0.1,
        "max_tokens": 180,
        "messages": [
            {"role": "system", "content": VISION_SYSTEM_PROMPT},
            {
                "role": "user",
                "content": [
                    {"type": "text", "text": context_text},
                    {"type": "image_url", "image_url": {"url": f"data:{mime};base64,{b64}"}},
                ],
            },
        ],
    }
    url = api_base.rstrip("/") + "/chat/completions"
    headers = {"Content-Type": "application/json"}
    if api_key:
        headers["Authorization"] = f"Bearer {api_key}"
    req = urllib.request.Request(url, data=json.dumps(payload).encode("utf-8"), headers=headers)
    with urllib.request.urlopen(req, timeout=timeout) as resp:
        data = json.loads(resp.read().decode("utf-8"))
    content = data["choices"][0]["message"]["content"].strip()
    # Strip optional thinking tags or markdown fences
    content = re.sub(r"<think>.*?</think>", "", content, flags=re.S).strip()
    m = re.search(r"\{.*\}", content, flags=re.S)
    if not m:
        return {"action": "wait", "secs": 3, "reason": f"unparseable model output: {content[:80]}"}
    return json.loads(m.group(0))


def execute_action(act: Dict) -> str:
    kind = str(act.get("action", "wait")).lower()
    if kind == "answer_phone":
        rig("answer", "MissionHost")
        return "answered phone on Host"
    if kind == "press":
        role = act.get("role", "MissionHost")
        key = str(act.get("key", "Return"))
        rig("key", role, "key", key)
        return f"pressed {key} on {role}"
    if kind == "jump_blip":
        rig("hold", "MissionHost", "0.6", "ctrl+F12")
        time.sleep(1.5)
        rig("hold", "MissionPartner", "0.6", "F11")
        return "Host Ctrl+F12 jump_blip + Partner F11 follow"
    if kind == "autodrive":
        rig("hold", "MissionHost", "0.6", "ctrl+F6")
        return "Host Ctrl+F6 autodrive toggled"
    if kind == "aimshot_both":
        rig("hold", "MissionPartner", "0.6", "ctrl+F4")
        time.sleep(0.5)
        rig("hold", "MissionHost", "0.6", "ctrl+F4")
        return "fired Ctrl+F4 aimshot on Partner + Host"
    if kind == "partner_follow":
        rig("hold", "MissionPartner", "0.6", "F11")
        return "Partner F11 teleport to Host"
    if kind == "partner_ride":
        rig("hold", "MissionPartner", "0.6", "F8")
        return "Partner F8 ride-along"
    if kind == "walk":
        role = act.get("role", "MissionHost")
        key = str(act.get("key", "w"))
        secs = str(min(5.0, max(0.3, float(act.get("secs", 1.5)))))
        rig("hold", role, secs, key)
        return f"held {key} for {secs}s on {role}"
    if kind == "enter_car":
        role = act.get("role", "MissionHost")
        rig("key", role, "key", "f")
        return f"pressed F on {role}"
    if kind == "done":
        return f"DONE: {act.get('reason', '')}"
    secs = min(10.0, max(1.0, float(act.get("secs", 3.0))))
    time.sleep(secs)
    return f"waited {secs:.1f}s"


def collect_audit() -> Dict:
    srv = read_log("server.log")
    host = read_log("host-plugin.log")
    partner = read_log("partner-plugin.log")

    anim_lines = [l for l in srv.splitlines() if "ANIM " in l]
    anim_snaps = [l for l in anim_lines if " snap " in l]
    remote_seat_warns = [l for l in (host + "\n" + partner).splitlines() if "RemoteSeat:" in l]
    room_share = [l for l in (host + "\n" + partner).splitlines() if "RoomShare:" in l]
    aimshots = [l for l in (host + "\n" + partner).splitlines() if "Playtest: aimshot" in l]
    dropped_hits = [l for l in host.splitlines() if "dropped" in l.lower() and "hit" in l.lower()]
    crashes = [
        l for l in (host + "\n" + partner).splitlines()
        if ("CRASH" in l or "EXCEPTION" in l or "VEH" in l)
        and "CRASH GUARD: vectored exception handler registered" not in l
    ]
    disconnects = [l for l in srv.splitlines() if "disconnected" in l.lower() or "timed out" in l.lower()]

    return {
        "anim_mismatches": len(anim_lines),
        "anim_teleports": len(anim_snaps),
        "anim_samples": anim_lines[-8:],
        "remote_seat_events": len(remote_seat_warns),
        "remote_seat_samples": remote_seat_warns[-6:],
        "room_share_events": len(room_share),
        "aimshot_lines": aimshots[-10:],
        "dropped_partner_hits": len(dropped_hits),
        "dropped_hit_samples": dropped_hits[-6:],
        "crashes": len(crashes),
        "disconnects": len(disconnects),
    }


def run_smoke(log_fn) -> int:
    log_fn("=== SMOKE PHASE 1: Wait for both clients to connect ===")
    ok, msg = wait_for_connect()
    log_fn(f"Connect: {ok} ({msg})")
    if not ok:
        return 1

    time.sleep(3)
    log_fn("=== SMOKE PHASE 2: Partner F11 follow + mutual walk sync ===")
    rig("hold", "MissionPartner", "0.6", "F11")
    time.sleep(3)
    rig("shot", "MissionHost", "smoke-01-meet")
    rig("shot", "MissionPartner", "smoke-01-meet")
    rig("hold", "MissionHost", "2.5", "w")
    rig("hold", "MissionPartner", "2.5", "w")
    time.sleep(1.5)

    log_fn("=== SMOKE PHASE 3: Host car spawn (Ctrl+F11), Partner F8 ride, drive, Seat Swap ===")
    rig("hold", "MissionHost", "0.6", "ctrl+F11")
    time.sleep(4)
    rig("hold", "MissionPartner", "0.6", "F8")
    time.sleep(4)
    rig("shot", "MissionHost", "smoke-02-ride")
    rig("shot", "MissionPartner", "smoke-02-ride")
    rig("hold", "MissionHost", "3.0", "w")
    time.sleep(1.5)
    # Seat swap on Host: F7 -> 5x Down -> Return
    rig("hold", "MissionHost", "0.6", "F7")
    time.sleep(0.6)
    for _ in range(5):
        rig("key", "MissionHost", "key", "Down")
        time.sleep(0.15)
    rig("key", "MissionHost", "key", "Return")
    time.sleep(3)  # choosing a row closes the menu by itself
    rig("shot", "MissionHost", "smoke-03-swap")
    rig("shot", "MissionPartner", "smoke-03-swap")
    # Partner drives forward 2.5s, then both exit car
    rig("hold", "MissionPartner", "2.5", "w")
    time.sleep(1)
    rig("key", "MissionHost", "key", "f")
    rig("key", "MissionPartner", "key", "f")
    time.sleep(3)

    log_fn("=== SMOKE PHASE 4: Synced combat arena (Ctrl+F7 Host, Ctrl+F4 Partner aimshot) ===")
    rig("hold", "MissionHost", "0.6", "ctrl+F7")
    time.sleep(3)
    for burst in range(3):
        rig("hold", "MissionPartner", "0.6", "ctrl+F4")
        time.sleep(2.5)
    rig("shot", "MissionHost", "smoke-04-combat")
    rig("shot", "MissionPartner", "smoke-04-combat")
    rig("hold", "MissionHost", "0.6", "ctrl+F8")
    time.sleep(1.5)

    return 0


def run_mission(args, log_fn) -> int:
    log_fn("=== MISSION MODE: Wait for both clients to connect ===")
    ok, msg = wait_for_connect()
    log_fn(f"Connect: {ok} ({msg})")
    if not ok:
        return 1

    # Kick off by jumping Host onto the contact marker & syncing Partner
    time.sleep(2)
    log_fn("Initial jump to contact blip (Ctrl+F12) + Partner F11...")
    rig("hold", "MissionHost", "0.6", "ctrl+F12")
    time.sleep(3)
    rig("hold", "MissionPartner", "0.6", "F11")
    time.sleep(2)

    for step in range(1, args.steps + 1):
        if not (RIG_DIR / "run-active").exists():
            log_fn("Rig stopped unexpectedly.")
            return 1

        shot_path = take_shot("MissionHost", f"step-{step:02d}")
        if step % 3 == 0:
            take_shot("MissionPartner", f"step-{step:02d}")

        recent_host = "\n".join(tail_lines("host-plugin.log", 8))
        recent_partner = "\n".join(tail_lines("partner-plugin.log", 6))
        ctx = (
            f"Step {step}/{args.steps}.\n"
            f"Recent Host log:\n{recent_host}\n\n"
            f"Recent Partner log:\n{recent_partner}\n"
            "Choose the single best JSON action."
        )

        if args.no_vision:
            act = {"action": "autodrive", "reason": "no-vision deterministic fallback"}
            dt = 0.0
        else:
            t0 = time.time()
            try:
                act = query_vision_decision(shot_path, ctx, args.api_base, args.model, args.api_key)
            except Exception as e:
                act = {"action": "wait", "secs": 3, "reason": f"vision error: {e}"}
            dt = time.time() - t0

        result = execute_action(act)
        log_fn(f"[step {step:02d} | {dt:.1f}s] {act.get('action')} ({act.get('reason', '')}) -> {result}")
        if str(act.get("action", "")).lower() == "done":
            break
        time.sleep(args.interval)

    return 0


def main() -> int:
    ap = argparse.ArgumentParser(description="Fast 2-client GTA IV playtest autopilot")
    ap.add_argument("--mode", choices=["smoke", "mission"], default="smoke")
    ap.add_argument("--steps", type=int, default=20, help="Max decision steps in mission mode")
    ap.add_argument("--interval", type=float, default=3.0, help="Seconds between mission steps")
    ap.add_argument("--api-base", default=os.environ.get("GCIV_VISION_API_BASE", "http://llmaster:8081/v1"))
    ap.add_argument("--model", default=os.environ.get("GCIV_VISION_MODEL", "Qwen4-35B-A3B-abliterated-UD-Q8_K_XL-Strata"))
    ap.add_argument("--api-key", default=os.environ.get("GCIV_VISION_API_KEY", ""))
    ap.add_argument("--no-vision", action="store_true", help="Skip vision model calls")
    args = ap.parse_args()

    log_path = RIG_DIR / "raw" / "autopilot.log"
    log_path.parent.mkdir(parents=True, exist_ok=True)

    def log_fn(msg: str) -> None:
        line = f"[{time.strftime('%H:%M:%S')}] {msg}"
        print(line, flush=True)
        with open(log_path, "a", encoding="utf-8") as f:
            f.write(line + "\n")

    rc = run_smoke(log_fn) if args.mode == "smoke" else run_mission(args, log_fn)
    audit = collect_audit()
    log_fn("=== AUDIT SUMMARY ===")
    log_fn(json.dumps(audit, indent=2))
    return rc


if __name__ == "__main__":
    sys.exit(main())
