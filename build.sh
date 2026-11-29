#!/usr/bin/env bash
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
cd "$SCRIPT_DIR"

mkdir -p dist/server/linux dist/server/windows dist/tests

echo "[build] Compiling Linux server -> dist/server/linux/GrandCoopIV.Server"
g++ -O2 -std=c++17 -Wall -Wextra -Isrc \
    src/server/main.cpp \
    -o dist/server/linux/GrandCoopIV.Server

echo "[build] Compiling Windows server -> dist/server/windows/GrandCoopIV.Server.exe"
i686-w64-mingw32-g++ -O2 -std=c++17 -Wall -Wextra -static -static-libgcc -static-libstdc++ -Isrc \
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

if [[ -f src/client/dllmain.cpp ]]; then
    mkdir -p dist/client
    echo "[build] Compiling Windows client ASI -> dist/client/GrandCoopIV.asi"
    shopt -s nullglob
    CLIENT_SRCS=(src/client/*.cpp)
    shopt -u nullglob
    i686-w64-mingw32-g++ -shared -O2 -std=c++17 -static -static-libgcc -static-libstdc++ -Isrc \
        "${CLIENT_SRCS[@]}" \
        -o dist/client/GrandCoopIV.asi \
        -lws2_32 -luser32
fi

RELEASE_VER="${RELEASE_VER:-v1_0}"
rm -rf dist/tools dist/server-template "dist/GrandCoopIV-${RELEASE_VER}.zip"
cp -r tools dist/tools
cp -r server-template dist/server-template
echo "[build] Packaging dist/GrandCoopIV-${RELEASE_VER}.zip"
(cd dist && python3 -m zipfile -c "GrandCoopIV-${RELEASE_VER}.zip" client server server-template tools)
ls -lh "dist/GrandCoopIV-${RELEASE_VER}.zip"

echo "[build] All targets built successfully."
