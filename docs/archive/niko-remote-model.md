# Remote story protagonist on Complete Edition 1.2.0.59

The Partner can opt in with `RemoteProtagonist=true` under `[GrandCoopIV]` in
`plugins/GrandCoopIV.ini` before launching. The default is **off**. The Host
needs no setting. The CE slot behavior and rendering have **not been playtested**.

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
  match +12. This extension is a candidate instruction shape, unverified on CE.
- Legacy IV-SDK [CPed](https://github.com/Zolika1351/iv-sdk/blob/dddbd3f54b146bdb3a9852809e48e5cb169af3cd/include/CPed.h#L72-L109)
  has drawable info at +0x21C, a player-info pointer at +0x228 and 11 drawable
  and texture slots. [CPlayerInfo](https://github.com/Zolika1351/iv-sdk/blob/dddbd3f54b146bdb3a9852809e48e5cb169af3cd/include/CPlayerInfo.h#L42)
  points back at +0x58C. On CE we require unique reciprocal live pointers in
  [+0x200,+0x240) and [+0x540,+0x5C0) using the loader's generation-checked
  ped pool. No candidate function is called and no field is written.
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

Try `CREATE_PLAYER` (0x335E3951) once. Require result 1, unchanged local ID,
info and ped, a distinct player info and `GET_PLAYER_CHAR` (0x511454A9),
reciprocal pointers, local control and the correct model. The episode selects
Niko, Johnny or Luis. Recheck ownership before playback and parking. On
failure use the existing episode proxy or styled multiplayer ped. All NPC
attempts, including pool and local-position retries, reject the player hash.

The advisor recommended parking because `DELETE_PLAYER` (0x627A3586) could
delete the local player. Hide, freeze and disable collision on our verified
ped, then reuse it. A process-local environment record carries the identity
through payload reload. A restart clears the reservation. A parked player
still takes a slot and could affect scripts, streaming, saves or input.
Checks after creation cannot undo an engine crash, local takeover or a
partially created player. A tick guard cannot catch an asynchronous render
fault. No CE executable or running game was inspected for this change.

Reuse `@SYS:HWRD:` in reliable NotifyToast. The Host samples the protagonist
every 1.5 seconds and broadcasts changes, joins and a 15-second refresh.
The 44 hex digits still encode all 11 drawable/texture pairs. Optional
`:<episode>` brings the text to 56 characters. Older receivers ignore it and
new receivers accept the original form. Validate sender, role epoch, order,
episode and component limits. Apply a changed outfit after 300 ms of spawn
settling, including on reuse. Never apply protagonist clothes to the proxy.
The wire structs, server and loader ABI are unchanged.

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
