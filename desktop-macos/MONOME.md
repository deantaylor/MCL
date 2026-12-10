# Monome MVP — first slice

Opt-in Grid X launcher for a 16×8 Monome via local serialosc. Requires a connected Machinedrum as MCL primary device and a loaded project. Build the WASM as usual, start serialosc, then run the developer server with `MCL_MONOME=1` and your existing CoreMIDI configuration. Optional `MCL_MONOME_ID` selects a device.

- Rows 1–6: stored MD slots, active slots, pending/deferred/queued slots; pressing a populated slot requests a load using existing MCL load mode and quantization.
- Row 7: MCL clock position; row 8 reserved, no controls assigned.
- Authenticated existing /input endpoint accepts `{type:"monomeAction",op:"offset",row:0}` (0–122), or `{type:"monomeAction",op:"load",row:0,mask:65535}` for a whole populated row. `op:"save"` queues a save for the mask; this is intentionally not bound to a physical button. Queue acceptance is not proof of completed save.
- No changes to Studio Grid or project file format. Adaptive sequencer and held-step CC capture are implemented below; physical MD tonal configuration and navigation remain unassigned.
- Run `node --test desktop-macos/monome.test.mjs` for protocol and rendering tests. Firmware build and real serialosc/MD tests required before performance use.

## Adaptive sequencer (development controls)
Use the authenticated existing /input endpoint with `type:"monomeAction"`:
- `op:"view",view:"seq"` or `view:"grid"`.
- `op:"page",page:0` (0–3, tonal only).
- `op:"tonal",root:0,scale:0,octave:0` (MCL scale index, machine-relative note domain). Development entry only; no Monome tonal menu.
The focused MD track determines layout: non-tonal 4×16 steps; tonal 7 scale degrees ×16 steps. Press empty step to add, press same existing step and release to remove; turning an MD parameter while held cancels removal and writes a lock. Another pitch on the same step replaces pitch, preserving other locks. No navigation buttons assigned. Needs hardware verification, particularly parameter-editor lifecycle, CC routing, tuning ranges and focus changes. No native export or Studio Grid dependency.
