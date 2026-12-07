# MCL for macOS

A development port of the original MCL firmware to macOS, with optional Native Instruments Komplete Kontrol S-Series Mk2 integration through [ENCDR](https://github.com/RufusIbiza/Encdr). This fork extends MCL rather than replacing its sequencer, project format or musical logic.

**Status: feature freeze.** Work is now limited to bug fixes, compatibility, regression testing, performance and packaging. The previously reported native startup issue is resolved according to the user's latest test; full release qualification remains outstanding.

## Build and run

Clone this fork and use its master branch. Requirements: macOS, Xcode command line tools, Node.js 22+, Python 3, LLVM/LLD with wasm32 support (Homebrew llvm and lld are supported), and Rust/Cargo for ENCDR.

```sh
git clone https://github.com/deantaylor/MCL.git
cd MCL
bash desktop-macos/build-wasm.sh
bash desktop-macos/app/build.sh
open dist/MCL.app
```

For updates, quit MCL completely, run `git pull`, and repeat the build commands. The app builder also rebuilds missing or stale firmware when source timestamps indicate a change. Explicitly rebuilding WASM is recommended after firmware changes. Set `MCL_SKIP_ENCDR=1` for a build without the optional keyboard companion.

The app bundle includes the firmware, Node runtime, native CoreMIDI bridge and optional ENCDR companion. Previous bundles are retained by the build script. This is a local ad-hoc-signed development build, not yet a dependency-free or notarized release.

## Using the application

On launch, confirm the MIDI configuration modal before the main window appears. Port 1 (DIN A) requires both input and output; Port 2 (DIN B) and Port 3 (USB) are optional and can have either direction independently disabled. Endpoints are stored by CoreMIDI unique ID; duplicate inputs or outputs are rejected. Saved selections are prefilled. Use the application menu to change MIDI settings or restart the engine; save the firmware project and stop playback first.

The main application window contains only the original MCL OLED, four encoders with push buttons, function buttons and navigation controls. The independent performance/mixer/effects surface is on the physical Komplete Kontrol only. Use drag, scroll or arrow keys on the encoders; the OLED accepts page-dependent mouse input. A/S/D/F map to Save/No, Page, Shift/Menu and Load/Yes. Arrow keys, Enter and Escape provide navigation where applicable.

## Komplete Kontrol S-Series Mk2

Keep the NI background hardware services running. The app menu enables or disables the optional ENCDR companion (engine restart required).

| Left top button | View | Encoders 1–4 |
| --- | --- | --- |
| 1 — PERF | Original four-macro performance view | A–D |
| 2 — MIXER | Original 16-track mixer | Selected four tracks |
| 3 — REVERB | Original Gate Box FX page | Four parameters |
| 4 — DELAY | Original Rhythm Echo FX page | Four parameters |

Repeated Mixer presses cycle through tracks 1–4, 5–8, 9–12 and 13–16; all 16 remain visible with an underline below the selected group. Repeated Reverb or Delay presses cycle between the two parameter banks; page-left/right also change banks. Shift + left top buttons in mixer mode toggle the corresponding track mute. The left meter envelope is independent of right-page focus.

The right screen shows the original MCL OLED near the bottom, with compact button labels spanning the screen. Top buttons 5–8 are Save/No, Page, Shift/Menu and Load/Yes; encoders 5–8 control the original page. The 4D encoder directions and press provide navigation. The left view does not switch the original active page.

Mapped button lights use dim white for idle, medium white for the selected page and maximum brightness while pressed. The Light Guide is intentionally not controlled by MCL. Encoder sensitivity can be set via `MCL_ENCDR_SENSITIVITY` (10–1000; default 100). These are implementation details; latest hardware verification of all controls is still required.

## Workspaces and recovery

The native Projects menu manages full firmware storage roots, rather than individual MCL patterns. Data is under `~/Library/Application Support/MCL Desktop/`:

- `data/`: default workspace
- `workspaces/`: additional workspaces
- `backups/`: saved-storage snapshots
- `midi-preferences.json`: global MIDI settings
- `startup.log`: startup diagnostics

Save in firmware and stop playback before workspace operations. Import and restore create separate workspaces, preserving the original. Clean engine shutdown attempts a backup and removes the session marker on success. Unexpected termination leaves a marker and shows a warning at the next MIDI setup. Backups cover saved disk data only; no automatic retention policy is implemented. Keep independent backups before testing or migrating projects.

If startup fails, check:
```sh
tail -n 50 "$HOME/Library/Application Support/MCL Desktop/startup.log"
```

## Developer host and architecture

The same firmware runs as portable WebAssembly in a Node worker. The localhost server exposes the original framebuffer and input events, handles MIDI and connects the optional ENCDR process. Native CoreMIDI receives timestamped MIDI input for clock measurement; output is currently immediate rather than timestamp-scheduled. Secondary views reuse MixerPage and FXPage graphics and shared kit/sequence state, with desktop-specific exports and input routing. They are not a second general-purpose MCL page stack.

For development without the native wrapper:
```sh
bash desktop-macos/build-wasm.sh
clang++ -std=c++17 -O2 desktop-macos/coremidi-bridge.cpp -framework CoreMIDI -framework CoreAudio -framework CoreFoundation -o desktop-macos/coremidi-bridge
MCL_COREMIDI=auto node desktop-macos/server.mjs
```

Open the printed localhost URL. Standalone native-MIDI host mode uses saved preferences; configure them using the app first. Legacy index mode supports `MCL_COREMIDI=inputIndex,outputIndex` (use `--list` on the bridge). Without MCL_COREMIDI, browser Web MIDI is available; do not run both modes simultaneously. Set MCL_ENCDR=1 after building the helper with `cargo build --release --manifest-path desktop-macos/encdr/Cargo.toml` to enable it in the developer host.

## Validation status

Earlier Machinedrum MDX X.20 hardware tests passed enhanced mode, navigation, grid operations, sequencing, transport, parameter locks, displayed clock stability, playhead alignment, live pattern transitions, grid save/load and restart persistence. The user also confirmed basic ENCDR operation and resolution of the native startup issue. These results refer to the tested builds, not a complete regression pass of current master.

The four left views, button lighting, native workspace management, multi-port routing and reconnect paths are implemented but require complete current-build verification. Performance scene morphing and quantitative output timing under load remain unverified. Intermittent Machinedrum button events require regression testing.

## Packaging and completion

```sh
bash desktop-macos/app/build.sh
bash desktop-macos/app/package.sh
```

The DMG packages the existing app; rebuild it first. Local signing is ad hoc, and copied Node may depend on non-system libraries. Public release readiness is not claimed.

See [completion roadmap](ROADMAP.md) and the [macOS user guide](../docs/manual/sections/macos.md). No new features are planned.
