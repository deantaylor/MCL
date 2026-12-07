# MCL macOS host (development)

The original MCL firmware runs in a Node WebAssembly worker, with a localhost virtual MegaCommand panel. Initial Machinedrum X20 hardware tests passed: enhanced mode, navigation, trigs, track selection, sequencing, transport and parameter locks. Clock display varied 120–129 at a fixed 125 BPM. Grid persistence and performance macros remain unverified.

## Native MIDI experiment (macOS)

Install Xcode command line tools if necessary (`xcode-select --install`). From the repository root:

```sh
clang++ -std=c++17 -O2 desktop-macos/coremidi-bridge.cpp -framework CoreMIDI -framework CoreAudio -framework CoreFoundation -o desktop-macos/coremidi-bridge
desktop-macos/coremidi-bridge --list
```

Choose the Machinedrum interface input and output indices from the listing. Example for input 0 and output 0:

```sh
MCL_COREMIDI=0,0 node desktop-macos/server.mjs
```

Open the printed localhost URL. Port 1 is assigned to native MIDI; browser MIDI is disabled. Other ports are not supported in this experimental mode. The helper captures CoreMIDI arrival timestamps and forwards them to the host, but the firmware worker does not yet consume those timestamps for scheduling. Output is immediate rather than timestamped. Native RX is not counted by the browser diagnostics. Native helper compilation and physical operation require macOS testing.

For the previous Web MIDI mode, launch without MCL_COREMIDI:

```sh
node desktop-macos/server.mjs
```

The existing WASM build can be reused; if absent run `bash desktop-macos/build-wasm.sh`. Keep using a disposable project for testing. Do not run both MIDI modes simultaneously.
