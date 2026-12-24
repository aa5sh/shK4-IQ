#include "dsp/SpectrumAnalyzer.h"
#include <algorithm>

void SpectrumAnalyzer::configure(int n, int rows)
{
    m_rows = rows;
    m_fft = Fft(n);
    m_window.resize(size_t(n));
    double sum = 0;
    for (int i = 0; i < n; ++i) {   // Blackman-Harris: -92 dB sidelobes
        const double a = 2 * std::numbers::pi * i / n;
        const double w = .35875 - .48829 * std::cos(a) + .14128 * std::cos(2 * a) - .01168 * std::cos(3 * a);
        m_window[size_t(i)] = float(w);
        sum += w;
    }
    m_norm = 1 / (sum * sum);
    m_work.resize(size_t(n));
    reset();
}

void SpectrumAnalyzer::reset()
{
    m_input.clear();
    m_power.assign(m_window.size(), 0.f);
    m_averaged = m_sinceRow = 0;
    m_clips = 0;
}

void SpectrumAnalyzer::process(const IqFrame &f, const Sink &sink)
{
    if (f.rate != m_rate || f.centerHz != m_center) {
        m_rate = f.rate;
        m_center = f.centerHz;
        reset();
    } else if (f.discontinuity) {
        m_input.clear();
    }
    m_clips += f.clips;
    m_input.insert(m_input.end(), f.samples.begin(), f.samples.end());

    const int n = m_fft.size();
    const int perRow = m_rate / m_rows;
    const int hop = std::min(n / 2, perRow);
    size_t start = 0;
    for (; start + size_t(n) <= m_input.size(); start += size_t(hop)) {
        for (int i = 0; i < n; ++i)
            m_work[size_t(i)] = m_input[start + size_t(i)] * m_window[size_t(i)];
        m_fft.forward(m_work.data());
        for (int i = 0; i < n; ++i)
            m_power[size_t(i)] += std::norm(m_work[size_t(i)]);
        ++m_averaged;
        m_sinceRow += hop;
        if (m_sinceRow < perRow) continue;
        m_sinceRow -= perRow;

        auto row = std::make_shared<SpectrumRow>();
        row->channel = f.channel;
        row->bits = f.bits;
        row->rate = m_rate;
        row->centerHz = m_center;
        row->utcMs = f.utcMs;
        row->clipped = float(m_clips) / float(2 * perRow);
        m_clips = 0;
        row->db.resize(size_t(n));
        const float k = float(m_norm / m_averaged);
        for (int i = 0; i < n; ++i)     // FFT order to low..high
            row->db[size_t(i)] = 10 * std::log10(m_power[size_t((i + n / 2) % n)] * k + 1e-20f);
        std::fill(m_power.begin(), m_power.end(), 0.f);
        m_averaged = 0;
        sink(row);
    }
    m_input.erase(m_input.begin(), m_input.begin() + std::ptrdiff_t(std::min(start, m_input.size())));
}
