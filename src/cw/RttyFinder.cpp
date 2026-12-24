#include "cw/RttyFinder.h"
#include <algorithm>
#include <cmath>
#include <numbers>

void RttyFinder::reset()
{
    m_in.clear();
    m_rows = 0;
}

bool RttyFinder::process(const IqFrame &f, std::vector<RttyCandidate> &found)
{
    if (f.rate != m_rate) {
        m_rate = f.rate;
        // Windows of about one bit, 21 ms, half overlapped.
        for (m_n = 256; m_n * 48 < m_rate; m_n *= 2) {}
        m_fft = std::make_unique<Fft>(m_n);
        m_window.resize(size_t(m_n));
        for (int i = 0; i < m_n; ++i)
            m_window[size_t(i)] = float((.5 - .5 * std::cos(2 * std::numbers::pi * i / m_n)) / m_n);
        m_history.assign(size_t(m_n) * kHistory, 0);
        m_average.resize(size_t(m_n));
        m_work.resize(size_t(m_n));
        reset();
    }
    if (f.centerHz != m_center || f.discontinuity) {
        m_center = f.centerHz;
        reset();
    }
    m_in.insert(m_in.end(), f.samples.begin(), f.samples.end());
    const int second = 2 * m_rate / m_n;
    bool fresh = false;
    size_t at = 0;
    for (; m_in.size() - at >= size_t(m_n); at += size_t(m_n / 2)) {
        for (int i = 0; i < m_n; ++i) m_work[size_t(i)] = m_in[at + size_t(i)] * m_window[size_t(i)];
        m_fft->forward(m_work.data());
        const size_t row = size_t(m_rows % kHistory);
        for (int i = 0; i < m_n; ++i)           // lowest frequency first
            m_history[size_t(i) * kHistory + row] = std::norm(m_work[size_t((i + m_n / 2) % m_n)]);
        if (++m_rows >= kHistory && m_rows % second == 0) {
            evaluate(found);
            fresh = true;
        }
    }
    m_in.erase(m_in.begin(), m_in.begin() + std::ptrdiff_t(at));
    return fresh;
}

void RttyFinder::evaluate(std::vector<RttyCandidate> &found)
{
    found.clear();
    const double bin = double(m_rate) / m_n, low = double(m_center) - m_rate / 2.;
    for (int k = 0; k < m_n; ++k) {
        const float *v = &m_history[size_t(k) * kHistory];
        float sum = 0;
        for (int t = 0; t < kHistory; ++t) sum += v[t];
        m_average[size_t(k)] = sum / kHistory;
    }
    constexpr int kStep = 64;
    std::vector<float> noise, some;
    for (int c = 0; c < m_n; c += kStep) {
        some.assign(m_average.begin() + std::max(0, c - kStep), m_average.begin() + std::min(m_n, c + 2 * kStep));
        const auto mid = some.begin() + std::ptrdiff_t(some.size() * 2 / 5);
        std::nth_element(some.begin(), mid, some.end());
        noise.push_back(*mid + 1e-20f);
    }

    struct Pair { double hz; float power, noise, score; };
    std::vector<Pair> pairs;
    const int gap = int(std::lround(kShift / bin)), edge = m_n / 40 + 2;
    for (int k = edge; k + gap < m_n - edge; ++k) {
        const float n = noise[size_t(k / kStep)], a = m_average[size_t(k)], b = m_average[size_t(k + gap)];
        if (std::min(a, b) < 3 * n || std::max(a, b) > 12 * std::min(a, b)) continue;
        const float *s = &m_history[size_t(k) * kHistory], *m = &m_history[size_t(k + gap) * kHistory];
        // Each tone against its own strength: fading often takes one more than the other.
        float same = 0, total = 0;
        int high = 0, turns = 0, silent = 0, last = 0;
        for (int t = 0; t < kHistory; ++t) {
            const float x = m[t] / b, y = s[t] / a;
            same += std::min(x, y);
            total += std::max(x, y);
            silent += std::max(x, y) < .35f;
            if (x > 2 * y || y > 2 * x) {
                const int side = x > y ? 1 : -1;
                turns += last && side != last;
                last = side;
                high += side > 0;
            }
        }
        const float overlap = same / total;
        const double seconds = kHistory * m_n / 2. / m_rate;
        // Morse leaves gaps, FT8 turns slowly, and voice has both tones at once.
        if (overlap > .42f || silent > kHistory / 5 || turns < 7 * seconds || high < kHistory / 6 || high > kHistory * 5 / 6) continue;
        const auto middle = [&](int i) {        // of the energy around it
            const float l = m_average[size_t(i - 1)], c = m_average[size_t(i)], r = m_average[size_t(i + 1)];
            return i + double(r - l) / double(l + c + r);
        };
        pairs.push_back({low + (middle(k) + middle(k + gap)) / 2 * bin, a + b, n, std::min(a, b) * (1 - overlap)});
    }
    std::sort(pairs.begin(), pairs.end(), [](auto &a, auto &b) { return a.score > b.score; });
    for (const Pair &p : pairs) {
        if (std::any_of(found.begin(), found.end(), [&p](auto &f) { return std::abs(f.hz - p.hz) < 250; })) continue;
        // The window spreads a tone over 1.5 bins.
        found.push_back({p.hz, float(10 * std::log10(std::max(p.power - 2 * p.noise, p.noise) / (p.noise * 500 / (1.5 * bin)) * 1.5))});
    }
}
