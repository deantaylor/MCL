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
[[ -f build_wasm/mcl.wasm ]] || bash desktop-macos/build-wasm.sh
mkdir -p "$(dirname "$out")"
stage="$(mktemp -d "$(dirname "$out")/.mcl-app.XXXXXX")"
trap 'rm -rf "$stage"' EXIT
bundle="$stage/MCL.app"
res="$bundle/Contents/Resources"
mkdir -p "$bundle/Contents/MacOS" "$res/host"
cp "$node_path" "$res/node"
chmod +x "$res/node"
cp build_wasm/mcl.wasm "$res/mcl.wasm"
for f in server.mjs worker.mjs runtime.mjs midi-stream.mjs panel.html; do
  cp "desktop-macos/$f" "$res/host/$f"
done
clang++ -std=c++17 -O2 desktop-macos/coremidi-bridge.cpp -framework CoreMIDI -framework CoreAudio -framework CoreFoundation -o "$res/host/coremidi-bridge"
if [[ "${MCL_SKIP_ENCDR:-0}" != 1 ]]; then
  command -v cargo >/dev/null || { echo "Install Rust or set MCL_SKIP_ENCDR=1" >&2; exit 1; }
  cargo build --release --manifest-path desktop-macos/encdr/Cargo.toml
  mkdir -p "$res/host/encdr/target/release"
  cp desktop-macos/encdr/target/release/mcl-encdr "$res/host/encdr/target/release/"
fi
swiftc -O -framework AppKit -framework WebKit desktop-macos/app/main.swift -o "$bundle/Contents/MacOS/MCL"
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
  backup="$out.previous"
  [[ ! -e "$backup" ]] || { echo "Remove or rename $backup first" >&2; exit 1; }
  mv "$out" "$backup"
fi
mv "$bundle" "$out"
echo "Built $out"
echo "Open with: open \"$out\""
