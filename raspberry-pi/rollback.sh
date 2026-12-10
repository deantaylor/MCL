#!/usr/bin/env bash
set -euo pipefail
STATE="$HOME/.local/share/mcl-pi"
[ -L "$STATE/previous" ] && [ -d "$STATE/previous" ] || { echo "No previous release." >&2; exit 1; }
echo "Stop playback and save first. This rolls back the executable, not project data."
read -r -p "Continue? [y/N] " answer
[ "$answer" = y ] || exit 0
sudo systemctl stop mcl-pi.service
current="$(readlink "$STATE/current")"
previous="$(readlink "$STATE/previous")"
ln -sfn "$previous" "$STATE/current.next"
mv -Tf "$STATE/current.next" "$STATE/current"
ln -sfn "$current" "$STATE/previous"
sudo systemctl start mcl-pi.service
echo "Running $(cat "$STATE/current/revision")"
