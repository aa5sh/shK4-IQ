#pragma once
#include <algorithm>
#include <cmath>
#include <vector>

// Restores the loudness a noise reducer takes from the wanted signal, so that
// switching methods or strengths does not change the volume.
//
// It compares the audio before and after the reducer, but only while the
// reducer lets most of it through. Between words the reducer is cutting deep,
// and learning there would turn the noise back up.
class LoudnessMatch {
    static constexpr float kRate = 48000;
public:
    void reset(int latency)
    {
        m_dry.assign(size_t(std::max(latency, 1)), 0.f);
        m_at = 0;
        m_in = m_out = m_sumIn = m_sumOut = 0;
        m_gain = 1;
    }
    void setStrength(float s) { m_open = std::pow(10.f, -std::min(6 + 34 * s, 27.f) / 30); }  // a third of the cut, in dB
    float gain() const { return m_gain; }
    // `dry` is what went into the reducer now, `wet` what came out (delayed by the latency).
    float process(float dry, float wet)
    {
        const float old = m_dry[m_at];
        m_dry[m_at] = dry;
        m_at = (m_at + 1) % m_dry.size();
        m_in += (old * old - m_in) / (.03f * kRate);
        m_out += (wet * wet - m_out) / (.03f * kRate);
        if (m_in > 1e-12f && m_out > m_open * m_in) {
            m_sumIn += (m_in - m_sumIn) / kRate;            // 1 s of speech
            m_sumOut += (m_out - m_sumOut) / kRate;
            const float target = std::clamp(std::sqrt(m_sumIn / m_sumOut), 1.f, 2.8f);
            m_gain += (target - m_gain) / (.5f * kRate);
        }
        return wet * m_gain;
    }
private:
    std::vector<float> m_dry{0.f};
    size_t m_at = 0;
    float m_open = .2f, m_in = 0, m_out = 0, m_sumIn = 0, m_sumOut = 0, m_gain = 1;
};
