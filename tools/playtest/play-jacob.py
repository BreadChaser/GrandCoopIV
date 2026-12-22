#!/usr/bin/env python3
"""Plays Little Jacob's mission (Crime-and-Punishment save) to its end with both players, at real speed.

Run `rig.sh again SAVE` first. Reacts to the two plugin logs, not to pictures; takes a `rig.sh look` at
every stage (captures/look-jacob-*.jpg) and prints how it ended and what the Partner's hits did.
"""
import os
import re
import subprocess
import sys
import time
from pathlib import Path

HERE = Path(__file__).resolve().parent
RAW = Path(os.environ.get("GCIV_RIG", "/tmp/gciv-rig")) / "raw"
SQUAD_ROW, WARP_ROW = 8, 1   # co-op menu: "Squad & Mission Tools", then "Warp To Mission Objective"
HOST, PARTNER = "MissionHost", "MissionPartner"


def rig(*args):
    return subprocess.run(["bash", str(HERE / "rig.sh"), *map(str, args)], capture_output=True, text=True).stdout


def hold(role, key, secs=0.6):
    rig("hold", role, secs, key)


def say(text):
    print(time.strftime("%H:%M:%S"), text, flush=True)


def look(label):
    rig("look", f"jacob-{label}")


class Log:
    def __init__(self, name):
        self.path = RAW / f"{name}-plugin.log"
        self.pos = 0

    def new(self):
        data = self.path.read_bytes()
        text, self.pos = data[self.pos:].decode("utf-8", "replace"), len(data)
        return text

    def wait(self, pattern, secs, meanwhile=None):
        seen, end = "", time.time() + secs
        while time.time() < end:
            seen += self.new()
            if m := re.search(pattern, seen):
                return m
            if meanwhile:
                meanwhile()
            time.sleep(0.4)
        return None


def need(ok, what):
    if not ok:
        look("stopped")
        say(f"STOPPED: {what}")
        sys.exit(1)


def warp_to_objective():
    hold(HOST, "F7", 0.3)
    time.sleep(0.4)
    for key in ["Down"] * SQUAD_ROW + ["Return"] + ["Down"] * WARP_ROW + ["Return"]:
        rig("key", HOST, "key", key)


def drive(host, done, secs):
    """AI drive to the objective blip until the log shows `done`; back off and retry when stuck."""
    end = time.time() + secs
    hold(HOST, "ctrl+F6")
    while time.time() < end:
        m = host.wait(done + r"|autodrive (stuck|arrived|ended|could not)", 5)
        if not m:
            continue
        if not m.group(m.lastindex or 0).startswith(("stuck", "arrived", "ended", "could")):
            return True
        if m.group(1) == "arrived":   # the AI stops a few metres short of the marker
            warp_to_objective()
            if host.wait(done, 7):
                return True
        else:
            hold(HOST, "s", 2.0)
        hold(HOST, "ctrl+F6")
    return False


def begin(host):
    time.sleep(6)
    hold(HOST, "ctrl+F12")
    need(host.wait(r"Host cutscene started", 25), "the opening cutscene did not start")
    look("cutscene")
    need(host.wait(r"Host cutscene ended", 90), "the opening cutscene did not end")
    need(host.wait(r"LJ1_BB'", 30), "no objective after the cutscene")
    hold(HOST, "ctrl+F11")
    time.sleep(8)


def deliver_jacob(host):
    say("driving Jacob")
    need(drive(host, "LJ1_FA", 300), "never reached the drop-off")
    say("drop-off scene")
    host.wait(r"host view ended", 25)
    look("dropoff")
    hold(PARTNER, "F11")
    need(drive(host, "broadcasting host scripted view", 120), "the car never reached the alley marker")
    say("alley, Jacob calls")
    need(host.wait(r"host view ended", 60, lambda: rig("answer", HOST)), "the alley scene did not end")
    look("alley")


def main():
    host, partner = Log("host"), Log("partner")
    host.new(), partner.new()
    stage = sys.argv[1] if len(sys.argv) > 1 else "start"   # start | drive | fight
    if stage == "start":
        begin(host)
    if stage != "fight":
        deliver_jacob(host)

    hold(PARTNER, "F11")
    time.sleep(2)
    for role in (HOST, PARTNER):
        rig("key", role, "key", "f")
    time.sleep(3)
    for role in (HOST, PARTNER):
        hold(role, "ctrl+F5")
    say("fight")
    ended, start, turn = None, time.time(), 0
    partner.new()
    while not ended and time.time() - start < 240:
        turn += 1
        for role in (HOST, PARTNER):   # top up health and ammo: the rig cannot dodge like a player
            hold(role, "ctrl+F5", 0.3)
        hold(PARTNER, "ctrl+F4")
        hold(HOST, "ctrl+F4")
        ended = host.wait(r"MissionEnd: now host hp=(\d+) dead=(\d)|LJ1_HA'", 2.2)
        if ended and "LJ1_HA" in ended.group(0):   # all dealers dead: hands off while he phones Jacob
            say("dealers dead, closing call")
            for n in range(6):
                look(f"call{n}")
                ended = host.wait(r"MissionEnd: now host hp=(\d+) dead=(\d)", 6)
                if ended:
                    break
            for n in range(4):
                look(f"result{n}")
                time.sleep(1)
            break
        if turn % 6 == 1:
            look(f"fight{turn}")
        if "aimshot no target" in partner.new()[-400:]:
            hold(HOST, "ctrl+F12")   # onto the next marked dealer
            time.sleep(2.5)
            hold(PARTNER, "F11")
            time.sleep(1.5)
    time.sleep(3)
    look("end")
    say(f"mission ended: {ended.group(0)}" if ended else "no end after 4 minutes")
    text = host.path.read_text(errors="replace")
    print(*re.findall(r"\[[\d:.]+\] (?:MissionEnd|Playtest: mission|Combat: partner|WarpToMissionObjective).*", text)[-30:], sep="\n")


if __name__ == "__main__":
    main()
