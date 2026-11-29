# Getting started

This guide walks through the full setup for **Grand Coop IV** on **GTA IV: The
Complete Edition (`1.2.0.59`, Steam &amp; Rockstar Launcher)** — first for every
player (client setup), then for the one person running the dedicated server, and
finally how to connect and troubleshoot common issues.

> [!WARNING]
> **Private co-op with trusted friends only — not for public servers.**
> Grand Coop IV has **no authentication, no anti-cheat, and no permission
> system**. Any connected player can claim Host, trigger teleports or regroups,
> or save and overwrite character profiles by username. Only share your server
> IP or VPN with people you trust.

> [!IMPORTANT]
> **Client vs. Server install:**
> - **Every player (Mission Host AND Co-op Partners)** installs
>   `GrandCoopIV.asi` into `Grand Theft Auto IV/GTAIV/plugins/` alongside
>   FusionFix's `dinput8.dll` ASI loader.
> - **Only ONE person** runs the standalone dedicated server
>   (`GrandCoopIV.Server.exe` on Windows or `GrandCoopIV.Server` on Linux) on
>   default **UDP port `4498`**.
> - **No downgrading required** — keep GTA IV on the official Complete Edition
>   (`1.2.0.59`) build.

---

## 1. Client setup (every player — Host and Partners)

Every player in the session needs **GTA IV: The Complete Edition (`1.2.0.59`)**
with an ASI loader (`dinput8.dll`, included with FusionFix) and
`plugins/GrandCoopIV.asi`. Zero external DLLs or .NET runtimes are required.

### Quick setup (automatic)

Run the client setup script from `tools/` (either from an extracted
`GrandCoopIV-v1_0.zip` release or a cloned repo):

- **Windows:** Double-click `tools/setup-client.bat` (or run
  `.\tools\setup-client.ps1` in PowerShell).
- **Linux / SteamOS / Proton:** Run:
  ```bash
  ./tools/setup-client.sh
  ```

The script auto-detects `Grand Theft Auto IV/GTAIV/`, checks whether FusionFix's
`dinput8.dll` is present (and offers to download the latest
[GTAIV.EFLC.FusionFix](https://github.com/ThirteenAG/GTAIV.EFLC.FusionFix/releases/latest)
if it is missing), installs `plugins/GrandCoopIV.asi`, creates
`plugins/GrandCoopIV.ini` without overwriting an existing config, and prints a
`[OK]` / `[MISSING]` verification checklist.

If you are on **Linux / SteamOS / Proton**, make sure you also add the Steam
Launch Option in [Step 3](#step-3--linux--steamos--proton-launch-options-only).

### Manual client setup

#### Step 1 — Install FusionFix (recommended) or Ultimate ASI Loader

Grand Coop IV is loaded by `dinput8.dll` inside `Grand Theft Auto IV/GTAIV/`.

- **Recommended (FusionFix):** Download the latest release zip from
  [ThirteenAG/GTAIV.EFLC.FusionFix](https://github.com/ThirteenAG/GTAIV.EFLC.FusionFix/releases/latest)
  and extract its contents into `Grand Theft Auto IV/GTAIV/` (next to
  `GTAIV.exe`). FusionFix fixes dozens of GTA IV PC issues and bundles
  `dinput8.dll`.
- **Minimal (ASI loader only):** Download the **32-bit** `dinput8.dll` from
  [ThirteenAG/Ultimate-ASI-Loader](https://github.com/ThirteenAG/Ultimate-ASI-Loader/releases/latest)
  and place it in `Grand Theft Auto IV/GTAIV/` next to `GTAIV.exe`.

#### Step 2 — Install `GrandCoopIV.asi`

1. Download `GrandCoopIV-v1_0.zip` from
   [**GrandCoopIV Releases**](https://github.com/BreadChaser/GrandCoopIV/releases/latest).
2. Create a `plugins/` folder inside `Grand Theft Auto IV/GTAIV/` if it does not
   already exist.
3. Copy `client/GrandCoopIV.asi` into `Grand Theft Auto IV/GTAIV/plugins/`.

Your `GTAIV/` folder should look like this:

```text
Grand Theft Auto IV/
└── GTAIV/
    ├── GTAIV.exe
    ├── dinput8.dll
    └── plugins/
        ├── GrandCoopIV.asi
        ├── GrandCoopIV.ini   (created on first launch or by setup-client)
        ├── GrandCoopIV.log   (created on launch)
        └── (FusionFix files, if installed)
```

#### Step 3 — Linux / SteamOS / Proton launch options only

On Linux / SteamOS, Proton uses its built-in `dinput8.dll` unless told to load
the native DLL in the game directory. In Steam:

Right-click **Grand Theft Auto IV: The Complete Edition** → **Properties →
General → Launch Options** and set:

```text
WINEDLLOVERRIDES="dinput8=n,b" %command%
```

*(Windows players do not need any launch options.)*

#### Step 4 — Quick sanity check

Launch GTA IV into **Story Mode** (GTA IV, TLaD, or TBoGT). Once you are in
Liberty City, you should see a toast notification in the top-right corner:
`Grand Coop IV ready - F9 Connect | F7 Menu | F8 Ride | F6 Studio`. Press
**`F9`** to verify the Connection menu opens cleanly.

---

## 2. Dedicated server setup (only one person)

Only **one person** needs to run the dedicated server. It is a tiny standalone
binary with zero runtime dependencies and can run on the same PC as the Mission
Host or on a separate Windows/Linux machine.

### Quick setup (automatic)

- **Windows:** Double-click `tools/setup-server.bat` (or run
  `.\tools\setup-server.ps1` in PowerShell).
- **Linux:** Run:
  ```bash
  ./tools/setup-server.sh
  ```

The script asks for a target directory (default `./grandcoopiv-server`), copies
`GrandCoopIV.Server(.exe)` (from the local release folder or the latest GitHub
release), writes a friends-only `GrandCoopIV.Server.ini` without overwriting an
existing config, sets `chmod +x` on Linux, and runs a verification checklist.

### Manual server setup

#### Step 1 — Extract the server files

1. Open `GrandCoopIV-v1_0.zip` from
   [**GrandCoopIV Releases**](https://github.com/BreadChaser/GrandCoopIV/releases/latest).
2. Extract `server/windows/` (Windows) or `server/linux/` (Linux) into its own
   folder (for example `C:\grandcoopiv-server` or `~/grandcoopiv-server`):
   ```text
   grandcoopiv-server/
   ├── GrandCoopIV.Server(.exe)
   ├── GrandCoopIV.Server.ini
   └── profiles/                 (created automatically when Partners save outfits)
   ```
3. On Linux, mark the binary executable:
   ```bash
   chmod +x GrandCoopIV.Server
   ```

#### Step 2 — Review `GrandCoopIV.Server.ini`

The default configuration (from
[`server-template/GrandCoopIV.Server.ini`](../server-template/GrandCoopIV.Server.ini))
is ready for a private friends-only session out of the box:

```ini
[Server]
Port=4498
MaxPlayers=8
ServerName=Grand Coop IV Server
HostUsername=
PreferLocalhostHost=true
AutoAssignFirstHost=true
AllowLiveHostSwap=true
DebugTelemetry=false
```

- Leave `HostUsername=` empty for automatic host selection (localhost preferred
  when `PreferLocalhostHost=true`, otherwise the first player who connects), or
  set it to the Mission Host's exact username.
- You can also override the port or enable telemetry from the command line:
  `GrandCoopIV.Server --port 4498 --debug-telemetry` (or `--config <path>`).

#### Step 3 — Networking (so friends can connect)

Pick whichever option is easiest for your group:

- **Mesh VPN (recommended, no router config):** Install
  [Tailscale](https://tailscale.com/) or [ZeroTier](https://www.zerotier.com/)
  on everyone's PC and have friends connect using the server machine's VPN IP
  on port `4498`.
- **Port forwarding:** Forward **UDP port `4498`** on your router to the server
  PC's local IP, allow **UDP `4498`** through Windows Firewall or `ufw`
  (`sudo ufw allow 4498/udp`), and give friends your public IP and port `4498`.
- **Same PC as the server:** Connect to `127.0.0.1` on port `4498`.

#### Step 4 — Start the server

Run `GrandCoopIV.Server.exe` (Windows) or `./GrandCoopIV.Server` (Linux). You
should see:

```text
[GrandCoopIV] Listening on UDP 0.0.0.0:4498 (MaxPlayers=8, Name='Grand Coop IV Server')
```

---

## 3. Joining and playing together

1. Make sure every player loads into the **same episode** (**GTA IV**,
   **The Lost and Damned**, or **The Ballad of Gay Tony**).
   - Whoever is acting as **Mission Host** should load the story save you want
     to play through.
   - **Co-op Partners** can load any save in the same episode — Grand Coop IV
     never overwrites your save files.
2. Press **`F9`** to open the Connection menu:
   - Edit **Server IP / Host** (`127.0.0.1` if running the server on the same
     PC, or `<server-ip>` for remote friends).
   - Verify **Server Port** is `4498`.
   - Set your **Username** (keep the same username each session so your `F6`
     Partner character reloads automatically from the server).
   - Select **Connect to Server**.
3. Wait a moment for the welcome toast showing your role (**Mission Host** or
   **Co-op Partner**).
4. Start playing:
   - **Co-op Partners** can press **`F6`** to customize their GTA IV Multiplayer
     character (`M_Y_MULTIPLAYER` / `F_Y_MULTIPLAYER`), pick a Liberty City
     preset, and choose **Save &amp; Sync Profile**.
   - The **Mission Host** always plays as **Niko**, **Johnny**, or **Luis** so
     Story Mode mission triggers and cutscenes fire reliably.
   - Press **`F8`** as a Partner to hop into an open seat in the Host's vehicle
     (or request a synced Wingman ride if the car is full).
   - Press **`F7`** for the full co-op menu (Claim/Pass Host, Summon All
     Players, Swap Driver/Passenger, Clean World &amp; Cutscene Sync toggles),
     **`F11`** to teleport to the Host, and **`F12`** to unfreeze if you ever
     get stuck after a scripted transition.

---

## 4. Troubleshooting

Check these log files first when diagnosing an issue:

| File / Output | What it tells you |
|---|---|
| `GTAIV/plugins/GrandCoopIV.log` | Whether `GrandCoopIV.asi` loaded, resolved GTA IV `1.2.0.59` patterns, hooked `CGameProcess`, read `GrandCoopIV.ini`, and connected to the server. |
| `GrandCoopIV.Server` console output | Whether the UDP socket bound to port `4498`, which clients connected, Host assignments, and `[TELEM:*]` diagnostics when `DebugTelemetry=true`. |

### Common issues

- **`GrandCoopIV.log` is not created and `F9` does nothing:**
  - Verify `dinput8.dll` is in `Grand Theft Auto IV/GTAIV/` (next to
    `GTAIV.exe`), **not** inside `plugins/`.
  - Verify `GrandCoopIV.asi` is inside `Grand Theft Auto IV/GTAIV/plugins/`.
  - On **Linux / SteamOS / Proton**, confirm your Steam Launch Options contain
    `WINEDLLOVERRIDES="dinput8=n,b" %command%`.
  - Make sure you downloaded the **32-bit** `dinput8.dll` (GTA IV is a 32-bit
    game).
- **`GrandCoopIV.log` says `Failed to resolve GTA IV 1.2.0.59 patterns`:**
  - Grand Coop IV targets **GTA IV: The Complete Edition (`1.2.0.59`)**. If you
    previously downgraded to `1.0.7.0` or `1.0.8.0`, verify game files in Steam /
    Rockstar Launcher to restore `1.2.0.59`.
- **Can connect locally (`127.0.0.1:4498`), but friends time out:**
  - Make sure you forwarded **UDP** (not just TCP) port `4498` and allowed
    `GrandCoopIV.Server` through Windows Firewall / `ufw`.
  - If your ISP uses CGNAT or router port forwarding is tricky, switch to
    [Tailscale](https://tailscale.com/) or [ZeroTier](https://www.zerotier.com/).
- **Wrong player got assigned Mission Host:**
  - Open **`F7`** and choose **Claim Mission Host Role** (as a Partner) or
    **Pass Mission Host Role** (as the Host), or set `HostUsername=<name>` in
    `GrandCoopIV.Server.ini`.
- **Stuck or frozen after a mission transition or cutscene:**
  - Press **`F12`** to unfreeze your character immediately, then **`F11`** to
    regroup with the Mission Host.
- **Partner can't open `F6` Character Studio:**
  - Check the top HUD pill — if you are currently the **Mission Host**, `F6` is
    intentionally locked so Story Mode missions don't break. Pass Host via `F7`
    if you want to edit your Partner character.
