#include "dsp/AudioChain.h"
#include <algorithm>
#include <chrono>

void AudioChain::setNoiseReduction(NrMethod method, float strength)
{
    m_wanted = method;
    m_strength = strength;
    if (method == m_method) {
        if (m_nr) m_nr->setStrength(strength);
        m_match.setStrength(strength);
    } else if (method != NrMethod::DeepFilter) {
        install(method, NoiseReducer::create(method));
    } else if (!m_loading.valid()) {
        m_loading = std::async(std::launch::async, [] { return NoiseReducer::create(NrMethod::DeepFilter); });
    }
}

void AudioChain::install(NrMethod method, std::unique_ptr<NoiseReducer> nr)
{
    m_method = method;
    m_nr = std::move(nr);
    m_gain.assign(m_nr ? size_t(m_nr->latency()) : 0, 0.f);
    m_late.assign(m_gain.size(), 0.f);
    m_fade = 0;
    if (m_nr) m_nr->setStrength(m_strength);
    m_match.reset(m_nr ? m_nr->latency() : 0);
    m_match.setStrength(m_strength);
}

void AudioChain::setNoiseBlanker(bool on, float level)
{
    if (on && !m_blank) m_blanker.reset();
    m_blank = on;
    m_blanker.setLevel(level);
}

float AudioChain::agc(float x)
{
    const float a = std::abs(x);
    if (a > m_envelope) {
        m_envelope += .03f * (a - m_envelope);              // 0.7 ms attack
        m_hang = Demodulator::kRate / 4;
    } else if (m_hang > 0) {
        --m_hang;
    } else {
        m_envelope += (a - m_envelope) / (.5f * Demodulator::kRate);
    }
    return .3f / std::max(m_envelope, 1e-6f);
}

bool AudioChain::process(const IqFrame &input, std::vector<float> &out, std::vector<float> *plain)
{
    if (m_loading.valid() && m_loading.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
        auto nr = m_loading.get();
        if (m_wanted == NrMethod::DeepFilter && m_method != m_wanted) install(m_wanted, std::move(nr));
    }
    if (m_blank) {
        m_work = input;                     // frames are shared with the spectrum
        m_blanker.process(m_work.samples.data(), m_work.samples.size(), m_work.rate);
    }
    const IqFrame &frame = m_blank ? m_work : input;
    m_audio.clear();
    const bool inside = m_demod.process(frame, m_audio);
    const int n = int(m_audio.size());
    for (float x : m_audio) m_gain.push_back(agc(x));
    m_late.insert(m_late.end(), m_audio.begin(), m_audio.end());

    if (m_nr) {
        // Reducers expect speech near a standard level; follow it slowly enough
        // (3 s) that they see a steady noise floor.
        m_scale.resize(size_t(n));
        m_dry = m_audio;
        for (int i = 0; i < n; ++i) {
            const float p = m_audio[size_t(i)] * m_audio[size_t(i)];
            m_level = m_level > 0 ? m_level + (p - m_level) / (3.f * Demodulator::kRate) : p + m_envelope * m_envelope / 9;
            m_scale[size_t(i)] = .05f / std::sqrt(m_level + 1e-14f);
            m_audio[size_t(i)] *= m_scale[size_t(i)];
        }
        m_nr->process(m_audio.data(), n);
        for (int i = 0; i < n; ++i) m_audio[size_t(i)] = m_match.process(m_dry[size_t(i)], m_audio[size_t(i)] / m_scale[size_t(i)]);
    }
    for (float x : m_audio) {
        m_fade = std::min(1.f, m_fade + 1.f / 2400);        // 50 ms, hides switching
        const float gain = m_gain.front() * m_fade;
        out.push_back(std::tanh(x * gain));
        if (plain) plain->push_back(std::tanh(m_late.front() * gain));
        m_gain.pop_front();
        m_late.pop_front();
    }
    return inside;
}
