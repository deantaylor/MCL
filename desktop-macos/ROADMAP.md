# Completion roadmap — MCL macOS

## Scope

Feature freeze: preserve existing MCL functionality and the implemented desktop/Komplete Kontrol integration. Only defect fixes, compatibility, verification, optimization, documentation and release packaging are in scope.

The previously reported startup blocker is resolved in the user's latest test. Retest it as part of release qualification. No complete current-master hardware regression pass has yet been recorded.

## P0 — Stability and timing

- [ ] Regress startup (including MIDI confirmation, recovery warning and saved endpoints), restart and clean shutdown.
- [ ] Resolve crashes, freezes, missed button events and input queue problems.
- [ ] Verify MIDI clock and transport under sustained load; measure outgoing timing and latency.
- [ ] Verify simultaneous three-port routing and MIDI/keyboard reconnect without stuck controls.
- [ ] Ensure display refresh and controller traffic do not degrade musical timing.

## P1 — Compatibility and functional verification

- [ ] Regress all previously passed Machinedrum X.20 workflows on current master.
- [ ] Verify remaining original firmware pages, including performance scenes, mixer mute sets, effects, LFO, arpeggiator, arrangements, sampling and external sequencing.
- [ ] Verify all four left views, bank selection, independent right view, encoders, mouse, keyboard and button illumination.
- [ ] Verify workspace creation, switching, import/export, persistence, backup and recovery without data loss.
- [ ] Verify project/storage compatibility with physical MCL; preserve copies before conversion.
- [ ] Compile original supported hardware targets and check desktop-only changes remain isolated.

## P2 — Release engineering

- [ ] Establish reproducible build and regression tests.
- [ ] Profile CPU, memory, display throughput and extended live performance.
- [ ] Remove obsolete experimental code where safe; review upstream merge compatibility.
- [ ] Verify app and DMG packaging; bundle required runtime dependencies.
- [ ] Verify supported Mac architectures and signing/notarization for public distribution.
- [ ] Maintain current user/build documentation and publish a versioned stable release.

## Definition of done

No known critical or major defects; original MCL functionality preserved; reliable MIDI timing, controller operation and storage; tested standalone installation; reproducible builds and recorded regression results.

A committed implementation is not equivalent to a passing hardware test. Record test date, commit, OS/device versions, procedure and result when qualifying builds.
