#pragma once
#include "dsp/Fft.h"
#include "dsp/Squelch.h"
#include "dsp/ToneFilters.h"
#include "net/IqProtocol.h"
#include <algorithm>
#include <cmath>
#include <optional>
#include <utility>

// What to listen to. Mode uses the K4's MD numbering; filter edges are
// relative to tuneHz, as in RadioState::passband().
struct Tuning {
    qint64 tuneHz = 0;
    int mode = 2;               // 1 LSB, 2 USB, 3 CW, 4 FM, 5 AM, 6 DATA, 7 CW-R, 9 DATA-R
    int lowHz = 150, highHz = 2850;
    int cwPitchHz = 600;
    // Between which audio pitches the detector puts what lies from low to high, relative to
    // tuneHz. FM has no such relation.
    std::optional<std::pair<double, double>> heard(double low, double high) const
    {
        if (mode == 4) return {};
        if (mode == 3) low += cwPitchHz, high += cwPitchHz;
        if (mode == 7) low -= cwPitchHz, high -= cwPitchHz;
        const double a = std::abs(low), b = std::abs(high);
        return std::pair{low < 0 && high > 0 ? 0. : std::min(a, b), std::max(a, b)};    // folded at zero
    }
    bool operator==(const Tuning &) const = default;
};

// I/Q to audio at 48 kHz: tune, decimate, channel filter, detect. No level control.
class Demodulator {
public:
    static constexpr int kRate = 48000;
    void resetStream();
    void setTuning(const Tuning &t);
    ToneFilters &tones() { return m_tones; }
    Squelch &squelch() { return m_squelch; }
    // Appends frame.samples.size() * 48000 / frame.rate samples. Returns false,
    // and appends silence, if tuneHz is outside the received span.
    // `open` gets what the squelch says, sample for sample.
    bool process(const IqFrame &frame, std::vector<float> &audio, std::vector<float> *open = nullptr);
    // Its two halves: appends tuneHz moved to 0, at 48 kHz, and turns that into audio.
    bool tune(const IqFrame &frame, std::vector<std::complex<float>> &base);
    void hear(std::vector<std::complex<float>> &base, std::vector<float> &audio, std::vector<float> *open = nullptr);

private:
    using C = std::complex<float>;
    static constexpr int kTaps = 2049, kFft = 4096, kChunk = kFft - kTaps + 1;
    void buildDecimator(int step);
    void buildFilter();
    void filter(C *x, int n);
    float detect(C z);

    Tuning m_tuning;
    ToneFilters m_tones;
    Squelch m_squelch;
    bool m_filterStale = true;
    int m_step = 0;
    std::vector<float> m_decimator;
    std::vector<C> m_input, m_base;         // decimator history + new samples; 48 kHz block
    std::complex<double> m_nco{1, 0}, m_pitch{1, 0};
    Fft m_fft{kFft};
    std::vector<C> m_kernel, m_history = std::vector<C>(kTaps - 1), m_work = std::vector<C>(kFft);
    C m_previous{};
    float m_dc = 0, m_deemphasis = 0;
};
