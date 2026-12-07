#!/usr/bin/env bash
# Build the original upstream firmware to portable WebAssembly, without wamrc.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
cd "$ROOT"
export MCL_WASM_INSTALL=0
export MCL_CLANGXX="${MCL_CLANGXX:-$(command -v clang++)}"
export MCL_CLANG="${MCL_CLANG:-$(command -v clang)}"
# Derive a temporary script alongside the upstream script so its relative
# paths and compile flags remain intact. Fail closed if upstream changes.
TMP="$(mktemp "$ROOT/tools/.desktop-wasm.XXXXXX")"
trap 'rm -f "$TMP"' EXIT
python3 - "$TMP" <<'PY'
import pathlib, sys
s = pathlib.Path("tools/build_mcl_wasm.sh").read_text()
def replace(old, new):
    global s
    if s.count(old) != 1:
        raise SystemExit("Upstream build script changed: " + old)
    s = s.replace(old, new)
replace('CC="${LLVM}/bin/clang"', 'CC="$MCL_CLANG"')
replace('CXX="${LLVM}/bin/clang++"', 'CXX="$MCL_CLANGXX"')
replace('[ -x "${WAMRC}" ] || { echo "wamrc not found at ${WAMRC}"; exit 1; }', ': # portable build does not require wamrc')
marker = 'echo "[mcl-wasm] AOT compile → ${AOT}"'
if s.count(marker) != 1:
    raise SystemExit("Upstream AOT boundary changed")
s = s.split(marker)[0] + '''
cp "${WASM}" "${PACKAGE_WASM}"
cp "${SPEC_SRC}" "${PACKAGE_SPEC}"
echo "Portable WASM: ${PACKAGE_WASM}"
'''
# V8 and other standard WASM engines require exported linear memory.
replace('-Wl,--export-dynamic', '-Wl,--export-dynamic -Wl,--export-memory')
pathlib.Path(sys.argv[1]).write_text(s)
PY
bash "$TMP"
