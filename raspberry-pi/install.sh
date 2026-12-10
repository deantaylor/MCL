#!/usr/bin/env bash
# Install/update the shared MCL host on Raspberry Pi OS (64-bit recommended).
# Run as the normal user, not sudo. The installer uses sudo for system packages
# and service definitions only. Project data and MIDI prefs live outside releases.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
STATE="$HOME/.local/share/mcl-pi"
USER_NAME="$(id -un)"
WASM=""
DEPS=1
while [ "$#" -gt 0 ]; do
  case "$1" in
    --wasm) [ "$#" -ge 2 ] || { echo "Missing WASM path" >&2; exit 2; }; WASM="$(realpath "$2")"; shift 2 ;;
    --skip-deps) DEPS=0; shift ;;
    *) echo "Usage: bash raspberry-pi/install.sh [--wasm PATH] [--skip-deps]" >&2; exit 2 ;;
  esac
done
[ "$(uname -s)" = Linux ] || { echo "Run this installer on Raspberry Pi OS / Linux." >&2; exit 1; }
[ "$(id -u)" != 0 ] || { echo "Run as your regular user, without sudo." >&2; exit 1; }
[ -d /run/systemd/system ] || { echo "This deployment requires systemd." >&2; exit 1; }
mkdir -p "$STATE/releases" "$STATE/data" "$STATE/backups"
# A portable package produced on macOS contains this prebuilt firmware.
if [ -z "$WASM" ] && [ -s "$ROOT/mcl.wasm" ]; then WASM="$ROOT/mcl.wasm"; fi
if [ "$DEPS" = 1 ]; then
  sudo apt-get update
  sudo apt-get install -y --no-install-recommends git build-essential python3 nodejs libasound2-dev alsa-utils pkg-config ca-certificates perl
  if [ -z "$WASM" ]; then sudo apt-get install -y --no-install-recommends clang lld; fi
  if ! command -v serialoscd >/dev/null 2>&1; then
    # Prefer the distro package if it exists. Otherwise follow monome's
    # documented source installation, with all dependencies installed.
    if apt-cache show serialosc >/dev/null 2>&1; then
      sudo apt-get install -y serialosc
    else
      sudo apt-get install -y liblo-dev libudev-dev libavahi-compat-libdnssd-dev libuv1-dev
      (
        TMP="$(mktemp -d)"
        trap 'rm -rf "$TMP"' EXIT
        git clone --depth 1 https://github.com/monome/libmonome.git "$TMP/libmonome"
        cd "$TMP/libmonome"
        # Examples (including test_arc) are not needed by serialosc.
        # Newer compilers can reject their warnings under upstream -Werror.
        # Keep the library and protocol modules; omit only example programs.
        sed -i '/^[[:space:]]*# win32 doesn.t have nanosleep()/,+2d' wscript
        ./waf configure
        ./waf
        sudo ./waf install
        sudo ldconfig
        git clone --depth 1 --recurse-submodules https://github.com/monome/serialosc.git "$TMP/serialosc"
        cd "$TMP/serialosc"
        PKG_CONFIG_PATH="/usr/local/lib/pkgconfig:/usr/local/lib/aarch64-linux-gnu/pkgconfig:${PKG_CONFIG_PATH:-}" ./waf configure
        ./waf
        sudo ./waf install
        sudo ldconfig
      )
    fi
  fi
fi
command -v serialoscd >/dev/null || { echo "serialoscd missing; rerun without --skip-deps." >&2; exit 1; }
NODE="$(command -v node)"
"$NODE" -e 'if (+process.versions.node.split(".")[0] < 18) { console.error("Node 18+ required"); process.exit(1) }'
if [ -z "$WASM" ]; then
  # The compiler output is portable; the existing build is shared with macOS.
  # Limit parallelism to avoid exhausting RAM on smaller Pis.
  (cd "$ROOT"; MCL_WASM_JOBS="${MCL_WASM_JOBS:-2}" bash desktop-macos/build-wasm.sh)
  WASM="$ROOT/build_wasm/mcl.wasm"
fi
[ -s "$WASM" ] || { echo "WASM missing: $WASM" >&2; exit 1; }
# Validate required exports before replacing the running installation.
"$NODE" --input-type=module - "$WASM" <<'JS'
import fs from 'node:fs';
const m = new WebAssembly.Module(fs.readFileSync(process.argv[2]));
const names = new Set(WebAssembly.Module.exports(m).map(x=>x.name));
for (const name of ['memory','mcl_setup','mcl_tick_gui','mcl_monome_enable','mcl_monome_grid_state','mcl_monome_seq_key','mcl_monome_quantize_pending']) {
  if (!names.has(name)) throw Error('Incompatible firmware; missing '+name);
}
JS
REV="$(git -C "$ROOT" rev-parse --short=12 HEAD 2>/dev/null || { if [ -f "$ROOT/revision" ]; then cat "$ROOT/revision"; else printf local; fi; })"
RELEASE="$(mktemp -d "$STATE/releases/$REV.XXXXXX")"
trap 'rm -rf "$RELEASE"' EXIT
mkdir "$RELEASE/host"
for file in server.mjs worker.mjs runtime.mjs midi-stream.mjs monome.mjs panel.html; do
  cp "$ROOT/desktop-macos/$file" "$RELEASE/host/$file"
done
cp "$WASM" "$RELEASE/mcl.wasm"
cp "$ROOT/raspberry-pi/configure-midi.py" "$RELEASE/configure-midi.py"
printf '%s\n' "$REV" > "$RELEASE/revision"
c++ -std=c++17 -O2 -Wall -Wextra -pthread "$ROOT/raspberry-pi/alsa-midi-bridge.cpp" -lasound -o "$RELEASE/alsa-midi-bridge"
for file in "$RELEASE"/host/*.mjs; do "$NODE" --check "$file"; done
# Register the daemon under the regular user, not root. Avoid duplicating an
# existing distro serialosc service. ALSA and FTDI access via service groups.
SERIAL="$(command -v serialoscd)"
if systemctl cat serialoscd.service >/dev/null 2>&1; then
  sudo systemctl enable --now serialoscd.service
elif systemctl cat serialosc.service >/dev/null 2>&1; then
  sudo systemctl enable --now serialosc.service
elif systemctl --user is-active --quiet serialoscd.service || systemctl --user is-active --quiet serialosc.service; then
  echo "Using existing user serialosc service. Ensure it starts at boot."
else
  sudo tee /etc/systemd/system/mcl-pi-serialosc.service >/dev/null <<UNIT
[Unit]
Description=Monome serialosc for MCL

[Service]
Type=simple
User=$USER_NAME
SupplementaryGroups=dialout
Environment="HOME=$HOME"
ExecStart="$SERIAL"
Restart=on-failure
RestartSec=3

[Install]
WantedBy=multi-user.target
UNIT
  sudo systemctl daemon-reload
  sudo systemctl enable --now mcl-pi-serialosc.service
fi
# Allow the regular SSH user to list/select MIDI ports and use the grid.
sudo usermod -aG audio,dialout "$USER_NAME"
# First-time MIDI selection. A freshly added group may require a new SSH login.
if [ ! -s "$STATE/midi-preferences.json" ]; then
  if [ -t 0 ]; then
    sudo -u "$USER_NAME" python3 "$RELEASE/configure-midi.py" --bridge "$RELEASE/alsa-midi-bridge" --prefs "$STATE/midi-preferences.json" || true
  fi
fi
# Stop only after the new code has compiled. Backup saved project data before
# switching releases. Keep previous binaries for rollback.
if systemctl is-active --quiet mcl-pi.service; then
  sudo systemctl stop mcl-pi.service
fi
if [ -n "$(ls -A "$STATE/data")" ]; then
  BACKUP="$STATE/backups/$(date -u +%Y%m%dT%H%M%SZ)-$REV-$$.tar.gz"
  tar -C "$STATE" -czf "$BACKUP" data
fi
if [ -L "$STATE/current" ]; then
  ln -sfn "$(readlink "$STATE/current")" "$STATE/previous"
fi
ln -sfn "$RELEASE" "$STATE/current.next"
mv -Tf "$STATE/current.next" "$STATE/current"
# Do not delete the activated release on subsequent service/config errors.
trap - EXIT
sudo tee /etc/systemd/system/mcl-pi.service >/dev/null <<UNIT
[Unit]
Description=MCL Machinedrum and Monome host
After=sound.target mcl-pi-serialosc.service serialoscd.service serialosc.service

[Service]
Type=simple
User=$USER_NAME
SupplementaryGroups=audio dialout
Environment="HOME=$HOME"
Environment=MCL_PI=1
Environment=MCL_MONOME=1
Environment=MCL_ENCDR=0
Environment=MCL_COREMIDI=auto
Environment="MCL_MIDI_BRIDGE=$STATE/current/alsa-midi-bridge"
Environment="MCL_MIDI_PREFS=$STATE/midi-preferences.json"
Environment=MCL_HTTP_PORT=8765
EnvironmentFile=-$STATE/environment
WorkingDirectory=$STATE/current
ExecStart="$NODE" "$STATE/current/host/server.mjs" "$STATE/current/mcl.wasm" "$STATE/data"
Restart=on-failure
RestartSec=3
KillMode=mixed
TimeoutStopSec=15

[Install]
WantedBy=multi-user.target
UNIT
sudo systemctl daemon-reload
if [ -s "$STATE/midi-preferences.json" ]; then
  sudo systemctl enable --now mcl-pi.service
  sleep 1
  sudo systemctl is-active --quiet mcl-pi.service || { sudo journalctl -u mcl-pi.service -n 40 --no-pager; exit 1; }
else
  echo "No MIDI ports configured. Log out/in if needed, then run:"
  echo "bash raspberry-pi/midi.sh"
  echo "sudo systemctl enable --now mcl-pi.service"
fi
echo "Installed $REV in $STATE/current"
echo "Data: $STATE/data"
echo "Logs: journalctl -u mcl-pi.service -f"
echo "Optional UI (SSH tunnel): ssh -L 8765:127.0.0.1:8765 user@raspberrypi.local"
