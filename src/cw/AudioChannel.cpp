#include "cw/AudioChannel.h"
#include "cw/Fir.h"

AudioChannel::AudioChannel(int iqRate, double toneHz, double halfWidthHz)
    : m_iqRate(iqRate), m_decimate(iqRate / kRate), m_turn(std::polar(1.f, float(fir::kTwoPi * toneHz / kRate))),
      m_coarse(fir::lowpass(6 * m_decimate + 1, .4 / m_decimate)), m_fine(fir::lowpass(129, (halfWidthHz + 150) / kRate)),
      m_mixed(m_coarse.size() - 1), m_slow(m_fine.size() - 1)
{
}

void AudioChannel::process(const C *x, size_t n, double offsetHz, std::vector<float> &audio)
{
    fir::mix(x, n, offsetHz / m_iqRate, m_phase, m_mixed);
    size_t from = 0;
    for (; from + m_coarse.size() <= m_mixed.size(); from += size_t(m_decimate))
        m_slow.push_back(fir::dot(&m_mixed[from], m_coarse));
    m_mixed.erase(m_mixed.begin(), m_mixed.begin() + std::ptrdiff_t(from));
    for (from = 0; from + m_fine.size() <= m_slow.size(); ++from) {
        const C y = fir::dot(&m_slow[from], m_fine);
        audio.push_back(y.real() * m_tone.real() - y.imag() * m_tone.imag());
        m_tone = {m_tone.real() * m_turn.real() - m_tone.imag() * m_turn.imag(),
                  m_tone.real() * m_turn.imag() + m_tone.imag() * m_turn.real()};
    }
    m_tone /= std::abs(m_tone);
    m_slow.erase(m_slow.begin(), m_slow.begin() + std::ptrdiff_t(from));
}
