#include "cw/SkimChannel.h"
#include <algorithm>
#include <cmath>
#include <numbers>

namespace {
constexpr double kTwoPi = 2 * std::numbers::pi;
std::vector<float> lowpass(int taps, double cutoff)     // cutoff as a fraction of the rate; Blackman
{
    std::vector<double> h(size_t(taps), 0.);
    double sum = 0;
    for (int i = 0; i < taps; ++i) {
        const double t = i - (taps - 1) / 2., w = .42 - .5 * std::cos(kTwoPi * i / (taps - 1)) + .08 * std::cos(2 * kTwoPi * i / (taps - 1));
        sum += h[size_t(i)] = w * (t == 0 ? 2 * cutoff : std::sin(kTwoPi * cutoff * t) / (std::numbers::pi * t));
    }
    std::vector<float> f;
    for (double v : h) f.push_back(float(v / sum));
    return f;
}
std::complex<float> dot(const std::complex<float> *x, const std::vector<float> &h)
{
    float re = 0, im = 0;
    for (size_t i = 0; i < h.size(); ++i) {
        re += x[i].real() * h[i];
        im += x[i].imag() * h[i];
    }
    return {re, im};
}
}

SkimChannel::SkimChannel(int iqRate, int audioRate, double toneHz)
    : m_iqRate(iqRate), m_audioRate(audioRate), m_decimate(iqRate / audioRate), m_tone(toneHz),
      m_coarse(lowpass(6 * m_decimate + 1, .4 / m_decimate)), m_fine(lowpass(audioRate / 17 | 1, 105. / audioRate)),
      m_mixed(m_coarse.size() - 1), m_slow(m_fine.size() - 1)
{
}

void SkimChannel::process(const C *x, size_t n, double offsetHz, std::vector<float> &audio)
{
    size_t at = m_mixed.size();
    m_mixed.resize(at + n);
    std::complex<double> z = std::polar(1., m_phase);
    const std::complex<double> turn = std::polar(1., -kTwoPi * offsetHz / m_iqRate);
    for (size_t i = 0; i < n; ++i) {
        const float c = float(z.real()), s = float(z.imag());
        m_mixed[at + i] = {x[i].real() * c - x[i].imag() * s, x[i].real() * s + x[i].imag() * c};
        z = {z.real() * turn.real() - z.imag() * turn.imag(), z.real() * turn.imag() + z.imag() * turn.real()};
    }
    m_phase = std::arg(z);

    size_t from = 0;
    for (; from + m_coarse.size() <= m_mixed.size(); from += size_t(m_decimate))
        m_slow.push_back(dot(&m_mixed[from], m_coarse));
    m_mixed.erase(m_mixed.begin(), m_mixed.begin() + std::ptrdiff_t(from));

    from = 0;
    for (; from + m_fine.size() <= m_slow.size(); ++from) {
        const C y = dot(&m_slow[from], m_fine);
        const float a = std::abs(y);
        // Fast up, slow down (5 s): key-down stays at one level between words.
        m_level += (a - m_level) / (a > m_level ? .01f * float(m_audioRate) : 5.f * float(m_audioRate));
        key(a);
        m_tonePhase = std::fmod(m_tonePhase + kTwoPi * m_tone / m_audioRate, kTwoPi);
        const C t(float(std::cos(m_tonePhase)), float(std::sin(m_tonePhase)));
        audio.push_back((y.real() * t.real() - y.imag() * t.imag()) * .1f / std::max(m_level, 1e-9f));
    }
    m_slow.erase(m_slow.begin(), m_slow.begin() + std::ptrdiff_t(from));
}

void SkimChannel::key(float a)
{
    m_smooth += (a - m_smooth) / (.007f * float(m_audioRate));
    ++m_run;
    const bool down = m_smooth > (m_down ? .4f : .55f) * m_level;
    if (down == m_down) return;
    if (m_run > m_audioRate / 70 && m_run < m_audioRate / 2) {      // 14 ms to half a second
        auto &list = m_down ? m_marks : m_gaps;
        list.push_back(m_run);
        if (list.size() > 60) list.pop_front();
    }
    m_down = down;
    m_run = 0;
}

int SkimChannel::wpm() const
{
    if (m_marks.size() < 12 || m_gaps.size() < 12) return 0;
    // Dots and the gaps inside letters are both one unit long. Filtering
    // lengthens one and shortens the other, so their mean is right.
    const auto shortest = [](const std::deque<int> &d) {
        std::vector<int> v(d.begin(), d.end());
        std::sort(v.begin(), v.end());
        const double limit = 1.8 * v[v.size() * 3 / 10];
        double sum = 0;
        int n = 0;
        for (int x : v) if (x < limit) { sum += x; ++n; }
        return sum / n;
    };
    const double unit = (shortest(m_marks) + shortest(m_gaps)) / 2 / m_audioRate;
    const int wpm = int(std::lround(1.2 / unit));
    return wpm >= 5 && wpm <= 60 ? wpm : 0;
}
