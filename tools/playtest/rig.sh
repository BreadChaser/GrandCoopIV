#!/usr/bin/env bash
# Private two-client GTA IV playtest rig (Linux + Proton + headless gamescope).
# Runs a Mission Host and a Mission Partner in a private user/mount/net namespace
# against a private server on loopback UDP/4500. The installed game stays a
# read-only overlay lower layer; saves are copied, never written back.
#
#   rig.sh build              build dev payload/loader/server from GCIV_SRC
#   rig.sh prepare SAVE       make fresh profiles that start from SAVE
#   rig.sh up                 launch server + both clients in the background, wait until both are in
#   rig.sh start              the same in the foreground (used by up)
#   rig.sh key ROLE ARGS...   xdotool into a client (key/keydown/keyup/type...)
#   rig.sh hold ROLE SECS KEY...  hold keys down for SECS (needed for hotkeys)
#   rig.sh fire ROLE [N]      aim (auto-lock) and fire N shots
#   rig.sh answer ROLE        click Answer on an incoming phone call
#   rig.sh save NAME          save the Host's game and keep it as checkpoints/rig/NAME.save
#   rig.sh shot ROLE LABEL    screenshot -> $GCIV_RIG/captures/ROLE-LABEL.png
#   rig.sh again SAVE         stop, clean, prepare SAVE and up, with the current build
#   rig.sh load               both running games load the test save again (no new start, no new sign-in)
#   rig.sh look [LABEL]       both screens in one picture + the new log lines
#   rig.sh status             running state and last log lines
#   rig.sh stop               stop clients and server
#   rig.sh clean              stop and delete profiles/runtime (keeps raw/ captures/)
#
# ROLE is MissionHost or MissionPartner. See tools/playtest/README.md.
set -Eeuo pipefail
here=$(cd "$(dirname "$0")" && pwd)
export GCIV_RIG=${GCIV_RIG:-/home/tony/.cache/agent-scratch/grand-coop-iv/rig}
export GCIV_SRC=${GCIV_SRC:-$(cd "$here/../.." && pwd)}
# The owned Steam install (1.2.0.59, the build players run) and its Proton prefix. Both are only copied
# or mounted read-only. slirp4netns lets the Rockstar launcher sign in; it is killed for good before a test save is in place, so
# a test save can never reach the owner's cloud saves.
GCIV_STEAM=${GCIV_STEAM:-/home/tony/.steam/debian-installation}
export GCIV_STEAM GCIV_GAME=${GCIV_GAME:-$GCIV_STEAM/steamapps/common/Grand Theft Auto IV/GTAIV}
GCIV_PREFIX=${GCIV_PREFIX:-$GCIV_STEAM/steamapps/compatdata/12210}
# From `apt-get download slirp4netns libslirp0`, unpacked with dpkg -x (no install needed).
GCIV_SLIRP=${GCIV_SLIRP:-/home/tony/.local/share/grand-coop-iv/playtests/slirp}
GCIV_RIG_MAX_MIN=${GCIV_RIG_MAX_MIN:-90}
root=$GCIV_RIG

die() { echo "rig: $*" >&2; exit 1; }
role_ok() { [[ "${1:-}" == MissionHost || "${1:-}" == MissionPartner ]] || die "ROLE must be MissionHost or MissionPartner"; }
outer() { [[ -s "$root/outer-pid" ]] || die "rig is not running"; cat "$root/outer-pid"; }
in_ns() { local pid; pid=$(outer); nsenter -t "$pid" --user --mount --net --preserve-credentials "$@"; }

# The Social Club profile folder that holds a role's saves.
save_dir_of() {
  local d
  d=$(find "$root/$1/pfx/pfx/drive_c/users/steamuser/Documents/Rockstar Games/GTA IV/Profiles" -mindepth 1 -maxdepth 1 -type d | head -n1)
  [[ -n "$d" ]] || die "no GTA IV profile in the copied prefix; start the Steam game once first"
  echo "$d"
}

cmd_build() {
  local out="$root/build"; mkdir -p "$out/server/client"
  local cxx=(nice -n 10 i686-w64-mingw32-g++ -O2 -s -ffunction-sections -fdata-sections -Wl,--gc-sections
             -std=c++17 -Wall -Wextra -static -static-libgcc -static-libstdc++ -I"$GCIV_SRC/src")
  "${cxx[@]}" -shared -DGCIV_PAYLOAD_DLL -DGCIV_DEV_TELEMETRY -DGCIV_VEHICLE_PHYSICS_TEST -DGCIV_PLAYTEST \
    "$GCIV_SRC/src/client/payload_main.cpp" -o "$out/server/client/GrandCoopIV.Client.dll" -lws2_32 -luser32 -lversion & local payload=$!
  "${cxx[@]}" -shared "$GCIV_SRC/src/client/loader_main.cpp" -o "$out/GrandCoopIV.asi" -lws2_32 -lwinhttp -luser32 & local loader=$!
  nice -n 10 g++ -O2 -std=c++17 -Wall -Wextra -I"$GCIV_SRC/src" "$GCIV_SRC/src/server/main.cpp" -o "$out/server/GrandCoopIV.Server" & local server=$!
  local failed=0
  wait "$payload" || failed=1; wait "$loader" || failed=1; wait "$server" || failed=1
  [[ $failed == 0 ]] || die "build failed"
  git -C "$GCIV_SRC" rev-parse HEAD > "$out/source-rev.txt" 2>/dev/null || true
  echo "built from $GCIV_SRC into $out"
}

cmd_prepare() {
  local save=${1:?usage: rig.sh prepare SAVE}
  [[ -f "$save" ]] || die "no save at $save"
  [[ ! -e "$root/run-active" ]] || die "rig is running; stop it first"
  [[ -f "$root/build/GrandCoopIV.asi" ]] || die "run rig.sh build first"
  [[ ! -e "$root/MissionHost" && ! -e "$root/runtime" ]] || die "old profiles exist; run rig.sh clean first"
  mkdir -p "$root/raw" "$root/captures"
  cp "$save" "$root/test.save"
  for role in MissionHost MissionPartner; do
    mkdir -p "$root/$role/game" "$root/$role/pfx" "$root/runtime/upper/$role/plugins" "$root/runtime/work/$role"
    cp -a "$GCIV_PREFIX/." "$root/$role/pfx/"
    # The real saves stay in the copy until the network gate is closed (session.sh swaps them).
    save_dir_of "$role" > "$root/$role/save-dir"
    # session.sh waits for a line in this run's log, not in the copied one.
    rm -f "$root/$role/pfx/pfx/drive_c/users/steamuser/Documents/Rockstar Games/Social Club/socialclub.log"
    cp "$root/build/GrandCoopIV.asi" "$root/runtime/upper/$role/plugins/GrandCoopIV.asi"
    local user=RigHost; [[ $role == MissionPartner ]] && user=RigPartner
    cat > "$root/runtime/upper/$role/plugins/GrandCoopIV.ini" <<INI
[GrandCoopIV]
ServerIP=127.0.0.1
ServerPort=4500
Username=$user
AutoConnect=true
CleanWorld=true
CutsceneSync=true
PartnerHud=true
AutoFollowHost=true
DebugTelemetry=true
INI
  done
  mkdir -p "$root/runtime/server/client"
  cp "$root/build/server/GrandCoopIV.Server" "$root/runtime/server/"
  cp "$root/build/server/client/GrandCoopIV.Client.dll" "$root/runtime/server/client/"
  cat > "$root/runtime/server/GrandCoopIV.Server.ini" <<'INI'
[Server]
Port=4500
MaxPlayers=2
ServerName=rig-private
HostUsername=RigHost
PreferLocalhostHost=true
AutoAssignFirstHost=true
AllowLiveHostSwap=false
DebugTelemetry=true
ClientPayloadPath=client/GrandCoopIV.Client.dll
INI
  printf '%s\n' "$save" > "$root/raw/save-source.txt"
  echo "prepared profiles from $save"
}

cmd_start() {
  [[ -d "$root/runtime" ]] || die "run rig.sh prepare first"
  [[ ! -e "$root/run-active" ]] || die "already running"
  rm -f "$root/stop" "$root/outer-pid" "$root/net-gone" "$root"/Mission*/display
  # pick up the latest `build` payload (prepare only copied the one it saw)
  [[ -f "$root/build/server/client/GrandCoopIV.Client.dll" ]] &&
    cp "$root/build/server/client/GrandCoopIV.Client.dll" "$root/runtime/server/client/"
  touch "$root/run-active"
  local session_pid watchdog_pid bridge_pid
  local net_pid
  rm -f "$root/net-closed"; : > "$root/raw/net.log"
  python3 -I "$here/steam-bridge.py" outer "$root/steam.sock" >> "$root/raw/net.log" 2>&1 & bridge_pid=$!
  unshare --user --map-root-user --mount --net --fork "$here/session.sh" > "$root/raw/session.out" 2>&1 & session_pid=$!
  (sleep $((GCIV_RIG_MAX_MIN * 60)); touch "$root/stop") & watchdog_pid=$!
  trap 'touch "$root/stop"' INT TERM HUP
  until [[ -s "$root/outer-pid" ]]; do kill -0 "$session_pid" 2>/dev/null || die "session failed; see raw/session.out"; sleep 0.1; done
  local ns; ns=/proc/$(cat "$root/outer-pid")/ns
  LD_LIBRARY_PATH="$GCIV_SLIRP/usr/lib/x86_64-linux-gnu" "$GCIV_SLIRP/usr/bin/slirp4netns" --configure --mtu=1500 \
    --disable-host-loopback --userns-path="$ns/user" --netns-type=path "$ns/net" tap0 >> "$root/raw/net.log" 2>&1 & net_pid=$!
  (until [[ -e "$root/net-closed" || -e "$root/stop" ]]; do sleep 0.2; done
   kill -KILL "$net_pid" 2>/dev/null; touch "$root/net-gone") &
  while [[ ! -e "$root/stop" ]] && kill -0 "$session_pid" 2>/dev/null; do sleep 1; done
  touch "$root/stop"; wait "$session_pid" 2>/dev/null || true
  kill "$watchdog_pid" "$bridge_pid" 2>/dev/null || true
  rm -f "$root/run-active" "$root/outer-pid"
  echo "rig stopped"
}

# Start in the background as its own systemd user service (an agent's or terminal's exit must not
# end the run) and wait until both players are in the session.
cmd_up() {
  [[ ! -e "$root/run-active" ]] || die "already running"
  rm -f "$root"/raw/*-plugin.log
  systemctl --user reset-failed gciv-rig 2>/dev/null || true
  systemd-run --user --quiet --collect --unit=gciv-rig -p TimeoutStopSec=30 \
    -E PATH="$PATH" -E GCIV_RIG="$root" -E GCIV_SRC="$GCIV_SRC" -E GCIV_STEAM="$GCIV_STEAM" -E GCIV_GAME="$GCIV_GAME" \
    -E GCIV_RIG_MAX_MIN="$GCIV_RIG_MAX_MIN" bash "$here/rig.sh" start
  local t0=$SECONDS
  sleep 3
  until grep -qs Welcome "$root/raw/host-plugin.log" && grep -qs Welcome "$root/raw/partner-plugin.log"; do
    [[ -e "$root/run-active" ]] || die "the rig ended; see raw/session.out and journalctl --user -u gciv-rig"
    ! grep -qs 'Auth window failed to load' "$root"/Mission*/pfx/pfx/drive_c/users/steamuser/Documents/"Rockstar Games"/Launcher/launcher.log ||
      die "the Rockstar sign-in page did not load"
    (( SECONDS - t0 < 240 )) || die "no session after 240 s; see raw/net.log and the captures"
    sleep 1
  done
  sleep 6; cmd_load
  echo "both players in after $((SECONDS - t0)) s"
}

# The games loaded a copy of the owner's save while they were still online (session.sh): load the test save, the
# only one left, from the pause menu: Game (left of Map), Load, the save, yes.
cmd_load() { load_test_save MissionHost & load_test_save MissionPartner & wait; sleep 20; }
load_test_save() {
  local k
  cmd_key "$1" key Escape; sleep 2
  for k in Left Return Return Return Return; do cmd_key "$1" key "$k"; sleep 1; done
}

cmd_key() {
  role_ok "${1:-}"; local role=$1; shift
  # The game polls key state, so an instant xdotool tap is often missed: turn taps into short holds.
  if [[ "${1:-}" == key ]]; then
    shift
    for k in "$@"; do cmd_key "$role" keydown "$k"; sleep 0.15; cmd_key "$role" keyup "$k"; sleep 0.1; done
    return
  fi
  if [[ "${1:-}" == click ]]; then
    shift
    for b in "$@"; do cmd_key "$role" mousedown "$b"; sleep 0.15; cmd_key "$role" mouseup "$b"; sleep 0.1; done
    return
  fi
  local display; display=$(cat "$root/$role/display")
  in_ns env DISPLAY=":$display" XAUTHORITY=/dev/null bash -c '
    w=$(xdotool search --onlyvisible --name "Grand Theft Auto IV" 2>/dev/null | tail -n1 || true)
    [[ -n "$w" ]] && xdotool windowfocus --sync "$w" 2>/dev/null || true
    exec xdotool "$@"' bash "$@"
}

cmd_hold() {
  role_ok "${1:-}"; local role=$1 secs=${2:?seconds}; shift 2
  cmd_key "$role" keydown "$@"; sleep "$secs"; cmd_key "$role" keyup "$@"
}

# Aim (right mouse, auto-locks onto the nearest enemy) and fire N times.
cmd_fire() {
  role_ok "${1:-}"; local role=$1 shots=${2:-5}
  cmd_key "$role" mousedown 3; sleep 0.8
  for _ in $(seq 1 "$shots"); do cmd_key "$role" mousedown 1; sleep 0.35; cmd_key "$role" mouseup 1; sleep 0.25; done
  cmd_key "$role" mouseup 3
}

# Click the phone's Answer soft key (bottom right). Keyboard keys do not answer calls.
cmd_answer() {
  role_ok "${1:-}"; local role=$1
  cmd_key "$role" mousemove 775 588; sleep 0.2
  cmd_key "$role" mousedown 1; sleep 0.2; cmd_key "$role" mouseup 1
}

# Save the Host's game to slot 1 through GTA's own save menu (Ctrl+F3 opens it) and copy
# the written file to checkpoints/rig/NAME.save, ready for `prepare`.
cmd_save() {
  local name=${1:?usage: rig.sh save NAME}
  local dir; dir=$(save_dir_of MissionHost)
  local stamp; stamp=$(mktemp); sleep 1
  cmd_hold MissionHost 0.6 ctrl+F3; sleep 3
  cmd_key MissionHost key Return; sleep 2
  cmd_key MissionHost key Return; sleep 8
  local newest; newest=$(find "$dir" -name 'SGTA4*' -newer "$stamp" -printf '%T@ %p\n' | sort -n | tail -n1 | cut -d' ' -f2-)
  rm -f "$stamp"
  [[ -n "$newest" ]] || die "no new save was written (is a mission or cutscene running?)"
  local out=/home/tony/.local/share/grand-coop-iv/playtests/checkpoints/rig
  mkdir -p "$out"; cp "$newest" "$out/$name.save"
  echo "saved -> $out/$name.save"
}

cmd_shot() {
  role_ok "${1:-}"; local role=$1 label=${2:?label}
  local rt; rt=$(cat "$root/$role/runtime-dir")
  mkdir -p "$root/captures"
  in_ns env XDG_RUNTIME_DIR="$rt" GAMESCOPE_WAYLAND_DISPLAY=gamescope-0 \
    timeout 10 /usr/games/gamescopectl screenshot "$root/captures/$role-$label.png"
  echo "$root/captures/$role-$label.png"
}

# Restart both games from a save with the current build: rig.sh again SAVE
cmd_again() {
  [[ ! -e "$root/run-active" ]] || cmd_stop
  cmd_clean > /dev/null
  cmd_prepare "$1"
  (cmd_up) && return
  # The sign-in page sometimes fails to load (network): one fresh try, never more.
  cmd_stop; cmd_clean > /dev/null
  cmd_prepare "$1"
  cmd_up
}

cmd_look() { python3 "$here/look.py" "$@"; }

cmd_status() {
  if [[ -e "$root/run-active" ]]; then echo "running (outer pid $(cat "$root/outer-pid" 2>/dev/null || echo ?))"; else echo "not running"; fi
  for f in host-plugin partner-plugin server; do
    [[ -f "$root/raw/$f.log" ]] && { echo "--- $f"; tail -n 5 "$root/raw/$f.log"; }
  done
}

cmd_stop() {
  touch "$root/stop"
  for _ in $(seq 1 30); do [[ -e "$root/run-active" ]] || break; systemctl --user --quiet is-active gciv-rig || rm -f "$root/run-active"; sleep 1; done
  [[ -e "$root/run-active" ]] && die "still running after 30 s" || echo "stopped"
}

cmd_clean() {
  [[ -e "$root/run-active" ]] && cmd_stop
  # overlay work dirs are left mode 000 by the namespace root; delete them as that root
  unshare --user --map-root-user rm -rf "$root/MissionHost" "$root/MissionPartner" "$root/runtime" "$root/stop"
  echo "profiles removed; logs in $root/raw, screenshots in $root/captures"
}

c=${1:-}; shift || true
case "$c" in
  build|prepare|again|load|up|start|key|hold|fire|answer|save|shot|look|status|stop|clean) "cmd_$c" "$@" ;;
  *) sed -n '2,24p' "$0"; exit 1 ;;
esac
