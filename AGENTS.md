# AGENTS.md — Grand Coop IV

Two-player co-op mod for GTA IV / EFLC (CE 1.2.0.59): a permanent ASI loader plus a
hot-reloadable client payload DLL, talking UDP to a small authoritative relay server.

## Module map

- `src/shared/` — wire & platform-neutral code (no game headers):
  - `protocol.hpp` — packet structs (`PacketHeader`, `PlayerStatePayload`, ...). **Wire
    format is frozen; never break compatibility.**
  - `reload_policy.hpp` — v1 hot-reload markers, five-second resume eligibility, queued event policy and mission interiors (`test_reload.cpp`).
  - `loader_update.hpp` — file IDs, loader PE/version checks and chunk assembly (host test `test_loader_update.cpp`, also run against both compiled binaries).
  - `manifest_attempts.hpp` — loader retry timing and local UDP send diagnostics.
  - `reconnect_policy.hpp` — when the client tries again by itself after the connection broke off (`test_reconnect.cpp`).
  - `loader_api.hpp` — `LoaderHostApi` C ABI bridge + payload entry-point typedefs.
  - `deferred_gameplay_packets.hpp` — reliable gameplay events held while the game is loading or recovering.
  - `scripted_camera_policy.hpp` — scripted-camera pose bounds and partner viewing limits (an indoor view is shown only to a Partner inside that building).
  - `first_person_policy.hpp` — built-in first-person camera suspend/resume rules, FOV scaling and head-bone pose calculation (`test_first_person_policy.cpp`).
  - `mission_ped_outfit.hpp` — accumulates mission NPC clothing samples from PedBatch and reapplies them on respawn.
  - `mission_warp_policy.hpp` — F7 "Warp To Mission Objective": foot / vehicle-with-passengers / refuse (companion would be left behind), car lands on the blip itself (a road node 5 m off never triggers the drop-off locate), and a Partner driving a Wingman car keeps it beside the Host after a regroup, a regrouped Partner car takes the first free spot behind the Host (`BesideHost`), and a warped car is held still until the ground under it is known, then stood on it (`SettleStep`; `test_mission_warp.cpp`).
  - `ride_along_policy.hpp` — F8 ride-along: "truly seated" check, press outcome, pending-ride wait for the Host car replica (`test_ride_along.cpp`).
  - `cutscene_policy.hpp` — HUD/hotkey cutscene gate (`test_hud_cutscene.cpp`), cutscene transitions, names, room selection, Partner ped prepare/restore rules and Wingman F8 feedback rules (`test_partner_freeze.cpp`).
  - `sync_policies.hpp` / `conversation_policy.hpp` / `remote_roster_policy.hpp` — pure,
    portable sync rules (snapshot interpolation, dedupe, wanted/radio/crash/conversation/
    seat/aim/roster policies). Must stay compilable by plain Linux g++.
  - `car_entry_policy.hpp` — extra PlayerState flag bits (no wire change) announcing a car entry/exit while it animates, so the copy animates in step (`test_car_entry.cpp`).
  - `anim_audit_policy.hpp` — what a remote player's copy must be doing given their flags (moving, in car, crouch, air, cover, ragdoll, dead, wheels on the road) and mismatch timing (`test_anim_audit.cpp`).
  - `remote_catchup_policy.hpp` — moves a remote copy at the player's own speed while the go-to order only animates it (AI run-up takes ~1 s), one gait order per run-up, a short slide after a stop; snap only beyond 14 m while moving (`test_remote_catchup.cpp`).
  - `room_share_policy.hpp` — `@SYS:ROOM:` room-key announcements, valid only near where they were announced; binds remote copies and repairs the own player right after a teleport beside a teammate (`test_room_share.cpp`).
  - `exe_sites.hpp` — patched code addresses per supported game build (1.2.0.59 Steam first, then 1.2.0.43); users still check the bytes, so an unknown build leaves the feature off (`test_exe_sites.cpp`).
  - `low_health_report_policy.hpp` — Host low-health telemetry reports new lows only (`test_low_health_report.cpp`).
  - `weapon_loadout_policy.hpp` — `@SYS:WPL:` Host loadout re-announce format and the Partner ledger of missing weapons (`test_weapon_loadout.cpp`).
  - `loadout_codec.hpp` — Partner weapon loadout model, `@SYS:LDO:`/`@SYS:LDS:` text codec, assembler, server-side `ConsumeClientLoadoutMsg`, and the `[Weapons]` ini section.
  - `host_text_policy.hpp` — keeps the Host's text tables loaded on the Partner when his own story scripts replace them; without them dialogue has no subtitles (`test_host_text.cpp`).
  - `persist_policy.hpp` — debounce and "safe to report" rules for saving a Partner's loadout and worn outfit on the server (`test_loadout_persist.cpp`).
  - `mission_blip_policy.hpp` — contact sprites, waypoint deduplication and mission objective fallback.
  - `mission_fade_policy.hpp` — measures continuous gameplay fades outside native scenes.
  - `remote_protagonist_policy.hpp` — Host eligibility, player slot ownership, pad routing, ordered HWRD outfits and stalled walk recovery (`test_remote_protagonist.cpp`, `test_protagonist_walk.cpp`).
  - `remote_anim_policy.hpp` — player pose, vehicle entry, climb, cover, and ragdoll rules.
  - `remote_fall_policy.hpp` — debounced/capped/rate-limited replay of the sender's ragdoll and sunk-replica detection (`test_remote_fall.cpp`).
  - `ped_combat_policy.hpp` — partner hit attribution, kill follow-up, host damage, NPC retaliation bounds, which player an enemy shoots at (`NPF_ENEMY`), and when a replica is collision-proof (seated in a car, ragdolling).
  - `gone_peds_policy.hpp` — the Host names peds that no longer exist, so no copy of them is left to shoot at (`@SYS:PGN:`, `test_gone_peds.cpp`).
  - `ped_sit_policy.hpp` — guests who sit on the Host (`NPF_SITTING`) are put on the same chair on the Partner (`test_ped_sit.cpp`).
  - `player_damage_policy.hpp` — friendly-fire relay, respawn and damage-source rules.
  - `wanted_policy.hpp` — Partner keeps no local wanted level (Host police are not synced); a new local rise is forwarded to the Host, then cleared.
  - `landmark_interior.hpp` — shared landmark locations and partner interior activation.
  - `reinforcement_policy.hpp` — outdoor enemy marker checks and mission-wide co-op spawn limits (cap 10 created and alive, none while wanted).
  - `ped_room_policy.hpp` — removes far passers-by before the 120-ped pool is full, because game scripts crash then (`test_ped_room.cpp`).
  - `ped_regroup_policy.hpp` — room recovery after character swaps and regroup, plus model request cleanup.
  - `vehicle_cleanup_policy.hpp` — keep occupied vehicles out of traffic cleanup.
  - `vehicle_playback.hpp` — interpolate signed speed, steering and bounded coasting.
  - `vehicle_authority_policy.hpp` — driver handoff, motion and engine damage reconciliation.
  - `seat_swap_policy.hpp` — targeted driver and passenger exchanges, transition order and timeout.
  - `vehicle_seat_policy.hpp` — validates NPC seat claims against current occupancy and snapshot age.
- `tests/check_package.py` — checks packaged files against the clean release manifest.
- `src/server/main.cpp` — standalone relay server (Linux + 32-bit Windows builds). `client_file.hpp` watches and serves the DLL and sibling ASI.
  `server_config.hpp` handles settings and profiles. `client_session.hpp` owns session state and sync diagnostics.
- `src/client/` — game-side code, all headers are include-once-per-TU style:
  - `loader_main.cpp` — **GrandCoopIV.asi** (permanent loader): pattern-scans GTAIV.exe,
    hooks `CGameProcess`, resolves the native table/pools, loads & hot-reloads the
    payload DLL, owns the F9 connect menu, auto-updater and crash logger.
  - `loader_updater.hpp` — payload checks and replaces the on-disk ASI on join for next launch. `client_file_io.hpp` shares bounded reads with the loader. Bump `GCIV_LoaderStamp.version` in `loader_main.cpp` for every new ASI release.
  - `payload_main.cpp` — **GrandCoopIV.Client.dll** (hot-reloadable payload): `Init` /
    `OnTick` / `Shutdown` exports; wires all subsystems below.
  - `iv_hooks.hpp` — logger (`GCIV_LOG`), pattern scanner, `IVHooks` (native dispatch,
    tick phase, engine pointers).
  - `iv_natives.hpp` — typed native wrappers (`iv::` namespace) and model hashes.
  - `crash_guard.hpp` — Windows VEH + atomic tick-thread `jmp_buf` crash guard (no `emutls`).
  - `ui_theme.hpp` — per-episode UI color tokens (`EpisodeTheme`, `GetEpisodeTheme`).
  - `world_sync.hpp` / `world_sync_ext.hpp` — world-sync orchestration (roles, world
    state, blips, telemetry) and its pose-ring/explosion/radio helpers.
  - `reload_handoff.hpp` — optional ASI-owned handoff for session sequence, remote NPC avatars and mission interiors. Older ASIs use a one-shot session handoff without game handles.
  - `reload_ride_handoff.hpp` — hot-reload ride handoff: saving/restoring the local
    ride across payload reloads via `GCIV_HOTRELOAD_RIDE`, plus role-change ride
    retention. Free functions taking references; `WorldSync` keeps thin delegates.
  - `bug_report.hpp` — F10 live bug-report diagnostics dump (client + server log,
    stats/note packets), extracted from `WorldSync::DumpBugReport`.
  - `player_state_capture.hpp` — outgoing 20 Hz local `PlayerState` snapshot builder
    and single-frame `BulletShot` broadcast, extracted from `WorldSync`.
  - `vehicle_sync_helper.hpp` — `VehicleSyncHelper`: Host vehicle scanning/batching,
    open-door & window polling, Partner synced-vehicle spawning/interpolation,
    damage/tyre/door/fire apply and Partner-driven upstream sync. Wired into
    `WorldSync` through small hooks (zero circular include).
  - `vehicle_playback.hpp` — drive remote replicas after seat and authority checks; lowers a replica that hovers off its wheels (its per-frame speed writes cancel gravity).
  - `vehicle_dents_sync.hpp` — the Host measures the dents of his vehicles, the Partner's copies get the same (`@SYS:VDT:`, `src/shared/vehicle_dents_policy.hpp`, `test_vehicle_dents.cpp`).
  - `vehicle_controls.hpp` — steering angle, pedals and handbrake of a vehicle, read from the game and held on its copy, which the game treats like the car of an online player (`src/shared/vehicle_controls_policy.hpp`, `test_vehicle_controls.cpp`).
  - `vehicle_extras_sync.hpp` — optional parts and paint scheme of the Host's vehicles (`@SYS:VXT:`, `src/shared/vehicle_extras_policy.hpp`, `test_vehicle_extras.cpp`).
  - `vehicle_damage_sync.hpp` — apply driver body and engine health, tyres, doors and fire to replicas.
  - `vehicle_sync_state.hpp` — tracked vehicle snapshots and occupied-car handoffs
    during role changes and payload reloads.
  - `ped_sync_helper.hpp` — `PedSyncHelper` + `SyncedPedEntry`: Host ped scanning /
    batch packing and Partner synced-ped spawning, outfits, interpolation, damage relay and
    cleanup. Wired into `WorldSync` through small hooks (zero circular include).
  - `weapon_sync_helper.hpp` — `WeaponSyncHelper`, `SnapshotPedWeapons`,
    `RestorePedWeapons`: Host -> Partner 8-slot weapon acquisition/ammo sync over
    `@SYS:WPN:` and full-loadout preservation across model swaps/cutscenes.
  - `ce_player_memory.hpp` — common CE signature, call target and memory checks.
  - `ce_remote_pad.hpp` — permanent ASI player input routing and optional payload binding export.
  - `ce_player_factory.hpp` — CE player factory signatures, pool and mode checks, construction, group setup and placement.
  - `remote_protagonist.hpp` — CE player-slot creation, validation, parking and reload recovery. See `docs/archive/niko-remote-model.md`.
  - `anim_audit.hpp` — compares each remote copy with what the real player does and reports `ANIM` events (server log) and `AnimAudit:` lines (plugin log); `RemoteSeat:` lines say why a copy could not take its car seat.
  - `room_share.hpp` — sends the local room key and binds copies / own player to interior rooms (`RoomShare:` log lines).
  - `remote_player_sync.hpp` — remote player spawning, pose interpolation,
    smooth car enter/exit, jump/climb animations, collision relax & floating nametags.
  - `avatar_model_hold.hpp` — the Host keeps the Partner's character model (47 MB of textures) loaded: in a busy street it cannot be loaded again.
  - `weapon_anim_sync.hpp` — outgoing reload detection and incoming weapon animation playback.
  - `player_damage_sync.hpp` / `player_damage_filter.hpp` — measured friendly-fire hits
    and native damage filtering for avatar and vehicle playback.
  - `world_env_helpers.hpp` — shared math helpers, mission blip diffing, smooth fade
    regroup controller, and clean-world ambient pruning.
  - `combat_coop_helper.hpp` — `CombatCoopHelper`: Host +0.8x mission enemy
    reinforcement scaling and Partner death-guard auto-revive, wired into
    `WorldSync` through small hooks (zero circular include).
  - `world_telemetry.hpp` — `WorldTelemetry` snapshot builders for `SendSyncTelemetry`
    and `SendDeepTelemetry` (`GCIV_DEV_TELEMETRY=1`), templated over the world-sync
    containers so there is no circular include.
  - `cutscene_sync.hpp` — `CutsceneSyncController`: Host cutscene detection, preload and
    start relay, and the Partner playback state machine. Wired into `WorldSync` through small
    callbacks (vehicle-net-id allocator, fade-regroup starter, notifier, Host probe) so it
    has no circular header dependency.
  - `scene_room.hpp` — puts the Partner's scene camera into the room of the Host's when the game did not find it (`@SYS:VRM:`, `src/shared/scene_room_policy.hpp`, `test_scene_room.cpp`).
  - `scripted_camera_sync.hpp` — relays the host's active mission camera and owns the partner's temporary view.
  - `first_person_camera.hpp` — optional built-in first-person head camera (`F3` / `F7`, `FirstPerson` INI) using scripting natives only, with automatic suspend/cleanup.
  - `script_env_sync.hpp` — reload-safe persistent native-table trampolines (IPLs,
    cutscene rooms, GXT/subtitles/mission titles, cash, doors, story building swaps,
    fires) + cutscene-skip lock patch.
  - `script_attack_orders.hpp` — which peds the scripts set on the player (attack orders and hate), so an enemy without a red marker can pick the Partner too.
  - `place_double_hider.hpp` — a shop's own script also runs on the Partner: hides his attendant while the copy of the Host's stands there (`place_double_policy.hpp`, `test_place_double.cpp`).
  - `partner_text.hpp` — the Host's objective and tip texts on the Partner; those that come while he still watches a scene are shown after it (`late_text_policy.hpp`, `test_late_text.cpp`).
  - `swap_footing.hpp` — stands the Partner on the new floor when a mission replaces the building around him (`swap_footing_policy.hpp`, `test_swap_footing.cpp`).
  - `script_effect_sync.hpp` — fire, smoke and sparks a mission script puts in the world (`@SYS:FX`, `src/shared/script_effect_policy.hpp`, `test_script_effect.cpp`).
  - `script_text.hpp` — safe reading of memory and text a game script points to.
  - `script_route.hpp` — the marker a script drew the GPS route to; shared as the objective whatever its icon.
  - `mission_combat_objectives.hpp` — vehicle hit credit for story chase scripts.
  - `keep_awake_key.hpp` / `src/shared/keep_awake_key_policy.hpp` — GTA IV presses F8 by itself every 96 s against the screensaver (our ride key); changes that key to F15 (`test_keep_awake_key.cpp`).
  - `mission_result_sync.hpp` — tells the Partner that the Host's mission was passed or failed (`@SYS:MRES:`).
  - `partner_phone_guard.hpp` — ends story calls from the Partner's own save as they start to ring.
  - `ped_density_hold.hpp` — no new passers-by for 20 s after a jump across town (with `PedRoomKeeper`, `ped_room_policy.hpp`).
  - `story_mission_guard.hpp` — keeps the local story launcher idle while connected as a partner, and 15 s beyond (reload, network drop; `src/shared/mission_start_guard_policy.hpp`, `test_mission_start_guard.cpp`).
  - `conversation_sync.hpp` — direct `g_ScriptedConversation` (`exeBase+0xE84A60`) Host
    capture, order-independent `CNV2` Partner reassembly, and Host-paced dialogue with
    recovery on the next cue after native playback ends early.
  - `script_native_hook.hpp` — reload-safe trampolines for native-table slots and native call sites.
  - `bowling_prop_sync.hpp` / `bowling_score_sync.hpp` — host bowling prop poses and scorecard
    results, mirrored by partners using `src/shared/bowling_policy.hpp`.
  - `script_obj_pickup_sync.hpp` — scripted mission object (pos + heading) & mission pickup
    (`CREATE_PICKUP`/`REMOVE_PICKUP`) replication owned by `ScriptEnvSync`.
  - `deep_telemetry.hpp` — compact F10 bug report & optional dev telemetry (`GCIV_DEV_TELEMETRY=1`).
  - `partner_ride.hpp` — Ride Along / Wingman, `G` passenger entry, teleport, summon, seat swap.
  - `mission_vehicle_seats.hpp` / `src/shared/mission_seat_policy.hpp` — story seat claims and partner seat changes.
  - `char_studio.hpp` — partner character profile editor & sync, plus the worn-outfit watcher that saves clothes changed outside the studio.
  - `loadout_persist.hpp` — Partner weapons saved per username on the server: reports the loadout (`@SYS:LDO:`), receives the saved one (`@SYS:LDS:`) and restores it through `WeaponSyncHelper::SetSavedLoadout`.
  - `playtest_hotkeys.hpp` / `src/shared/playtest_jump_policy.hpp` / `src/shared/playtest_aim_policy.hpp` / `src/shared/playtest_drive_policy.hpp` — rig-only hotkeys (`GCIV_PLAYTEST`): Ctrl+F4 aim shot (either role, on foot; head-bone burst of up to 3 shots at visible peds; Partner prefers synced replica peds; peds fighting now or within 30 s beat idle ones; group members and story-buddy models are never targets; result logged 0.6 s after the last shot; target choice, burst rule, key latch and arena sizing in the aim policy), Ctrl+F7/F8 Host enemy arena spawn/clear, Ctrl+F5 give an SMG, Ctrl+F6 autodrive to objective (enters the nearest car first; left-car rule in the drive policy), Ctrl+F11 car, Ctrl+F12 jump onto the exact centre of the next mission blip, Ctrl+F2 start the mission script named in `plugins/playtest-script.txt` (`playtest_script_launch.hpp` starts it inside a game script's WAIT, on the largest free script stack; name rules in `src/shared/playtest_script_policy.hpp`).
  - `hud_menu.hpp` — F7 co-op menu, F6 studio menu, top status pill, toasts, F10 bug-report panel (opens idle and never captures input; Enter starts typing, Enter sends, F10/Esc close; rules in `src/shared/bug_report_input_policy.hpp`, `test_bug_report_input.cpp`).
  - `playtest_follow.hpp` / `src/shared/playtest_follow_policy.hpp` — rig-only: tail the marked person on foot (Ctrl+F6, `test_playtest_follow.cpp`).
  - `playtest_camera.hpp` — rig-only: a script camera on the Host while `plugins/playtest-camera.txt` holds an offset (`tools/playtest/test-room-view.sh`).
  - `mission_end_trace.hpp` — dev telemetry only: logs the Host's last group/scripted-ped snapshot when the mission flag drops (why did the mission end).
  - `net_client.hpp` — UDP client (connect, reliable sends, ping).
  - `config.hpp` — `GrandCoopIV.ini` load/save.
- `tests/` — standalone `test_*.cpp` programs gate the build except the network peer. Suites include `session_policy_cases.hpp`,
  `vehicle_policy_cases.hpp` (seat, driving, and vehicle snapshots), `test_peer.cpp` with `udp_peer.hpp` (protocol test peer).
  Run `dist/tests/test_peer --reload PORT` against an empty, disposable local relay with
  `MaxPlayers=2` for the resume scenarios in `reload_peer_cases.hpp`; `--come-back PORT` (same server settings) for
  players who return after their connection broke off.

## Build & test

```bash
nice -n 19 bash ./build.sh
```

Builds Linux server, Windows server, the host tests and network peer, the ASI and the payload DLL
with `g++` / `i686-w64-mingw32-g++` (`-std=c++17 -Wall -Wextra`), runs
each standalone host test (failure stops the build), then packages
`dist/GrandCoopIV-v1_0_14.zip`. Pass `GCIV_DEV_TELEMETRY=1` for playtest deep telemetry.
Zero warnings is a hard requirement on every target.

## Hot-reload architecture

`GrandCoopIV.asi` (loader, never unloaded while the game runs) resolves engine
addresses once and passes them, plus callbacks (`logFn`, `requestHotReloadFn`,
`setTickPhaseFn`, ...), in a `LoaderHostApi` struct to `GrandCoopIV.Client.dll`.
The server can push a `ClientUpdateNotify`; the payload asks the loader to
`requestHotReloadFn`, which downloads the new DLL, calls `GCIV_Shutdown`, unmaps the
old payload and loads the new one — the ASI and its CGameProcess hook stay untouched.

## Safety invariants

- **Never spawn the `"player"` model (0x6F0783F5) as an NPC ped** — it hijacks the
  local protagonist. `ped_sync_helper.hpp` rejects/remaps it before `CreateChar`.
- **Unregister the VEH (`TickCrashGuard`) before payload unload/hot-reload** —
  `Shutdown()` does it first; `DllMain(DLL_PROCESS_DETACH)` is the safety net.
  A dangling vectored-handler pointer after unmapping = instant CTD.
- **Never write raw DLL function pointers into GTA IV's native table** — `.sco`
  scripts cache native pointers in `scrProgram->m_pNatives[]` across DLL hot-reloads.
  All native hooks must go through `ScriptEnvSync::InstallOne` (persistent `VirtualAlloc`
  trampoline whose detour pointer is atomically zeroed on unload).
- **Keep `src/shared/sync_policies.hpp` portable** — no Windows/game headers; it is
  compiled by Linux g++ for the tests and by MinGW for the game.
- **Never edit `src/shared/protocol.hpp` field sizes/order** without a matching
  server + payload + test_peer update; the wire format must stay compatible.
- `loader_main.cpp` stays under ~1,450 lines and `world_sync.hpp` under ~1,500;
  new logic goes in small modular headers.
- The guard only ever intercepts faults on the thread currently inside
  `GuardedTick(...)`; unrelated game threads must pass through untouched.
