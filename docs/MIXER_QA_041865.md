# v0.4.18.6.5 — Physical Mac qualification package and sample-clock controls

Based on green v0.4.18.5 candidate. Enable existing local Apple Silicon qualification packaging/smoke test and functional sample-clock PCM controls. Packaging is not physical validation or notarization. Strict 60-minute realtime certification remains unresolved; no MAIN merge.

Independent native macOS RAM control failed after 9246 blocks, PCM correct, peak 12.7927 ms versus 10.6667 ms budget. This is evidence of timing failure without JUCE, not proof of an exclusively runner-side problem. Latest experimental multimic paced diagnostic reported 85600 underrun voice frames. Preserve all earlier failed reports. Artwork remains unresolved.
