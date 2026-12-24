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
    const int ms[] = {10, 22, 40};
    for (int i = 0; i < 3; ++i) m_keying[i].recent.assign(size_t(audioRate * ms[i] / 1000), 0.f);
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
        for (Keying &k : m_keying) k.add(a, m_audioRate);
        m_tonePhase = std::fmod(m_tonePhase + kTwoPi * m_tone / m_audioRate, kTwoPi);
        const C t(float(std::cos(m_tonePhase)), float(std::sin(m_tonePhase)));
        audio.push_back((y.real() * t.real() - y.imag() * t.imag()) * .1f / std::max(m_level, 1e-9f));
    }
    m_slow.erase(m_slow.begin(), m_slow.begin() + std::ptrdiff_t(from));
}

void SkimChannel::Keying::add(float level, int rate)
{
    sum += double(level) - double(recent[at]);
    recent[at] = level;
    at = (at + 1) % recent.size();
    const float a = float(std::max(sum, 0.) / double(recent.size())), r = float(rate);

    // Follows fading while the station sends, and holds through its pauses,
    // or it would sink until noise looked like keying.
    if (a > peak) peak += (a - peak) / (.008f * r);
    else peak -= (peak - floor) / ((down || run < rate / 2 ? 1.2f : 30.f) * r);
    if (!down) floor += (a - floor) / ((a < floor ? .05f : .4f) * r);
    if (peak > 1.6f * peakBefore) {             // a signal rose out of what was timed so far
        marks.clear();
        gaps.clear();
        peakBefore = peak;
    }
    peakBefore = std::max(peakBefore - peakBefore / (10.f * r), peak);

    ++run;
    const bool now = a > floor + (down ? .42f : .55f) * (peak - floor);
    if (now == down) return;
    if (run > rate / 70 && run < rate * 4 / 5) {                    // 14 ms to 0.8 s
        auto &list = down ? marks : gaps;
        list.push_back(run);
        if (list.size() > 50) list.pop_front();
    }
    down = now;
    run = 0;
}

double SkimChannel::Keying::fit(int rate, int &wpm) const
{
    if (marks.size() < 12 || gaps.size() < 12) return 0;
    // The unit that best explains everything heard: marks of one and three
    // units, gaps of one, three and more. Filtering lengthens the marks and
    // shortens the gaps by the same amount, so that is fitted too.
    const auto one = [](double length, double unit) {
        const double d = (length - unit) / (.3 * unit);
        return 1 / (1 + d * d * d * d);
    };
    const auto three = [](double length, double unit) {             // by hand, long ones vary more
        const double d = (length - 3 * unit) / (.6 * unit);
        return 1 / (1 + d * d * d * d);
    };
    double bestScore = 0, best = 0;
    for (double unit = 1.2 / 50 * rate; unit < 1.2 / 7 * rate; unit *= 1.02) {
        for (double longer = -.2; longer <= .41; longer += .1) {
            const double b = longer * unit;
            double hit = 0, score = 0;
            for (int m : marks) hit += std::max(one(m - b, unit), three(m - b, unit));
            // Dots alone also look like dashes sent three times as fast; the real dashes then fit nothing.
            if (hit < .65 * double(marks.size())) continue;
            score = hit;
            for (int g : gaps) score += g > 5 * unit ? .5 : std::max(one(g + b, unit), three(g + b, unit));
            if (score > bestScore) {
                bestScore = score;
                best = unit;
            }
        }
    }
    if (best > 0) wpm = int(std::lround(1.2 * rate / best));
    return bestScore / double(marks.size() + gaps.size());
}

int SkimChannel::wpm() const
{
    int result = 0;
    double best = .67;                          // noise alone reaches .65
    for (const Keying &k : m_keying) {
        int wpm = 0;
        if (const double f = k.fit(m_audioRate, wpm); f > best) {
            best = f;
            result = wpm;
        }
    }
    return result;
}
