#!/usr/bin/env bash
set -euo pipefail
STATE="$HOME/.local/share/mcl-pi"
[ -x "$STATE/current/alsa-midi-bridge" ] || { echo "Run install.sh first." >&2; exit 1; }
python3 "$STATE/current/configure-midi.py" --bridge "$STATE/current/alsa-midi-bridge" --prefs "$STATE/midi-preferences.json" "$@"
