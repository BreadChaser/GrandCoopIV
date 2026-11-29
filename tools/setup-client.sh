#!/usr/bin/env bash
# Grand Coop IV - Linux / SteamOS / Proton Client Setup Script
# Detects GTA IV: The Complete Edition (1.2.0.59), checks FusionFix / dinput8.dll,
# installs the permanent one-time GrandCoopIV.asi loader into GTAIV/plugins/
# (future client updates stream automatically from the server on join),
# writes GrandCoopIV.ini non-destructively, and verifies every required file.

set -euo pipefail

GRANDCOOP_API_URL="https://api.github.com/repos/BreadChaser/GrandCoopIV/releases/latest"
FUSIONFIX_API_URL="https://api.github.com/repos/ThirteenAG/GTAIV.EFLC.FusionFix/releases/latest"
FUSIONFIX_RELEASES_URL="https://github.com/ThirteenAG/GTAIV.EFLC.FusionFix/releases/latest"
ASI_LOADER_RELEASES_URL="https://github.com/ThirteenAG/Ultimate-ASI-Loader/releases/latest"
USER_AGENT="GrandCoopIV-Setup"

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO_ROOT="$(cd "$SCRIPT_DIR/.." && pwd)"

GAME_DIR=""
SERVER_IP=""
USERNAME=""
ASSUME_YES=0
INSTALL_FUSIONFIX=0

usage() {
    cat <<'EOF'
Usage: setup-client.sh [--game-dir <path>] [--server-ip <ip>] [--username <name>] [--install-fusionfix] [-y|--yes]

Options:
  --game-dir <path>     Path to your GTAIV folder (containing GTAIV.exe) or parent Grand Theft Auto IV folder
  --server-ip <ip>      Server IP or hostname to write into GrandCoopIV.ini (if creating new config)
  --username <name>     Username to write into GrandCoopIV.ini (if creating new config)
  --install-fusionfix   Automatically download and install FusionFix if dinput8.dll is missing
  -y, --yes             Accept detected path and defaults without prompting
  -h, --help            Show this help text
EOF
}

while [[ $# -gt 0 ]]; do
    case "$1" in
        --game-dir)
            if [[ $# -lt 2 ]]; then
                echo "Error: --game-dir requires a path argument." >&2
                exit 1
            fi
            GAME_DIR="$2"
            shift 2
            ;;
        --server-ip)
            if [[ $# -lt 2 ]]; then
                echo "Error: --server-ip requires an argument." >&2
                exit 1
            fi
            SERVER_IP="$2"
            shift 2
            ;;
        --username)
            if [[ $# -lt 2 ]]; then
                echo "Error: --username requires an argument." >&2
                exit 1
            fi
            USERNAME="$2"
            shift 2
            ;;
        --install-fusionfix)
            INSTALL_FUSIONFIX=1
            shift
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

detect_gta4_dir() {
    if ! command -v python3 >/dev/null 2>&1; then
        return 0
    fi
    python3 - <<'PYEOF'
import os, re

home = os.path.expanduser("~")
steam_roots = [
    os.path.join(home, ".steam", "steam"),
    os.path.join(home, ".local", "share", "Steam"),
    os.path.join(home, ".var", "app", "com.valvesoftware.Steam", ".local", "share", "Steam"),
    os.path.join(home, ".var", "app", "com.valvesoftware.Steam", ".steam", "steam"),
]

libraries = []
seen = set()

def add_lib(p):
    if not p:
        return
    rp = os.path.realpath(p)
    if os.path.isdir(p) and rp not in seen:
        seen.add(rp)
        libraries.append(p)

for root in steam_roots:
    add_lib(root)
    vdf = os.path.join(root, "steamapps", "libraryfolders.vdf")
    if os.path.isfile(vdf):
        try:
            with open(vdf, "r", encoding="utf-8", errors="ignore") as f:
                text = f.read()
            for m in re.finditer(r'"path"\s+"([^"]+)"', text):
                add_lib(m.group(1).replace("\\\\", "/"))
        except OSError:
            pass

candidates = []
for lib in libraries:
    candidates.append(os.path.join(lib, "steamapps", "common", "Grand Theft Auto IV", "GTAIV"))
    candidates.append(os.path.join(lib, "steamapps", "common", "Grand Theft Auto IV"))

for cand in candidates:
    if os.path.isfile(os.path.join(cand, "GTAIV.exe")):
        print(cand)
        break
PYEOF
}

find_local_asi() {
    local cand
    for cand in \
        "$REPO_ROOT/client/GrandCoopIV.asi" \
        "$REPO_ROOT/dist/client/GrandCoopIV.asi" \
        "$SCRIPT_DIR/GrandCoopIV.asi" \
        "$REPO_ROOT/GrandCoopIV.asi"
    do
        if [[ -f "$cand" ]]; then
            printf '%s\n' "$cand"
            return 0
        fi
    done
    return 1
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

install_fusionfix() {
    local target_dir="$1"
    local tmp_dir="$2"

    print_step "Downloading latest GTAIV.EFLC.FusionFix..."
    local ff_meta
    if ! mapfile -t ff_meta < <(fetch_release_asset "$FUSIONFIX_API_URL" "*fusionfix*.zip" "$tmp_dir/fusionfix.json"); then
        echo "  [WARNING] Could not resolve FusionFix release from GitHub." >&2
        return 1
    fi
    if [[ "${#ff_meta[@]}" -lt 3 ]]; then
        echo "  [WARNING] Unexpected FusionFix release response." >&2
        return 1
    fi

    local ff_tag="${ff_meta[0]}"
    local ff_name="${ff_meta[1]}"
    local ff_url="${ff_meta[2]}"

    echo "  Release: $ff_tag ($ff_name)"
    curl -fsSL -H "User-Agent: ${USER_AGENT}" "$ff_url" -o "$tmp_dir/$ff_name"

    python3 - "$tmp_dir/$ff_name" "$target_dir" <<'PYEOF'
import os, shutil, sys, zipfile

zip_path, dest_root = sys.argv[1], sys.argv[2]
count = 0

with zipfile.ZipFile(zip_path, "r") as zf:
    for info in zf.infolist():
        if info.is_dir():
            continue
        rel = info.filename.replace("\\", "/").lstrip("/")
        lower = rel.lower()
        if lower.startswith("gtaiv/"):
            rel = rel[len("gtaiv/"):]
        if not rel or ".." in rel.split("/"):
            continue
        target = os.path.join(dest_root, rel)
        os.makedirs(os.path.dirname(target), exist_ok=True)
        with zf.open(info, "r") as src, open(target, "wb") as dst:
            shutil.copyfileobj(src, dst)
        count += 1

if count == 0:
    print("Error: No FusionFix files were extracted.", file=sys.stderr)
    sys.exit(1)

print(f"  Installed {count} FusionFix file(s) into {dest_root}")
PYEOF
}

print_header "Grand Coop IV - Client Setup (Linux / SteamOS / Proton)"
echo "Installs the permanent one-time GrandCoopIV.asi loader into GTAIV/plugins/."
echo "Future client updates stream automatically from the server on join (no manual updates)."
echo "Targets GTA IV: The Complete Edition (1.2.0.59) - no downgrade required."

if [[ -z "$GAME_DIR" ]]; then
    DETECTED_DIR="$(detect_gta4_dir || true)"
    if [[ -n "$DETECTED_DIR" ]]; then
        echo ""
        echo "Detected GTA IV folder:"
        echo "  $DETECTED_DIR"
        if [[ "$ASSUME_YES" -eq 1 ]]; then
            GAME_DIR="$DETECTED_DIR"
        else
            read -r -p "Press Enter to use this folder, or enter another GTAIV path: " INPUT_DIR
            GAME_DIR="${INPUT_DIR:-$DETECTED_DIR}"
        fi
    else
        echo ""
        echo "Could not auto-detect your GTA IV folder."
        if [[ "$ASSUME_YES" -eq 1 ]]; then
            echo "Error: GTA IV folder not found. Re-run with --game-dir '<path to GTAIV>'." >&2
            exit 1
        fi
        read -r -p "Enter the full path to your GTAIV folder (containing GTAIV.exe): " GAME_DIR
    fi
fi

# Strip surrounding quotes if pasted
GAME_DIR="${GAME_DIR%\"}"
GAME_DIR="${GAME_DIR#\"}"
GAME_DIR="${GAME_DIR%\'}"
GAME_DIR="${GAME_DIR#\'}"

# If user pointed to the parent "Grand Theft Auto IV" directory, step into GTAIV/
if [[ -d "$GAME_DIR/GTAIV" && -f "$GAME_DIR/GTAIV/GTAIV.exe" && ! -f "$GAME_DIR/GTAIV.exe" ]]; then
    GAME_DIR="$GAME_DIR/GTAIV"
fi

if [[ -z "$GAME_DIR" || ! -d "$GAME_DIR" ]]; then
    echo "Error: Directory does not exist: $GAME_DIR" >&2
    exit 1
fi

GAME_DIR="$(cd "$GAME_DIR" && pwd)"

if [[ ! -f "$GAME_DIR/GTAIV.exe" ]]; then
    echo ""
    echo "[WARNING] GTAIV.exe was not found in: $GAME_DIR"
    if [[ "$ASSUME_YES" -eq 0 ]]; then
        read -r -p "Continue anyway? [y/N]: " CONFIRM
        if [[ ! "$CONFIRM" =~ ^[Yy]$ ]]; then
            echo "Cancelled."
            exit 1
        fi
    fi
fi

TMP_DIR="$(mktemp -d "${TMPDIR:-/tmp}/grandcoopiv-client.XXXXXX")"
trap 'rm -rf "$TMP_DIR"' EXIT

# ----------------------------------------------------------------------
# 1. Check ASI Loader (FusionFix dinput8.dll)
# ----------------------------------------------------------------------
print_step "Checking ASI Loader (dinput8.dll / FusionFix)..."
if [[ -f "$GAME_DIR/dinput8.dll" ]]; then
    echo "  dinput8.dll is already present."
else
    echo "  dinput8.dll was not found in: $GAME_DIR"
    echo "  Grand Coop IV loads via FusionFix's Ultimate ASI Loader (dinput8.dll)."
    WANT_FF=0
    if [[ "$INSTALL_FUSIONFIX" -eq 1 ]]; then
        WANT_FF=1
    elif [[ "$ASSUME_YES" -eq 0 ]]; then
        read -r -p "Download and install the latest GTAIV.EFLC.FusionFix (includes dinput8.dll)? [Y/n]: " FF_ANS
        if [[ -z "$FF_ANS" || "$FF_ANS" =~ ^[Yy]$ ]]; then
            WANT_FF=1
        fi
    fi

    if [[ "$WANT_FF" -eq 1 ]]; then
        if ! install_fusionfix "$GAME_DIR" "$TMP_DIR"; then
            echo ""
            echo "  Automatic FusionFix install failed. Install it manually from:"
            echo "    $FUSIONFIX_RELEASES_URL"
            echo "  Or drop 32-bit dinput8.dll from Ultimate ASI Loader:"
            echo "    $ASI_LOADER_RELEASES_URL"
        fi
    else
        echo ""
        echo "  To install an ASI loader manually, extract FusionFix into $GAME_DIR:"
        echo "    $FUSIONFIX_RELEASES_URL"
        echo "  Or drop 32-bit dinput8.dll from Ultimate ASI Loader into $GAME_DIR:"
        echo "    $ASI_LOADER_RELEASES_URL"
    fi
fi

# ----------------------------------------------------------------------
# 2. Install permanent one-time GrandCoopIV.asi loader into GTAIV/plugins/
# ----------------------------------------------------------------------
print_step "Installing permanent one-time GrandCoopIV.asi loader..."
PLUGINS_DIR="$GAME_DIR/plugins"
mkdir -p "$PLUGINS_DIR"

if LOCAL_ASI="$(find_local_asi)"; then
    echo "  Using local plugin: $LOCAL_ASI"
    cp "$LOCAL_ASI" "$PLUGINS_DIR/GrandCoopIV.asi"
    echo "  Installed -> $PLUGINS_DIR/GrandCoopIV.asi"
else
    echo "  Local GrandCoopIV.asi not found; fetching latest GitHub release..."
    mapfile -t GC_META < <(fetch_release_asset "$GRANDCOOP_API_URL" "grandcoopiv*.zip" "$TMP_DIR/grandcoopiv.json")
    if [[ "${#GC_META[@]}" -lt 3 ]]; then
        echo "Error: Could not resolve latest GrandCoopIV release zip from GitHub." >&2
        exit 1
    fi
    GC_TAG="${GC_META[0]}"
    GC_NAME="${GC_META[1]}"
    GC_URL="${GC_META[2]}"

    echo "  Release: $GC_TAG ($GC_NAME)"
    curl -fsSL -H "User-Agent: ${USER_AGENT}" "$GC_URL" -o "$TMP_DIR/$GC_NAME"

    python3 - "$TMP_DIR/$GC_NAME" "$PLUGINS_DIR/GrandCoopIV.asi" <<'PYEOF'
import os, shutil, sys, zipfile

zip_path, dest_asi = sys.argv[1], sys.argv[2]
found = False

with zipfile.ZipFile(zip_path, "r") as zf:
    for info in zf.infolist():
        if info.is_dir():
            continue
        base = os.path.basename(info.filename.replace("\\", "/"))
        if base.lower() == "grandcoopiv.asi":
            with zf.open(info, "r") as src, open(dest_asi, "wb") as dst:
                shutil.copyfileobj(src, dst)
            found = True
            break

if not found:
    print("Error: Could not find GrandCoopIV.asi inside downloaded archive.", file=sys.stderr)
    sys.exit(1)

print(f"  Installed -> {dest_asi}")
PYEOF
fi

# ----------------------------------------------------------------------
# 3. Create GrandCoopIV.ini (non-destructive if already present)
# ----------------------------------------------------------------------
print_step "Configuring plugins/GrandCoopIV.ini..."
INI_PATH="$PLUGINS_DIR/GrandCoopIV.ini"

if [[ -f "$INI_PATH" ]]; then
    echo "  Keeping existing config: $INI_PATH"
else
    CFG_USER="${USERNAME:-Player}"
    CFG_IP="${SERVER_IP:-127.0.0.1}"

    if [[ "$ASSUME_YES" -eq 0 ]]; then
        if [[ -z "$USERNAME" ]]; then
            read -r -p "Your co-op username [Player]: " INPUT_USER
            CFG_USER="${INPUT_USER:-Player}"
        fi
        if [[ -z "$SERVER_IP" ]]; then
            read -r -p "Server IP or hostname [127.0.0.1]: " INPUT_IP
            CFG_IP="${INPUT_IP:-127.0.0.1}"
        fi
    fi

    cat > "$INI_PATH" <<EOF
[GrandCoopIV]
ServerIP=${CFG_IP}
ServerPort=4498
Username=${CFG_USER}
AutoConnect=false
CleanWorld=true
CutsceneSync=true
PartnerHud=true
AutoFollowHost=true
DebugTelemetry=false
EOF
    echo "  Created config -> $INI_PATH (ServerIP=${CFG_IP}, Username=${CFG_USER})"
fi

# ----------------------------------------------------------------------
# 4. Steam / Proton Launch Options Reminder
# ----------------------------------------------------------------------
print_step "Important Steam / Proton launch option"
echo "  In Steam: Grand Theft Auto IV: The Complete Edition -> Properties -> Launch Options:"
echo '    WINEDLLOVERRIDES="dinput8=n,b" %command%'
echo "  Without this override, Proton will not load dinput8.dll or plugins/GrandCoopIV.asi."

# ----------------------------------------------------------------------
# 5. Final Verification Checklist
# ----------------------------------------------------------------------
print_header "Verification Checklist ($GAME_DIR)"

MISSING=0
check_file() {
    local label="$1"
    local path="$2"
    if [[ -f "$path" ]]; then
        printf '  [OK]      %s\n' "$label"
    else
        printf '  [MISSING] %s\n' "$label"
        MISSING=$((MISSING + 1))
    fi
}

check_file "GTAIV.exe (GTA IV Complete Edition)" "$GAME_DIR/GTAIV.exe"
check_file "dinput8.dll (FusionFix / Ultimate ASI Loader)" "$GAME_DIR/dinput8.dll"
check_file "plugins/GrandCoopIV.asi (permanent one-time loader)" "$PLUGINS_DIR/GrandCoopIV.asi"
check_file "plugins/GrandCoopIV.ini" "$INI_PATH"

echo ""
if [[ "$MISSING" -eq 0 ]]; then
    echo "All client files are in place! Launch GTA IV into Story Mode and press F9 to connect."
    echo "You won't need to manually update GrandCoopIV.asi -- future client updates stream"
    echo "automatically from the server on join (and hot-reload live without restarting GTA IV)."
else
    echo "$MISSING required item(s) still missing (see [MISSING] lines above)."
    echo "Once added, launch GTA IV into Story Mode and press F9 to connect."
fi
echo ""
echo "[SECURITY NOTE] Connecting downloads and loads a native client DLL from the server"
echo "into GTA IV. ONLY connect to servers run by people you completely trust."
