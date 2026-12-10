# Monome stabilization baseline

All six previously modified src/mcl firmware files are restored byte-for-byte from master (1708ed3097b8b01831a770138c108f7d3011f660). The adapter no longer installs any firmware callbacks, intercepts MD keys or CCs, activates the parameter editor, changes live kit update state, saves clips, auto-saves or clears live tracks on empty slots, or globally requantizes sequences.

With MCL_MONOME=1: existing clip loading through the native queue, clock/LED display, automatic step-record view, percussion trig edits and fixed C-major pitch-lock entry remain. Hold/release is local to the grid (short tap removes existing step); MD encoders and physical trig editing are exclusively native. Scale/root/octave controls, viewport scrolling, held-step editing, Monome saves and empty-slot creation are suspended. Use native MCL to save/create clips. No project format changes. MCL_MONOME=0 disables the adapter; use this for baseline comparison.

Historical functionality preserved in backup/monome-before-kit-stabilization. Reintroduce one feature at a time after confirming kit integrity and clock stability on a disposable project. Compare raw kit values (including volume normalization settings) before/after native saves and loads. Do not treat this rollback as proof that the adapter caused the issue.

Clock diagnostics: launch native app with MCL_CLOCK_TRACE=1 MCL_CLOCK_TRACE_FILE=/tmp/mcl-clock.log and MCL_MONOME=0 or 1. Monitor tail -f /tmp/mcl-clock.log. Compare native baseline and adapter-enabled run on same project/hardware.
