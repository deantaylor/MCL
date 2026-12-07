# MCL on macOS (development port)

This fork runs the original MCL firmware on a Mac. The native application presents the same MCL display and controls; the optional Komplete Kontrol S-Series Mk2 adds an independent performance, mixer and effects surface. The original hardware workflows in this manual still apply where supported. This is a development build, not a fully qualified release.

## Starting MCL

Build using the macOS host instructions in the fork's desktop-macos directory. Open MCL.app and confirm the MIDI setup dialog. Select both Machinedrum input and output on Port 1 (DIN A). Ports 2 (DIN B) and 3 (USB) are optional; either direction may be disabled. Saved endpoints are preselected on subsequent launches. Confirm before the main panel opens.

The application menu provides MIDI Setup, Restart MCL Engine and an optional Komplete Kontrol toggle. Save the firmware project and stop playback before restarting or changing MIDI connections.

## Mac controls

The main window shows one MCL OLED, four encoders with push buttons and function/navigation buttons. Turn encoders by dragging or scrolling, or with the arrow keys when focused. The display also supports page-dependent mouse interactions.

| Computer key | MCL function |
| --- | --- |
| A | Save / No |
| S | Page |
| D | Shift / Menu |
| F | Load / Yes |
| Arrow keys | Navigation |
| Enter / Escape | Confirm / cancel navigation where applicable |

## Komplete Kontrol

The optional ENCDR companion works with the S-Series Mk2 keyboard. Keep the NI background services running. The right display mirrors the original MCL OLED; its four top buttons map to Save/No, Page, Shift/Menu and Load/Yes, and encoders 5–8 operate the active MCL page. The 4D control provides navigation.

The left display operates independently, without navigating away from the original page.

| Top button | Page | Left encoders |
| --- | --- | --- |
| 1 | Performance | Four macros A–D |
| 2 | Mixer | Four selected track levels |
| 3 | Reverb | Gate Box parameters |
| 4 | Delay | Rhythm Echo parameters |

The mixer always displays all 16 tracks. Repeated Mixer presses cycle groups 1–4, 5–8, 9–12 and 13–16; an underline shows the controlled group. Shift plus a left top button toggles the corresponding mute in mixer mode. The effects each have two banks of four parameters; repeat the effect button to change bank. Page-left and page-right also change banks in mixer/effects mode. These controls reuse the existing MCL page graphics and firmware parameters.

Mapped button lights indicate idle (dim), selected (medium) and pressed (full brightness). The Light Guide is intentionally not controlled.

For musical operation, refer to the original [Mixer Page](mixer-page.md), [Performance Page](perf-page.md), [FX Reverb Page](fx-reverb-page.md) and [FX Delay Page](fx-delay-page.md).

## Projects and recovery

The native Projects menu manages full firmware storage workspaces. Save within MCL and stop playback before switching, backing up, exporting or importing. Imports and restores create separate workspaces rather than overwriting the original.

The default data folder is `~/Library/Application Support/MCL Desktop/data/`. Additional workspaces, backups and global MIDI preferences are kept in the same application-support directory. Clean shutdown attempts a backup of saved data. A recovery warning after abnormal termination does not mean data has been erased.

Keep independent backups of important projects. Current-build validation of all workspace operations and cross-platform project compatibility remains outstanding.

## Known validation limits

The startup issue was reported resolved by the user. Earlier hardware testing on Machinedrum MDX X.20 verified core sequencing, navigation, grid operations, clock display, transport, parameter locks and persistence. The latest keyboard views and full native workflow still need regression testing; output timing under load and performance scene morphing are not yet qualified. No new features are planned during the completion phase.

For startup troubleshooting, inspect `~/Library/Application Support/MCL Desktop/startup.log`.
