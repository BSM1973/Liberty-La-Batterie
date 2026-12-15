# v0.4.18.6.6 — Multimic baseline and expanded cache qualification

Based on green v0.4.18.5 experimental microphone candidate. Run existing baseline and expanded 12-page cache configurations. Compare strict outcomes, PCM, underrun voice frames, callback budget and memory; distinct runner instances are not controlled matched A/B. No change to production defaults, no weakened acceptance criteria, no MAIN merge.

Independent native macOS RAM control failed after 9246 blocks, PCM correct, peak 12.7927 ms versus 10.6667 ms budget. This is evidence of timing failure without JUCE, not proof of an exclusively runner-side problem. Latest experimental multimic paced diagnostic reported 85600 underrun voice frames. Preserve all earlier failed reports. Artwork remains unresolved.
