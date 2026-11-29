#!/usr/bin/env bash
# Grand Coop IV - Linux Dedicated Server Setup Script
# Installs the standalone GrandCoopIV.Server binary, copies the server-streamed
# client/GrandCoopIV.Client.dll payload, and writes a friends-only
# GrandCoopIV.Server.ini config without overwriting existing settings.

set -euo pipefail

GRANDCOOP_API_URL="https://api.github.com/repos/BreadChaser/GrandCoopIV/releases/latest"
USER_AGENT="GrandCoopIV-Setup"

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO_ROOT="$(cd "$SCRIPT_DIR/.." && pwd)"

SERVER_DIR=""
ASSUME_YES=0

usage() {
    cat <<'EOF'
Usage: setup-server.sh [--server-dir <path>] [-y|--yes]

Options:
  --server-dir <path>   Target server directory (default: ./grandcoopiv-server)
  -y, --yes             Accept defaults and keep existing config files without prompting
  -h, --help            Show this help text
EOF
}

while [[ $# -gt 0 ]]; do
    case "$1" in
        --server-dir)
            if [[ $# -lt 2 ]]; then
                echo "Error: --server-dir requires a path argument." >&2
                exit 1
            fi
            SERVER_DIR="$2"
            shift 2
            ;;
        -y|--yes)
            ASSUME_YES=1
            shift
            ;;
        -h|--help)
            usage
            exit 0
            ;;
        *)
            echo "Unknown option: $1" >&2
            usage >&2
            exit 1
            ;;
    esac
done

print_header() {
    printf '\n============================================================\n'
    printf '  %s\n' "$1"
    printf '============================================================\n'
}

print_step() {
    printf '\n==> %s\n' "$1"
}

require_download_deps() {
    local dep
    for dep in curl python3; do
        if ! command -v "$dep" >/dev/null 2>&1; then
            echo "Error: '$dep' is required for downloading releases but was not found in PATH." >&2
            exit 1
        fi
    done
}

find_local_server_bin() {
    local cand
    for cand in \
        "$REPO_ROOT/server/linux/GrandCoopIV.Server" \
        "$REPO_ROOT/dist/server/linux/GrandCoopIV.Server" \
        "$REPO_ROOT/server/GrandCoopIV.Server" \
        "$SCRIPT_DIR/GrandCoopIV.Server"
    do
        if [[ -f "$cand" ]]; then
            printf '%s\n' "$cand"
            return 0
        fi
    done
    return 1
}

find_local_client_dll() {
    local cand
    for cand in \
        "$REPO_ROOT/server/linux/client/GrandCoopIV.Client.dll" \
        "$REPO_ROOT/server/windows/client/GrandCoopIV.Client.dll" \
        "$REPO_ROOT/client/GrandCoopIV.Client.dll" \
        "$REPO_ROOT/dist/server/linux/client/GrandCoopIV.Client.dll" \
        "$REPO_ROOT/dist/server/windows/client/GrandCoopIV.Client.dll" \
        "$REPO_ROOT/dist/client/GrandCoopIV.Client.dll" \
        "$SCRIPT_DIR/GrandCoopIV.Client.dll"
    do
        if [[ -f "$cand" ]]; then
            printf '%s\n' "$cand"
            return 0
        fi
    done
    return 1
}

find_local_server_ini() {
    local cand
    for cand in \
        "$REPO_ROOT/server-template/GrandCoopIV.Server.ini" \
        "$REPO_ROOT/server/linux/GrandCoopIV.Server.ini" \
        "$REPO_ROOT/dist/server/linux/GrandCoopIV.Server.ini"
    do
        if [[ -f "$cand" ]]; then
            printf '%s\n' "$cand"
            return 0
        fi
    done
    return 1
}

write_default_server_ini() {
    cat <<'EOF'
; Grand Coop IV Dedicated Server Configuration
; Edit these values to customize your private co-op session.

[Server]
Port=4498
MaxPlayers=8
ServerName=Grand Coop IV Server
HostUsername=
PreferLocalhostHost=true
AutoAssignFirstHost=true
AllowLiveHostSwap=true
DebugTelemetry=false
ClientPayloadPath=client/GrandCoopIV.Client.dll
EOF
}

fetch_release_asset() {
    local api_url="$1"
    local pattern="$2"
    local json_file="$3"

    require_download_deps
    curl -fsSL -H "User-Agent: ${USER_AGENT}" -H "Accept: application/vnd.github+json" "$api_url" -o "$json_file"

    python3 - "$json_file" "$pattern" <<'PYEOF'
import fnmatch, json, sys

with open(sys.argv[1], "r", encoding="utf-8") as f:
    data = json.load(f)

pattern = sys.argv[2]
tag = data.get("tag_name", "unknown")
assets = data.get("assets", [])

for pat in (pattern, "*.zip"):
    for asset in assets:
        name = asset.get("name", "")
        if fnmatch.fnmatch(name.lower(), pat.lower()):
            print(tag)
            print(name)
            print(asset.get("browser_download_url", ""))
            sys.exit(0)
    if pat == pattern and pat == "*.zip":
        break

sys.exit(1)
PYEOF
}

RELEASE_ZIP=""

ensure_release_zip() {
    if [[ -n "$RELEASE_ZIP" && -f "$RELEASE_ZIP" ]]; then
        return 0
    fi
    echo "  Fetching latest GitHub release..."
    local gc_meta
    mapfile -t gc_meta < <(fetch_release_asset "$GRANDCOOP_API_URL" "grandcoopiv*.zip" "$TMP_DIR/grandcoopiv.json")
    if [[ "${#gc_meta[@]}" -lt 3 ]]; then
        echo "Error: Could not resolve latest GrandCoopIV release zip from GitHub." >&2
        exit 1
    fi
    local gc_tag="${gc_meta[0]}"
    local gc_name="${gc_meta[1]}"
    local gc_url="${gc_meta[2]}"

    echo "  Release: $gc_tag ($gc_name)"
    RELEASE_ZIP="$TMP_DIR/$gc_name"
    curl -fsSL -H "User-Agent: ${USER_AGENT}" "$gc_url" -o "$RELEASE_ZIP"
}

print_header "Grand Coop IV - Dedicated Server Setup (Linux)"
echo "Only ONE person runs the dedicated server (zero runtime dependencies)."
echo "Every player installs the permanent one-time GrandCoopIV.asi loader in GTAIV/plugins/;"
echo "client updates stream automatically from this server's client/GrandCoopIV.Client.dll."

if [[ -z "$SERVER_DIR" ]]; then
    DEFAULT_DIR="./grandcoopiv-server"
    if [[ "$ASSUME_YES" -eq 1 ]]; then
        SERVER_DIR="$DEFAULT_DIR"
    else
        echo ""
        read -r -p "Target server directory [$DEFAULT_DIR]: " INPUT_DIR
        SERVER_DIR="${INPUT_DIR:-$DEFAULT_DIR}"
    fi
fi

# Strip surrounding quotes if pasted
SERVER_DIR="${SERVER_DIR%\"}"
SERVER_DIR="${SERVER_DIR#\"}"
SERVER_DIR="${SERVER_DIR%\'}"
SERVER_DIR="${SERVER_DIR#\'}"

mkdir -p "$SERVER_DIR"
SERVER_DIR="$(cd "$SERVER_DIR" && pwd)"
echo "Using server directory: $SERVER_DIR"

TMP_DIR="$(mktemp -d "${TMPDIR:-/tmp}/grandcoopiv-server.XXXXXX")"
trap 'rm -rf "$TMP_DIR"' EXIT

# ----------------------------------------------------------------------
# 1. Install GrandCoopIV.Server binary
# ----------------------------------------------------------------------
print_step "Installing GrandCoopIV.Server..."
if LOCAL_BIN="$(find_local_server_bin)"; then
    echo "  Using local binary: $LOCAL_BIN"
    cp "$LOCAL_BIN" "$SERVER_DIR/GrandCoopIV.Server"
    chmod +x "$SERVER_DIR/GrandCoopIV.Server"
    echo "  Installed -> $SERVER_DIR/GrandCoopIV.Server"
else
    echo "  Local server binary not found."
    ensure_release_zip

    python3 - "$RELEASE_ZIP" "$SERVER_DIR/GrandCoopIV.Server" <<'PYEOF'
import os, shutil, sys, zipfile

zip_path, dest_bin = sys.argv[1], sys.argv[2]
found = False

with zipfile.ZipFile(zip_path, "r") as zf:
    for info in zf.infolist():
        if info.is_dir():
            continue
        base = os.path.basename(info.filename.replace("\\", "/"))
        if base == "GrandCoopIV.Server":
            with zf.open(info, "r") as src, open(dest_bin, "wb") as dst:
                shutil.copyfileobj(src, dst)
            found = True
            break

if not found:
    print("Error: Could not find Linux GrandCoopIV.Server inside downloaded archive.", file=sys.stderr)
    sys.exit(1)

print(f"  Installed -> {dest_bin}")
PYEOF
    chmod +x "$SERVER_DIR/GrandCoopIV.Server"
fi

# ----------------------------------------------------------------------
# 2. Install client/GrandCoopIV.Client.dll (server-streamed payload)
# ----------------------------------------------------------------------
print_step "Installing client/GrandCoopIV.Client.dll (server-streamed client payload)..."
CLIENT_DIR="$SERVER_DIR/client"
CLIENT_DLL_DEST="$CLIENT_DIR/GrandCoopIV.Client.dll"
mkdir -p "$CLIENT_DIR"

if LOCAL_DLL="$(find_local_client_dll)"; then
    echo "  Using local payload: $LOCAL_DLL"
    cp "$LOCAL_DLL" "$CLIENT_DLL_DEST"
    echo "  Installed -> $CLIENT_DLL_DEST"
else
    echo "  Local GrandCoopIV.Client.dll not found."
    ensure_release_zip

    python3 - "$RELEASE_ZIP" "$CLIENT_DLL_DEST" <<'PYEOF'
import os, shutil, sys, zipfile

zip_path, dest_dll = sys.argv[1], sys.argv[2]
found = False

with zipfile.ZipFile(zip_path, "r") as zf:
    for info in zf.infolist():
        if info.is_dir():
            continue
        base = os.path.basename(info.filename.replace("\\", "/"))
        if base.lower() == "grandcoopiv.client.dll":
            with zf.open(info, "r") as src, open(dest_dll, "wb") as dst:
                shutil.copyfileobj(src, dst)
            found = True
            break

if not found:
    print("Error: Could not find GrandCoopIV.Client.dll inside downloaded archive.", file=sys.stderr)
    sys.exit(1)

print(f"  Installed -> {dest_dll}")
PYEOF
fi

# ----------------------------------------------------------------------
# 3. Write Friends-Only GrandCoopIV.Server.ini (non-destructive)
# ----------------------------------------------------------------------
print_step "Writing friends-only server config..."
INI_DEST="$SERVER_DIR/GrandCoopIV.Server.ini"
SHOULD_WRITE=1

if [[ -f "$INI_DEST" ]]; then
    if [[ "$ASSUME_YES" -eq 1 ]]; then
        echo "  Keeping existing GrandCoopIV.Server.ini ($INI_DEST)"
        SHOULD_WRITE=0
    else
        read -r -p "GrandCoopIV.Server.ini already exists at '$INI_DEST'. Overwrite with template? [y/N]: " ANS
        if [[ ! "$ANS" =~ ^[Yy]$ ]]; then
            echo "  Keeping existing GrandCoopIV.Server.ini."
            SHOULD_WRITE=0
        fi
    fi
fi

if [[ "$SHOULD_WRITE" -eq 1 ]]; then
    if LOCAL_INI="$(find_local_server_ini)"; then
        cp "$LOCAL_INI" "$INI_DEST"
        if ! grep -qi '^ClientPayloadPath=' "$INI_DEST"; then
            printf '\nClientPayloadPath=client/GrandCoopIV.Client.dll\n' >> "$INI_DEST"
        fi
    else
        write_default_server_ini > "$INI_DEST"
    fi
    echo "  Wrote GrandCoopIV.Server.ini -> $INI_DEST"
elif ! grep -qi '^ClientPayloadPath=' "$INI_DEST"; then
    echo "  Note: Existing GrandCoopIV.Server.ini has no ClientPayloadPath key (defaults to client/GrandCoopIV.Client.dll)."
fi

# ----------------------------------------------------------------------
# 4. Verification Checklist
# ----------------------------------------------------------------------
print_header "Verification Checklist ($SERVER_DIR)"

MISSING=0
if [[ -x "$SERVER_DIR/GrandCoopIV.Server" ]]; then
    printf '  [OK]      GrandCoopIV.Server (executable)\n'
else
    printf '  [MISSING] GrandCoopIV.Server (executable)\n'
    MISSING=$((MISSING + 1))
fi

if [[ -f "$INI_DEST" ]]; then
    printf '  [OK]      GrandCoopIV.Server.ini\n'
else
    printf '  [MISSING] GrandCoopIV.Server.ini\n'
    MISSING=$((MISSING + 1))
fi

if [[ -f "$CLIENT_DLL_DEST" ]]; then
    printf '  [OK]      client/GrandCoopIV.Client.dll (server-streamed client payload)\n'
else
    printf '  [MISSING] client/GrandCoopIV.Client.dll (server-streamed client payload)\n'
    MISSING=$((MISSING + 1))
fi

# ----------------------------------------------------------------------
# 5. Next Steps & Friends-Only Reminder
# ----------------------------------------------------------------------
print_step "Next steps"
cat <<EOF
  1. Start the dedicated server:
       cd "$SERVER_DIR"
       ./GrandCoopIV.Server
     Look for '[GrandCoopIV] Listening on UDP 0.0.0.0:4498' in the console.

  2. Let friends connect (pick one):
     - Port forwarding: forward UDP port 4498 on your router and allow UDP 4498
       through your firewall (e.g. 'sudo ufw allow 4498/udp'), then share
       <your-public-ip> (port 4498).
     - Mesh VPN (no router config): install Tailscale or ZeroTier on everyone's
       machine and connect via <vpn-ip> (port 4498).
     - Connecting from the same PC as the server: 127.0.0.1 (port 4498)

  3. Updating clients later (zero restart):
     Drop a new GrandCoopIV.Client.dll into "$CLIENT_DIR/" at any time.
     The server detects the update within ~2 seconds and live hot-reloads
     connected players without restarting GTA IV or the server.

  [SECURITY REMINDER - TRUSTED FRIENDS ONLY]
  Grand Coop IV is built for private co-op sessions with trusted friends.
  - This server automatically streams and loads a native client DLL
    (GrandCoopIV.Client.dll) directly into GTA IV. Players should ONLY
    connect to servers run by people they completely trust.
  - There is no authentication, no anti-cheat, and no permission system --
    any connected player can claim Host, trigger teleports/regroups, or
    overwrite saved character profiles by username. Only share your server
    IP or VPN with people you trust.
EOF
