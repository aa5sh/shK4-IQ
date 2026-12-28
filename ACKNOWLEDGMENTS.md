# Acknowledgments

shK4-IQ is licensed under the GNU General Public License, version 3 or later ([LICENSE](LICENSE)). It builds on the
work below. Each component keeps its own license.

## Included in this repository

| Component | Copyright | License |
| --- | --- | --- |
| [WDSP 2.2.0](https://github.com/TAPR/OpenHPSDR-wdsp/tree/92e842f90aa903f56f48a5df9a9375cdb1db7c38) neural noise reduction and four [models](third_party/wdsp/README.md) | Warren Pratt, NR0V | GPL 2.0 or later ([LICENSE and LibriSpeech attribution](third_party/wdsp/LICENSE)) |
| [RNNoise](https://github.com/xiph/rnnoise), `third_party/rnnoise` | Jean-Marc Valin, Mozilla, Xiph.Org Foundation, Amazon, Mark Borgerding and others | BSD 3-clause ([COPYING](third_party/rnnoise/COPYING)) |
| [libspecbleach](https://github.com/lucianodato/libspecbleach), `third_party/libspecbleach` | Luciano Dato | LGPL 2.1 or later ([LICENSE](third_party/libspecbleach/LICENSE)) |
| [ggmorse](https://github.com/ggerganov/ggmorse), `third_party/ggmorse`, with AetherSDR's changes ([AETHERSDR-PATCHES.md](third_party/ggmorse/AETHERSDR-PATCHES.md)) | Georgi Gerganov | MIT ([LICENSE](third_party/ggmorse/LICENSE)) |
| DeepCW decoder, `third_party/deepcw`: a C++ port of [deepcw-engine](https://github.com/e04/deepcw-engine) | e04, AetherSDR contributors, Michael Morgan | AGPL 3.0 or later ([LICENSE](third_party/deepcw/LICENSE)) |
| FT8, FT4 and RTTY decoders from shDigital, `third_party/shdigital`. The FT8 parity-check matrix comes from [WSJT-X](https://wsjt.sourceforge.io) ([provenance](third_party/shdigital/PROVENANCE.md)) | Michael Morgan | Apache 2.0 ([LICENSE](third_party/shdigital/LICENSE)); RTTY: GPL 3.0 or later |
| [whisper.cpp](https://github.com/ggml-org/whisper.cpp) 1.9.6 with ggml, `third_party/whisper`: speech to text. Only the parts used are here | The ggml authors | MIT ([LICENSE](third_party/whisper/LICENSE)) |
| [Natural Earth](https://www.naturalearthdata.com), `third_party/natural-earth`: the outlines on the map | none | Public domain ([LICENSE](third_party/natural-earth/LICENSE)) |
| [Big CTY country file](https://www.country-files.com), `third_party/country-files`: which country a callsign belongs to | Jim Reisert AD1C | MIT ([LICENSE](third_party/country-files/LICENSE)) |

GPLv3 section 13 allows combining the AGPL part with this program. For that part the AGPL applies: if a modified
version is offered to users over a network, they must be able to get its source.

MNR follows the Wiener estimator and tuning described in AetherSDR's
[MacNRFilter](https://github.com/aethersdr/AetherSDR/blob/51947d5c03cd0f2130438588875a5f9434704f9c/src/core/MacNRFilter.h)
([GPLv3](https://github.com/aethersdr/AetherSDR/blob/51947d5c03cd0f2130438588875a5f9434704f9c/LICENSE)).
The shK4-IQ implementation uses its own cross-platform FFT, mono receiver buffers and a decibel strength scale.

The RNNoise and libspecbleach copies came from the [AetherSDR](https://github.com/aethersdr/AetherSDR) repository (GPLv3). The RNNoise copy
includes AetherSDR's dry-mix addition, described in
[AETHERSDR-PATCHES.md](third_party/rnnoise/AETHERSDR-PATCHES.md). For this project the RNNoise weights were converted
from C source to RNNoise's binary format (`weights.bin`) without changing their values.

## Used when building

Not in this repository. The ready-made Mac app contains them, with their license texts and those of the libraries they
need in turn, in `Contents/Resources/Notices`.

| Component | License |
| --- | --- |
| [Qt 6](https://www.qt.io) | LGPL 3 / GPL |
| [FFTW 3](https://www.fftw.org), optional, for SpecBleach | GPL 2 or later |
| [DeepFilterNet](https://github.com/Rikorose/DeepFilterNet), optional: library and DeepFilterNet3 model by Hendrik Schröter. Its Rust dependencies have their own permissive licenses | MIT or Apache 2.0 |
| [ONNX Runtime](https://onnxruntime.ai), optional, for DeepCW | MIT |
| [QtKeychain](https://github.com/frankosterfeld/qtkeychain), optional | BSD |

Whoever passes on an app bundle with these libraries has to include their license texts and offer the source code.

## Downloaded by the app

- Weekly updates of the [Big CTY country file](https://www.country-files.com), once you have chosen a log
- The DeepCW model from [deepcw-engine](https://github.com/e04/deepcw-engine), AGPL 3.0
- OpenAI's [Whisper](https://github.com/openai/whisper) large-v3-turbo and small.en models, MIT, in the [whisper.cpp format](https://huggingface.co/ggerganov/whisper.cpp), once you ask for it in Voice text
- The [Super Check Partial](https://www.supercheckpartial.com) callsign database

## Thanks

- [K4-IQ](https://github.com/worldwidedx/K4-IQ) by worldwidedx, which makes the K4's I/Q available. This app speaks its
  network protocol. It contains no K4-IQ code.
- [AetherSDR](https://github.com/aethersdr/AetherSDR), the inspiration for offering several noise reduction methods.

## Published methods implemented here

- Speech enhancement: Ephraim and Malah (1985), Cohen (2002), Gerkmann and Hendriks (2012)
- Neural noise reduction in DeepFilterNet: Schröter, Escalante-B., Rosenkranz and Maier (2022, 2023)
- FT8 and FT4: Franke, Somerville and Taylor, "The FT4 and FT8 Communication Protocols", QEX, July/August 2020
- Impulse repair: Janssen, Veldhuis and Vries (1986)
- Login: SCRAM-SHA-256-PLUS, RFC 5802 and RFC 7677

Elecraft and K4 are trademarks of Elecraft, Inc. This project is independent and not affiliated with Elecraft.
