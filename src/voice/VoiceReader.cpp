#include "voice/VoiceReader.h"
#include <algorithm>
#include <cmath>

namespace {
constexpr int kRate = VoicePhrase::kRate, kBefore = kRate * 3 / 10, kHold = kRate * 8 / 10;     // the squelch stays open that long
constexpr float kOpenDb = 4;
}

void VoiceReader::listenTo(int vfo, const std::optional<Tuning> &tuning)
{
    const bool other = vfo != m_vfo || !tuning || !m_tuning || tuning->mode != m_tuning->mode || std::abs(tuning->tuneHz - m_tuning->tuneHz) > 300;
    if (other) {
        finish();
        m_phrase.clear();
        m_demodulator = Demodulator();
        m_demodulator.squelch().set(true, kOpenDb);
    }
    m_vfo = vfo;
    m_tuning = tuning && isVoice(tuning->mode) ? tuning : std::nullopt;
    if (m_tuning) m_demodulator.setTuning(*m_tuning);
}

void VoiceReader::process(const IqFramePtr &frame)
{
    if (!m_tuning || frame->channel != m_vfo) return;
    m_audio.clear();
    m_open.clear();
    if (!m_demodulator.process(*frame, m_audio, &m_open)) return;
    m_now = frame->utcMs;
    for (size_t i = size_t(m_phase); i < m_audio.size(); i += 3) {      // the channel filter has left nothing above 8 kHz
        const bool open = i < m_open.size() && m_open[i] > 0;
        if (open && !m_speaking) {
            m_speaking = true;
            m_snr = 0;
            if (m_phrase.size() > size_t(kBefore)) m_phrase.erase(m_phrase.begin(), m_phrase.end() - kBefore);
            m_start = m_now - qint64(m_phrase.size()) * 1000 / kRate;
        }
        m_phrase.push_back(m_audio[i]);
        if (!m_speaking) {
            if (m_phrase.size() > size_t(2 * kBefore)) m_phrase.erase(m_phrase.begin(), m_phrase.end() - kBefore);
        } else if (!open) {
            finish();
        } else if (m_phrase.size() >= size_t(kLongest * kRate)) {       // where it is quietest in the last seconds
            constexpr size_t part = kRate / 10;
            size_t best = m_phrase.size();
            float least = INFINITY;
            for (size_t at = m_phrase.size() - 5 * kRate; at + part <= m_phrase.size(); at += part / 2) {
                float e = 0;
                for (size_t k = at; k < at + part; ++k) e += m_phrase[k] * m_phrase[k];
                if (e < least) least = e, best = at + part / 2;
            }
            emitFirst(best);
            m_snr = 0;
        }
    }
    m_phase = int((size_t(m_phase) + 3 * ((m_audio.size() - size_t(m_phase) + 2) / 3)) - m_audio.size());
    m_snr = std::max(m_snr, m_demodulator.squelch().levelDb());
}

void VoiceReader::finish()
{
    if (!m_speaking) return;
    m_speaking = false;
    // Without most of the silence that showed it was over.
    if (m_phrase.size() > size_t(kHold)) emitFirst(m_phrase.size() - size_t(kHold) + kBefore);
    m_phrase.clear();
}

void VoiceReader::emitFirst(size_t n)
{
    n = std::min(n, m_phrase.size());
    if (n >= size_t(kShortest * kRate)) {
        auto p = std::make_shared<VoicePhrase>();
        p->audio.assign(m_phrase.begin(), m_phrase.begin() + std::ptrdiff_t(n));
        float peak = 1e-12f;
        for (float v : p->audio) peak = std::max(peak, std::abs(v));
        for (float &v : p->audio) v *= .8f / peak;
        p->hz = m_tuning ? m_tuning->tuneHz : 0;
        p->vfo = m_vfo;
        p->startMs = m_start;
        p->snrDb = m_snr;
        emit phraseReady(p);
    }
    m_phrase.erase(m_phrase.begin(), m_phrase.begin() + std::ptrdiff_t(n));
    m_start += qint64(n) * 1000 / kRate;
}
