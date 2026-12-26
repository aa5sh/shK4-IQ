#include "dsp/ClearFrequency.h"
#include "net/BandPlan.h"
#include <algorithm>
#include <cmath>

namespace {
constexpr double kStretch = .5;                 // seconds judged at a time: a syllable or a few dots
constexpr float kLongest = 3600;

bool isCw(int mode) { return mode == 3 || mode == 7; }
bool isData(int mode) { return mode == 6 || mode == 9; }
}

void ClearFrequency::reset()
{
    m_cells.clear();
    m_rate = 0;
    m_center = m_stretch = 0;
    m_utcMs = 0;
}

// Tuning moves the span. What is known of the part that stays in it is kept.
void ClearFrequency::place(double center, int rate)
{
    const double reach = rate * .47;            // the ends of the span fall off
    const qint64 first = qint64(std::ceil((center - reach) / kCell)), last = qint64(std::floor((center + reach) / kCell));
    std::vector<Cell> cells(size_t(std::max<qint64>(0, last - first)));
    for (size_t i = 0; i < cells.size(); ++i) {
        const qint64 old = first + qint64(i) - m_first;
        if (old >= 0 && old < qint64(m_cells.size())) cells[i] = m_cells[size_t(old)];
        cells[i].power = 0;
    }
    m_cells = std::move(cells);
    m_first = first;
    m_center = center;
    m_rate = rate;
    m_stretch = 0;
}

bool ClearFrequency::add(const SpectrumRow &row)
{
    if (row.db.empty() || row.rate <= 0) return false;
    // A recording wound back, or a long time without the radio: what was heard no longer counts.
    const qint64 since = m_utcMs ? row.utcMs - m_utcMs : 0;
    if (since < -1000 || since > 180000) reset();
    m_utcMs = row.utcMs;
    if (double(row.centerHz) != m_center || row.rate != m_rate) place(double(row.centerHz), row.rate);

    const double edge = row.lowEdgeHz(), bin = row.binHz();
    const int n = int(row.db.size());
    for (size_t i = 0; i < m_cells.size(); ++i) {
        // The bins centered in the cell, or the one it lies in if they are wider.
        const double low = double((m_first + qint64(i)) * kCell);
        int a = int(std::ceil((low - edge) / bin - .5)), b = int(std::ceil((low + kCell - edge) / bin - .5));
        if (b <= a) a = int((low + kCell / 2. - edge) / bin), b = a + 1;
        a = std::clamp(a, 0, n - 1);
        b = std::clamp(b, a + 1, n);
        float sum = 0;
        for (int k = a; k < b; ++k) sum += std::exp(row.db[size_t(k)] * .2302585f);
        m_cells[i].power += sum / float(b - a);
    }
    m_stretch += double(std::clamp<qint64>(since, 0, 200)) / 1000;     // transmitting is a pause
    if (m_stretch < kStretch) return false;
    finish();
    return true;
}

void ClearFrequency::finish()
{
    // The noise beside each cell, now: a low percentile, so that neither a full band nor a
    // crash of static, which lifts everything, counts as a station.
    const int n = int(m_cells.size());
    constexpr int kStep = 20, kReach = 120;
    std::vector<float> noise, some;
    for (int c = 0; c < n; c += kStep) {
        some.clear();
        for (int i = std::max(0, c - kReach); i < std::min(n, c + kReach); ++i) some.push_back(m_cells[size_t(i)].power);
        const auto low = some.begin() + std::ptrdiff_t(some.size() / 4);
        std::nth_element(some.begin(), low, some.end());
        noise.push_back(*low * 1.08f + 1e-30f);         // it lies this much under the mean of noise alone
    }
    std::vector<float> &over = m_over;
    over.assign(size_t(n), 0.f);
    m_heard.assign(size_t(n), false);
    for (int i = 0; i < n; ++i) over[size_t(i)] = m_cells[size_t(i)].power / noise[size_t(i / kStep)];
    const float dt = float(m_stretch), a = 1 - std::exp(-dt / 10);
    for (int i = 0; i < n; ++i) {
        Cell &c = m_cells[size_t(i)];
        const float x = over[size_t(i)], beside = std::max(i ? over[size_t(i - 1)] : 0, i + 1 < n ? over[size_t(i + 1)] : 0);
        const bool heard = x > 4 || (x > 2.5f && beside > 2.5f);        // 6 dB, or 4 dB in two cells together
        m_heard[size_t(i)] = heard;
        c.excess += std::max(a, dt / (c.seconds + dt)) * (std::min(x, 4.f) - 1 - c.excess);
        c.seconds = std::min(c.seconds + dt, kLongest);
        c.quiet = heard ? 0 : std::min(c.quiet + dt, kLongest);
        c.power = 0;
    }
    m_stretch = 0;
}

int ClearFrequency::listened() const
{
    float least = m_cells.empty() ? 0 : float(kNeeded);
    for (const Cell &c : m_cells) least = std::min(least, c.seconds);
    return int(least);
}

std::optional<std::pair<int, int>> ClearFrequency::width(const Query &q)
{
    if (isCw(q.mode)) return std::pair{-250, 250};
    switch (q.mode) {
    case 1: return std::pair{-2900, -100};
    case 2: return std::pair{100, 2900};
    case 5: return std::pair{-3000, 3000};
    }
    if (isData(q.mode)) return q.passband && q.passband->second - q.passband->first >= 200 ? *q.passband : std::pair{100, 2900};
    return {};
}

bool ClearFrequency::allowed(qint64 hz, const Query &q)
{
    const auto w = width(q);
    if (!w) return false;
    const qint64 low = hz + w->first, high = hz + w->second;
    const Segment use = isCw(q.mode) ? Segment::Cw : isData(q.mode) ? Segment::Digital : Segment::Phone;
    const bool inside = std::any_of(std::begin(kBandPlan), std::end(kBandPlan), [&](const PlanSegment &s) {
        // 60 m has channels of its own.
        return (s.use == use || (s.use == Segment::All && s.low > 50000000)) && low >= s.low && high <= s.high;
    });
    return inside && std::none_of(std::begin(kKeepClear), std::end(kKeepClear),
                                  [&](const KeepClear &k) { return low < k.high && high > k.low; });
}

bool ClearFrequency::anyAllowed(const Query &q) const
{
    for (qint64 hz = (m_first * kCell + 999) / 1000 * 1000; hz < (m_first + qint64(m_cells.size())) * kCell; hz += 500)
        if (allowed(hz, q)) return true;
    return false;
}

std::optional<ClearSpot> ClearFrequency::judge(qint64 hz, std::pair<int, int> w, float &faint) const
{
    const auto cellAt = [this](qint64 f) { return int(std::floor(double(f) / kCell) - double(m_first)); };
    const int n = int(m_cells.size()), a = cellAt(hz + w.first), b = cellAt(hz + w.second - 1);
    if (a < 0 || b >= n || a > b) return {};
    float quiet = kLongest;
    faint = 0;
    for (int i = a; i <= b; ++i) {
        const Cell &c = m_cells[size_t(i)];
        if (c.seconds < kNeeded) return {};
        quiet = std::min(quiet, c.quiet);
        faint += c.excess / float(b - a + 1);
    }
    constexpr int kFar = 50;                    // cells
    int room = 0;
    // In use within the last half minute. Before listening for that long, quiet since the start is quiet.
    const auto used = [&](int i) {
        if (i < 0 || i >= n) return true;
        const Cell &c = m_cells[size_t(i)];
        return c.quiet < 30 && c.quiet < c.seconds;
    };
    while (room < kFar && !used(a - room - 1) && !used(b + room + 1)) ++room;
    return ClearSpot{hz, int(quiet), room * kCell};
}

std::optional<ClearSpot> ClearFrequency::check(qint64 hz, const Query &q) const
{
    const auto w = width(q);
    float faint;
    return w ? judge(hz, *w, faint) : std::nullopt;
}

std::vector<ClearSpot> ClearFrequency::find(const Query &q, size_t most) const
{
    const auto w = width(q);
    if (!w || m_cells.empty()) return {};
    const bool cw = isCw(q.mode);
    const int step = cw ? 100 : isData(q.mode) ? 500 : 1000;
    const int apart = cw ? 1500 : std::max(500, w->second - w->first), taken = cw ? 400 : apart, enough = cw ? 300 : 500;
    std::vector<std::pair<double, ClearSpot>> all;
    const qint64 low = m_first * kCell, high = low + qint64(m_cells.size()) * kCell;
    for (qint64 hz = (low + step - 1) / step * step; hz < high; hz += step) {
        if (!allowed(hz, q)) continue;
        if (std::any_of(q.spotted.begin(), q.spotted.end(), [&](qint64 s) { return std::abs(s - hz) < taken; })) continue;
        float faint = 0;
        const auto s = judge(hz, *w, faint);
        if (!s || s->quietSeconds < kNeeded || faint > .4f) continue;           // 1.5 dB over all of it: a weak voice
        const double score = std::min(s->quietSeconds, 120) / 60. + double(std::min(s->roomHz, enough)) / enough
                             - 2 * std::max(0.f, faint) - std::abs(double(hz - q.nearHz)) / 200e3
                             + (std::find(q.shown.begin(), q.shown.end(), hz) != q.shown.end() ? .5 : 0);
        all.push_back({score, *s});
    }
    std::stable_sort(all.begin(), all.end(), [](auto &a, auto &b) { return a.first > b.first; });
    std::vector<ClearSpot> best;
    for (const auto &[score, s] : all) {
        if (best.size() >= most) break;
        if (std::none_of(best.begin(), best.end(), [&, hz = s.hz](auto &o) { return std::abs(o.hz - hz) < apart; })) best.push_back(s);
    }
    return best;
}
