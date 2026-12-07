# PROFESSIONAL MIXER GOLD MASTER VALIDATION — OPEN

This is an isolated validation candidate, not an approved release. It combines the green smoothing, wet return crossfade, DSP snapshots and combined PCM audit in 0.4.17.1 and repeats the 20-case callback benchmark. The benchmark on 0.4.16.7 produced all 20 rows; the macOS paced gate subsequently failed. That gate remains unchanged.

## Required before release
- [ ] 0.4.17.1–0.4.17.7 exact candidate CI results and integration into a single tested commit.
- [ ] Both platform native and real hosted tests, including actual AU full topology and VST3 optional output routing.
- [ ] Confirm full automation and bypass stress with audio continuity, all DSP enabled and realistic polyphony.
- [ ] Integrate and certify the experimental multi-microphone stream in production, qualify actual bank and isolated spill availability.
- [ ] Persist all applicable output and microphone parameters and verify old project migration.
- [ ] Real-device timing, CPU, peak process memory, 20 rate/buffer combinations and long endurance with actual kit.
- [ ] Review all screenshots, real 13-inch host UI, artwork, translations and actual acoustic output; no fictitious controls.
- [ ] Installers, signing/notarization and final artifact verification.

MAIN remains unchanged. A green build alone cannot close these gates.
