#!/usr/bin/env python3
"""measure-wheels.py DRIVER : the driver (already seated, MissionHost or MissionPartner) steers, drives, brakes and
slides for about 25 s; compares the wheels of the real car with those of its copy in the other game (1.2.0.59 only).
Needs room ahead. Angles in degrees, spin in m/s at the tyre, brake lamps as a share of the samples that differ."""
import math, os, subprocess, sys, threading, time

from ivmem import Game

SPEED_LAG = 0.12
RIG = os.path.join(os.path.dirname(os.path.abspath(__file__)), "rig.sh")

driver = sys.argv[1]
other = "MissionPartner" if driver == "MissionHost" else "MissionHost"
real, copy = Game(driver), Game(other)
def key(*args):
    subprocess.run([RIG, *args], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)


def hold(seconds, *keys):
    for k in keys: key("key", driver, "keydown", k)
    time.sleep(seconds)
    for k in reversed(keys): key("key", driver, "keyup", k)


# Only a player's own steering key moves the field at +0x1080.
steered = lambda: {c[0]: abs(real.read("f", c[0] + 0x1080)[0]) > 0.5 for c in real.cars()}
before = steered(); key("key", driver, "keydown", "a"); time.sleep(0.5); after = steered()
mine = next((c for c in real.cars() if after.get(c[0]) and not before.get(c[0])), None)
key("key", driver, "keyup", "a")
if not mine: sys.exit(driver + " is not at the wheel of a car")
theirs = copy.nearest(mine[1])
gap = math.dist(mine[1], theirs[1])
print("copy is %.2f m from the real car" % gap)
if gap > 3: sys.exit("the other game has no copy of it")
time.sleep(1)

parts = [("stand left", 1.2, "a"), ("stand right", 1.2, "d"), ("stand", 1.0), ("launch", 2.0, "w"), ("drive left", 1.5, "w", "a"),
         ("drive right", 1.5, "w", "d"), ("brake", 1.5, "s"), ("reverse left", 1.8, "s", "a"), ("launch 2", 1.8, "w"),
         ("handbrake", 1.5, "space", "a"), ("rest", 2.0), ("burnout", 2.0, "w", "s"), ("rest 2", 1.5)]
for part in parts:
    rows, stop = [], threading.Event()

    def watch():
        while not stop.is_set():
            rows.append((real.sample(mine[0]), copy.sample(theirs[0])))
            time.sleep(0.02)
    thread = threading.Thread(target=watch); thread.start()
    hold(part[1], *part[2:])
    stop.set(); thread.join()
    # The copy is shown a moment later: compare it with the real car of that moment.
    pairs = []
    for _, c in rows:
        past = [r for r, _ in rows if r["t"] <= c["t"] - SPEED_LAG]
        if past: pairs.append((past[-1], c))
    n = len(pairs)
    mean = lambda f: sum(f(r, c) for r, c in pairs) / n
    top = lambda i: max((r[i]["steer"] for r in rows), key=abs)
    print("%-12s steer real %4.0f copy %4.0f off mean %4.1f | front wheel off %4.1f | spin real %5.1f copy %5.1f off %4.1f | lamps differ %3.0f%% (real lit %3.0f%%) | gap %.2f m" % (
        part[0], top(0), top(1), mean(lambda r, c: abs(r["steer"] - c["steer"])), mean(lambda r, c: abs(r["front"][0] - c["front"][0])),
        *(sum(sum(abs(s) for s in r[i]["spin"]) / len(r[i]["spin"]) for r in rows) / len(rows) for i in (0, 1)),
        mean(lambda r, c: sum(abs(x - y) for x, y in zip(r["spin"], c["spin"])) / len(r["spin"])),
        100 * mean(lambda r, c: (r["brake"] > 0.1) != (c["brake"] > 0.1)), 100 * mean(lambda r, c: r["brake"] > 0.1),
        mean(lambda r, c: math.dist(r["pos"], c["pos"]))))
