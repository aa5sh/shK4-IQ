#include "dsp/AudioChain.h"
#include <algorithm>
#include <chrono>
#include <utility>

void AudioChain::setNoiseReduction(NrMethod method, float strength, bool cw, float postFilterBeta)
{
    // libDF's 0 dB path skips its normal lookahead. Bypass the entire
    // chain of reduction and speech protection to keep plain audio aligned.
    if (method == NrMethod::DeepFilter && strength <= 0) method = NrMethod::Off;
    m_postFilterBeta = postFilterBeta;
    const Request next{method, cw && NoiseReducer::nnr(method)};
    if (m_failed && next == m_wanted) return; // retry on reselection, not every radio update
    m_failed = false;
    m_wanted = next;
    m_strength = strength;
    if (m_wanted == m_current) {
        updateReduction();
    } else if (method != NrMethod::DeepFilter && !NoiseReducer::nnr(method)) {
        install(m_wanted, NoiseReducer::create(method));
    } else {
        // Never leave a voice network running across a switch to CW or vice versa.
        if (cw && NoiseReducer::speechOnly(m_current.method))
            install({}, nullptr);
        else if (NoiseReducer::nnr(m_current.method) && cw != m_current.cw)
            install({}, nullptr);
        if (m_loading.valid()) return;
        m_pending = m_wanted;
        m_loading = std::async(std::launch::async, [request = m_pending] {
            return NoiseReducer::create(request.method, request.cw);
        });
    }
}

void AudioChain::install(Request method, std::unique_ptr<NoiseReducer> nr)
{
    m_failed = method.method != NrMethod::Off && !nr;
    m_current = nr ? method : Request{};
    m_nr = std::move(nr);
    m_gain.assign(m_nr ? size_t(m_nr->latency()) : 0, 0.f);
    m_late.assign(m_gain.size(), 0.f);
    m_open.assign(m_gain.size(), 0.f);
    m_fade = 0;
    m_match.reset(m_nr ? m_nr->latency() : 0);
    updateReduction();
}

void AudioChain::updateReduction()
{
    if (!m_nr) return;
    m_nr->setStrength(m_strength);
    m_nr->setPostFilterBeta(m_postFilterBeta);
    // LoudnessMatch uses the legacy 6–40 dB strength scale.
    const float match = m_current.method == NrMethod::DeepFilter
        ? std::clamp((100 * m_strength - 6) / 34, 0.f, 1.f) : m_strength;
    m_match.setStrength(match);
}

void AudioChain::setSquelch(bool on, float thresholdDb)
{
    if (on != m_demod.squelch().on()) {
        m_held.assign(on ? size_t(kLookAhead) : 0, {0.f, 0.f});
        m_fade = 0;
        m_gate = on ? 0 : 1;
    }
    m_demod.squelch().set(on, thresholdDb);
}

void AudioChain::setNoiseBlanker(bool on, float level)
{
    if (on && !m_blank) m_blanker.reset();
    m_blank = on;
    m_blanker.setLevel(level);
}

void AudioChain::setDynamics(const AudioDynamics &settings)
{
    m_holdSamples = std::clamp(settings.hangMs, 0, 1000) * Demodulator::kRate / 1000;
    m_hang = std::min(m_hang, m_holdSamples);
    m_releaseSamples = float(std::clamp(settings.releaseMs, 50, 3000) * Demodulator::kRate) / 1000;
    m_blanker.setTail(settings.blankerTailUs);
}

float AudioChain::agc(float x)
{
    const float a = std::abs(x);
    if (a > m_envelope) {
        m_envelope += .03f * (a - m_envelope);              // 0.7 ms attack
        m_hang = m_holdSamples;
    } else if (m_hang > 0) {
        --m_hang;
    } else {
        m_envelope += (a - m_envelope) / m_releaseSamples;
    }
    return .3f / std::max(m_envelope, 1e-6f);
}

void AudioChain::resetStream()
{
    m_demod.resetStream();
    m_blanker.reset();
    m_equalizer.reset();
    m_before.reset();
    m_after.reset();
    m_levels.reset();
    m_envelope = 1e-3f;
    m_hang = 0;
    m_level = 0;
    m_gate = m_demod.squelch().on() ? 0 : 1;
    m_held.assign(m_demod.squelch().on() ? kLookAhead : 0, {0.f, 0.f});
    // Recreate any stateful reducer. Slow models still load off the audio
    // thread and an outstanding, unused model has no previous audio in it.
    install({}, nullptr);
    setNoiseReduction(m_wanted.method, m_strength, m_wanted.cw, m_postFilterBeta);
}

const IqFrame &AudioChain::blank(const IqFrame &input)
{
    if (std::exchange(m_resetPending, false) || input.discontinuity) resetStream();
    if (!m_blank) return input;
    m_work = input;                         // frames are shared with the spectrum
    m_blanker.process(m_work.samples.data(), m_work.samples.size(), m_work.rate);
    return m_work;
}

bool AudioChain::process(const IqFrame &input, std::vector<float> &out, std::vector<float> *plain)
{
    m_audio.clear();
    m_opening.clear();
    const bool inside = m_demod.process(blank(input), m_audio, opening());
    finish(out, plain);
    return inside;
}

bool AudioChain::tune(const IqFrame &input, std::vector<std::complex<float>> &base) { return m_demod.tune(blank(input), base); }

void AudioChain::hear(std::vector<std::complex<float>> &base, std::vector<float> &out, std::vector<float> *plain)
{
    m_audio.clear();
    m_opening.clear();
    m_demod.hear(base, m_audio, opening());
    finish(out, plain);
}

void AudioChain::finish(std::vector<float> &out, std::vector<float> *plain)
{
    if (m_loading.valid() && m_loading.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
        auto nr = m_loading.get();
        if (m_pending == m_wanted) install(m_wanted, std::move(nr));
        else if (m_current != m_wanted) setNoiseReduction(m_wanted.method, m_strength, m_wanted.cw, m_postFilterBeta);
    }
    const bool squelched = m_demod.squelch().on();
    m_opening.resize(m_audio.size(), 1.f);
    m_open.insert(m_open.end(), m_opening.begin(), m_opening.end());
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
        const float level = x * gain;
        std::pair<float, float> now{std::tanh(m_equalizer.process(level)), std::tanh(m_late.front() * gain)};
        if (m_watched) {
            const bool ready = m_before.push(level);        // these two stay in step
            m_after.push(now.first);
            if (ready) {
                AudioLevels l;
                m_before.bands(l.before);
                m_after.bands(l.after);
                m_after.fine(l.fine);
                l.signalDb = m_demod.squelch().levelDb();
                l.open = m_demod.squelch().isOpen();
                m_levels = l;
            }
        }
        if (squelched) {
            // Opens in 5 ms, ahead of the signal, and closes in 40.
            m_gate = std::clamp(m_gate + (m_open.front() > 0 ? 1.f / 240 : -1.f / 1920), 0.f, 1.f);
            m_held.push_back(now);
            now = m_held.front();
            now.first *= m_gate;
            m_held.pop_front();
        }
        out.push_back(now.first);
        if (plain) plain->push_back(now.second);
        m_gain.pop_front();
        m_late.pop_front();
        m_open.pop_front();
    }
}
