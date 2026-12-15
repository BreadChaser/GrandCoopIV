# Remote story protagonist on Complete Edition 1.2.0.59

The Partner can opt in with `RemoteProtagonist=true` under `[GrandCoopIV]` in
`plugins/GrandCoopIV.ini` before launching. The default is **off**. The Host
needs no setting. The option only changes how the Partner renders the Host.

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
controlled on-foot Partner. Slot 0 must be local, and slots 1–31 empty on creation.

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
  provide a separate input context like IV:MP. Other gameplay states
  may still use local input, so the option remains off by default.

### Lifetime and clothing

The advisor recommended parking because `DELETE_PLAYER` (0x627A3586) could
delete the local player. Hide, freeze and disable collision on our verified
ped, then reuse it. A process-local environment record carries the identity
through payload reload. A restart clears the reservation. A parked player
still takes a slot and could affect scripts, streaming, saves or input.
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
walk away and return. The Partner's own player moved with W while the Host
stood still. Jumping outside and regrouping parked and reused the same ped.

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
Review run (same day): with the Host in a car the Partner process died silently
within seconds in four of four runs (access violation at 0xB4B852, a null group
read of the kind the player constructor avoids with flags `{1,1}`); the control
run without the option survived. The real protagonist now stands in only while
the Host's state lacks `PF_IN_VEHICLE`; otherwise the ped is parked and the
episode proxy plays the drive, and the protagonist returns on foot. After that,
on foot, car ride (F8, Host drives, both exit), arena combat, the Little Jacob
cutscene and a process restart ran without a fault.
Only base GTA IV was exercised. Johnny, Luis, outfit changes, driving, cutscenes,
save/load and hot reload still need dedicated playtests.

## In-game check

1. Use a disposable save with autosave off, matching episodes, and a Partner
   wearing an MP model. Enable the option on the Partner and meet on foot.
   Look in `plugins/GrandCoopIV.log` for `RemoteProtagonist: experimental slot enabled`,
   `player table candidates=… verified=1`, `requesting slot=1`, then
   `created slot=1 ped=… local=… episode=… model=0x6F0783F5`. Verify distinct
   handles and unchanged Partner controls, character and camera.
2. Change clothes on the Host. Expect `RemoteProtagonist: wardrobe applied`
   and matching textures. Check driving, entering a cutscene, and returning to
   gameplay. Repeat in the two episodes with a fresh game process for each.
3. Leave the 220 m range or disconnect. Expect `parked slot=1` and then
   `reused slot=1` when returning. Check role changes and payload reload too.
4. `RemoteProtagonist: fallback (...)` records a rejected experiment.
   A missing match or slot rejection means real rendering remains unconfirmed.
   If input, camera or local identity changes, quit without saving. Disable
   the setting and restart to return to the old path and clear any parked slot.
