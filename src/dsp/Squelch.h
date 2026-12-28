#pragma once
#include "dsp/Fft.h"
#include <QtGlobal>
#include <complex>
#include <vector>

// Opens when the channel holds more power than the noise beside it would put there.
// That works before the AGC, which makes noise as loud as signals, needs no calibrated
// level, and holds for carriers and FM, which never pause.
class Squelch {
public:
    static constexpr int kRate = 48000;
    using C = std::complex<float>;
    // The threshold is in dB over the noise.
    void set(bool on, float thresholdDb) { m_on = on; m_threshold = thresholdDb; }
    void reset() { m_in.clear(); m_frames = m_hold = 0; m_level = m_noise = m_channel = 0; }
    bool on() const { return m_on; }
    void setChannel(qint64 tuneHz, int mode, int lowHz, int highHz);
    void listen(const C *x, int n);             // the tuned 48 kHz I/Q before the channel filter
    // After it. Appends 1 for each sample at which it is open, else 0.
    void measure(const C *x, int n, std::vector<float> &open);
    float levelDb() const { return m_level; }   // the channel's power over the noise, now
    bool isOpen() const { return !m_on || m_hold > 0; }
private:
    static constexpr int N = 2048;              // 23 Hz bins, 43 ms
    void estimate();
    bool m_on = false;
    float m_threshold = 6, m_level = 0;
    qint64 m_tune = 0;
    int m_mode = 0, m_low = 150, m_high = 2850;
    Fft m_fft{N};
    std::vector<float> m_window, m_power = std::vector<float>(N), m_sorted;
    std::vector<C> m_in;
    int m_frames = 0, m_hold = 0;
    float m_noise = 0, m_channel = 0;           // density per Hz; power in the channel
};
