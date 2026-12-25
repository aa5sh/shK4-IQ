#pragma once
#include "dsp/Fft.h"
#include <QtGlobal>
#include <array>
#include <vector>

// Makes one signal of MAIN and SUB, on separate antennas and tuned alike, at 48 kHz before the channel filter.
//
// The K4 samples both by the same clock, but starts and stamps them up to some milliseconds apart. So they are
// lined up by what they have in common. Until that is found, MAIN goes through alone.
//
// Then each is turned and weighted for the best ratio of signal to noise, some 20 times a second. The noise is
// that beside the filter, so if both antennas hear the same local noise, it cancels as well.
class Diversity {
public:
    using C = std::complex<float>;
    static constexpr int kRate = 48000;
    void setChannel(qint64 tuneHz, int lowHz, int highHz);
    // Appends to out what is ready. startNs is the radio's clock at the start of the block; gap says that it does
    // not follow the one before, and moved that its receiver was retuned.
    void add(int channel, const std::vector<C> &x, quint64 startNs, bool gap, bool moved, std::vector<C> &out);
    // Listens for 0.7 s, then holds the setting that leaves the least of what was in the filter. It ends by
    // itself with a gap or a change of tuning, after which it would no longer fit.
    void setNull(bool on);
    void reset();

    bool missing(int channel) const { return m_missing[channel]; }
    bool inStep() const { return m_inStep; }
    bool nulling() const { return m_null != Null::Off; }
    bool nulled() const { return m_null == Null::Held; }
    float nullDb() const { return m_nullDb; }           // how much less than on the antennas by themselves
    float subShare() const;                             // of the signal, 0 to 1
private:
    using D = std::complex<double>;
    struct Cov {                                        // of MAIN and SUB
        double a = 0, b = 0;
        D ab;
        void mix(const Cov &o, double k) { a += k * (o.a - a); b += k * (o.b - b); ab += k * (o.ab - ab); }
        void add(const Cov &o) { a += o.a; b += o.b; ab += o.ab; }
        Cov operator*(double k) const { return {a * k, b * k, ab * k}; }
    };
    using Weights = std::array<D, 2>;
    static double power(const Cov &r, const Weights &w);
    // The weights with the most, or the least, of r for the given noise.
    static double extreme(const Cov &r, const Cov &noise, bool most, Weights &w);
    static constexpr int kHop = 512, kFft = 1024, kSpan = 300;      // bins to either side, 14 kHz
    static constexpr int kLong = 16384, kSearch = 1500;             // 31 ms either way
    static constexpr int kTaps = 17;
    static constexpr int kMissing = kRate * 3 / 10;
    void step(std::vector<C> &out);
    void compare(const C *a, const C *b);
    void lookForLag();
    void shift(double samples);                         // SUB is so much later than MAIN
    void drop();
    void weigh(const C *a, const C *b);
    void forget();                                      // the lag found so far

    int m_low = 150, m_high = 2850;
    qint64 m_tune = 0;
    std::vector<C> m_queue[2];
    size_t m_drop[2] = {0, 0};
    qint64 m_endNs[2] = {0, 0};
    bool m_missing[2] = {false, false}, m_align = true;

    bool m_inStep = false, m_settled = false;
    double m_fraction = 0, m_lastLag = 0;
    int m_same = 0, m_blocks = 0, m_tries = 0;
    std::array<float, kTaps> m_taps{};
    std::vector<C> m_long[2];
    std::vector<Cov> m_cross = std::vector<Cov>(size_t(kLong));
    Fft m_longFft{kLong}, m_fft{kFft};

    std::vector<C> m_recent[2] = {std::vector<C>(kFft), std::vector<C>(kFft)};
    std::array<Cov, 2 * kSpan + 1> m_bins{};
    Cov m_noise, m_signal, m_heard;
    int m_frames = 0;
    Weights m_w{D(1), D(0)};
    enum class Null { Off, Listening, Held } m_null = Null::Off;
    int m_listened = 0;
    float m_nullDb = 0;
};
