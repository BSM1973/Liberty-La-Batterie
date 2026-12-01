# Timing investigation — 2026-12-01 — v0.3.5.14 remains uncertified

Run 46595187971, commit a6f5d7c138f41f7b561c456a65363fc410f0fd10:
- Both compilations and short diagnostics PASS.
- Same hosted macOS runner, sequential 600s controls: streaming PASS, 56250 blocks, 96212 reads, 0 underruns, 0 deadline misses, peak 10.550250 ms; RAM FAIL at 149.271s / 13994 blocks, zero disk reads, zero underruns, 1 deadline miss, peak 10.776 ms, 10.794042 ms measured thread CPU. RAM trace setup voice 20 4.693125 ms; no page lookup or request scans. Global VM swapouts zero. Exact cause unproven.
- Timing anomaly is not exclusive to streaming. Same-runner controls do not establish equal system load or isolate the hypervisor.

Freeze all production plugin sources, version and strict certification gates. This diagnostic-only commit skips rebuilding the unchanged plugin and compiles a separate native C++ executable without JUCE or the plugin, 32 fully resident stereo takes / 368640000 bytes, 48kHz / 512 samples, note cadence 48 blocks, same native Mach time-constraint policy. It verifies both PCM channels and fails on a callback over 10.6667 ms. No per-voice clocks. It is not the plugin and cannot certify it. Thread CPU measurement includes output verification, so is labelled approximate. Wake lateness is separately reported, not silently counted as a successful physical audio deadline. No paid runners. A native failure would establish that a timing anomaly can occur independently of the plugin; a native pass cannot rule out system effects.

## Physical Apple Silicon Mac control (existing binary, no plugin installation)

Download the audit-runner artifact from the exact failed comparison, not the AU/VST3:
https://github.com/BSM1973/Liberty-La-Batterie/actions/runs/46595187971/artifacts/15461313151
Artifact expires December 4, 2026. Unzip it and extract audit-runner.tar in a new directory. In Terminal, run from that directory:
```sh
LB_EXTENDED_AUDIT=ram-control ./LaBatterieVisualAudit "$PWD/ram-control-physical"
```
For the matching streaming comparison:
```sh
LB_EXTENDED_AUDIT=stream-control ./LaBatterieVisualAudit "$PWD/stream-control-physical"
```
These run the existing synthetic audit, not a physical audio interface or DAW test. Use a plugged-in Mac with other DAWs closed, record macOS and hardware, retain both audio-audit.txt reports. A successful result is not the mandatory full 60-minute streaming certification or a real Metal bank validation. No progression to 0.3.6. 

## Independent native result — run 46600760384

Native control compiled successfully, with no JUCE or plugin code. macOS 15.8.2, 3 reported CPUs, 7516192768 bytes RAM. Native scheduling policy accepted (0). 368640000 bytes initialized PCM, 9804 blocks, peak 59 voices, 104.578 seconds, all PCM checks correct, zero late wakes beyond one block, one callback deadline miss: 11.8131 ms against 10.6667 ms. Approximate thread CPU including verification: 11.821167 ms. Global swapouts zero. Native control FAILED. The occurrence of a similar anomaly outside the plugin is demonstrated; this does not prove a specific hypervisor, OS, hardware or clock mechanism, nor excuse any plugin defect.

**Decision: stop speculative CI retries and production DSP modifications for this timing issue.** Preserve v0.3.5.14. Both compilation/short qualification results remain valid for their exact source; macOS full streaming certification remains OPEN, Windows previous full pass is not certification of the new version. Next required evidence: run the existing audit binary on a physical ARM64 Mac. No new build is justified until new evidence or a demonstrated defect. No phase advancement or threshold relaxation. Native report: https://github.com/BSM1973/Liberty-La-Batterie/actions/runs/46600760384/artifacts/15463686820
