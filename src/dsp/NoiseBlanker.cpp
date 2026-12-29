#include "dsp/NoiseBlanker.h"
#include <algorithm>
#include <cmath>
#include <numbers>

void NoiseBlanker::setLevel(float s)
{
    // Multiple of the average envelope. Band noise and crowds of signals peak
    // at 3 to 4 times their average, so 4 is as low as is safe.
    m_threshold = 14 * std::pow(4.f / 14.f, std::clamp(s, 0.f, 1.f));
}

void NoiseBlanker::setTail(int us)
{
    m_tailUs = std::clamp(us, 10, 500);
    m_holdSamples = int(m_delay.size()) + std::max(1, int(std::lround(m_tailUs * 1e-6 * m_rate)));
}

void NoiseBlanker::configure(int rate)
{
    m_rate = rate;
    const auto samples = [&](double us) { return std::max(1, int(std::lround(us * 1e-6 * rate))); };
    const int ramp = samples(30);
    m_edge.resize(size_t(ramp + 1));
    for (int i = 0; i <= ramp; ++i)
        m_edge[size_t(i)] = float(.5 + .5 * std::cos(std::numbers::pi * i / ramp));
    m_delay.assign(size_t(ramp + samples(25)), C{});    // fully muted 25 us early
    setTail(m_tailUs);
    m_maxOver = samples(1500);
    m_track = float(1 - std::exp(-1 / (.010 * rate)));
    m_settle = samples(20000);
    m_at = 0;
    m_average = 0;
    m_hold = m_over = m_ramp = 0;
    m_activity = 0;
}

void NoiseBlanker::process(C *x, size_t n, int rate)
{
    if (rate != m_rate) configure(rate);
    size_t muted = 0;
    const int bottom = int(m_edge.size()) - 1;
    for (size_t i = 0; i < n; ++i) {
        const float a = std::sqrt(std::norm(x[i]));
        if (m_settle > 0) {             // learn the level before acting on it
            --m_settle;
            m_average += 5 * m_track * (a - m_average);
        } else {
            if (a > m_threshold * m_average) {
                m_hold = m_holdSamples;
                // Longer than any impulse, so a signal has come up: accept it.
                if (++m_over > m_maxOver) {
                    m_average = a;
                    m_over = m_hold = 0;
                }
            } else if (m_over > 0) {
                --m_over;
            }
            // Capped, so pulses barely raise the average they are judged by.
            m_average += m_track * (std::min(a, 2 * m_average + 1e-12f) - m_average);
        }
        if (m_hold > 0) {
            --m_hold;
            m_ramp = std::min(m_ramp + 1, bottom);
        } else {
            m_ramp = std::max(m_ramp - 1, 0);
        }
        muted += m_ramp > 0;
        const C out = m_delay[m_at] * m_edge[size_t(m_ramp)];
        m_delay[m_at] = x[i];
        m_at = (m_at + 1) % m_delay.size();
        x[i] = out;
    }
    if (n) m_activity += .1f * (float(muted) / float(n) - m_activity);
}
