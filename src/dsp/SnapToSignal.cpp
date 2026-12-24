#include "dsp/SnapToSignal.h"
#include <algorithm>
#include <cmath>

namespace {
constexpr double kVoiceMargin = 8000;

std::optional<qint64> carrier(const SpectrumSlice &s, double at, double reach)
{
    const int n = int(s.db.size());
    const int lo = std::max(1, int(std::ceil((at - reach - s.firstHz) / s.binHz)));
    const int hi = std::min(n - 2, int(std::floor((at + reach - s.firstHz) / s.binHz)));
    if (lo > hi) return {};
    const int top = int(std::max_element(s.db.begin() + lo, s.db.begin() + hi + 1) - s.db.begin());
    // On the slope of something outside the reach, the top is no peak.
    if (s.db[size_t(top)] < s.db[size_t(top - 1)] || s.db[size_t(top)] < s.db[size_t(top + 1)]) return {};
    std::vector<float> sorted = s.db;
    const auto middle = sorted.begin() + n / 3;
    std::nth_element(sorted.begin(), middle, sorted.end());
    if (s.db[size_t(top)] < *middle + 5) return {};
    const float a = s.db[size_t(top - 1)], b = s.db[size_t(top)], c = s.db[size_t(top + 1)], bend = a - 2 * b + c;
    const double shift = bend < 0 ? std::clamp(.5f * (a - c) / bend, -.5f, .5f) : 0;
    return qRound64((s.firstHz + (top + shift) * s.binHz) / 10) * 10;
}

std::optional<qint64> voice(const SpectrumSlice &s, double at, bool upper)
{
    const int n = int(s.db.size());
    if (n < 20 || s.binHz > 200) return {};
    std::vector<float> sorted = s.db;
    const auto quiet = sorted.begin() + n * 7 / 20;     // not lower: the ends of the span fall off
    std::nth_element(sorted.begin(), quiet, sorted.end());
    // Running sum of the level above the noise, limited so that one strong
    // syllable, or a strong neighbor, does not decide it all.
    std::vector<double> sum(size_t(n) + 1);
    for (int i = 0; i < n; ++i) sum[size_t(i) + 1] = sum[size_t(i)] + std::clamp(s.db[size_t(i)] - *quiet - 1.f, 0.f, 20.f);
    // The mean between two audio frequencies of a station whose carrier is at c.
    const auto level = [&](double c, double from, double to) {
        double a = upper ? c + from : c - to, b = upper ? c + to : c - from;
        const int i = std::clamp(int(std::lround((a - s.firstHz) / s.binHz)), 0, n - 1);
        const int j = std::clamp(int(std::lround((b - s.firstHz) / s.binHz)), i + 1, n);
        return (sum[size_t(j)] - sum[size_t(i)]) / (j - i);
    };
    const double side = upper ? 1 : -1;
    double best = -1e9, bestHz = 0;
    // at lies in the voice, or up to 400 Hz on the other side of the carrier.
    for (double off = -400; off <= 2900; off += 25) {
        const double c = at - side * off;
        // Most stations transmit from about 100 Hz up.
        const double score = level(c, 100, 900) + level(c, 100, 2500) - 1.5 * level(c, -600, 50) - .5 * level(c, 3000, 3600);
        if (score > best) best = score, bestHz = c;
    }
    if (level(bestHz, 250, 2500) < 3 || best < 4) return {};
    const auto round = [bestHz](double step) { return std::round(bestHz / step) * step; };
    if (std::abs(round(1000) - bestHz) <= 200) return qRound64(round(1000));
    if (std::abs(round(500) - bestHz) <= 80) return qRound64(round(500));
    return qRound64(round(100));
}
}

double snapMargin(int mode, double reach) { return mode == 1 || mode == 2 ? kVoiceMargin : reach + 3000; }

std::optional<qint64> snapToSignal(const SpectrumSlice &s, double at, int mode, double reach)
{
    if (s.db.size() < 5 || s.binHz <= 0) return {};
    switch (mode) {
    case 3: case 5: case 7: return carrier(s, at, reach);
    case 1: case 2: return voice(s, at, mode == 2);
    default: return {};
    }
}
