"""Reads a running game of the rig from outside (1.2.0.59 only)."""
import math, struct, subprocess, time

POOL, PEDS = 0x12E22A4, 0x18B6F1C  # pointers to the vehicle and the ped pool
PLAYERS = 0x11A8808  # 32 player infos, the local player first


class Game:
    def __init__(self, role):
        pids = subprocess.run(["pgrep", "-f", role + ".game.GTAIV.exe"], capture_output=True, text=True).stdout.split()
        rss = lambda p: int(next(l for l in open(f"/proc/{p}/status") if l.startswith("VmRSS")).split()[1])
        self.mem = open(f"/proc/{max(pids, key=rss)}/mem", "rb", buffering=0)

    def read(self, fmt, at):
        self.mem.seek(at)
        return struct.unpack("<" + fmt, self.mem.read(struct.calcsize("<" + fmt)))

    def player(self):
        """Where the local player stands."""
        ped = self.read("I", self.read("I", PLAYERS)[0] + 0x598)[0]
        return self.read("3f", self.read("I", ped + 0x20)[0] + 0x30)

    def cars(self):
        store, flags, count, size = self.read("IIii", self.read("I", POOL)[0])
        for i, flag in enumerate(self.read(f"{count}B", flags)):
            matrix = 0 if flag & 0x80 else self.read("I", store + i * size + 0x20)[0]
            if matrix:
                yield store + i * size, self.read("3f", matrix + 0x30)

    def nearest(self, pos):
        return min(self.cars(), key=lambda c: math.dist(c[1], pos))

    def sample(self, car):
        gas, brake, _, _, steer = self.read("5f", car + 0x1078)
        wheels, count = self.read("Ii", car + 0xF80)
        pos = self.read("3f", self.read("I", car + 0x20)[0] + 0x30)
        spin, front, tyres, grip = [], [], [], []
        for k in range(count):
            w = self.read("92f", wheels + k * 0x170)
            spin.append(w[0x80 // 4]); front.append(math.degrees(w[0x14C // 4])); tyres.append(w[0x160 // 4]); grip.append(w[0x70 // 4])
        return dict(t=time.time(), gas=gas, brake=brake, steer=math.degrees(steer), front=front, spin=spin, tyres=tyres, grip=grip, pos=pos)
