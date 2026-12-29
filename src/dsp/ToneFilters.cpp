#include "dsp/ToneFilters.h"
#include <algorithm>
#include <cmath>
#include <numbers>

namespace {
constexpr double kTwoPi = 2 * std::numbers::pi;
constexpr int kHalfWindow = 20;         // frames: a carrier has to last 0.9 to 1.7 s
constexpr float kSteady = .4f;          // its weakest moment over its mean: voices waver
}

void ToneFilters::set(const ToneSettings &s)
{
    m_settings = s;
    if (std::abs(m_peak) > s.searchHz || !s.peak) {
        m_peak = 0;
        m_resonator = {};
    }
}

void ToneFilters::setChannel(qint64 tune, int mode, int low, int high)
{
    if (mode != m_mode) {
        resetDetection();
    } else if (tune != m_tune) {
        if (m_peak) m_peak += double(m_tune - tune);
        forget();
    }
    // Moving either filter edge can exclude a tracked signal without a retune.
    if (m_peak < low || m_peak > high || std::abs(m_peak) > m_settings.searchHz) {
        m_peak = 0;
        m_resonator = {};
    }
    // Track a whistle in RF coordinates across small steps. A notch outside
    // this passband can alias back into it at multiples of the 48 kHz rate.
    std::erase_if(m_carriers, [=](const Carrier &c) {
        const double hz = c.hz - double(tune);
        return hz < low || hz > high || (mode == 5 && std::abs(hz) < 80);
    });
    m_tune = tune;
    m_mode = mode;
    m_low = low;
    m_high = high;
}

void ToneFilters::forget()
{
    m_frames = m_fill = 0;
    std::fill(m_in.begin(), m_in.end(), C{});
}

void ToneFilters::listen(const C *x, int n)
{
    if (!notches()) m_carriers.clear();
    if (!notches() && !peaks()) {
        m_frames = m_fill = 0;
        return;
    }
    for (int i = 0; i < n; ++i) {
        m_in[size_t(N - kHop + m_fill)] = x[i];
        if (++m_fill == kHop) {
            m_fill = 0;
            analyze();
        }
    }
}

void ToneFilters::analyze()
{
    if (m_window.empty())               // Blackman-Harris: a strong carrier has no side lobes to notch
        for (int i = 0; i < N; ++i) {
            const double a = kTwoPi * i / N;
            m_window.push_back(float(.35875 - .48829 * std::cos(a) + .14128 * std::cos(2 * a) - .01168 * std::cos(3 * a)));
        }
    for (size_t i = 0; i < N; ++i) m_work[i] = m_in[i] * m_window[i];
    std::copy(m_in.begin() + kHop, m_in.end(), m_in.begin());
    m_fft.forward(m_work.data());
    const float settle = std::max(.08f, 1.f / float(m_frames + 1));      // a plain average at first
    const bool turn = m_frames % kHalfWindow == 0;
    for (size_t k = 0; k < N; ++k) {
        const float p = std::norm(m_work[k]) + 1e-20f;
        if (m_frames < 2) {             // the first one still holds samples from before
            m_power[k] = m_mean[k] = m_lowNow[k] = m_lowBefore[k] = p;
            continue;
        }
        m_power[k] += .5f * (p - m_power[k]);
        m_mean[k] += settle * (p - m_mean[k]);
        if (turn) {
            m_lowBefore[k] = m_lowNow[k];
            m_lowNow[k] = m_power[k];
        }
        m_lowNow[k] = std::min(m_lowNow[k], m_power[k]);
    }
    ++m_frames;
    if (notches() && m_frames > 2 * kHalfWindow) findCarriers();
    if (peaks() && m_frames > 14) followPeak();
}

double ToneFilters::refine(const std::vector<float> &p, int k) const
{
    const float a = std::log(p[at(k - 1)]), b = std::log(p[at(k)]), c = std::log(p[at(k + 1)]);
    const float bend = a - 2 * b + c;
    return (k + (bend < 0 ? std::clamp(.5f * (a - c) / bend, -.5f, .5f) : 0.f)) * kBin;
}

void ToneFilters::findCarriers()
{
    const float prominence = std::pow(10.f, float(m_settings.prominenceDb) / 10);
    const auto low = [this](int k) { return std::min(m_lowNow[at(k)], m_lowBefore[at(k)]); };
    struct Found { double hz; float power; };
    std::vector<Found> found;
    std::array<float, 52> around;
    for (int k = int(std::floor((m_low - 30) / kBin)); k <= int(std::ceil((m_high + 30) / kBin)); ++k) {
        if (m_mode == 5 && std::abs(k * kBin) < 80) continue;       // AM needs its carrier
        const float here = low(k);
        bool top = true;
        for (int d = 1; d <= 4 && top; ++d) top = here >= low(k - d) && here > low(k + d);
        if (!top || here < kSteady * m_mean[at(k)]) continue;
        size_t n = 0;
        for (int d = 5; d <= 30; ++d) {
            around[n++] = low(k - d);
            around[n++] = low(k + d);
        }
        std::nth_element(around.begin(), around.begin() + 26, around.end());
        if (here > prominence * around[26]) found.push_back({refine(m_mean, k), here});
    }
    std::sort(found.begin(), found.end(), [](const Found &a, const Found &b) { return a.power > b.power; });
    if (found.size() > 8) found.resize(8);

    for (Carrier &c : m_carriers) ++c.missing;
    for (const Found &f : found) {
        const double hz = double(m_tune) + f.hz;
        if (f.hz < m_low || f.hz > m_high || (m_mode == 5 && std::abs(f.hz) < 80)) continue;
        const auto c = std::find_if(m_carriers.begin(), m_carriers.end(), [&](const Carrier &c) { return std::abs(c.hz - hz) < 30; });
        if (c == m_carriers.end()) {
            m_carriers.push_back({hz});
        } else {
            c->hz += .4 * (hz - c->hz);
            c->missing = 0;
        }
    }
    std::erase_if(m_carriers, [](const Carrier &c) { return c.missing > 12; });
}

void ToneFilters::followPeak()
{
    // Around the VFO, where the operator put the station. Dits and dahs average out.
    const int range = m_settings.searchHz;
    const int lo = int(std::ceil(std::max(m_low, -range) / kBin)), hi = int(std::floor(std::min(m_high, range) / kBin));
    if (hi - lo < 2) return;
    int best = lo;
    for (int k = lo; k <= hi; ++k)
        if (m_mean[at(k)] > m_mean[at(best)]) best = k;
    std::vector<float> around;
    for (int d = 5; d <= 40; ++d) {
        around.push_back(m_mean[at(best - d)]);
        around.push_back(m_mean[at(best + d)]);
    }
    std::nth_element(around.begin(), around.begin() + 36, around.end());
    if (m_mean[at(best)] < 6 * around[36]) return;      // nothing there: stay
    const double hz = refine(m_mean, best);
    if (hz < m_low || hz > m_high || std::abs(hz) > range) return;
    const float current = m_mean[at(int(std::lround(m_peak / kBin)))];
    if (!peakInBand()) m_peak = hz;
    else if (std::abs(hz - m_peak) < 40) m_peak += .3 * (hz - m_peak);
    else if (m_mean[at(best)] > 4 * current) m_peak = hz;       // not for a brief rival
}

void ToneFilters::notch(C *x, int n, Section &s, double hz, double width)
{
    const double r = std::exp(-std::numbers::pi * width / kRate), a = kTwoPi * hz / kRate;
    const std::complex<double> zero = std::polar(1., a), pole = r * zero;
    const double gain = (1 + r) / 2;    // unity far away
    for (int i = 0; i < n; ++i) {
        const std::complex<double> in(x[i]);
        s.y = in - zero * s.x + pole * s.y;
        s.x = in;
        x[i] = C(gain * s.y);
    }
}

void ToneFilters::apply(C *x, int n)
{
    // Keep the running state of notches that stay.
    std::vector<Manual> manual;
    for (const Notch &want : m_settings.notches) {
        const double hz = double(want.hz - m_tune);
        if (hz < m_low - want.widthHz || hz > m_high + want.widthHz) continue;
        const auto old = std::find_if(m_manual.begin(), m_manual.end(), [&](const Manual &m) { return m.notch == want; });
        manual.push_back(old != m_manual.end() ? *old : Manual{want});
    }
    m_manual = std::move(manual);
    for (Manual &m : m_manual)          // three side by side: a flat bottom
        for (int i = 0; i < 3; ++i)
            notch(x, n, m.state[size_t(i)], double(m.notch.hz - m_tune) + (i - 1) * m.notch.widthHz / 3., m.notch.widthHz / 2.);
    for (Carrier &c : m_carriers)
        for (Section &s : c.state) notch(x, n, s, c.hz - double(m_tune), m_settings.notchWidthHz);
    if (!peaks() || !peakInBand()) return;
    const float background = float(m_settings.backgroundPercent) / 100;
    const double r = std::exp(-std::numbers::pi * m_settings.peakWidthHz / kRate);
    const std::complex<double> pole = std::polar(r, kTwoPi * m_peak / kRate);
    for (int i = 0; i < n; ++i) {
        std::complex<double> v(x[i]);
        for (Section &s : m_resonator) v = s.y = (1 - r) * v + pole * s.y;
        x[i] = background * x[i] + (1 - background) * C(v);
    }
}

std::vector<qint64> ToneFilters::carriers() const
{
    std::vector<qint64> hz;
    for (const Carrier &c : m_carriers) hz.push_back(qRound64(c.hz));
    std::sort(hz.begin(), hz.end());
    return hz;
}

qint64 ToneFilters::peakHz() const { return peaks() && peakInBand() ? m_tune + qRound64(m_peak) : 0; }
