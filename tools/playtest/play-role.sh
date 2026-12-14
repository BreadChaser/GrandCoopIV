#!/usr/bin/env bash
# Started by gamescope inside the rig namespace: runs GTAIV.exe under Proton for one role.
set -euo pipefail
printf '%s\n' "${DISPLAY#:}" > "$TEST_PROFILE/display"
export STEAM_COMPAT_DATA_PATH="$TEST_PROFILE/pfx"
export STEAM_COMPAT_CLIENT_INSTALL_PATH=${STEAM_COMPAT_CLIENT_INSTALL_PATH:-/home/tony/.steam/debian-installation}
export STEAM_COMPAT_APP_ID=0
export WINEDLLOVERRIDES='dinput8=n,b;d3dx9_43=n,b;d3dcompiler_43=n,b'
export DXVK_FRAME_RATE=45 DXVK_LOG_PATH="$TEST_PROFILE"
cd "$TEST_PROFILE/game"
exec "$STEAM_COMPAT_CLIENT_INSTALL_PATH/steamapps/common/Proton - Experimental/proton" run ./GTAIV.exe
