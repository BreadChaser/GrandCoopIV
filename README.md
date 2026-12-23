<h1 align="center">Grand Coop IV</h1>

<p align="center"><b>Play GTA IV Story Mode (plus TLaD &amp; TBoGT) together in co-op on Complete Edition 1.2.0.59 — no downgrade required.</b></p>

<p align="center">
  <a href="https://github.com/BreadChaser/GrandCoopIV/releases/latest"><img src="https://img.shields.io/github/v/release/BreadChaser/GrandCoopIV?include_prereleases&label=release" alt="Latest release"></a>
  <a href="https://github.com/BreadChaser/GrandCoopIV/releases"><img src="https://img.shields.io/github/downloads/BreadChaser/GrandCoopIV/total" alt="Downloads"></a>
  <a href="LICENSE"><img src="https://img.shields.io/badge/license-MIT-blue" alt="MIT License"></a>
  <img src="https://img.shields.io/badge/platform-GTA%20IV%20CE%201.2.0.59%20%7C%20FusionFix-2ea44f" alt="GTA IV CE 1.2.0.59 | FusionFix">
</p>

<p align="center">
  <a href="#install">Install</a> ·
  <a href="docs/getting-started.md">Guide</a> ·
  <a href="#controls">Controls</a> ·
  <a href="#features">Features</a> ·
  <a href="#configuration">Configuration</a> ·
  <a href="#known-issues">Known issues</a> ·
  <a href="#faq">FAQ</a> ·
  <a href="https://github.com/BreadChaser/GrandCoopIV/issues/new">Report a problem</a>
</p>

<table>
  <tr>
    <td align="center"><img src="docs/screenshots/menu-f7.png" width="260" alt="Grand Coop IV main co-op menu opened with F7"><br><sub>Co-op menu (F7)</sub></td>
    <td align="center"><img src="docs/screenshots/character-studio-f6.png" width="260" alt="Partner Character Studio opened with F6 showing custom Liberty City multiplayer presets"><br><sub>Partner Character Studio (F6)</sub></td>
    <td align="center"><img src="docs/screenshots/coop-liberty-city.png" width="260" alt="Co-op session running live in Liberty City"><br><sub>Liberty City Co-op</sub></td>
  </tr>
</table>

Grand Coop IV turns **GTA IV: The Complete Edition (`1.2.0.59`, Steam &amp;
Rockstar Launcher)** into a private story co-op session across **GTA IV**,
**The Lost and Damned (TLaD)**, and **The Ballad of Gay Tony (TBoGT)** — with
**no downgrading required** and full compatibility with
[FusionFix](https://github.com/ThirteenAG/GTAIV.EFLC.FusionFix). One player acts
as the **Mission Host** running the story save, while friends join as **Co-op
Partners** with synced vehicles, mission enemies, blips, weather, clock time,
cutscenes, and a built-in Partner Character Studio.

Every player installs the lightweight **`GrandCoopIV.asi`** loader **once** into
`GTAIV/plugins/`, and **only one person** runs the standalone
`GrandCoopIV.Server` binary alongside `client/GrandCoopIV.Client.dll` — no .NET
runtime, no ScriptHookIV, and no external DLLs required. Whenever you connect
(`F9`), `GrandCoopIV.asi` checks the server's client payload hash, caches it in
`GTAIV/plugins/GrandCoopIV_cache/`, and automatically streams and hot-loads any
newer `GrandCoopIV.Client.dll` over UDP in under a second — so friends never
have to manually update again.

> [!WARNING]
> **Private co-op with trusted friends ONLY — never connect to untrusted or public servers.**
> - **Automatic native DLL streaming:** When you connect to a server,
>   `GrandCoopIV.asi` automatically downloads and loads a native client DLL
>   (`GrandCoopIV.Client.dll`) directly into your GTA IV process. The DLL can also
>   replace the loader on disk for future launches. **ONLY connect
>   to servers run by people you completely trust.**
> - **No server permissions or auth:** Grand Coop IV has **no authentication, no
>   anti-cheat, and no permission system**. Any connected player can claim Host,
>   trigger teleports or regroups, or save and overwrite character profiles by
>   username. Only share your server IP or VPN with people you trust.

All screenshots were taken in-game.

> [!NOTE]
> This was built so you and a buddy can play through Liberty City's story
> together. It's playable, but expect some jank on heavily scripted missions —
> GTA IV's campaign wasn't designed for multiplayer, and some mission scripts
> still show rough edges. See [Known issues](#known-issues).
>
> I'm not sure how actively I'll maintain this going forward, so pull requests
> and forks are more than welcome.

## Features

**Install once, automatic updates**
- **Permanent one-time client loader (`GrandCoopIV.asi`)**: every player installs
  `GrandCoopIV.asi` once into `GTAIV/plugins/` and never has to manually update
  client files again
- **Fast cached joins &amp; sub-second UDP streaming**: on connect (`F9`),
  `GrandCoopIV.asi` checks the server's payload hash — if unchanged, it loads
  instantly from `GTAIV/plugins/GrandCoopIV_cache/`; if newer, it downloads
  `GrandCoopIV.Client.dll` over UDP in under a second and hot-loads it without
  restarting GTA IV
- **Live mid-session hot-reload**: drop a new `GrandCoopIV.Client.dll` into the
  server's `client/` folder while everyone is playing — the server detects the
  change within ~2 seconds and notifies connected players, who cleanly unload
  the old DLL, stream and hot-load the new one, and reconnect right where they
  were (**zero game restart and zero server restart**)

**Play the story together**
- **Complete Edition 1.2.0.59, no downgrade**: hooks `GTAIV.exe` directly via
  pattern scanning alongside FusionFix's `dinput8.dll`, supporting **GTA IV**
  (Niko), **The Lost and Damned** (Johnny), and **The Ballad of Gay Tony**
  (Luis)
- **One Host, up to 32 players (default 8)**: the Mission Host runs GTA IV's
  native story missions from their own save while Co-op Partners play alongside
  them in a Clean World with conflicting ambient traffic and cops suppressed
- **Live host swap**: claim or pass the Mission Host role live from the `F7`
  menu, with automatic host failover if the current Host disconnects
- **Shared world &amp; combat**: syncs vehicles (including headlights,
  high-beams, brake lights, sirens, colors, and passenger seats), mission and
  combat peds, bullets, partner-to-host damage relay, active mission blips,
  wanted level, weather, and clock time

**Cutscenes and regrouping**
- **Cutscene sync**: tracks active story cutscenes on the Mission Host and keeps
  Partners aligned with smooth fade regrouping back to the Host (or into an open
  seat in the Host's car) when the cutscene ends
- **Partner Top HUD**: live top bar showing the Host's health and armor bars,
  current mission hint, ping, and `[F8] Ride` prompt

**Your own multiplayer character (Co-op Partners)**
- **Host stays Story Protagonist, Partners customize freely**: the Mission Host
  must play as **Niko**, **Johnny**, or **Luis** so Story Mode mission triggers
  and cutscenes work properly, while Co-op Partners can build their own custom
  GTA IV Multiplayer character (`M_Y_MULTIPLAYER` / `F_Y_MULTIPLAYER`) in the
  **`F6` Partner Character Studio**
- **Full GTA IV MP customization**: toggle male or female models, dial in all 11
  component slots (*Head*, *Upper*, *Lower*, *Accs*, *Hands*, *Feet*, *Jacket*,
  *Hair*, *Suse*, *Teeth*, *Face*) with drawable and texture variations, plus 3
  prop slots (*Hat*, *Glasses*, *Ears*)
- **Quick presets &amp; randomizer**: 5 male (*Broker Street*, *Algonquin Suit*,
  *Bohan Biker*, *Alderney Merc*, *Dukes Hoodie*) and 5 female (*Star Junction*,
  *Hove Beach*, *Midtown Chic*, *Boabo Racer*, *Bohan Crew*) Liberty City
  outfits plus a one-click randomizer
- **Saved per username**: profiles save to the server under
  `profiles/<username>.ini`, reload automatically on connect, and stay saved if
  you temporarily claim Host via `F7` (which automatically switches you back to
  the Story Protagonist and restores your custom character when you return to
  Partner mode)
- **The server remembers each Partner's outfit and weapons**: clothes changed
  outside the studio and the weapons a Partner picks up or buys are saved by
  username and come back automatically on the next connect or server restart
  (the Host always keeps its own save-game weapons)

**Native menus, riding along, and recovery**
- **Native in-game UI**: `F9` Connect Menu, `F7` Co-op Menu, and `F6` Partner
  Character Studio render directly through GTA IV's native HUD with full
  keyboard and mouse support — zero third-party UI dependencies
- **One-button ride along (`F8`)**: unlocks and seats you into an open passenger
  seat in the Host's vehicle; if the car is full or the Host is on foot, the
  Host spawns a synced Wingman ride near them automatically
- **Quick travel &amp; recovery**: teleport to the Host (`F11`), summon all
  players, swap driver/passenger seats, or recover from a stuck state with
  Unfreeze (`F12`)

## Install

> [!IMPORTANT]
> **Client vs. Server install — read carefully:**
> - **Every player (Mission Host AND Co-op Partners)** installs the permanent
>   one-time `GrandCoopIV.asi` loader into `Grand Theft Auto IV/GTAIV/plugins/`
>   (alongside FusionFix's `dinput8.dll` ASI loader). Future client updates
>   stream automatically from the server — zero external DLLs or .NET runtime
>   required.
> - **Only ONE person** runs the standalone dedicated server
>   (`GrandCoopIV.Server.exe` on Windows or `GrandCoopIV.Server` on Linux) with
>   `client/GrandCoopIV.Client.dll` beside it — zero runtime dependencies,
>   default **UDP port `4498`**.

**Client requirements (every player):** GTA IV: The Complete Edition
(`1.2.0.59`, Steam or Rockstar Launcher) +
[FusionFix](https://github.com/ThirteenAG/GTAIV.EFLC.FusionFix/releases/latest)
(provides `dinput8.dll` ASI loader, or standalone
[Ultimate ASI Loader](https://github.com/ThirteenAG/Ultimate-ASI-Loader/releases/latest))
+ `GrandCoopIV.asi` (one-time loader).

**Server requirements (only one person):** `GrandCoopIV.Server.exe` (Windows) or
`GrandCoopIV.Server` (Linux) + `client/GrandCoopIV.Client.dll` — standalone
binary, no runtimes needed.

For the full walkthrough (Windows &amp; Linux/SteamOS/Proton launch options,
exact folder layout, networking / Tailscale / ZeroTier, and log
troubleshooting), see the **[Getting started guide](docs/getting-started.md)**.

### Quick setup (automatic)

Setup scripts live in [`tools/`](tools/) and either use the files bundled inside
the release zip or fetch the latest official GitHub release automatically:

- **Every player (Host &amp; Partners) — One-time client loader setup:**
  - **Windows:** Double-click `tools/setup-client.bat` (or run `.\tools\setup-client.ps1` in PowerShell).
  - **Linux / SteamOS / Proton:** Run `./tools/setup-client.sh`.
  - Auto-detects `Grand Theft Auto IV/GTAIV/`, checks for FusionFix's
    `dinput8.dll` (and offers to install FusionFix if missing), installs the
    permanent one-time `plugins/GrandCoopIV.asi` loader, creates
    `plugins/GrandCoopIV.ini` without overwriting an existing config, and runs a
    `[OK]` / `[MISSING]` file checklist.
- **Server host (only one person) — Dedicated server setup:**
  - **Windows:** Double-click `tools/setup-server.bat` (or run `.\tools\setup-server.ps1` in PowerShell).
  - **Linux:** Run `./tools/setup-server.sh`.
  - Copies `GrandCoopIV.Server(.exe)`, `client/GrandCoopIV.Client.dll`, and a
    ready-to-use friends-only `GrandCoopIV.Server.ini` into
    `./grandcoopiv-server` (without overwriting existing configs) and prints UDP
    `4498` / Tailscale / ZeroTier instructions.

### Manual install

**Upgrading from an earlier beta?** Stop the server, replace its executable,
`client/GrandCoopIV.Client.dll` and `client/GrandCoopIV.asi`, then restart it.
Keep your configuration. If you set `ClientPayloadPath`, place the ASI beside that DLL.
Players on 1.0.10 or later can join normally. The payload installs the newer
loader in a writable `plugins/` folder and prompts them to restart GTA IV once.

**Every player (Host &amp; Partners) — one-time install**

1. Make sure **FusionFix** (`dinput8.dll`) is installed in your
   `Grand Theft Auto IV/GTAIV/` folder (next to `GTAIV.exe`).
2. Download `GrandCoopIV-v1_0_14.zip` from
   [**GrandCoopIV Releases**](https://github.com/BreadChaser/GrandCoopIV/releases/latest).
3. Copy `client/GrandCoopIV.asi` into `Grand Theft Auto IV/GTAIV/plugins/` so
   you have:
   - `Grand Theft Auto IV/GTAIV/dinput8.dll`
   - `Grand Theft Auto IV/GTAIV/plugins/GrandCoopIV.asi`
4. *(Linux / SteamOS / Proton only)* Set your Steam Launch Options to:
   ```text
   WINEDLLOVERRIDES="dinput8=n,b" %command%
   ```
5. Launch GTA IV into Story Mode and press **`F9`** to enter your username and
   server IP, then click **Connect to Server**. On first connect (and whenever
   the server updates), `GrandCoopIV.asi` automatically downloads and hot-loads
   `GrandCoopIV.Client.dll` into `plugins/GrandCoopIV_cache/`.

**Server host (only one person)**

1. From `GrandCoopIV-v1_0_14.zip`, extract `server/windows/` (Windows) or
   `server/linux/` (Linux) into its own folder (for example
   `C:\grandcoopiv-server` or `~/grandcoopiv-server`), keeping the `client/`
   subfolder with both `GrandCoopIV.Client.dll` and `GrandCoopIV.asi` next to the server binary.
2. On Linux, mark the binary executable: `chmod +x GrandCoopIV.Server`.
3. Forward **UDP port `4498`** (or connect over Tailscale / ZeroTier) and run
   `GrandCoopIV.Server.exe` / `./GrandCoopIV.Server`. The console should print:
   ```text
   [GrandCoopIV] Listening on UDP 0.0.0.0:4498 (MaxPlayers=8, Name='Grand Coop IV Server')
   ```
4. To push a client update later, just replace `client/GrandCoopIV.Client.dll`
   in your server folder — connected players automatically hot-reload within ~2
   seconds with no game or server restart.

## Configuration

### Server config (`GrandCoopIV.Server.ini`)

Created automatically next to the server binary on first run (template in
[`server-template/GrandCoopIV.Server.ini`](server-template/GrandCoopIV.Server.ini)):

| Key | Default | What it does |
|---|---|---|
| `Port` | `4498` | UDP port the server listens on (can also be overridden with `--port <n>`). |
| `MaxPlayers` | `8` | Maximum simultaneous players (`1`–`32`). |
| `ServerName` | `Grand Coop IV Server` | Name shown in the in-game connect toast. |
| `HostUsername` | `""` | Always assign this username as Mission Host when they connect. Leave empty for automatic selection. |
| `PreferLocalhostHost` | `true` | Prefer a client connecting from `127.0.0.1` when choosing the initial Mission Host. |
| `AutoAssignFirstHost` | `true` | Assign the first player who joins as Mission Host, and promote the next player if the Host disconnects. |
| `AllowLiveHostSwap` | `true` | Allow connected players to claim or pass the Mission Host role live from the `F7` menu. |
| `friendly_fire` | `true` | Allow players to damage one another. Set it to `false` and restart the relay to turn it off. |
| `DebugTelemetry` | `false` | Print verbose `[TELEM:*]` sync diagnostics to the server console (or pass `--debug-telemetry`). |
| `ClientPayloadPath` | `client/GrandCoopIV.Client.dll` | Path to the hot-reloadable client payload DLL streamed to connecting players and watched for live updates (~2 s polling). |

Saved partner character profiles (outfit under `[CharProfile]`, weapons under
`[Weapons]`) are stored on the server in `profiles/<username>.ini`.

### Client config (`GTAIV/plugins/GrandCoopIV.ini`)

Created automatically next to `GrandCoopIV.asi` on first launch (and updated
whenever you edit settings in `F9` or `F7`):

| Key | Default | What it does |
|---|---|---|
| `ServerIP` | `127.0.0.1` | Server IP address or hostname to connect to. |
| `ServerPort` | `4498` | Server UDP port. |
| `Username` | `Player` | Display name and key for saving/loading your `F6` character profile. |
| `AutoConnect` | `false` | Automatically connect to `ServerIP:ServerPort` as soon as you load into Liberty City. |
| `CleanWorld` | `true` | Suppresses conflicting ambient traffic, cops, and random peds on Partners so the Host's world stays authoritative. |
| `CutsceneSync` | `true` | Syncs cutscene state from the Mission Host and regroups Partners smoothly afterward. |
| `PartnerHud` | `true` | Shows the top co-op status pill (Host HP/armor, mission hint, ping, `[F8] Ride`). |
| `AutoFollowHost` | `true` | Automatically regroups Partners near the Host when separated across long distances or transitions. |
| `FirstPerson` | `false` | Enables the built-in first-person head camera (remembers your last `F3` / `F7` toggle). |
| `DebugTelemetry` | `false` | Send client diagnostic telemetry lines to the server log. |

## Controls

| Key | Action |
|---|---|
| `F3` | Toggle built-in first-person view on or off |
| `F9` | Open or close the Connection menu (IP, port, username, auto-connect, connect/disconnect) |
| `F7` | Open or close the Grand Coop IV menu (ride along, host swap, teleports, toggles) |
| `F6` | Open or close the Partner Character Studio (Co-op Partners only) |
| `F8` | Hop into an open seat in the Host's vehicle, or request a synced Wingman ride |
| `F11` | Teleport / smooth fade regroup to the Mission Host |
| `F12` | Unfreeze player (recovery if stuck after a transition or cutscene) |
| `Arrow keys` / `Enter` / `Backspace` / `Esc` | Navigate menus, edit/toggle values, or close |
| `Mouse` | Hover and left-click rows in any Grand Coop IV menu |

## Known issues

- Heavily scripted mission set-pieces (forced animations, tight interior
  triggers, scripted car chases, or phone-call checkpoints) can occasionally
  desync or leave a Partner waiting outside — press **`F11`** to regroup to the
  Host or **`F12`** to unfreeze if needed.
- GTA IV Story Mode mission scripts only execute on the Mission Host's game;
  Partners can fight enemies, drive alongside, and trigger damage synced back to
  the Host, while the Host steps into yellow mission markers and answers
  story phone calls.
- Some scripted mission vehicles (single-seat bikes, locked story cars, or
  turret/chase vehicles) do not accept extra passengers; press **`F8`** to spawn
  a synced Wingman ride instead.
- All players should load the same episode (**GTA IV**, **TLaD**, or **TBoGT**)
  so episode-specific vehicles, weapons, and models match cleanly.
- Switching the Mission Host mid-mission resets active mission progress to the
  new Host's save; swap hosts in free-roam between missions for the cleanest
  handoff.
- Subway trains, small car dents, where a body comes to rest and how far a bike
  leans can differ between the two screens.
- High-latency connections (>200 ms) can show slight vehicle interpolation jitter
  during fast bumper-to-bumper collisions.
- Only **GTA IV: The Complete Edition (`1.2.0.59`)** is supported; downgraded
  `1.0.7.0` / `1.0.8.0` executables use different memory patterns and are not
  targeted.

Found something else? [Open an issue](https://github.com/BreadChaser/GrandCoopIV/issues/new)
with your `GrandCoopIV.Server` console output and `GTAIV/plugins/GrandCoopIV.log`
if you can.

## FAQ

**Do all players need to install Grand Coop IV, or only the server?**
**Every player (Host and Partners)** installs the permanent `GrandCoopIV.asi`
loader **once** in `Grand Theft Auto IV/GTAIV/plugins/` (plus FusionFix's
`dinput8.dll`). Only **one person** runs `GrandCoopIV.Server.exe` /
`GrandCoopIV.Server` along with `client/GrandCoopIV.Client.dll`.

**Do my friends have to re-download anything when a new update comes out?**
No. `GrandCoopIV.asi` is a permanent one-time loader. When the server owner
updates `client/GrandCoopIV.Client.dll`, players automatically receive the new
payload over UDP in under a second on join (`F9`) — or live mid-session within
~2 seconds if the file is replaced while playing — with **zero GTA IV restart
and zero server restart**. Loader upgrades take effect on the next GTA IV launch. Cached payloads live in
`GTAIV/plugins/GrandCoopIV_cache/`.

**Why does Grand Coop IV warn about trusted friends only?**
Because the server automatically streams and loads native
`GrandCoopIV.Client.dll` code directly into GTA IV (and because there is no
authentication or permission system). **Never connect to a server run by someone
you don't completely trust**, and never expose your server to the public.

**Do I need to downgrade GTA IV to 1.0.7.0 or 1.0.8.0?**
No. Grand Coop IV is built specifically for **GTA IV: The Complete Edition
(`1.2.0.59`)** on Steam and Rockstar Games Launcher, and works right alongside
**FusionFix**.

**Does it work with The Lost and Damned and The Ballad of Gay Tony?**
Yes. All three episodes (**GTA IV**, **TLaD**, and **TBoGT**) are supported.
Make sure everyone loads into the same episode before connecting.

**Can the Mission Host use a custom multiplayer character?**
No. GTA IV's Story Mode mission scripts require the Mission Host to play as
**Niko**, **Johnny**, or **Luis** so mission triggers and cutscenes work
reliably. Custom `M_Y_MULTIPLAYER` / `F_Y_MULTIPLAYER` characters (`F6`) are for
Co-op Partners — if you claim Host live via `F7`, Grand Coop IV switches you
back to the Story Protagonist automatically while keeping your custom character
saved for when you return to Partner mode.

**How many players can join?**
`MaxPlayers` defaults to `8` and can be raised up to `32` in
`GrandCoopIV.Server.ini`, with one active Mission Host and everyone else playing
as Co-op Partners.

**Will this overwrite my Story Mode saves?**
No. Grand Coop IV never modifies your save files. The Mission Host plays from
their own save as usual; Partners stay in Clean World so their local story
progress isn't disrupted.

**Where are Partner character outfits saved?**
On the server under `profiles/<username>.ini`, together with the weapons you
carry as a Partner. Whenever you reconnect with the same username, your
character and weapons load automatically and the outfit syncs to everyone else.

## Building from source

Grand Coop IV has zero external SDK dependencies — just a C++17 compiler (`g++`
for the Linux server and 32-bit `i686-w64-mingw32-g++` for the Windows server
and `GrandCoopIV.asi` client plugin):

```bash
git clone https://github.com/BreadChaser/GrandCoopIV.git
cd GrandCoopIV
./build.sh
```

Outputs land in:
- `dist/client/GrandCoopIV.asi` (permanent one-time client loader)
- `dist/client/GrandCoopIV.Client.dll` (server-streamed hot-reloadable client payload)
- `dist/server/windows/GrandCoopIV.Server.exe` (+ `GrandCoopIV.Server.ini` and both client files)
- `dist/server/linux/GrandCoopIV.Server` (+ `GrandCoopIV.Server.ini` and both client files)
- `dist/tests/test_peer`

## Credits and license

- **BreadChaser**: Grand Coop IV
- [GTAIV.EFLC.FusionFix](https://github.com/ThirteenAG/GTAIV.EFLC.FusionFix)
  (ThirteenAG and contributors): Ultimate ASI Loader (`dinput8.dll`) and
  open-source GTA IV Complete Edition native/engine reference

Grand Coop IV is licensed under the [MIT License](LICENSE). It is not affiliated
with Rockstar Games or Take-Two Interactive.
