# LA BATTERIE — Liberty Music Software
v0.2.5 / OBSIDIAN FINAL INTEGRATION — certification pending — development preview.

Native JUCE/C++ instrument: AU and VST3 on macOS ARM64; VST3 on Windows x64; standalone on both. The nine UI reference layouts are the target, not yet reproduced at final fidelity. The approved flame artwork can be embedded at build time as Assets/metal-factory.jpg; the Player also supports a bundled resource Contents/Resources/metal-factory.jpg (AU, VST3 and macOS app), or La Batterie Resources/metal-factory.jpg beside the Windows standalone executable. The legacy local path remains a development fallback. The native visual audit is a separate CI-only executable.

Implemented foundation: MIDI note-on playback at event offsets, 16 mapped slots, simple one-shot PCM voices (64), per-slot gain/pan/mute/solo, master, state recall, native navigation and audition. No audio ships. For internal playback tests only, place owner-provided mono/stereo WAV files named by MIDI note (e.g. 36.wav, 38.wav) under the user's JUCE application-data directory / Liberty Music Software / La Batterie / DevelopmentSamples, then reopen the plugin. Maximum 30 seconds per test file. No commercial expansion loader yet. No round robin, velocity layers, multi-mic routing, DSP or MIDI groove playback yet. Do not treat this as release-ready.

Build with CMake (3.22+) and C++17. JUCE 8.0.6 is fetched at configure time. Appropriate JUCE licensing must be confirmed before commercial distribution. No proprietary sample content, private signing keys or internal Expansion Creator source belongs here.

Copyright Liberty Music Software. No public source-code licence is granted by this README.
