#pragma once
#include "dsp/Fft.h"
#include <QMetaType>
#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>
#include <vector>

// Audio levels in bands a sixth of an octave wide, as on a real-time analyzer.
struct AudioLevels {
    static constexpr int kBands = 40;
    static double edgeHz(int i) { return 80 * std::pow(2., i / 6.); }           // of band i, up to 8.1 kHz
    std::array<float, kBands> before{}, after{};    // of the equalizer, in dB; a tone of amplitude 1 reads 0
    float signalDb = 0;         // the channel's power over the noise
    bool open = true;           // the squelch
    // What is heard once more, in even steps from 0 Hz up to 6 kHz, on the same scale.
    static constexpr double kFineHz = 48000. / 4096;
    static constexpr int kFine = 512;
    std::vector<float> fine;
};
Q_DECLARE_METATYPE(AudioLevels)

class AudioSpectrum {
public:
    void reset() { m_at = 0; }
    // True when there is a new spectrum, 23 times a second.
    bool push(float x)
    {
        m_in[m_at++] = x;
        if (m_at < size_t(N)) return false;
        for (size_t i = 0; i < size_t(N); ++i)
            m_work[i] = m_in[i] * float(.5 - .5 * std::cos(2 * std::numbers::pi * double(i) / N));
        std::copy(m_in.begin() + N / 2, m_in.end(), m_in.begin());
        m_at = N / 2;
        m_fft.forward(m_work.data());
        return true;
    }
    void bands(std::array<float, AudioLevels::kBands> &db) const
    {
        constexpr double kBin = 48000. / N;
        for (int b = 0; b < AudioLevels::kBands; ++b) {
            // Narrow bands get their share of a bin.
            const double low = AudioLevels::edgeHz(b) / kBin + .5, high = AudioLevels::edgeHz(b + 1) / kBin + .5;
            double sum = 0;
            for (int k = int(low); k <= int(high); ++k)
                sum += std::norm(m_work[size_t(k)]) * (std::min(high, k + 1.) - std::max(low, double(k)));
            db[size_t(b)] = float(10 * std::log10(sum * 4 / (.375 * N * N) + 1e-12));
        }
    }
    void fine(std::vector<float> &db) const
    {
        static_assert(AudioLevels::kFineHz * N == 48000);
        db.resize(size_t(AudioLevels::kFine));
        for (size_t k = 0; k < db.size(); ++k)
            db[k] = float(10 * std::log10(double(std::norm(m_work[k])) * 16 / (double(N) * N) + 1e-12));
    }
private:
    static constexpr int N = 4096;
    Fft m_fft{N};
    std::vector<float> m_in = std::vector<float>(N);
    std::vector<Fft::C> m_work = std::vector<Fft::C>(N);
    size_t m_at = 0;
};
