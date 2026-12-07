# MCL macOS host (development)

Experimental standalone host for the upstream MCL firmware. This directory does not modify embedded firmware targets.

The production integration should use the existing WebAssembly ABI documented in `src/platform/wasm/ABI.md`, with serialized engine calls, CoreMIDI input/output, persistent storage isolated in Application Support, and a virtual panel. The native CMake compile oracle is not a production host API.

Status: planning only; no runnable application yet. Hardware MIDI timing, project storage and compatibility must be verified before release.
