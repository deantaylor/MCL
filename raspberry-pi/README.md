# MCL + Monome on Raspberry Pi

**Development / hardware test build**, using the same portable MCL firmware and
Monome adapter as macOS. Target: 64-bit Raspberry Pi OS (Bookworm or later),
USB MIDI interface with Linux ALSA raw MIDI support, and 16x8 Monome Grid.
No desktop environment, browser, ENCDR or Studio Grid dependency. Keep the
Machinedrum's compatible enhanced firmware and Turbo MIDI setup.

## Fast installation from a portable bundle

On the Mac, quit MCL, update the development checkout and build the bundle:

    git switch feature/monome-mvp
    git pull --ff-only
    bash raspberry-pi/package.sh

This creates dist/MCL-Pi-<revision>.tar.gz. The archive includes the portable
WASM, shared host, Monome code, Linux bridge source and installer. Copy the
archive to the Pi using scp or USB. On the Pi (as your normal user):

    tar -xzf MCL-Pi-<revision>.tar.gz
    cd MCL-Pi-<revision>
    bash raspberry-pi/install.sh

Replace <revision> with the actual filename. The installer uses sudo for system
packages and services, compiles the small ALSA bridge locally, installs
serialosc if necessary (package preferred, official source fallback), then
configures MIDI and starts the service. No LLVM build is needed on the Pi
when using the bundle. If MIDI access is denied after group changes, log out
and back in, then run bash raspberry-pi/midi.sh and
sudo systemctl enable --now mcl-pi.service.

## Alternative: clone and build directly on the Pi

    git clone --branch feature/monome-mvp --single-branch https://github.com/deantaylor/MCL.git
    cd MCL
    bash raspberry-pi/install.sh

The source installation additionally installs Clang/LLD and builds WASM.
MCL_WASM_JOBS=2 is the default on Pi to limit memory use. If the portable
compiler fails on an older Pi OS LLVM version, build the bundle on macOS instead.

## Connect and test

1. Connect the grid and USB MIDI interface to the Pi. Connect the interface's
   MIDI OUT to Machinedrum IN and Machinedrum OUT to interface IN.
2. Select the corresponding input and output as Port 1 (DIN A).
   Port 2 and 3 are optional; leave disconnected unless needed.
3. Save/stop playback before engine changes. Configure Turbo MIDI in MCL and
   on compatible hardware as on macOS; ALSA does not itself negotiate Turbo.
4. Check the service log for MIDI port 1 connected and Monome connected.
5. Check native MD enhanced navigation, clip loading, step record, parameter
   locks and the tonal menu with scale OFF by default.

    sudo systemctl status mcl-pi.service
    journalctl -u mcl-pi.service -f
    bash raspberry-pi/midi.sh --list

If serialosc fails, check the installed service (mcl-pi-serialosc,
serialoscd, or serialosc) with journalctl. The source fallback follows
https://monome.org/docs/serialosc/source/ . The installer expects access to
the Monome via dialout and MIDI via audio.

The raw MIDI bridge uses ALSA card ID plus device/subdevice/direction to
derive stable numeric preferences, and timestamps incoming read batches with
CLOCK_MONOTONIC. IDs may change if ALSA renames identical interfaces. Timing,
SysEx, hardware Turbo compatibility and hotplug require real hardware tests.

## Optional setup / diagnostic display

The engine has a localhost-only web panel, not exposed to the LAN. From the
Mac, run (replace user and hostname):

    ssh -L 8765:127.0.0.1:8765 user@raspberrypi.local

Open http://localhost:8765 in a browser. Use this for MCL configuration
and firmware project setup if necessary; it is not required for playback.
MIDI configuration on the Pi is via the CLI:

    bash raspberry-pi/midi.sh
    sudo systemctl restart mcl-pi.service

The CLI asks before saving. Only restart if you changed the ports.

## Updates, data and recovery

For a new portable archive, extract it and rerun its install.sh with
--skip-deps if all system dependencies are already installed. For a Git
checkout:

    git pull --ff-only
    bash raspberry-pi/install.sh --skip-deps

The installer compiles and checks the new release before stopping the
existing engine, backs up the saved data, activates a separate release
directory, and starts the engine. Stop playback/save before updating.

Persistent files (never overwritten by a code update):

    ~/.local/share/mcl-pi/data/
    ~/.local/share/mcl-pi/midi-preferences.json
    ~/.local/share/mcl-pi/backups/
    ~/.local/share/mcl-pi/environment

The data directory is the same firmware storage format as macOS. To migrate,
stop both engines, back up both data directories, and copy the CONTENTS of
the desired macOS workspace (for example
~/Library/Application Support/MCL Desktop/data/) into the Pi data directory.
Do not copy the macOS MIDI preferences; ALSA has different endpoint IDs.

Rollback the executable to the previous install (does not restore data):

    bash raspberry-pi/rollback.sh

To select a particular grid or enable timing diagnostics, create
~/.local/share/mcl-pi/environment with systemd environment assignments:

    MCL_MONOME_ID=m128-000
    MCL_CLOCK_TRACE=1

Use the real device ID. Restart after changing the file. Disable tracing
during normal use. Logs are available via journalctl.

## Validation / limitations

The first Pi implementation uses the existing WASM timing engine, raw MIDI
instead of CoreMIDI, and the same serialosc adapter. Unused ENCDR surface
rendering is skipped. It is not a native ARM sequencer rewrite. No project
format or firmware core changes are required by the Linux transport.

A successful portable build is not hardware qualification. Test against a
copy of projects, at low monitor volume, and verify clock stability, kit
parameter integrity, MIDI hotplug and clean shutdown before performance use.
