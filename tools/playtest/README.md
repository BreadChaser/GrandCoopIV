# Private two-client playtest rig

Runs a Mission Host and a Mission Partner (two headless GTA IV clients under Proton)
against a private server on loopback UDP/4500, inside a private namespace. The real
game install and the live server (UDP/4499) are never touched. Linux only.

```bash
R=tools/playtest/rig.sh
$R build                         # dev build of the current checkout (test hotkeys on)
$R prepare ~/.local/share/grand-coop-iv/playtests/checkpoints/voice-work/uncle-vlad-complete.save
$R up                            # background service; returns when both players are in (~95 s)
$R look first                    # both screens in one picture + new log lines (captures/look-first.jpg)
$R shot MissionHost look         # -> $GCIV_RIG/captures/MissionHost-look.png
$R hold MissionHost 2 w          # hold W for 2 s
$R key MissionPartner key Return
$R fire MissionPartner 5           # aim (auto-locks onto the nearest enemy) and fire 5 shots
$R key MissionHost click 5         # mouse wheel: next weapon
$R stop; $R clean
```

## Fast autopilot (`autopilot.py`)

Drives both clients at real-time speed and prints an audit summary (`ANIM` mismatches,
copy teleports, `RemoteSeat:` warnings, `RoomShare:`, aimshot results, dropped hits,
crashes/disconnects). Rig audio is muted by default (`GCIV_RIG_MUTE=1`; pass
`GCIV_RIG_MUTE=0` to hear it).

```bash
# 90-second deterministic 2-client smoke suite (connect, walk, car/F8, seat swap, combat arena):
python3 tools/playtest/autopilot.py --mode smoke

# Vision-guided story mission runner (defaults to local llmaster Qwen4-35B vision, $0 quota;
# pass --api-base / --model / --api-key for Gemini/GPT via CLIProxyAPI, or --no-vision):
python3 tools/playtest/autopilot.py --mode mission --steps 20
```

- A cutscene is skipped with Space (or left click), on either client; Return and BackSpace do nothing.
- `GCIV_RIG` (default `/home/tony/.cache/agent-scratch/grand-coop-iv/rig`) holds profiles (~1 GB), `raw/` logs and
  `captures/`. Run `clean` and delete it when finished: the disk is nearly full.
- Logs: `raw/host-plugin.log`, `raw/partner-plugin.log`, `raw/server.log`.
- Checkpoint saves: `~/.local/share/grand-coop-iv/playtests/checkpoints/`.
- The window is 960x600. Load a save from the pause menu (Esc) if the game does not
  resume it on its own.

## Keys

The game polls keys with GetAsyncKeyState, so instant taps get missed: `key ROLE key K...`
and `key ROLE click B...` hold each key or button 0.15 s for you, and hotkeys are safest as `hold ROLE 0.6 KEY`. Movement is WASD; Space sprint/handbrake, F enter car, right mouse aim.

| Key | Effect |
|---|---|
| F7 | Co-op menu (arrows + Enter). "Swap Driver / Passenger Seats" is 5 Downs from the top |
| F8 | Partner: ride along in the Host's car |
| G | Partner: enter nearest car as passenger |
| F10 | Write a compact bug report to the plugin log |
| F11 | Partner: teleport to Host |
| F12 | Unfreeze |
| Ctrl+F4 | Either client, rig build only: face the nearest ped within 40 m that is in line of sight (preferring ones in front; never the other player) and fire real bullets at its head bone: up to 3, 0.25 s apart, until its health drops. The local player (either role) must not be seated in a car; unless he holds an SMG with ammo he is given one and switches to it first (the pistol and melee weapons did 0 damage). Peds seated in cars are skipped, and a ped that takes a whole burst unhurt is set aside for 60 s. On the Partner, synced copies of Host peds (replicas) are preferred over local ambient peds, so kills go through the sync path. Logs `Playtest: aimshot ped H dist D hp N [replica] weapon=W ammo=A`, then 0.6 s after the last shot `Playtest: aimshot result ped H hp A->B dead=0/1 shots=N` (a ped that vanished counts as dead), or `Playtest: aimshot no target (...)`. Holding the chord 0.6 s fires exactly once |
| Ctrl+F5 | Either client, rig build only: give the local player an SMG (weapon 13, 240 ammo), full health and armour, 6 s of invulnerability (`plugins/playtest-safe.txt`: up to 120 s, e.g. on the Host in a long gunfight; say so in the findings), clear his wanted level, and mend the car he sits in (dents stay). On the Partner this tests that the server saves its own weapons (`@SYS:LDO:` in the plugin log, `[Weapons]` in `$GCIV_RIG/runtime/server/profiles/`) and gives them back after `stop` + `start` (no `prepare`) |
| Ctrl+F7 | Host, rig build only: testing ground. Spawns 3 armed hostile enemies (SMG/pistol, 200 hp) 15-20 m around the Host as script-created mission peds, so they stream to the Partner as replicas and fight the Host. Press again to add 3 more (max 6 alive). Logs `Playtest: arena spawned N (ids ...)` |
| Ctrl+F8 | Host, rig build only: delete all arena enemies. Logs `Playtest: arena cleared` |
| Ctrl+F11 | Host, rig build only: spawn a car and drive it (`plugins/playtest-car.txt`: another model, e.g. `pcj` for a motorbike) |
| Ctrl+F3 | Host, rig build only: open GTA's save menu. `rig.sh save NAME` does the whole save and keeps it as `checkpoints/rig/NAME.save` for `prepare`. Save in free roam right after a mission passes |
| Ctrl+F6 | Host, rig build only: the game's AI drives to the current objective blip on real roads. If the Host is not in a car he is first tasked into the nearest free car as driver (15 s limit), then it starts. Press again to stop; it lets go by itself on arrival, after 6 s stuck, or when he has left the driver seat for 1.5 s (nothing counts in the first 3 s). Use this for drive legs instead of jumping |
| Ctrl+F6 in a chase | Host at the wheel (car or bike), rig build only: when the mission marks somebody in a vehicle within 400 m, the AI drives after him until he is gone or the key is pressed again. On foot he is put on the nearest free vehicle first |
| Ctrl+F6 on foot | Host, rig build only: when the mission marks a walking person within 400 m, the Host tails him along his own path, 14 m or more behind, until he is gone or the key is pressed again; when he falls more than 32 m behind he is put back on that path |
| Phone | An incoming mission call (Answer/Ignore) must be answered on the Host or the mission waits: `rig.sh answer MissionHost` clicks Answer (keys do not work). A "Try again?" text means the mission already failed |
| Ctrl+F1 | Either client, rig build only: teleport to the `x y z` in `$GCIV_RIG/runtime/upper/ROLE/plugins/playtest-goto.txt`, without binding a room (like a mission script). Logs `Playtest: room at ... interior here/bound key` for 10 s; so does F11 |
| Ctrl+F2 | Host, rig build only: start the story mission script named on the first line of `$GCIV_RIG/runtime/upper/MissionHost/plugins/playtest-script.txt` (e.g. `brucie1`). Logs `Playtest: started script NAME (thread T, stack S)`. It skips the contact trigger and its intro cutscene, so a mission that waits for setup done by its trigger or phone call may show no objective (brucie1 did) |
| Ctrl+F12 | Host, rig build only: jump onto the exact centre of the next contact marker or objective blip (repeat to cycle). On a contact he lands facing the nearest road, and the mission starts by itself within a few seconds. The Host lands standing with control on, and any Ctrl chord (also with no blip to jump to) stands him up again afterwards. Only the Host moves: press F11 on the Partner afterwards (`AutoFollowHost` only follows after a cutscene, not after a jump). Jumping skips the drive, so the mission may not count it; prefer driving the last stretch |

## A whole mission, unattended

`rig.sh again ~/.local/share/grand-coop-iv/playtests/checkpoints/ef5bcea7/Crime-and-Punishment.save` and then
`python3 tools/playtest/play-jacob.py` plays Little Jacob's first mission to its end with both players in about
7 minutes (stages: `start`, `drive`, `fight`). `watch-subtitles.sh KEY` compares the dialogue on both screens.

## Short checks

- `start-mission.sh`: from a checkpoint beside a contact, start the mission and skip its opening scene on both clients (40 s).
- `stress-reload.sh N`: hot-reload both clients N times, stop at the first crash (10 s each). Run it on a contact marker after
  `start-mission.sh` too: that is where a reload once let the Partner start the mission himself and crash.
- `test-enemy-fire.sh X Y Z`: three enemies attack both players on an open street (1338 -835 8.5); who is shot at, who is hurt.
- `try-missions.sh SAVE NAME...`: start story missions by their script and compare both screens after the opening scene.
- `only-on-one.py [METRES]`: people and cars near the Host that only one of the two games has.
- `measure-wheels.py DRIVER`: steering, wheel spin and brake lamps of the driven car and its copy.
- `clear-room.sh SECONDS MODELS`: indoors, go up to every enemy of these models and shoot, both players.
- `fight.sh SECONDS`: both players shoot at whoever fights them, the Host is kept alive; kills and hits of both. After a hot reload the magazine is empty and test shots do nothing: fire once by hand first.
- `test-car-warp.sh X Y Z`: the menu car warp onto a spot (Host in a car); reports whether the car ends on its wheels.
- `repeat-start.sh SAVE N`: load a checkpoint and start its mission N times, count crashes (2.5 min each). For crashes that only happen sometimes.
- `next-mission.sh`: after a passed mission, answer every call that rings and jump to the next contact.
- `play-brucie2.sh`: "Easy as Can Be" from `rig/brucie1-passed.save` to the pass (2.5 min; both drives are skipped by jumps).
- `play-biker.sh`: "No Love Lost" from `rig/faustin3-passed.save` up to the motorbike chase, both on one bike.
- `test-bike-lean.sh`: both on a motorbike in a turn: distance while leaning, and a picture of the lean.
- `test-warp-passenger.sh N [keep]`: the Host warps his vehicle across town, does the Partner still sit in it? In a mission.
- `test-room-view.sh LABEL`: Host indoors, does the Partner get the right picture for a script camera there?

## Measuring sync

Rig builds log how far each copy is from the real player (`Motion:`) and from the real car
(`CarMotion:`, player-driven cars only; `MyCar:` on the driver's side). With the rig running:

- `measure-foot.sh TAG`: Host starts, turns and stops; prints the Partner's start/stop lag and distance.
- `measure-actions.sh ROLE`: walk, aim-walk, crouch, jump, shoot; distance per action.
- `measure-car.sh ROLE`: ROLE must be driving. Launch, turn, brake, reverse, handbrake; distance,
  height error and time off the wheels. Use a street: the beach at 1150 -790 ends in the sea.

Good values (2026-12-21): on foot within 0.55 m and 0.1 s late, cars within about 1 m and 0.25 m of height.

## Starting a story mission from a contact blip

Example: Little Jacob (radar sprite 26, Hove Beach, 1332 115 31). The mission starts when the Host
stands on the **exact centre of the yellow chevron marker** (about 1-2 m wide; standing near it for
minutes does nothing). Ctrl+F12 lands on that centre, so on a fresh checkpoint the script loads
(`JACOB1`) and cutscene `lilj1_a` starts about 3-5 s later. While the Host is crouched, frozen or in a
car nothing starts. If a Roman phone call (Answer/Ignore) appears first, answer it with
`rig.sh answer MissionHost` (keys do not work), then press Ctrl+F12 again. An unanswered call leaves
the Host standing in the marker for ever. The Partner does not need to be near.
