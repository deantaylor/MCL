# MCL macOS host (development)

The original MCL firmware runs in a Node WebAssembly worker with a localhost hardware-style panel. User hardware testing on Machinedrum X20 verified enhanced mode, navigation, sequencing, transport, parameter locks, stable displayed tempo, playhead alignment, grid save/load, live pattern transitions and project persistence. Basic ENCDR operation was also reported working. Performance morphing and quantitative MIDI output timing remain unverified.

## Build and launch

From the repository root, with Node and Xcode command line tools installed:

```sh
bash desktop-macos/build-wasm.sh
clang++ -std=c++17 -O2 desktop-macos/coremidi-bridge.cpp -framework CoreMIDI -framework CoreAudio -framework CoreFoundation -o desktop-macos/coremidi-bridge
MCL_COREMIDI=auto node desktop-macos/server.mjs
```

Open the printed localhost URL. Select the Machinedrum input and output in MIDI connections, save, stop playback, then stop and restart the server with the same command. Preferences are stored by CoreMIDI endpoint unique ID in midi-preferences.json alongside the data directory. Missing endpoints require selecting available devices. This mode currently supports one native MIDI port; changes apply on restart, not live.

Legacy index-based launch remains available: run `desktop-macos/coremidi-bridge --list` and set MCL_COREMIDI to the selected input and output indices separated by a comma. Without MCL_COREMIDI, the browser Web MIDI mode is available. Do not run both modes simultaneously.

The native helper captures arrival timestamps for tempo measurement. Output is immediate rather than timestamped. Native input traffic is not counted by browser diagnostics.

## Optional Komplete Kontrol S-Series Mk2

```sh
cargo build --release --manifest-path desktop-macos/encdr/Cargo.toml
MCL_ENCDR=1 MCL_COREMIDI=auto node desktop-macos/server.mjs
```

Keep NI background hardware services running. The right screen mirrors the OLED near its bottom; top buttons 5–8 are Save, Page, Shift/Menu, Load. Knobs 5–8 are MCL encoders, top buttons 1–4 their pushes. The left screen is reserved. The browser remains available with ASDF shortcuts and drag/scroll knobs.

## TODO

### Application
- [ ] Hardware-test the latest browser controls, right-screen layout and native endpoint selection.
- [ ] Standalone macOS application window, bundled runtime and helpers.
- [ ] Device disconnect/reconnect and safe input ownership across browser and ENCDR.
- [ ] Multiple native MIDI ports.
- [ ] Project manager, import/export, backup and recovery.
- [ ] Verify performance macros and scene morphing.
- [ ] Measure outgoing MIDI timing under load.
- [ ] Build, sign and package a distributable application.

### Deferred ENCDR enhancements
- [ ] Context-sensitive parameter names, values and units.
- [ ] Left screen functionality.
- [ ] Remaining four encoders and 4D navigation.
- [ ] Light Guide and performance controls.
- [ ] Configurable button mappings and encoder sensitivity.

Use a disposable project for unverified changes.
