# MCL macOS host (development)

The original MCL firmware runs in a Node WebAssembly worker with a localhost hardware-style panel. User hardware testing on Machinedrum X20 verified enhanced mode, navigation, sequencing, transport, parameter locks, stable displayed tempo, playhead alignment, grid save/load, live pattern transitions and project persistence. Basic ENCDR operation was also reported working. Performance morphing and quantitative MIDI output timing remain unverified.

## Native MCL.app (local development build)

Stop any running MCL server first. From the repository root:

```sh
bash desktop-macos/app/build.sh
open dist/MCL.app
```

This builds an ad-hoc-signed local application containing the current WASM firmware, Node runtime, native MIDI helper and optional ENCDR companion. Use MCL_SKIP_ENCDR=1 to build without the keyboard helper. Existing projects and MIDI preferences are reused. Select and save MIDI endpoints in the panel, stop playback, then use Cmd+R to restart the engine. The application menu also offers an ENCDR toggle (restart required). Previous bundles are preserved with unique timestamped .previous names.

The build reuses an existing build_wasm/mcl.wasm; rebuild firmware separately if firmware sources changed. A Homebrew Node binary may still depend on installed dylibs; this is a local development bundle, not a dependency-free or notarized distribution. Native build, startup, shutdown and restart require macOS validation.

## Build and launch

From the repository root, with Node and Xcode command line tools installed:

```sh
bash desktop-macos/build-wasm.sh
clang++ -std=c++17 -O2 desktop-macos/coremidi-bridge.cpp -framework CoreMIDI -framework CoreAudio -framework CoreFoundation -o desktop-macos/coremidi-bridge
MCL_COREMIDI=auto node desktop-macos/server.mjs
```

Open the printed localhost URL. Select the Machinedrum input and output in MIDI connections, save, stop playback, then stop and restart the server with the same command. Preferences are stored by CoreMIDI endpoint unique ID in midi-preferences.json alongside the data directory. Missing endpoints require selecting available devices. Native auto mode supports three independent firmware ports (DIN A, DIN B, USB). Port 1 requires both endpoints; Ports 2 and 3 can have either direction independently disabled. Existing single-pair preferences migrate automatically. Changes apply on restart, not live.

Legacy index-based launch remains available: run `desktop-macos/coremidi-bridge --list` and set MCL_COREMIDI to the selected input and output indices separated by a comma. Without MCL_COREMIDI, the browser Web MIDI mode is available. Do not run both modes simultaneously.

The native helper captures arrival timestamps for tempo measurement. Output is immediate rather than timestamped. Native input traffic is not counted by browser diagnostics.

## Optional Komplete Kontrol S-Series Mk2

```sh
cargo build --release --manifest-path desktop-macos/encdr/Cargo.toml
MCL_ENCDR=1 MCL_COREMIDI=auto node desktop-macos/server.mjs
```

Keep NI background hardware services running. The right screen mirrors the OLED near its bottom; top buttons 5–8 are Save, Page, Shift/Menu, Load. Knobs 5–8 are MCL encoders, top buttons 1–4 their pushes. The left screen is reserved. The browser remains available with ASDF shortcuts and drag/scroll knobs.

## Workspaces, backups and packaging

The native Projects menu manages complete firmware storage roots (not individual firmware patterns). Existing data stays in the default data workspace; additional workspaces are stored under ~/Library/Application Support/MCL Desktop/workspaces. MIDI preferences are global. Save in firmware and stop playback before workspace operations. Copies are made with the engine stopped, and import/restore creates a separate workspace rather than overwriting the original. Clean engine shutdown creates a snapshot in the backups directory; abnormal shutdown leaves a marker and shows a warning at next launch. Backups contain saved disk data only and currently have no automatic retention policy.

Build a local drag-to-Applications disk image with:

```sh
bash desktop-macos/app/package.sh
```

This is ad-hoc-signed local packaging, not a notarized or dependency-independent distribution.

## TODO

### Application
- [ ] Hardware-test the latest browser controls, right-screen layout and native endpoint selection.
- [x] Initial standalone macOS window and local bundle build script (implementation).
- [ ] Validate native application startup, restart, shutdown and bundled helpers on macOS.
- [x] Device reconnect, connection indicators and separate input ownership (implementation).
- [ ] Hardware-test reconnect and transport resynchronization.
- [x] Three native MIDI ports and independent endpoint preferences (implementation).
- [ ] Hardware-test simultaneous multi-port routing, clock selection and optional endpoints.
- [x] Workspace manager, import/export, stopped-engine backups and recovery warning (implementation).
- [ ] Validate workspace operations on macOS, add backup retention and verify restoration.
- [ ] Verify performance macros and scene morphing.
- [ ] Measure outgoing MIDI timing under load.
- [x] Local ad-hoc-signed DMG packaging (implementation).
- [ ] Verify DMG build, bundle non-system runtime dependencies, Developer ID sign and notarize.

### Deferred ENCDR enhancements
- [ ] Context-sensitive parameter names, values and units.
- [ ] Left screen functionality.
- [ ] Remaining four encoders and 4D navigation.
- [ ] Light Guide and performance controls.
- [ ] Configurable button mappings and encoder sensitivity.

Use a disposable project for unverified changes.
