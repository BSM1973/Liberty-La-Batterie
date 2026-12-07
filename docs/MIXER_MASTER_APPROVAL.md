# MIXER MASTER APPROVAL — OPEN

This branch is a pre-approval qualification of previously green 0.4.4–0.4.7 DSP foundations, not a released mixer.

Required before approval:
- [ ] Corrected 0.4.3 metering passes macOS and Windows, with CPU/streaming regression checks.
- [ ] Consolidate 0.4.1/0.4.2 UI with metering and all DSP branches.
- [ ] Integrate live microphone controls, polarity/width and real isolated bleed sources; verify availability and provenance of samples.
- [ ] Declare host output buses, qualify AU/VST3 and real DAW routing.
- [ ] Integrate EQ, compressor and send/return in the actual per-channel audio graph; verify bypass, smoothing and rate matrix.
- [ ] Integrate preset content/UI, automation and state migration for all new controls.
- [ ] Verify 13-inch UI, accents, no overlap, actual host automation, PCM and timing gates.
- [ ] Complete physical host tests and streaming certification independently.

No production activation or automatic merge until the corresponding gates pass.
