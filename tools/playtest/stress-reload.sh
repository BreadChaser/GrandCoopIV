#!/usr/bin/env bash
# Hot-reloads the client again and again on both running clients and stops at the first crash.
# Usage: stress-reload.sh [TIMES]   (about 9 s each)
set -euo pipefail
root="${GCIV_RIG:-/home/tony/.cache/agent-scratch/grand-coop-iv/rig}"; dll=GrandCoopIV.Client.dll
live="$root/runtime/server/client/$dll"; built="$root/build/server/client/$dll"
count() { grep -c "$1" "$root/raw/$2-plugin.log" || true; }
for i in $(seq "${1:-6}"); do
  h=$(count "hot-loaded cleanly" host); p=$(count "hot-loaded cleanly" partner)
  # Bytes after the end of a DLL are ignored by the loader but make it a new version.
  { cat "$built"; printf 'reload %s %s' "$i" "$RANDOM"; } > "$live.new"; mv "$live.new" "$live"
  for _ in $(seq 40); do
    sleep 0.5
    [[ $(count "hot-loaded cleanly" host) -gt $h && $(count "hot-loaded cleanly" partner) -gt $p ]] && break
  done
  [[ $(count "hot-loaded cleanly" host) -gt $h && $(count "hot-loaded cleanly" partner) -gt $p ]] ||
    { echo "reload $i never happened on both clients (is the rig running?)"; exit 1; }
  sleep 5
  if grep -H "CRASH:\|CRASH STACK" "$root"/raw/{host,partner}-plugin.log; then echo "crash after reload $i"; exit 1; fi
  echo "reload $i ok"
done
