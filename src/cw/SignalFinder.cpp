#include "cw/SignalFinder.h"
#include <algorithm>
#include <array>
#include <cmath>

bool SignalFinder::inCwSegment(double hz)
{
    static constexpr std::pair<double, double> kSegments[] = {
        {1800e3, 1840e3}, {3500e3, 3573e3}, {7000e3, 7074e3}, {10100e3, 10136e3}, {14000e3, 14074e3},
        {18068e3, 18100e3}, {21000e3, 21074e3}, {24890e3, 24915e3}, {28000e3, 28074e3}, {50000e3, 50100e3}};
    return std::any_of(std::begin(kSegments), std::end(kSegments),
                       [hz](auto s) { return hz >= s.first && hz < s.second; });
}

void SignalFinder::reset()
{
    m_in.clear();
    m_rows = 0;
    std::fill(m_average.begin(), m_average.end(), 0.f);
}

bool SignalFinder::process(const IqFrame &f, std::vector<CwCandidate> &found)
{
    if (f.rate != m_rate) {
        m_rate = f.rate;
        // About 23 Hz per bin at any rate: wide enough to see dots, narrow
        // enough to part neighbors.
        for (m_n = 256; m_n * 24 < m_rate; m_n *= 2) {}
        m_fft = std::make_unique<Fft>(m_n);
        m_window.resize(size_t(m_n));
        for (int i = 0; i < m_n; ++i)
            m_window[size_t(i)] = float((.5 - .5 * std::cos(2 * std::numbers::pi * i / m_n)) / m_n);
        m_average.assign(size_t(m_n), 0);
        m_history.assign(size_t(m_n) * kHistory, 0);
        m_work.resize(size_t(m_n));
        reset();
    }
    if (f.centerHz != m_center || f.discontinuity) {
        m_center = f.centerHz;
        reset();
    }
    m_in.insert(m_in.end(), f.samples.begin(), f.samples.end());
    bool fresh = false;
    size_t at = 0;
    for (; m_in.size() - at >= size_t(m_n); at += size_t(m_n / 2)) {
        for (int i = 0; i < m_n; ++i) m_work[size_t(i)] = m_in[at + size_t(i)] * m_window[size_t(i)];
        m_fft->forward(m_work.data());
        float *row = &m_history[size_t(m_rows % kHistory) * size_t(m_n)];
        const float a = 1.f / float(std::min(m_rows + 1, 3 * kRowsPerSecond));
        for (int i = 0; i < m_n; ++i) {
            row[i] = std::norm(m_work[size_t((i + m_n / 2) % m_n)]);        // lowest frequency first
            m_average[size_t(i)] += a * (row[i] - m_average[size_t(i)]);
        }
        ++m_rows;
        if (m_rows >= 3 * kRowsPerSecond && m_rows % kRowsPerSecond == 0) {
            evaluate(found);
            fresh = true;
        }
    }
    m_in.erase(m_in.begin(), m_in.begin() + std::ptrdiff_t(at));
    return fresh;
}

void SignalFinder::evaluate(std::vector<CwCandidate> &found)
{
    found.clear();
    const double bin = double(m_rate) / m_n, low = double(m_center) - m_rate / 2.;
    const auto &avg = m_average;

    // Noise near each bin: a low percentile, so that a crowded band does not raise it.
    constexpr int kStep = 64, kReach = 128;
    std::vector<float> noise, some;
    for (int c = 0; c < m_n; c += kStep) {
        some.assign(avg.begin() + std::max(0, c - kReach), avg.begin() + std::min(m_n, c + kReach));
        const auto mid = some.begin() + std::ptrdiff_t(some.size() * 2 / 5);
        std::nth_element(some.begin(), mid, some.end());
        noise.push_back(*mid + 1e-20f);
    }

    const int rows = std::min(m_rows, int(kHistory)), edge = m_n / 40;
    std::vector<float> v(size_t(rows), 0.f), sorted;
    for (int k = std::max(edge, 20); k < m_n - std::max(edge, 20); ++k) {
        const float p = avg[size_t(k)], n = noise[size_t(k / kStep)];
        if (p < 3.2f * n) continue;                                         // 5 dB
        if (m_segmentsOnly && !inCwSegment(low + k * bin)) continue;
        const auto near = [&](int r) { return *std::max_element(&avg[size_t(k - r)], &avg[size_t(k + r)] + 1); };
        if (near(3) > p || near(6) > 10 * p || near(16) > 1000 * p) continue;   // a skirt of something stronger
        int wide = 0;
        for (int i = std::max(0, k - 40); i <= std::min(m_n - 1, k + 40); ++i) wide += avg[size_t(i)] > std::max(p / 16, 2 * n);
        if (wide > 32) continue;                                            // voice and the like

        for (int t = 0; t < rows; ++t) {
            // Oldest first.
            const float *row = &m_history[size_t((m_rows - rows + t) % kHistory) * size_t(m_n)] + k;
            v[size_t(t)] = row[-1] + row[0] + row[1];
        }
        sorted = v;
        std::sort(sorted.begin(), sorted.end());
        const float off = sorted[size_t(rows / 5)], on = sorted[size_t(rows * 85 / 100)];
        if (on < 4 * off) continue;                                         // a steady carrier
        if (on < 8 * n) continue;                                           // it stopped; only the average remembers it
        const float middle = std::sqrt(on * off);
        int marks = 0;
        bool down = false;
        for (float x : v) {
            if (!down && x > 1.4f * middle) { down = true; ++marks; }
            else if (down && x < middle / 1.4f) down = false;
        }
        if (marks < rows / kRowsPerSecond) continue;                        // too slow for Morse

        const float a = avg[size_t(k - 1)], b = avg[size_t(k + 1)];
        const double shift = (b - a) / (a + p + b);
        const float tone = std::max(on - 3 * n, n) / 1.5f;                  // the window spreads it over 1.5 bins
        found.push_back({low + (k + shift) * bin,
                         float(10 * std::log10(tone / (n * 500 / (1.5 * bin))))});
    }
    std::sort(found.begin(), found.end(), [](auto &a, auto &b) { return a.snrDb > b.snrDb; });
}
