# Optional first person

[First Person Overhaul IV v1.2](https://github.com/matiaselebi/First-Person-Overhaul-IV/releases/tag/v1.2)
targets **Steam Complete Edition 1.2.0.59** with an ASI loader such as FusionFix's
`dinput8.dll`. Each player chooses independently. No ScriptHook or server change is needed.
Leave it off on private **1.2.0.43**. The [source](https://github.com/matiaselebi/First-Person-Overhaul-IV/blob/v1.2/src/FirstPersonCutscene.cpp)
uses .59-specific camera addresses. Proton and co-op hook compatibility are unverified.
Keep the usual Proton launch options if testing .59.

1. Close GTA IV. With Grand Coop IV and FusionFix already installed, copy only
   `FirstPersonCutscene.asi` and `FirstPersonCutscene.ini` from the release's
   `Main files/plugins` into `GTAIV/plugins`. Back up any existing pair first.
   The [original mod](https://github.com/Thomaxius/gta-iv-first-person-mod) uses
   the same filenames. Use only one. Neither repository declares a redistribution
   license, so Grand Coop IV ships neither mod.
2. Reserve **F7** for co-op. In the camera INI under `[General]`, set
   `ToggleKey = F3`, `StartEnabled = 0` and `DebugMode = 0`.
   The optional Python 3 helper checks the executable file version, file presence
   and these settings. Run from the extracted Grand Coop IV ZIP or source folder (Windows can use
   `py -3`). Omit `--apply` for a read-only check.

   ```sh
   python3 tools/first_person.py "/path/to/GTAIV" --apply
   ```

3. Connect and look for `FirstPersonCutscene.asi loaded` in
   `plugins/GrandCoopIV.log`. This detects a loaded module by name only.
   **F3** toggles the view on foot and in vehicles. **V**, Xbox Back or
   DualSense touchpad cycle views by default. **Ctrl+F5** or **L3+R3** opens
   camera settings. **F5** saves.

Return to third person before scripted cameras or cutscenes. Upstream reports
occasional wrong actor selection. Both plugins hook the game loop and the camera
mod stays loaded through co-op disconnects and payload reloads. To disable it
completely, exit the game, move the camera ASI and INI outside the game folder
and restart. Leave FusionFix and Grand Coop IV in place.
