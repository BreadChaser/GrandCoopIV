#!/usr/bin/env bash
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
cd "$SCRIPT_DIR"

python3 -B tests/test_first_person.py

mkdir -p dist/server/linux/client dist/server/windows/client dist/client dist/tests

echo "[build] Compiling Linux server -> dist/server/linux/GrandCoopIV.Server"
g++ -O2 -std=c++17 -Wall -Wextra -Isrc \
    src/server/main.cpp \
    -o dist/server/linux/GrandCoopIV.Server

echo "[build] Compiling Windows server -> dist/server/windows/GrandCoopIV.Server.exe"
i686-w64-mingw32-g++ -O2 -s -std=c++17 -Wall -Wextra -static -static-libgcc -static-libstdc++ -Isrc \
    src/server/main.cpp \
    -o dist/server/windows/GrandCoopIV.Server.exe \
    -lws2_32

if [[ -f server-template/GrandCoopIV.Server.ini ]]; then
    cp server-template/GrandCoopIV.Server.ini dist/server/linux/GrandCoopIV.Server.ini
    cp server-template/GrandCoopIV.Server.ini dist/server/windows/GrandCoopIV.Server.ini
fi

echo "[build] Compiling protocol test peer -> dist/tests/test_peer"
g++ -O2 -std=c++17 -Wall -Wextra -Isrc \
    tests/test_peer.cpp \
    -o dist/tests/test_peer

# Standalone host regressions gate packaging. The protocol peer needs a running server.
for source in tests/test_*.cpp; do
    [[ "$source" == tests/test_peer.cpp ]] && continue
    name="$(basename "$source" .cpp)"
    echo "[build] Compiling and running $name"
    g++ -O2 -std=c++17 -Wall -Wextra -Isrc "$source" -o "dist/tests/$name"
    "./dist/tests/$name"
done

if [[ -f src/client/loader_main.cpp ]]; then
    echo "[build] Compiling Windows permanent loader ASI -> dist/client/GrandCoopIV.asi"
    i686-w64-mingw32-g++ -shared -O2 -s -ffunction-sections -fdata-sections -Wl,--gc-sections -std=c++17 -Wall -Wextra -static -static-libgcc -static-libstdc++ -Isrc \
        src/client/loader_main.cpp \
        -o dist/client/GrandCoopIV.asi \
        -lws2_32 -luser32
fi

DEV_FLAGS=()
if [[ "${GCIV_DEV_TELEMETRY:-0}" == "1" ]]; then
    DEV_FLAGS+=(-DGCIV_DEV_TELEMETRY)
    echo "[build] Dev deep telemetry enabled (-DGCIV_DEV_TELEMETRY)"
fi

if [[ -f src/client/payload_main.cpp ]]; then
    echo "[build] Compiling Windows hot-reloadable payload DLL -> dist/client/GrandCoopIV.Client.dll"
    i686-w64-mingw32-g++ -shared -O2 -s -ffunction-sections -fdata-sections -Wl,--gc-sections -std=c++17 -Wall -Wextra -DGCIV_PAYLOAD_DLL "${DEV_FLAGS[@]}" -static -static-libgcc -static-libstdc++ -Isrc \
        src/client/payload_main.cpp \
        -o dist/client/GrandCoopIV.Client.dll \
        -lws2_32 -luser32 -lversion

    ./dist/tests/test_loader_update dist/client/GrandCoopIV.asi dist/client/GrandCoopIV.Client.dll
    for platform in linux windows; do
        cp dist/client/GrandCoopIV.{Client.dll,asi} "dist/server/$platform/client/"
    done
fi

RELEASE_VER="${RELEASE_VER:-v1_0_11}"
rm -rf dist/tools dist/server-template dist/.pkg "dist/GrandCoopIV-${RELEASE_VER}.zip"
mkdir -p dist/tools
cp tools/setup-{client,server}.{bat,ps1,sh} tools/first_person.py dist/tools/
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
mkdir -p dist/.pkg/docs
cp docs/first-person.md dist/.pkg/docs/
echo "[build] Packaging dist/GrandCoopIV-${RELEASE_VER}.zip"
(cd dist/.pkg && python3 -m zipfile -c "../GrandCoopIV-${RELEASE_VER}.zip" client server server-template tools docs)
python3 tests/check_package.py "dist/GrandCoopIV-${RELEASE_VER}.zip"
rm -rf dist/.pkg
ls -lh dist/client/GrandCoopIV.asi dist/client/GrandCoopIV.Client.dll "dist/GrandCoopIV-${RELEASE_VER}.zip"

echo "[build] All targets built successfully."
