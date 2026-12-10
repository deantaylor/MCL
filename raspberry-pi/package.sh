#!/usr/bin/env bash
# Build the portable firmware on your Mac and package a Pi-ready installer.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
cd "$ROOT"
bash desktop-macos/build-wasm.sh
REV="$(git rev-parse --short=12 HEAD)"
OUT="$ROOT/dist/MCL-Pi-$REV.tar.gz"
TMP="$(mktemp -d)"
trap 'rm -rf "$TMP"' EXIT
BUNDLE="$TMP/MCL-Pi-$REV"
mkdir -p "$BUNDLE/desktop-macos" "$BUNDLE/raspberry-pi" "$ROOT/dist"
cp build_wasm/mcl.wasm "$BUNDLE/mcl.wasm"
printf '%s\n' "$REV" > "$BUNDLE/revision"
for file in server.mjs worker.mjs runtime.mjs midi-stream.mjs monome.mjs panel.html; do
  cp "desktop-macos/$file" "$BUNDLE/desktop-macos/$file"
done
cp raspberry-pi/install.sh raspberry-pi/midi.sh raspberry-pi/rollback.sh raspberry-pi/configure-midi.py raspberry-pi/alsa-midi-bridge.cpp raspberry-pi/README.md "$BUNDLE/raspberry-pi/"
tar -C "$TMP" -czf "$OUT" "MCL-Pi-$REV"
echo "Portable Pi bundle: $OUT"
