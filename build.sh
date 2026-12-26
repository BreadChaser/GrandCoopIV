#!/usr/bin/env bash
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
cd "$SCRIPT_DIR"

mkdir -p dist/server/linux/client dist/server/windows/client dist/client dist/tests

if [[ -f server-template/GrandCoopIV.Server.ini ]]; then
    cp server-template/GrandCoopIV.Server.ini dist/server/linux/GrandCoopIV.Server.ini
    cp server-template/GrandCoopIV.Server.ini dist/server/windows/GrandCoopIV.Server.ini
fi

DEV_FLAGS=()
if [[ "${GCIV_DEV_TELEMETRY:-0}" == "1" ]]; then
    DEV_FLAGS+=(-DGCIV_DEV_TELEMETRY)
    echo "[build] Dev deep telemetry enabled (-DGCIV_DEV_TELEMETRY)"
fi

WARN=(-std=c++17 -Wall -Wextra -Isrc)
WIN=(i686-w64-mingw32-g++ -O2 -s "${WARN[@]}" -static -static-libgcc -static-libstdc++)
WIN_DLL=("${WIN[@]}" -shared -ffunction-sections -fdata-sections -Wl,--gc-sections)

# The four big targets compile side by side; the tests share the remaining half of the cores.
pids=()
start() { echo "[build] Compiling $1"; shift; "$@" & pids+=("$!"); }
start "Linux server" g++ -O2 "${WARN[@]}" src/server/main.cpp -o dist/server/linux/GrandCoopIV.Server
start "Windows server" "${WIN[@]}" src/server/main.cpp -o dist/server/windows/GrandCoopIV.Server.exe -lws2_32
start "permanent loader ASI" "${WIN_DLL[@]}" src/client/loader_main.cpp -o dist/client/GrandCoopIV.asi -lws2_32 -luser32
start "hot-reloadable payload DLL" "${WIN_DLL[@]}" -DGCIV_PAYLOAD_DLL "${DEV_FLAGS[@]}" \
    src/client/payload_main.cpp -o dist/client/GrandCoopIV.Client.dll -lws2_32 -luser32 -lversion

# Standalone host regressions gate packaging. The protocol peer needs a running server, so it
# is only compiled.
build_test() {
    local name; name="$(basename "$1" .cpp)"
    g++ -O2 -std=c++17 -Wall -Wextra -Isrc "$1" -o "dist/tests/$name" || { echo "[build] FAILED to compile $name"; return 1; }
    [[ "$name" == test_peer ]] && return 0
    "./dist/tests/$name" || { echo "[build] FAILED $name"; return 1; }
}
export -f build_test
JOBS=$(( $(nproc) / 2 - 4 )); (( JOBS >= 1 )) || JOBS=1
failed=0
printf '%s\0' tests/test_*.cpp | xargs -0 -n1 -P"$JOBS" bash -c 'build_test "$1"' _ || failed=1
for pid in "${pids[@]}"; do wait "$pid" || failed=1; done
(( failed == 0 )) || { echo "[build] FAILED" >&2; exit 1; }

./dist/tests/test_loader_update dist/client/GrandCoopIV.asi dist/client/GrandCoopIV.Client.dll
for platform in linux windows; do
    cp dist/client/GrandCoopIV.{Client.dll,asi} "dist/server/$platform/client/"
done

RELEASE_VER="${RELEASE_VER:-v1_0_16}"
rm -rf dist/tools dist/server-template dist/.pkg "dist/GrandCoopIV-${RELEASE_VER}.zip"
mkdir -p dist/tools
cp tools/setup-{client,server}.{bat,ps1,sh} dist/tools/
cp -r server-template dist/server-template
mkdir -p dist/.pkg/client
cp dist/client/GrandCoopIV.asi dist/.pkg/client/GrandCoopIV.asi
# A reused server directory may contain player profiles and local settings.
for platform in linux windows; do
    dest="dist/.pkg/server/$platform"
    mkdir -p "$dest/client"
    cp "dist/server/$platform/client/GrandCoopIV."{Client.dll,asi} "$dest/client/"
    cp server-template/GrandCoopIV.Server.ini "$dest/"
done
cp dist/server/linux/GrandCoopIV.Server dist/.pkg/server/linux/
cp dist/server/windows/GrandCoopIV.Server.exe dist/.pkg/server/windows/
cp -r dist/server-template dist/.pkg/server-template
cp -r dist/tools dist/.pkg/tools
echo "[build] Packaging dist/GrandCoopIV-${RELEASE_VER}.zip"
(cd dist/.pkg && python3 -m zipfile -c "../GrandCoopIV-${RELEASE_VER}.zip" client server server-template tools)
python3 tests/check_package.py "dist/GrandCoopIV-${RELEASE_VER}.zip"
rm -rf dist/.pkg
ls -lh dist/client/GrandCoopIV.asi dist/client/GrandCoopIV.Client.dll "dist/GrandCoopIV-${RELEASE_VER}.zip"

echo "[build] All targets built successfully."
