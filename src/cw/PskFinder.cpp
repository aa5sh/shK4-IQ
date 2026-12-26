#include "cw/PskFinder.h"
#include "cw/Psk31.h"
#include <algorithm>
#include <cmath>
#include <numbers>

namespace { constexpr double kTwoPi = 2 * std::numbers::pi; }

const std::vector<std::pair<int, int>> &PskFinder::usual()
{
    static const std::vector<std::pair<int, int>> list = {
        {1837, 1840}, {3579, 3583}, {7035, 7044}, {7069, 7074}, {10139, 10146}, {14069, 14074}, {18096, 18101}, {21069, 21074},
        {24919, 24924}, {28119, 28124}, {50289, 50294}};
    return list;
}

void PskFinder::reset()
{
    m_in.clear();
    m_rows = 0;
    std::fill(m_average.begin(), m_average.end(), 0.f);
}

bool PskFinder::process(const IqFrame &f, bool everywhere, std::vector<PskCandidate> &found)
{
    const bool resized = f.rate != m_rate;
    if (resized) {
        m_rate = f.rate;
        // Windows of 43 ms, of which the middle counts most: about one symbol. A quarter forward each time.
        for (m_n = 512; m_n * 24 < m_rate; m_n *= 2) {}
        m_fft = std::make_unique<Fft>(m_n);
        m_window.resize(size_t(m_n));
        for (int i = 0; i < m_n; ++i) m_window[size_t(i)] = float((.5 - .5 * std::cos(kTwoPi * i / m_n)) / m_n);
        m_average.assign(size_t(m_n), 0);
        m_work.resize(size_t(m_n));
    }
    if (resized || f.centerHz != m_center || f.discontinuity || everywhere != m_everywhere) {
        m_center = f.centerHz;
        m_everywhere = everywhere;
        reset();
        m_bins.clear();
        const double bin = double(m_rate) / m_n, low = double(m_center) - m_rate / 2.;
        for (int k = m_n / 40 + 3; k < m_n - m_n / 40 - 3; ++k) {
            const double khz = (low + k * bin) / 1000;
            if (everywhere || std::any_of(usual().begin(), usual().end(), [khz](auto &u) { return khz >= u.first && khz <= u.second; }))
                m_bins.push_back(k);
        }
        m_history.assign(m_bins.size() * kHistory, 0);
    }
    if (m_bins.empty()) return false;
    m_in.insert(m_in.end(), f.samples.begin(), f.samples.end());
    const int second = 4 * m_rate / m_n;
    bool fresh = false;
    size_t at = 0;
    for (; m_in.size() - at >= size_t(m_n); at += size_t(m_n / 4)) {
        for (int i = 0; i < m_n; ++i) m_work[size_t(i)] = m_in[at + size_t(i)] * m_window[size_t(i)];
        m_fft->forward(m_work.data());
        const size_t row = size_t(m_rows % kHistory);
        const float share = 1.f / float(std::min(m_rows + 1, kHistory / 2));
        for (int i = 0; i < m_n; ++i)           // lowest frequency first
            m_average[size_t(i)] += share * (std::norm(m_work[size_t((i + m_n / 2) % m_n)]) - m_average[size_t(i)]);
        for (size_t b = 0; b < m_bins.size(); ++b) {
            // As if the window had stood still: the phase of the bin's own frequency is taken out.
            const int turn = (m_bins[b] - m_n / 2) * (m_rows & 3) & 3;
            const C v = m_work[size_t((m_bins[b] + m_n / 2) % m_n)];
            m_history[b * kHistory + row] = turn == 0 ? v : turn == 1 ? C(v.imag(), -v.real()) : turn == 2 ? -v : C(-v.imag(), v.real());
        }
        if (++m_rows >= kHistory && m_rows % second == 0) {
            evaluate(found);
            fresh = true;
        }
    }
    m_in.erase(m_in.begin(), m_in.begin() + std::ptrdiff_t(at));
    return fresh;
}

void PskFinder::evaluate(std::vector<PskCandidate> &found)
{
    found.clear();
    const double bin = double(m_rate) / m_n, low = double(m_center) - m_rate / 2., rows = 4 * bin;       // a second
    std::vector<C> square(kHistory), copy;
    std::vector<float> some;
    std::vector<std::pair<PskCandidate, double>> beside;    // a stronger signal, and where that is
    const auto power = [this](int k) { return m_average[size_t(k)]; };
    const auto line = [&](const C *x, double hz) {          // how much of it is at this frequency
        std::complex<double> sum = 0;
        for (int t = 0; t < kHistory; ++t) sum += std::complex<double>(x[t]) * std::polar(1., -kTwoPi * hz / rows * t);
        return sum;
    };
    for (size_t b = 0; b < m_bins.size(); ++b) {
        const int k = m_bins[b];
        const bool peak = power(k) >= power(k - 1) && power(k) >= power(k + 1);     // else perhaps beside a stronger one
        some.assign(m_average.begin() + std::max(0, k - 100), m_average.begin() + std::min(m_n, k + 100));
        const auto mid = some.begin() + std::ptrdiff_t(some.size() * 2 / 5);
        std::nth_element(some.begin(), mid, some.end());
        const float noise = *mid + 1e-20f;
        if (power(k) < 1.6f * noise) continue;

        // Oldest first. Clipped, or one click of noise would look like every line at once.
        const C *h = &m_history[b * kHistory];
        std::vector<C> z(h + m_rows % kHistory, h + kHistory);
        z.insert(z.end(), h, h + m_rows % kHistory);
        float mean = 0, total = 0;
        for (const C &v : z) mean += std::norm(v) / kHistory;
        for (int t = 0; t < kHistory; ++t) {
            const float p = std::norm(z[size_t(t)]), keep = std::min(1.f, 3 * mean / (p + 1e-30f));
            z[size_t(t)] *= std::sqrt(keep);
            square[size_t(t)] = z[size_t(t)] * z[size_t(t)];
            total += p * keep;
        }
        copy = square;
        m_across.forward(copy.data());
        const auto top = std::max_element(copy.begin(), copy.end(), [](auto &x, auto &y) { return std::norm(x) < std::norm(y); });
        if (std::abs(*top) < .25f * total) continue;
        const int i = int(top - copy.begin());
        const float l = std::abs(copy[size_t((i + kHistory - 1) % kHistory)]), c = std::abs(*top), r = std::abs(copy[size_t((i + 1) % kHistory)]);
        const double twice = (i + (r > l ? double(r / (c + r)) : -double(l / (c + l)))) * rows / kHistory;

        // Half of that, or half a turn further: the one nearer to the middle of the energy.
        float around = 0;
        double middle = 0;
        for (int d = -2; d <= 2; ++d) {
            const float p = std::max(0.f, power(k + d) - noise);
            around += p;
            middle += d * bin * double(p);
        }
        middle /= double(around) + 1e-30;
        double off = std::remainder(twice / 2, rows / 2);
        if (std::abs(off) > .55 * bin) {
            if (!peak) continue;                // another bin is nearer
            off = middle + std::remainder(off - middle, rows / 2);
        }
        if (!peak) around = std::max(0.f, power(k) - noise) * 2;

        const std::complex<double> carrier = line(square.data(), twice);
        const double strength = std::abs(carrier) + 1e-30;
        // Morse and carriers have a line before they are squared.
        if (std::norm(line(z.data(), off)) > .2 * kHistory * double(total)) continue;
        // The strength goes up and down with the symbols, so both side lines agree.
        const auto up = line(square.data(), twice + Psk31Demodulator::kBaud), down = line(square.data(), twice - Psk31Demodulator::kBaud);
        if ((up * down * std::conj(carrier) * std::conj(carrier)).real() / std::pow(strength, 4) < .003) continue;
        const double hz = low + k * bin + off;
        const PskCandidate p{hz, float(10 * std::log10(double(std::max(around, noise * .1f) / noise) * bin / 500))};
        if (!peak) {
            const auto strongest = std::max_element(m_average.begin() + std::max(0, k - 4), m_average.begin() + std::min(m_n, k + 5));
            beside.push_back({p, low + double(strongest - m_average.begin()) * bin});
            continue;
        }
        const auto near = std::find_if(found.begin(), found.end(), [hz](auto &f) { return std::abs(f.hz - hz) < 30; });
        if (near == found.end()) found.push_back(p);
        else if (near->snrDb < p.snrDb) *near = p;
    }
    // Morse has edges that look like it, so only beside other PSK31.
    const size_t peaks = found.size();
    for (const auto &[p, strong] : beside) {
        const auto close = [&found](size_t n, double hz, double reach) {
            return std::any_of(found.begin(), found.begin() + std::ptrdiff_t(n), [=](auto &f) { return std::abs(f.hz - hz) < reach; });
        };
        if (close(peaks, strong, 30) && !close(found.size(), p.hz, 30)) found.push_back(p);
    }
    std::sort(found.begin(), found.end(), [](auto &a, auto &b) { return a.snrDb > b.snrDb; });
    // What is left of a strong one, half a turn further
    const double turn = rows / 2;
    for (size_t i = 0; i < found.size(); ++i)
        std::erase_if(found, [strong = found[i], turn](auto &f) {
            const double away = std::abs(f.hz - strong.hz);
            return away < 120 && f.snrDb < strong.snrDb - (std::abs(std::remainder(away, turn)) < 4 ? 8 : 30);
        });
}
