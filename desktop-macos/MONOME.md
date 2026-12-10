# Monome MVP — first slice

Opt-in Grid X launcher for a 16×8 Monome via local serialosc. Requires a connected Machinedrum as MCL primary device and a loaded project. Build the WASM as usual, start serialosc, then run the developer server with `MCL_MONOME=1` and your existing CoreMIDI configuration. Optional `MCL_MONOME_ID` selects a device.

- Rows 1–6: stored MD slots, active slots, pending/deferred/queued slots; pressing a populated slot requests a load using existing MCL load mode and quantization.
- Row 7: 64-step MCL clock cycle: bright moving sixteenth-note playhead, dim bar marker on LEDs 1–4 (bright wins on overlap), unlit when stopped; row 8 reserved, no controls assigned.
- Authenticated existing /input endpoint accepts `{type:"monomeAction",op:"offset",row:0}` (0–122), or `{type:"monomeAction",op:"load",row:0,mask:65535}` for a whole populated row. `op:"save"` queues a save for the mask; this is intentionally not bound to a physical button. Queue acceptance is not proof of completed save.
- No changes to Studio Grid or project file format. Adaptive sequencer and held-step CC capture are implemented below; physical MD tonal configuration and navigation remain unassigned.
- Run `node --test desktop-macos/monome.test.mjs` for protocol and rendering tests. Firmware build and real serialosc/MD tests required before performance use.

## Adaptive sequencer (development controls)
Use the authenticated existing /input endpoint with `type:"monomeAction"`:
- Enter MD step record mode to open the sequencer; exit to return to the launcher. Live record retains the launcher.
- `op:"page",page:0` (0–3, tonal only).
- `op:"tonal",root:0,scale:1,octave:0` (MCL scale index, machine-relative note domain). Development entry only; no Monome tonal menu.
The focused MD track determines layout: non-tonal 4×16 steps; tonal 8 scale rows ×16 steps (seven-note scales include both tonics). Press empty step to add, press same existing step and release to remove; turning an MD parameter while held cancels removal and writes a lock. Another pitch on the same step replaces pitch, preserving other locks. No navigation buttons assigned. Needs hardware verification, particularly parameter-editor lifecycle, CC routing, tuning ranges and focus changes. No native export or Studio Grid dependency.

## First hardware smoke test
Use a disposable copy of a project; do not test saves against your only copy. Quit other Monome apps and MCL instances. Run `node --test desktop-macos/monome.test.mjs`, build with `MCL_SKIP_ENCDR=1 bash desktop-macos/app/build.sh`, and launch `MCL_MONOME=1 MCL_COREMIDI=auto node desktop-macos/server.mjs` with serialosc running and existing MIDI preferences. Copy the printed loopback URL into `URL` in another terminal. Press REC on the MD to enter step record, and exit step record to return to the launcher. The helper still accepts `page 1` for the second tonal page and `release` to cancel held keys. First verify stored clips and one launch, then stopped/running clock, then focus changes, trig add/remove, and finally one held-step filter lock. Long hold without editing leaves the trig intact. The helper is temporary; the final MD navigation remains unassigned. Report build failures and exact observed behaviour before proceeding to saves or tonal configuration.

Default is C major. The melodic renderer chooses the nearest octave with playable notes for the machine's tuning table rather than assuming octave zero is playable. All scales use eight consecutive degrees, continuing into another octave for short scales. Notes outside the selected pitch window are shown as dim markers at the nearest valid row; pressing that row writes its displayed pitch. Tonal playhead spans the full column, dimmer when playback is on a different step page.

Empty sequencer cells remain unlit, without beat separators. Active notes and playhead remain highlighted.

Normal app quit clears the connected Monome and sends MD record/key/encoder/enhanced GUI and MIDI release commands before closing CoreMIDI. Forced termination or a physically disconnected device cannot guarantee cleanup.

Launcher follows the native Grid X cursor; solid cursor overrides pulsing loaded clip, queued clips flash faster, stored clips dim. The six-row viewport follows the native row cursor. MD FUNC+YES opens existing hosted Save page; press a Monome slot to queue a save, occupied destinations require MD YES confirmation, NO cancels. No MD arrow mappings changed. Native grid Y remains outside Monome scope.

Clip occupancy checks stored MD/SPS-X sequence trigs and parameter locks, not just machine allocation. Sound-only slots stay dark (except cursor); saved data is not deleted. Save overwrite protection still checks actual allocated storage. Row scans are staggered across snapshots to limit I/O bursts.

Press an empty cell on Grid X to clear the corresponding live sequence, select its MD track and move the native cursor to the destination. Remain in the launcher. REC enters native step record, REC exits, and FUNC+YES opens the native Save page for explicit saving. No automatic destination save occurs. Before clearing, an associated live sequence with events is saved back to its previous slot; unassociated events require explicit save first. Pending loads reject creation. Native controls are unchanged.

Tonal configuration (Monome-enabled MD step record only, no held steps): hold YES then press SCALE, release both. LEFT/RIGHT root, UP/DOWN requested octave, SCALE next scale; NO exits configuration. The MD popup uses persistent display mode, with NO explicitly dismissing it. Other keys and page changes do not reset tonal configuration; tonal adjustments are restricted to MD step record. Uses the existing MCL scale table and machine pitch mapping, with global session-only Monome settings; does not change Chromatic page settings, saved grid clips or parameter encoder assignments. SCALE alone follows native step page navigation. Verify physical chord delivery and MD popups on hardware.

Changing SCALE in tonal configuration quantizes active trigs within each live tonal MD track's current length to the nearest representable note in the new scale (ties downward). Other locks, inactive steps, non-tonal tracks and stored grid clips are not directly edited. Root adjustments alone do not quantize. UP/DOWN changes the requested octave and transposes active notes on all live tonal MD tracks by exactly +12/-12 semitones. Notes outside machine tuning range or failed lock writes remain unchanged, with a skipped-count popup. The pitch window prefers the nearest requested octave with any playable notes, even if some rows are unavailable. This is a destructive live sequence edit; previous pitches are not remembered. Unrepresentable notes or failed lock writes are skipped with MD feedback.
