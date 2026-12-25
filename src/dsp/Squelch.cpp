#include "dsp/Squelch.h"
#include <algorithm>
#include <cmath>
#include <numbers>

void Squelch::setChannel(qint64 tuneHz, int mode, int lowHz, int highHz)
{
    if (tuneHz != m_tune) m_frames = 0;         // other neighbors; the noise so far does until they are known
    m_tune = tuneHz;
    m_mode = mode;
    m_low = lowHz;
    m_high = highHz;
}

void Squelch::listen(const C *x, int n)
{
    if (m_window.empty())
        for (int i = 0; i < N; ++i) m_window.push_back(float(.5 - .5 * std::cos(2 * std::numbers::pi * i / N)));
    for (int i = 0; i < n; ++i) {
        m_in.push_back(x[i] * m_window[m_in.size()]);
        if (m_in.size() < size_t(N)) continue;
        estimate();
        m_in.clear();
    }
}

void Squelch::estimate()
{
    m_fft.forward(m_in.data());
    ++m_frames;
    const float keep = 1 - 1.f / float(std::min(m_frames, 24));         // 1 s
    constexpr float kScale = 1 / (float(N) * .375f * float(N));         // so that the bins add up to the mean power
    for (size_t k = 0; k < size_t(N); ++k) m_power[k] = keep * m_power[k] + (1 - keep) * std::norm(m_in[k]) * kScale;
    if (m_frames < 4) return;                   // closed until then, or by the noise from before
    // The quieter part of the 14 kHz to either side: there may be other stations.
    constexpr float kBin = float(kRate) / N;
    m_sorted.clear();
    for (int k = -600; k <= 600; ++k) {
        const float hz = float(k) * kBin;
        if (hz < float(m_low - 200) || hz > float(m_high + 200)) m_sorted.push_back(m_power[size_t(k & (N - 1))]);
    }
    const auto quarter = m_sorted.begin() + std::ptrdiff_t(m_sorted.size() / 4);
    std::nth_element(m_sorted.begin(), quarter, m_sorted.end());
    // Of even noise the lower quarter ends below the mean, the further the less has been averaged (Wilson-Hilferty).
    const float spread = 1 / (9.f * float(std::min(m_frames, 47)));
    m_noise = *quarter / std::pow(1 - spread - .6745f * std::sqrt(spread), 3.f) / kBin;
}

void Squelch::measure(const C *x, int n, std::vector<float> &open)
{
    const float expected = m_noise * float(std::max(20, m_high - m_low)) + 1e-20f;
    const float opens = expected * std::pow(10.f, m_threshold / 10), closes = opens * .75f;
    // Morse and speech have pauses, a carrier has none.
    const bool fm = m_mode == 4;
    const int hold = fm ? kRate / 20 : kRate * 4 / 5;
    const float smooth = 1 / ((fm ? .005f : .025f) * kRate);
    for (int i = 0; i < n; ++i) {
        m_channel += (std::norm(x[i]) - m_channel) * smooth;
        if (m_noise > 0 && m_channel > (m_hold > 0 ? closes : opens)) m_hold = hold;
        else if (m_hold > 0) --m_hold;
        open.push_back(isOpen() ? 1.f : 0.f);
    }
    m_level = 10 * std::log10(std::max(m_channel, 1e-20f) / expected);
}
