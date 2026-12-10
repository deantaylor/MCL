#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/../.."
repo="$PWD"
out="${1:-$repo/dist/MCL.app}"
if [[ "$out" != /* ]]; then out="$repo/$out"; fi
[[ "$out" == *.app ]] || { echo "Output must end in .app" >&2; exit 1; }
command -v node >/dev/null || { echo "Install Node first" >&2; exit 1; }
node_path="$(node -p 'process.execPath')"
node -e 'if (+process.versions.node.split(".")[0] < 22) process.exit(1)' || { echo "Node 22 or newer required" >&2; exit 1; }
# A stale firmware binary silently disables optional surface exports.
if [[ ! -f build_wasm/mcl.wasm ]] || [[ -n "$(find src desktop-macos/font-compat -type f -newer build_wasm/mcl.wasm -print -quit)" ]]; then
  bash desktop-macos/build-wasm.sh
fi
node --input-type=module -e 'import fs from "node:fs";const names=new Set(WebAssembly.Module.exports(new WebAssembly.Module(fs.readFileSync("build_wasm/mcl.wasm"))).map(x=>x.name));for(const n of ["mcl_perf_delta","mcl_surface_mixer_track","mcl_surface_render","mcl_surface_right_labels","mcl_surface_fx_delta","mcl_monome_row","mcl_monome_cell","mcl_monome_seq_focus","mcl_monome_seq_key","mcl_monome_grid_state","mcl_monome_grid_press","mcl_monome_enable","mcl_monome_seq_page","mcl_desktop_shutdown_devices"]){if(!names.has(n)){console.error("Firmware missing "+n+"; run bash desktop-macos/build-wasm.sh");process.exit(1)}}'
mkdir -p "$(dirname "$out")"
stage="$(mktemp -d "$(dirname "$out")/.mcl-app.XXXXXX")"
trap 'rm -rf "$stage"' EXIT
bundle="$stage/MCL.app"
res="$bundle/Contents/Resources"
mkdir -p "$bundle/Contents/MacOS" "$res/host"
cp "$node_path" "$res/node"
chmod +x "$res/node"
cp build_wasm/mcl.wasm "$res/mcl.wasm"
for f in server.mjs worker.mjs runtime.mjs midi-stream.mjs monome.mjs panel.html; do
  cp "desktop-macos/$f" "$res/host/$f"
done
clang++ -std=c++17 -O2 desktop-macos/coremidi-bridge.cpp -framework CoreMIDI -framework CoreAudio -framework CoreFoundation -o "$res/host/coremidi-bridge"
if [[ "${MCL_SKIP_ENCDR:-0}" != 1 ]]; then
  command -v cargo >/dev/null || { echo "Install Rust or set MCL_SKIP_ENCDR=1" >&2; exit 1; }
  cargo build --release --manifest-path desktop-macos/encdr/Cargo.toml
  mkdir -p "$res/host/encdr/target/release"
  cp desktop-macos/encdr/target/release/mcl-encdr "$res/host/encdr/target/release/"
fi
swiftc -O -framework AppKit -framework WebKit desktop-macos/app/main.swift desktop-macos/app/ProjectStore.swift -o "$bundle/Contents/MacOS/MCL"
cp desktop-macos/app/Info.plist "$bundle/Contents/Info.plist"
# Render the original MCL logo into a native macOS icon.
swiftc -O -framework AppKit desktop-macos/app/icon.swift -o "$stage/render-icon"
"$stage/render-icon" "$repo/docs/manual/assets/images/mcl_logo_black_short.png" "$stage/MCL.iconset"
iconutil -c icns "$stage/MCL.iconset" -o "$res/MCL.icns"
# A copied Homebrew Node may have non-system dylib dependencies. Local
# development builds can use installed dependencies; distribution cannot.
otool -L "$res/node"
codesign --force --deep --sign - "$bundle"
codesign --verify --deep --strict "$bundle"
if [[ -e "$out" ]]; then
  backup="$out.previous-$(date +%Y%m%d-%H%M%S)-$"
  mv "$out" "$backup"
fi
mv "$bundle" "$out"
echo "Built $out"
echo "Open with: open \"$out\""
