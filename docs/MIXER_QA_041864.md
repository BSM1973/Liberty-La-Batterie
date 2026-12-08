# v0.4.18.6.4 — Independent native macOS timing control

Run existing 600-second native control without JUCE to isolate runner/scheduling effects. Preserve strict outcome; no production changes.

Prior macOS 81055 and 104436 callbacks, each one strict deadline miss, no main-test underruns. Windows 337500 callbacks without misses. Artwork and experimental multi-mic qualification remain open. No MAIN merge.
