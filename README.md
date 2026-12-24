# shK4-IQ

A macOS panadapter and waterfall for the Elecraft K4, fed by live I/Q from
[K4-IQ](https://github.com/worldwidedx/K4-IQ) running on the radio, with CAT over the K4's TCP port 9200.
Qt 6 / C++20, written to stay portable to Windows and Linux. Only macOS has been built so far.

## Build

    brew install qt cmake ninja qtkeychain fftw
    cmake -S . -B build -G Ninja -DCMAKE_PREFIX_PATH=/opt/homebrew
    cmake --build build
    open build/shK4-IQ.app

`qtkeychain` is optional and enables **Remember** for the password.

## Use

On the K4, set a password under **Fn → IQ → Setup → Access / Password**, then tap **Enable stream**. In the app,
enter the radio's address and that password. The radio accepts one IQ client at a time, so close other viewers.

- Wheel zooms, drag or horizontal scroll pans, **Full span** resets.
- Double-click tunes the K4 (VFO A on MAIN, VFO B on SUB) to the nearest 10 Hz. It is refused during transmit.
- Levels are relative dB: 0 dB is 16-bit full scale at K4-IQ's Normal gain. The dBm figures come from the K4's S-meter.

## Listen

Choose MAIN or SUB under **Listen**. Turn the K4's own AF gain down, since the PC audio arrives a little later.

- **Follow K4** uses the radio's VFO, RIT, mode and filter. Untick it to click anywhere in the spectrum and listen
  there, with the mode and width chosen in the app, without retuning the radio.
- **NR** methods can be switched while listening:

| Method | Good for | Notes |
| --- | --- | --- |
| Spectral (LSA) | Voice and CW | Written for this app: log-spectral amplitude estimator |
| RNNoise | Voice | Neural. Removes CW, so the app bypasses it in CW |
| SpecBleach | Voice and CW | Gentler. Built only if FFTW is installed (`brew install fftw`) |

## Develop without the radio

    python3 tools/k4sim.py                       # then connect to 127.0.0.1, password "test"
    cd build && ctest -j6 --output-on-failure

## Layout

| Path | Contents |
| --- | --- |
| `src/net/IqClient` | TLS + SCRAM login, framing, reconnects. Emits `IqFrame`. Runs on a worker thread |
| `src/net/CatClient` | CAT polling and tuning |
| `src/dsp` | Spectrum, demodulator, noise reducers and AGC. No Qt GUI or audio device code |
| `src/audio` | Sound output with clock-drift correction |
| `src/ui` | Window and panadapter/waterfall widget |

`IqFrame` (`src/net/IqProtocol.h`) is the hand-off point for new processing of the raw I/Q: connect another
consumer to `IqClient::frameReceived`. New audio noise reduction methods implement `NoiseReducer`.

## Third-party code

- `third_party/rnnoise`: BSD, from Xiph with AetherSDR's dry-mix patch. The weights were converted from
  `rnnoise_data.c` to `weights.bin`, RNNoise's own binary format.
- `third_party/libspecbleach`: LGPL-2.1. It needs FFTW, which is GPL, so a build that includes it can only be
  distributed under the GPL. Configure with `-DENABLE_SPECBLEACH=OFF` to leave it out.
