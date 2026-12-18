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
launch MissionHost > "$root/raw/host-proton.log" 2>&1 & pids+=($!)
for _ in $(seq 1 40); do [[ -s "$root/MissionHost/display" ]] && break; sleep 0.25; done
launch MissionPartner > "$root/raw/partner-proton.log" 2>&1 & pids+=($!)
while [[ ! -e "$root/stop" ]]; do sleep 1; done
