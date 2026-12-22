#!/usr/bin/env bash
# Started by gamescope inside the rig namespace: runs GTAIV.exe under Proton for one role.
set -euo pipefail
printf '%s\n' "${DISPLAY#:}" > "$TEST_PROFILE/display"
export STEAM_COMPAT_DATA_PATH="$TEST_PROFILE/pfx"
export STEAM_COMPAT_CLIENT_INSTALL_PATH=$GCIV_STEAM
export STEAM_COMPAT_APP_ID=12210 SteamAppId=12210 SteamGameId=12210
export WINEDLLOVERRIDES='dinput8=n,b'
export DXVK_FRAME_RATE=45 DXVK_LOG_PATH="$TEST_PROFILE"
cd "$TEST_PROFILE/game"
"$GCIV_STEAM/steamapps/common/Proton 11.0/proton" waitforexitandrun ./PlayGTAIV.exe || true
# PlayGTAIV.exe can hand over to the launcher and return: keep the display open while the game lives.
sleep 15
while grep -qsz "^TEST_PROFILE=$TEST_PROFILE\$" $(pgrep -f 'GTAIV.exe|Launcher.exe' | sed 's|.*|/proc/&/environ|') /dev/null; do sleep 2; done
