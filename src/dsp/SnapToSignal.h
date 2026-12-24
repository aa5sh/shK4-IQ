#pragma once
#include <QtGlobal>
#include <optional>
#include <vector>

// Part of a spectrum, averaged over some seconds. Levels in dB; the first bin
// is centered at firstHz.
struct SpectrumSlice {
    double firstHz = 0, binHz = 0;
    std::vector<float> db;
};

// Where to tune for the signal at a frequency, or nullopt if there is none that
// stands out. mode is a K4 MD value.
// CW and AM: the strongest carrier within reachHz.
// SSB: the suppressed carrier of the voice around atHz. That lies just outside
// the voice's steep edge, and is taken to the round kHz most stations use when
// one is close enough to be meant.
// Other modes have no carrier to find.
std::optional<qint64> snapToSignal(const SpectrumSlice &s, double atHz, int mode, double reachHz);
// How much of the spectrum around atHz that needs, to either side.
double snapMargin(int mode, double reachHz);
