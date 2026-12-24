# DeepCW decoder

Copied unchanged from shDigital (`src/cw/src`), which adapted it from
[AetherSDR](https://github.com/aethersdr/AetherSDR) (GPL-3.0-or-later).
The spectrogram and greedy CTC decoder are a C++ port of `decode_morse.py` from
[e04/deepcw-engine](https://github.com/e04/deepcw-engine), AGPL-3.0-or-later.

The trained model is not included. The app downloads it on first use and checks its SHA-256.
