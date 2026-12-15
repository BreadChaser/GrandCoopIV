# Remote story protagonist on Complete Edition 1.2.0.59

The Partner uses a stand-in by default. The experimental player slot can
respond to the Partner's movement and firing inputs even with slot 1 control
disabled. Existing explicit settings are preserved. To turn the experiment
off, set `RemoteProtagonist=false` under `[GrandCoopIV]` in the Partner's
`plugins/GrandCoopIV.ini` and restart GTA IV. The Host needs no setting.

## Evidence

- [GTA Connected's createPlayer](https://wiki.gtaconnected.com/gta.createPlayer)
  accepts a model. [spawnPlayer](https://wiki.gtaconnected.com/spawnPlayer)
  distinguishes network and client-only players. [ped.skin](https://wiki.gtaconnected.com/ped.skin)
  supports players. Those APIs do not document GTA IV's internal construction
  or prove that the stock CE scripting native can create a second player.
- [IV:MP CNetworkPlayer](https://github.com/Neproify/ivmultiplayer/blob/e9fadfc74a87f0d1d232f507b2e0bbdf22a1ab52/Client/Core/CNetworkPlayer.cpp#L170-L301)
  reuses parked players or reserves a player index, installs a fresh player info
  and context, allocates a ped, calls the player constructor and setup, then
  links both objects. Its [1.0.7.0 offsets](https://github.com/Neproify/ivmultiplayer/blob/e9fadfc74a87f0d1d232f507b2e0bbdf22a1ab52/Client/Core/COffsets.cpp#L231-L245)
  include `uiBase + 0x9C1910` for the constructor and `uiBase + 0x43A6A0` for
  setup. The [player array](https://github.com/Neproify/ivmultiplayer/blob/e9fadfc74a87f0d1d232f507b2e0bbdf22a1ab52/Client/Core/COffsets.cpp#L383-L385)
  is `uiBase + 0x11A7008`. None of those are CE addresses.
- The public CitizenFX NY code is a reference for IV, without assuming a
  particular CitizenIV fork. [HostSystemNY](https://github.com/citizenfx/fivem/blob/385332334a38ad3e912d4f445cf2b16f31ef8958/code/components/gta-net-ny/src/HostSystemNY.cpp#L284-L312)
  uses the game's network session and player launch path.
  [CPlayerInfo::GetPlayer](https://github.com/citizenfx/fivem/blob/385332334a38ad3e912d4f445cf2b16f31ef8958/code/components/gta-game-ny/src/CPlayerInfo.cpp#L6-L28)
  uses `8B 44 24 04 83 F8 1F 77 08` for a bounds-checked lookup. Grand Coop
  extends this with `8B 04 85 ? ? ? ? C3` to read a 32-entry table address at
  match +12. On the Steam CE executable below the lookup is at `0x93F780`.
- Legacy IV-SDK [CPed](https://github.com/Zolika1351/iv-sdk/blob/dddbd3f54b146bdb3a9852809e48e5cb169af3cd/include/CPed.h#L72-L109)
  has drawable info at +0x21C, a player-info pointer at +0x228 and 11 drawable
  and texture slots. [CPlayerInfo](https://github.com/Zolika1351/iv-sdk/blob/dddbd3f54b146bdb3a9852809e48e5cb169af3cd/include/CPlayerInfo.h#L42)
  points back at +0x58C. On CE the actual reciprocal offsets are +0x228 and
  +0x598. The payload also checks the index byte at info +0x4E6 and the
  loader's generation-checked ped pool.
- [IV-SDK.NET](https://github.com/ClonkAndre/IV-SDK-DotNet/blob/f5f5d63f705819525fe2f5307648661fb5613124/IVSDKDotNetWrapper/Native.h#L433-L445)
  labels the first argument of `CREATE_PLAYER` a player ID. [GTAMods](https://gtamods.com/wiki/CREATE_PLAYER)
  labels it a model hash. [IV startup](https://github.com/0x52617665/GTAIVMissionScripts/blob/master/IV/startup.txt#L558-L562)
  passes zero. This does **not** establish that passing 1 selects slot 1.
  [DELETE_PLAYER](https://gtamods.com/wiki/DELETE_PLAYER) has no target argument.
  See [native hashes](https://github.com/Zolika1351/iv-sdk/blob/dddbd3f54b146bdb3a9852809e48e5cb169af3cd/include/Scripting/NativeHashes.h).

## Implementation and limits

Use the existing loader lookup (`56 8B 35 ? ? ? ? 85 F6 75 06`) and ped pool
(`8B 3D ? ? ? ? 8B F1 8B 47`). The payload checks the file version and resolves
the additional table lazily. Only attempt creation for the current Host with
the same live episode, a streamed `player` model (0x6F0783F5), and a stable,
controlled on-foot Partner. A parked player can be reused while the Partner
is seated, subject to the same identity and group checks. Slot 0 must be local, and slots 1–31 empty on creation.

### CE factory

Inspected Steam GTAIV.exe (FileVersion 1.2.0.43, SHA-256
`f2139278a370493cc99993b6bad4e033fe161dfb3a1b65e11bb87da4f188242d`).
The addresses below are for reproducing the analysis at image base 0x400000.
The payload uses unique signatures and checks the call targets at runtime.

- `CREATE_PLAYER` (0x335E3951) dispatches through 0xBB1520 and 0xBB2C10.
  The latter ignores argument zero. At 0xBB4C9E the local-ped lookup
  returns nonzero, so the wrapper skips the factory, leaves EBX zero, then
  calls the created-by setter with a null ped. The write to ped +0xA60 at
  0x9F1268 explains the previous rig fault. Preallocating slot 1 cannot
  fix this call.
- Call the underlying factory (0x93E4C0) with flags `{1,1}`, index 1,
  the streamed `player` model index (0x9DBF40) and network registration
  disabled. The script's `{0,1}` flags would overwrite the local index.
  The factory allocates and constructs the 0x5D0-byte player info, stores it
  in the table, calls the ped factory through vtable +0x1C, and links the
  ped via 0x8D3060. The ped factory (0x5C3A90) has an alternate branch
  which ignores the requested slot. Require the normal branch and free
  capacity in all three pools before calling. The engine can replace an
  occupied slot, so recheck the table immediately before creation.
- Verify the returned pointer against `GET_PLAYER_CHAR(1)`, both reciprocal
  links and the original local identity. Disable control on slot 1 using
  `SET_PLAYER_CONTROL`. Check distinct pool addresses, identical player
  vtables, the initial flags, and opposite control states. Only then clear
  the remote ped's byte at +0x218. Keep +0x219 set. This allows the game
  to obtain a valid pad without changing the local slot or its control
  setting. Use the game's created-by setter
  (0x9F1260) and placement routine (0x93DF10) with the Host's center position.
  Check model, local control, and health before playback. On rejection,
  use the existing episode proxy or styled multiplayer ped. All NPC paths
  reject the player hash.

### Why the flags change after construction

- `{0,0}` enters group setup in the player constructor before +0x22C
  exists. The rig faulted at 0xB4B6D8 and then crashed outside the tick.
- `{1,1}` is also used at 0x4B942B for network players. It skips that
  early group setup and yields a separate player with the correct model.
  Even after disabling slot 1 and issuing an idle task, movement reads
  the pad from 0xA2AC00 at 0xA6F2ED. For these flags it returns null,
  causing the next-frame crash at 0x8EF50C through 0xA75234 and 0x8EFC7B.
- Clearing +0x219 instead skips one input task but sends the player down
  the ordinary drawable path at 0x9E2798. A 0x370-byte copy from null
  at 0x8DC576 then crashes at 0xDF98C0. Default clothing did not help.
- With +0x218 cleared after construction the pad lookup can see the
  local pad. Slot 1 control stays disabled, and script tasks drive it.
  This is the only direct ped write added by this path. It does not
  provide a separate input context like IV:MP. The input check below
  showed the Partner's input moving both characters, including after a
  reconnect. Network corrections can hide this in screenshots.

### CE player groups and cars

The remote flags skip the constructor's call at 0xA292BA. This leaves the
ped's group byte (+0xD32) at 0xFF and the player info's group index
(+0x444) at -1. Vehicle tasks at 0xD33C3A and 0xD37905 check the player
flag at +0x219 and call 0x9E8060. The lookup at 0xB4BB50 returns null for
0xFF. Both sites add eight for membership and call 0xB4B850 to count
followers. That explains ECX=8 and the fault at 0xB4B852. The earlier
0xB4B6D8 constructor fault was a separate access to ped +0x22C.

CE reserves player groups at 0xB4B8C0. After construction and placement
use the game's own setup routine (0xA2CD30). Check its index function
(0xB4BB70 reads info +0x4E6), the lookup and the group array references.
Only use the empty, allocated type-2 group for slot 1. Refuse even a
network-only member. Setup removes an existing info group, so require
the unassigned values above. CE sets the leader using 0xB4C4F0, registers
the entity reference at 0xB4B696 and skips the task branch with +0x219 set.
Validate both leaders and controls afterwards. Check the remote membership
on reuse and each playback tick, including before any seat assignment.

Keep the engine's reserved group attached while parked. The ped retains its
player flag and CE can still run tasks that require a valid group. There is
no verified teardown for the registered leader reference. Clear the player's
tasks and freeze it, leaving group removal to CE. Refuse reuse if the group
has acquired any local or network followers. Never evict them.

### Lifetime and clothing

The advisor recommended parking because `DELETE_PLAYER` (0x627A3586) could
delete the local player. Hide, freeze and disable collision on our verified
ped, then reuse it. Keep the process-local reservation published both while
visible and while parked. Shutdown cannot call game natives during a loading
screen. Even offline or with the option disabled, the next payload waits
for the load screen to clear, the screen to fade in and the episode and
player table to be readable. It checks the process, slot, pool generation
and reciprocal links before parking. If control came back, log a warning,
disable it and park the verified player. Only reuse it in the same episode.
A restart clears the reservation. A parked player still takes a slot and
could affect scripts, streaming, saves or input.
Checks after creation cannot undo an engine crash, local takeover or a
partially created player. A tick guard cannot catch an asynchronous render
fault.

Reuse `@SYS:HWRD:` in reliable NotifyToast. The Host samples the protagonist
every 1.5 seconds and broadcasts changes, joins and a 15-second refresh.
The 44 hex digits still encode all 11 drawable/texture pairs. Optional
`:<episode>` brings the text to 56 characters. Older receivers ignore it and
new receivers accept the original form. Validate sender, role epoch, order,
episode and component limits. Apply a changed outfit after 300 ms of spawn
settling, including on reuse. Never apply protagonist clothes to the proxy.
The wire structs, server and loader ABI are unchanged.

## Rig evidence

The 2026-12-15 private two-client run used the Uncle Vlad checkpoint and
enabled the feature only on MissionPartner. From welcome at 11:24:30
through regroup at 11:28:56, neither client logged a crash, guard recovery
or fallback. The Host and Partner views
showed the same jacket, jeans and shoes. The Partner saw the tagged Host
walk away and return. The Host appeared stationary during the Partner's W test. Later
position logging showed that the remote player can move between corrections. Jumping outside and regrouping parked and reused the same ped.

```text
11:24:31.774 RemoteProtagonist: player table candidates=1 verified=1
11:24:31.944 RemoteProtagonist: created slot=1 ped=6915 local=6658 episode=0 model=0x6F0783F5
11:24:32.074 RemoteProtagonist: wardrobe applied ped=6915 version=1
11:24:57.989 RemoteProtagonist: parked slot=1 ped=6915
11:25:02.078 RemoteProtagonist: reused slot=1 ped=6915 local=6658 episode=0 model=0x6F0783F5
11:25:02.384 RemoteProtagonist: wardrobe applied ped=6915 version=1
```

Screenshots and logs are outside the repo in
`~/.local/share/grand-coop-iv/playtests/niko/`. Compare
`MissionPartner-final-front.png` with `MissionHost-final-compare.png`.
The initial review reproduced the vehicle fault four times in four runs.
An interim workaround parked the protagonist during drives. With group
setup enabled, the same ped (9730) remained active for a drive, F8 ride,
driver/passenger seat swap, Partner driving and both exits. The server
reported vehicle 221 on both clients. See the `group/` logs.

The `reload/` run used a temporary rig build that skipped Partner entity
cleanup at shutdown, simulating a loading screen. A server update loaded
the normal playtest DLL. It recovered and parked ped 2563 at 12:06:49.555
and reused it at 12:06:50.050. The local handle changed from 7682 to 6915.
The Host died in the alley chase and the same remote player returned on
regroup after the hospital.

The `mission/` run reloaded at 12:22:09, recovered ped 4867 and replayed
Concrete Jungle from the contact marker. Both clients played `lilj1_a`,
drove to Willis, played Jacob's call and followed the scripted cameras.
The rig simulated the marked NPC deaths in the alley and house using a
temporary Host-only test control. The mission script ran normally. After
the car got stuck the rig jumped to the house, then spawned a replacement
car for the drive back to the café. Both clients reported vehicle 3937.
The final dialogue ended at 12:33:30. The disposable autosave title was
`Concrete Jungle` at 12:34:00. Neither plugin or Proton log showed a fault.
The autosave prompt paused the Host long enough to hit the 25-second
stale threshold. The initial run showed the proxy until exit, which led
to separating the on-foot creation gate from parked player reuse.

The `default/` run started without an ini override. With both players in
vehicle 165, the save menu paused Host updates for over 25 seconds.
The Partner parked ped 3843 at 12:36:50.655, reused it at 12:36:53.927 and
remained in seat 0. A subsequent live switch to the release payload
recovered the same ped and ride. A temporary proxy can still appear during
reconnection while the Partner model settles.

The installed game includes TLAD and TBoGT assets. The available rig saves
all belong to GTA IV and the rig loads SGTA412. Johnny and Luis have no
in-game coverage. Host tests exercise episode matching and rejection for
both expansions. The proxy remains available if the episode, CE signatures,
player links or group checks fail.

### Input and disconnect check, 2026-12-15

Two private Uncle Vlad runs used temporary playtest logging before remote
position correction. Samples recorded both local ped positions, seat and
shooting state, the Host's transmitted position and seat, and slot 1
control. The Host was idle during the Partner input tests.

- The Partner saw ped 4611 follow the Host driving vehicle 320. F8 seated
  the Partner as passenger. Exiting left Niko driving, and a second F8
  followed by a seat swap put the Partner behind the wheel.
- After Host reconnect, the Partner held W for two seconds. Niko moved
  from (913.14, -548.96) at 12:47:11.071 to (914.00, -553.15) at
  12:47:13.739. The Host stayed at (913.14, -548.96) and slot 1 reported
  control off. After a full stop and restart, six indoor samples between
  12:48:49.800 and 12:48:51.425 showed both peds firing during Partner
  aim and fire. The Host supplied no input.
- In the second run, after swapping seats in vehicle 686 and waiting for
  the Host to get out, Partner acceleration coincided with about 1 m of
  movement by on-foot Niko. During the Partner's exit Niko moved over
  1.5 m from the stationary Host's position. Slot 1 control stayed off.
- When the Host left, the Partner parked ped 4611 at 12:46:52.166. Rejoining reused it at
  12:47:01.167. Partner disconnect parked it at 12:47:16.321. Reloading
  the Partner payload recovered and parked it at 12:47:23.762 and reused
  it at 12:47:33.295. The Partner disconnected again before the full rig
  restart, which created ped 6914. No fault or guard recovery was logged.
- A fresh profile on the final build without the temporary logging used
  the stand-in (0x879495E2). Opting in created ped 3589. Host reconnect
  reused it. Switching the Partner setting off during disconnect recovered
  and parked 3589 at 12:52:40.211 and spawned the stand-in again.

These checks do not cover a pause-menu save load or live episode switch.

## In-game check

1. Use a disposable save with autosave off, matching episodes, and a Partner
   wearing an MP model. For this test only, set `RemoteProtagonist=true`
   on the Partner and restart. Meet on foot.
   Look in `plugins/GrandCoopIV.log` for `RemoteProtagonist: experimental slot enabled`,
   `player table candidates=… verified=1`, `requesting slot=1`, then
   `created slot=1 group=1 ped=… local=… episode=… model=0x6F0783F5`. Verify distinct
   handles and unchanged Partner controls, character and camera.
2. Change clothes on the Host. Expect `RemoteProtagonist: wardrobe applied`
   and matching textures. Check driving, entering a cutscene, and returning to
   gameplay. Repeat in the two episodes with a fresh game process for each.
3. Leave the 220 m range or disconnect. Expect `parked slot=1` and then
   `reused slot=1 group=1` when returning. Check role changes and payload reload too.
4. `RemoteProtagonist: fallback (...)` records a rejected player slot.
   A missing match or slot rejection means real rendering remains unconfirmed.
   If input, camera or local identity changes, quit without saving. Disable
   the setting and restart to return to the old path and clear any parked slot.
