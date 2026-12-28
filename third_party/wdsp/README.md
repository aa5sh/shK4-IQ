# WDSP neural noise reduction

From [TAPR/OpenHPSDR-wdsp at 92e842f90aa903f56f48a5df9a9375cdb1db7c38](https://github.com/TAPR/OpenHPSDR-wdsp/tree/92e842f90aa903f56f48a5df9a9375cdb1db7c38),
directory `wdsp 2.2.0/Source`. See [LICENSE](LICENSE) for Warren Pratt's copyright, GPL terms and speech training data attribution.

The inference layers and tensor reader are from `nnet.c` and `nnio.c` with their headers.
The local adaptation uses standard C allocation, omits WDSP logging, file access and global
model slots, and passes the embedded tensor reader directly to the network. Each network
owns its weights and recurrent state. The adapter in [WdspNnr.cpp](../../src/dsp/WdspNnr.cpp)
implements the resampling and overlap-add from `nnr.c` with the app's FFT at a fixed
48 kHz input rate. No WDSP radio channels or external model files are needed.

All models process mono 16 kHz audio with a 512-point transform and one hop of lookahead.

| File | Signal | Quality | Hop in samples |
| --- | --- | --- | --- |
| model0.bin | Speech | Standard | 256 |
| model1.bin | Speech | Premium | 256 |
| model2.bin | CW | Standard | 256 |
| model3.bin | CW | Premium | 128 |

The binary files are the original byte arrays. To reproduce them in this directory,
run the following with the upstream source directory as the first argument.

```python
from pathlib import Path
import sys

for k in range(4):
    text = (Path(sys.argv[1]) / f"nnr_model_{k}.c").read_text()
    values = text.split("data[] = {", 1)[1].split("}", 1)[0]
    data = bytes.fromhex(values.replace("0x", "").replace(",", ""))
    Path(f"model{k}.bin").write_bytes(data)
```
