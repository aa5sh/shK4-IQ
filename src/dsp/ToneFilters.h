#pragma once
#include "dsp/Fft.h"
#include <QtGlobal>
#include <array>
#include <complex>
#include <vector>

// Placed by the user. Stays on its radio frequency when the receiver tunes.
struct Notch {
    qint64 hz = 0;
    int widthHz = 100;
    bool operator==(const Notch &) const = default;
};
struct ToneSettings {
    std::vector<Notch> notches;
    bool autoNotch = false;     // carriers in SSB and AM
    bool peak = false;          // CW
    int notchWidthHz = 30, prominenceDb = 10;
    int peakWidthHz = 110, searchHz = 250, backgroundPercent = 20;
    bool operator==(const ToneSettings &) const = default;
};

// Notches out carriers and lifts a CW signal out of the noise, on the tuned
// 48 kHz I/Q ahead of the detector and the AGC, so that a carrier does not hold
// the volume down either.
class ToneFilters {
public:
    static constexpr int kRate = 48000;
    using C = std::complex<float>;
    void set(const ToneSettings &s);
    // The passband is relative to tuneHz. Modes as in Tuning.
    void setChannel(qint64 tuneHz, int mode, int lowHz, int highHz);
    void resetDetection() { m_carriers.clear(); m_manual.clear(); m_resonator = {}; m_peak = 0; forget(); }
    // The signal before the channel filter: neighbors help to judge a carrier.
    void listen(const C *x, int n);
    void apply(C *x, int n);    // after the channel filter

    // What they are doing now, for display.
    std::vector<qint64> carriers() const;
    qint64 peakHz() const;      // 0 when off

    bool notches() const { return m_settings.autoNotch && (m_mode == 1 || m_mode == 2 || m_mode == 5); }
    bool peaks() const { return m_settings.peak && (m_mode == 3 || m_mode == 7); }
private:
    static constexpr int N = 4096, kHop = N / 2;        // 11.7 Hz bins, 43 ms
    static constexpr double kBin = double(kRate) / N;
    struct Section { std::complex<double> x{}, y{}; };
    struct Carrier { double hz; int missing = 0; std::array<Section, 2> state{}; };
    struct Manual { Notch notch; std::array<Section, 3> state{}; };

    void analyze();
    void findCarriers();
    void followPeak();
    bool peakInBand() const { return m_peak >= m_low && m_peak <= m_high; }
    void forget();              // the spectrum statistics
    double refine(const std::vector<float> &p, int k) const;     // Hz of the maximum at bin k
    static size_t at(int k) { return size_t(k & (N - 1)); }
    static void notch(C *x, int n, Section &s, double hz, double widthHz);

    ToneSettings m_settings;
    qint64 m_tune = 0;
    int m_mode = 2, m_low = 150, m_high = 2850;
    Fft m_fft{N};
    std::vector<float> m_window;
    std::vector<C> m_in = std::vector<C>(N), m_work = std::vector<C>(N);
    // Per bin: smoothed power, its minimum now and in the last half window, long mean.
    std::vector<float> m_power = std::vector<float>(N), m_lowNow = m_power, m_lowBefore = m_power, m_mean = m_power;
    int m_fill = 0, m_frames = 0;
    std::vector<Carrier> m_carriers;
    std::vector<Manual> m_manual;
    double m_peak = 0;          // Hz from m_tune
    std::array<Section, 2> m_resonator{};
};
