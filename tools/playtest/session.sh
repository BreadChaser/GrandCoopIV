#!/usr/bin/env bash
# Runs inside the private namespace started by rig.sh start: overlays the game,
# starts the private server and both clients, and waits for $GCIV_RIG/stop.
set -Eeuo pipefail
root=$GCIV_RIG; game=$GCIV_GAME; here=$(cd "$(dirname "$0")" && pwd)
cd "$root"
ip link set lo up
mount --make-rprivate /
mount --bind "$game" "$game"
mount -o remount,bind,ro "$game"
x11_dir=$(mktemp -d "$root/runtime/x11.XXXXXX"); chmod 1777 "$x11_dir"
mount --bind "$x11_dir" /tmp/.X11-unix
for role in MissionHost MissionPartner; do
  mount -t overlay overlay -o "lowerdir=$game,upperdir=$root/runtime/upper/$role,workdir=$root/runtime/work/$role" "$root/$role/game"
done
ulimit -c 0
printf '%s\n' "$$" > "$root/outer-pid"
pids=()
cleanup() {
  trap - EXIT INT TERM HUP
  touch "$root/stop"
  for p in "${pids[@]}"; do kill -TERM "$p" 2>/dev/null || true; done
  python3 - "$root" <<'PY'
import os, signal, sys, time
prefix = os.fsencode(sys.argv[1]); targets = []
for ent in os.scandir('/proc'):
    if not ent.name.isdigit(): continue
    try: env = open(f'/proc/{ent.name}/environ', 'rb').read().split(b'\0')
    except OSError: continue
    if any(v.startswith(b'TEST_PROFILE=' + prefix + b'/Mission') or
           v.startswith(b'STEAM_COMPAT_DATA_PATH=' + prefix + b'/Mission') for v in env):
        targets.append(int(ent.name))
for sig in (signal.SIGTERM, signal.SIGKILL):
    for p in targets:
        try: os.kill(p, sig)
        except ProcessLookupError: pass
    time.sleep(2)
PY
  for p in "${pids[@]}"; do wait "$p" 2>/dev/null || true; done
}
trap cleanup EXIT INT TERM HUP
for r in host:MissionHost partner:MissionPartner; do
  : > "$root/raw/${r%%:*}-plugin.log"
  tail -n0 -F "$root/${r#*:}/game/plugins/GrandCoopIV.log" >> "$root/raw/${r%%:*}-plugin.log" 2>/dev/null & pids+=($!)
done
(cd "$root/runtime/server" && exec stdbuf -oL -eL ./GrandCoopIV.Server --debug-telemetry) > "$root/raw/server.log" 2>&1 & pids+=($!)
printf 'nameserver 10.0.2.3\n' > "$root/runtime/resolv.conf"
printf 'hosts: files dns\n' > "$root/runtime/nsswitch.conf"
mount --bind "$root/runtime/resolv.conf" "$(readlink -f /etc/resolv.conf)"
mount --bind "$root/runtime/nsswitch.conf" /etc/nsswitch.conf
python3 -I "$here/steam-bridge.py" inner "$root/steam.sock" >> "$root/raw/net.log" 2>&1 & pids+=($!)
# Pid of a role's real game (not its launcher stub).
game_pid() {
  local e
  for e in $(pgrep -f 'GTAIV[.]exe' | sed 's|.*|/proc/&|'); do
    grep -qz "^TEST_PROFILE=$root/$1$" "$e/environ" 2>/dev/null || continue
    tr '\0' ' ' < "$e/cmdline" | grep -q -- '-skipPatcherCheck' && { echo "${e#/proc/}"; return 0; }
  done
  return 1
}
launch() (
  role=$1; export TEST_PROFILE="$root/$role"
  export XDG_RUNTIME_DIR; XDG_RUNTIME_DIR=$(mktemp -d "$TEST_PROFILE/runtime.XXXXXX")
  printf '%s\n' "$XDG_RUNTIME_DIR" > "$TEST_PROFILE/runtime-dir"
  chmod 700 "$XDG_RUNTIME_DIR"
  export PATH="/usr/games:$PATH"; unset DISPLAY WAYLAND_DISPLAY XAUTHORITY
  export PULSE_SERVER=unix:/run/user/1000/pulse/native PULSE_PROP="application.name=$role"
  export PIPEWIRE_REMOTE=/run/user/1000/pipewire-0
  exec nice -n 10 /usr/games/gamescope --backend headless -w 960 -h 600 -r 45 --force-windows-fullscreen -- "$here/play-role.sh"
)
if [[ "${GCIV_RIG_MUTE:-1}" == "1" ]] && command -v pactl >/dev/null 2>&1; then
  (
    export PULSE_SERVER=unix:/run/user/1000/pulse/native
    while [[ ! -e "$root/stop" ]]; do
      pactl list sink-inputs 2>/dev/null | awk '
        /^Sink Input #/ { id = substr($3, 2); muted = 0; match_app = 0 }
        /Mute: yes/ { muted = 1 }
        /application\.name = "(Grand Theft Auto IV|MissionHost|MissionPartner)"/ { match_app = 1 }
        /^$/ { if (match_app && !muted && id != "") print id; id = "" }
        END { if (match_app && !muted && id != "") print id }
      ' | while read -r sid; do
        pactl set-sink-input-mute "$sid" 1 2>/dev/null || true
      done
      sleep 1
    done
  ) & pids+=($!)
fi
# Pause a role's game once Rockstar's overlay page has loaded, a few seconds after the start: without the network
# that page is a "No internet" page over the whole picture. (Ending the page instead
# signs the game out, and it starts over.) After 20 s the game is paused anyway.
# It may have loaded the copied save of the owner by then; rig.sh loads the test save once both are in.
declare -A game
hold_game() {
  local log="$root/$1/pfx/pfx/drive_c/users/steamuser/Documents/Rockstar Games/Social Club/socialclub.log" note="overlay not loaded"
  until game[$1]=$(game_pid "$1"); do [[ -e "$root/stop" ]] && exit 0; sleep 0.1; done
  for _ in $(seq 200); do
    if tr -d '\0' < "$log" 2>/dev/null | grep -q 'Finished loading Social Club UI'; then note="overlay loaded"; break; fi
    sleep 0.1
  done
  kill -STOP "${game[$1]}"; echo "$1 game up, $note, paused" >> "$root/raw/net.log"
}
# One at a time: both sign in with the same account.
until ip link show tap0 2>/dev/null | grep -q UP; do [[ -e "$root/stop" ]] && exit 1; sleep 0.1; done
launch MissionHost > "$root/raw/host-proton.log" 2>&1 & pids+=($!)
hold_game MissionHost
launch MissionPartner > "$root/raw/partner-proton.log" 2>&1 & pids+=($!)
hold_game MissionPartner
# Cut the network for good, and only then put the test saves in place.
touch "$root/net-closed"
until [[ -e "$root/net-gone" ]]; do sleep 0.1; done
ip link show tap0 >/dev/null 2>&1 && { echo "network still up" >&2; exit 1; }
for role in MissionHost MissionPartner; do
  d=$(cat "$root/$role/save-dir")
  rm -f "$d"/SGTA4*; cp "$root/test.save" "$d/SGTA412"
done
kill -CONT "${game[@]}"
echo "network cut, test saves in place" >> "$root/raw/net.log"
while [[ ! -e "$root/stop" ]]; do sleep 1; done
