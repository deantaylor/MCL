#!/usr/bin/env bash
# Build the original upstream firmware to portable WebAssembly, without wamrc.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
cd "$ROOT"
export MCL_WASM_INSTALL=0
# Prefer Homebrew LLVM and LLD over Apple Clang when available.
if [ "$(uname -s)" = Darwin ] && command -v brew >/dev/null 2>&1; then
    for formula in lld llvm; do
        prefix="$(brew --prefix "$formula" 2>/dev/null || true)"
        if [ -n "$prefix" ] && [ -d "$prefix/bin" ]; then
            export PATH="$prefix/bin:$PATH"
        fi
    done
fi
export MCL_CLANGXX="${MCL_CLANGXX:-$(command -v clang++)}"
export MCL_CLANG="${MCL_CLANG:-$(command -v clang)}"
# Fail before compiling hundreds of files if the WASM linker is unavailable.
PROBE="$(mktemp -d)"
trap 'rm -rf "$PROBE"' EXIT
printf 'extern "C" int mcl_link_probe(void) { return 0; }\n' > "$PROBE/probe.cpp"
if ! "$MCL_CLANGXX" --target=wasm32-unknown-unknown -nostdlib -Wl,--no-entry -Wl,--export=mcl_link_probe -o "$PROBE/probe.wasm" "$PROBE/probe.cpp"; then
    echo "WebAssembly compiler/linker unavailable. On macOS: brew install llvm lld" >&2
    echo "Then place both formula bin directories on PATH, or set MCL_CLANGXX and MCL_CLANG explicitly." >&2
    exit 1
fi
rm -rf "$PROBE"
trap - EXIT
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
replace('-I"${MCL_ROOT}/.pio/libdeps/tbd/Adafruit GFX Library"', '-I"${MCL_ROOT}/desktop-macos/font-compat"')
a = s.index('ADAFRUIT_ROOT=')
b = s.index('echo "[mcl-wasm] sources:', a)
s = s[:a] + 'ADAFRUIT_CPP=()\n' + s[b:]
a = s.index('"${CXX}" \\\n    "${COMMON_FLAGS[@]}"', s.index('echo "[mcl-wasm] compiling'))
b = s.index('\ncp "${WASM}"', a)
s = s[:a] + r'''
mkdir -p "$OUT/obj"
objects=(); pids=()
for f in "${MCL_CPP[@]}" "${MCL_C[@]}" "${DESKTOP_COMMON_CPP[@]}" "${WASM_CPP[@]}" "${WASM_LIBC_C[@]}" "${RESOURCE_CPP[@]}"; do
  obj="$OUT/obj/$(printf '%s' "$f" | shasum | cut -d' ' -f1).o"
  objects+=("$obj")
  "$CXX" "${COMMON_FLAGS[@]}" "${CXX_FLAGS[@]}" "${DEFINES[@]}" -DMCL_MACOS_TIMESTAMPED_MIDI "${INCLUDES[@]}" -x c++ -c "$f" -o "$obj" & pids+=("$!")
  if [ "${#pids[@]}" -ge "${MCL_WASM_JOBS:-4}" ]; then
    for pid in ${pids[@]+"${pids[@]}"}; do wait "$pid"; done
    pids=()
  fi
done
for pid in ${pids[@]+"${pids[@]}"}; do wait "$pid"; done
"$CXX" --target=wasm32-unknown-unknown -nostdlib -Wl,--no-entry -Wl,--export-dynamic -Wl,--export-memory -Wl,-z,stack-size="$WASM_STACK_SIZE" @"$ABI_LINKER_RSP" -Wl,--allow-undefined -o "$WASM" "${objects[@]}"
''' + s[b:]
pathlib.Path(sys.argv[1]).write_text(s)
PY
bash "$TMP"
