#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/../.."
app="$PWD/dist/MCL.app"
[[ -d "$app" ]] || bash desktop-macos/app/build.sh
codesign --verify --deep --strict "$app"
stage="$(mktemp -d "$PWD/dist/.mcl-dmg.XXXXXX")"
trap 'rm -rf "$stage"' EXIT
ditto "$app" "$stage/MCL.app"
ln -s /Applications "$stage/Applications"
out="$PWD/dist/MCL-$(uname -m).dmg"
[[ ! -e "$out" ]] || { echo "Move existing $out before packaging." >&2; exit 1; }
hdiutil create -volname MCL -srcfolder "$stage" -format UDZO "$out"
echo "Created $out (local ad-hoc-signed development distribution)"
