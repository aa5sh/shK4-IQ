#include "dsp/Diversity.h"
#include <algorithm>
#include <cmath>
#include <numbers>

namespace {
constexpr double kPi = std::numbers::pi;
float hann(int i, int n) { return float(.5 - .5 * std::cos(2 * kPi * i / n)); }
}

void Diversity::setChannel(qint64 tuneHz, int lowHz, int highHz)
{
    if (tuneHz != m_tune) {
        m_frames = 0;                   // other neighbors
        setNull(false);
    }
    m_tune = tuneHz;
    m_low = lowHz;
    m_high = highHz;
}

void Diversity::setNull(bool on)
{
    if (on == nulling()) return;
    m_null = on ? Null::Listening : Null::Off;
    m_listened = 0;
    m_heard = {};
}

void Diversity::reset()
{
    for (int i = 0; i < 2; ++i) {
        m_queue[i].clear();
        m_endNs[i] = 0;
        m_missing[i] = false;
    }
    m_align = true;
    m_w = {D(1), D(0)};
    m_frames = 0;
    setNull(false);
    forget();
}

void Diversity::forget()
{
    m_inStep = m_settled = false;
    m_same = m_blocks = m_tries = 0;
    m_drop[0] = m_drop[1] = 0;
    m_fraction = 0;
    for (auto &l : m_long) l.clear();
    shift(0);
}

void Diversity::add(int ch, const std::vector<C> &x, quint64 startNs, bool gap, bool moved, std::vector<C> &out)
{
    const int other = 1 - ch;
    // Transmitting, for one, leaves a gap that is only seen in the time.
    if (m_endNs[ch] && std::abs(qint64(startNs) - m_endNs[ch]) > 100'000'000) gap = true;
    if (gap || m_missing[ch]) {
        m_queue[ch].clear();
        m_align = true;
        setNull(false);
        forget();
    }
    if (moved) {                        // the lag may have changed a little: check soon
        m_settled = false;
        m_blocks = m_tries = 0;
        for (auto &l : m_long) l.clear();
        setNull(false);
    }
    m_missing[ch] = false;
    m_queue[ch].insert(m_queue[ch].end(), x.begin(), x.end());
    m_endNs[ch] = qint64(startNs) + qint64(x.size()) * 1'000'000'000 / kRate;

    if (m_align && !m_queue[0].empty() && !m_queue[1].empty()) {
        const auto start = [this](int i) { return m_endNs[i] - qint64(m_queue[i].size()) * 1'000'000'000 / kRate; };
        const int early = start(0) < start(1) ? 0 : 1;
        const qint64 extra = (start(1 - early) - start(early)) * kRate / 1'000'000'000;
        if (extra <= kMissing) m_drop[early] = size_t(extra);
        m_align = false;
    }
    drop();
    if (m_queue[ch].size() > size_t(kMissing)) {
        m_missing[other] = true;
        m_w = {D(ch == 0), D(ch == 1)};
        setNull(false);
    }
    if (m_missing[other]) {
        out.insert(out.end(), m_queue[ch].begin(), m_queue[ch].end());
        for (auto &q : m_queue) q.clear();
        return;
    }
    if (m_align) return;
    while (std::min(m_queue[0].size(), m_queue[1].size()) >= size_t(kHop + kTaps - 1) && !m_drop[0] && !m_drop[1]) step(out);
}

void Diversity::drop()
{
    for (int i = 0; i < 2; ++i) {
        const size_t n = std::min(m_drop[i], m_queue[i].size());
        m_queue[i].erase(m_queue[i].begin(), m_queue[i].begin() + std::ptrdiff_t(n));
        m_drop[i] -= n;
    }
}

void Diversity::shift(double samples)
{
    const double whole = std::floor(m_fraction + samples);
    m_fraction += samples - whole;
    if (whole > 0) m_drop[1] += size_t(whole);
    else m_drop[0] += size_t(-whole);
    // Reads SUB between its samples; MAIN is taken from the middle of the same stretch.
    double sum = 0;
    std::array<double, kTaps> h;
    for (int k = 0; k < kTaps; ++k) {
        const double t = k - kTaps / 2 - m_fraction, w = std::cos(kPi * t / (kTaps + 1));
        sum += h[size_t(k)] = (std::abs(t) < 1e-9 ? 1 : std::sin(kPi * t) / (kPi * t)) * w * w;
    }
    for (int k = 0; k < kTaps; ++k) m_taps[size_t(k)] = float(h[size_t(k)] / sum);
}

void Diversity::step(std::vector<C> &out)
{
    C a[kHop], b[kHop];
    for (int i = 0; i < kHop; ++i) {
        a[i] = m_queue[0][size_t(i + kTaps / 2)];
        float re = 0, im = 0;
        for (int k = 0; k < kTaps; ++k) {
            const C s = m_queue[1][size_t(i + k)];
            re += m_taps[size_t(k)] * s.real();
            im += m_taps[size_t(k)] * s.imag();
        }
        b[i] = {re, im};
    }
    for (auto &q : m_queue) q.erase(q.begin(), q.begin() + kHop);

    const Weights before = m_w;
    if (m_inStep) weigh(a, b);
    for (int i = 0; i < kHop; ++i) {
        const double k = double(i + 1) / kHop;
        const C u(std::conj(before[0] + k * (m_w[0] - before[0]))), v(std::conj(before[1] + k * (m_w[1] - before[1])));
        out.push_back({u.real() * a[i].real() - u.imag() * a[i].imag() + v.real() * b[i].real() - v.imag() * b[i].imag(),
                       u.real() * a[i].imag() + u.imag() * a[i].real() + v.real() * b[i].imag() + v.imag() * b[i].real()});
    }
    compare(a, b);
}

void Diversity::compare(const C *a, const C *b)
{
    m_long[0].insert(m_long[0].end(), a, a + kHop);
    m_long[1].insert(m_long[1].end(), b, b + kHop);
    if (m_long[0].size() < size_t(kLong)) return;
    lookForLag();
    for (auto &l : m_long) l.clear();
    drop();
}

void Diversity::lookForLag()
{
    for (auto &l : m_long) {
        for (int i = 0; i < kLong; ++i) l[size_t(i)] *= hann(i, kLong);
        m_longFft.forward(l.data());
    }
    // Each bin counts by how alike the two are there, not by its strength. Averaged for 8 blocks, 3 s.
    const double keep = 1 - 1. / std::min(++m_blocks, 8);
    std::vector<C> c(static_cast<size_t>(kLong));
    for (size_t k = 0; k < c.size(); ++k) {
        const D x(m_long[0][k]), y(m_long[1][k]);
        m_cross[k] = m_cross[k] * keep;
        m_cross[k].add(Cov{std::norm(x), std::norm(y), y * std::conj(x)} * (1 - keep));
        c[k] = C(std::conj(m_cross[k].ab / (std::sqrt(m_cross[k].a * m_cross[k].b) + 1e-30)));  // conjugated: an inverse transform
    }
    m_longFft.forward(c.data());
    const auto at = [&c](int lag) { return double(std::abs(c[size_t(lag & (kLong - 1))])); };
    double sum = 0;
    for (const C &v : c) sum += std::norm(v);
    int best = 0;
    for (int lag = -kSearch; lag <= kSearch; ++lag) if (at(lag) > at(best)) best = lag;
    if (at(best) < 8 * std::sqrt(sum / kLong)) {
        m_same = 0;
        return;
    }
    // The top of a parabola through three points. Not exact, but it is 0 at the right place, and is repeated.
    const double next = at(best + 1), last = at(best - 1), bend = last - 2 * at(best) + next;
    const double lag = best + (bend < 0 ? .5 * (last - next) / bend : 0);
    m_inStep = m_inStep || std::abs(lag) < 1;
    if (std::abs(lag) < (m_settled ? .3 : .1)) {
        m_settled = true;
        m_same = 0;
        return;
    }
    // It was right before, so one odd reading does not count.
    m_same = std::abs(lag - m_lastLag) < 1 ? m_same + 1 : 1;
    m_lastLag = lag;
    if (m_settled && m_same < 3) return;
    shift(lag);
    if (std::abs(lag) < .5 && ++m_tries >= 6) m_settled = true;     // as good as it gets
    m_same = m_blocks = 0;
}

double Diversity::power(const Cov &r, const Weights &w)
{
    return std::norm(w[0]) * r.a + std::norm(w[1]) * r.b + 2 * (std::conj(w[0]) * r.ab * w[1]).real();
}

double Diversity::extreme(const Cov &r, const Cov &n, bool most, Weights &w)
{
    const double det = n.a * n.b - std::norm(n.ab);
    if (!(det > 0)) return 0;
    const D g11 = (n.b * r.a - n.ab * std::conj(r.ab)) / det, g12 = (n.b * r.ab - n.ab * r.b) / det;
    const D g21 = (n.a * std::conj(r.ab) - std::conj(n.ab) * r.a) / det, g22 = (n.a * r.b - std::conj(n.ab) * r.ab) / det;
    const double half = (g11 + g22).real() / 2, product = (r.a * r.b - std::norm(r.ab)) / det;
    const double value = half + (most ? 1 : -1) * std::sqrt(std::max(0., half * half - product));
    const Weights p{g12, value - g11}, q{value - g22, g21};
    const auto size = [](const Weights &v) { return std::norm(v[0]) + std::norm(v[1]); };
    const Weights &v = size(p) > size(q) ? p : q;
    if (size(v) > 1e-20) w = v;
    return value;
}

void Diversity::weigh(const C *a, const C *b)
{
    std::array<C, kFft> spectrum[2];
    for (int i = 0; i < 2; ++i) {
        auto &r = m_recent[i];
        std::copy(r.begin() + kHop, r.end(), r.begin());
        std::copy_n(i ? b : a, kHop, r.begin() + kHop);
        for (int k = 0; k < kFft; ++k) spectrum[i][size_t(k)] = r[size_t(k)] * hann(k, kFft);
        m_fft.forward(spectrum[i].data());
    }
    const auto bin = [&spectrum](int k) {
        const D x(spectrum[0][size_t(k & (kFft - 1))]), y(spectrum[1][size_t(k & (kFft - 1))]);
        return Cov{std::norm(x), std::norm(y), x * std::conj(y)};
    };
    constexpr double kBin = double(kRate) / kFft;
    const int low = int(std::floor(m_low / kBin)), high = int(std::ceil(m_high / kBin)), guard = 4;
    Cov now;
    for (int k = low; k <= high; ++k) now.add(bin(k));
    m_signal.mix(now, .2);                              // 50 ms: fading is slower than that

    // The quieter part of what is beside the filter: there may be other stations.
    const double k = 1. / std::min(++m_frames, 94);     // 1 s
    std::vector<const Cov *> beside;
    for (int i = -kSpan; i <= kSpan; ++i) {
        Cov &c = m_bins[size_t(i + kSpan)];
        c.mix(bin(i), k);
        if (i < low - guard || i > high + guard) beside.push_back(&c);
    }
    if (m_frames < 8) return;
    const auto quarter = beside.begin() + std::ptrdiff_t(beside.size() / 4);
    std::nth_element(beside.begin(), quarter, beside.end(), [](const Cov *x, const Cov *y) { return x->a + x->b < y->a + y->b; });
    m_noise = {};
    for (auto i = beside.begin(); i != quarter; ++i) m_noise.add(**i);
    m_noise = m_noise * (1.15 * double(high - low + 1) / double(quarter - beside.begin()));

    if (m_null == Null::Held) return;
    if (m_null == Null::Listening) {
        ++m_listened;
        m_heard.mix(now, 1. / m_listened);
        if (m_listened * kHop < kRate * 7 / 10) return;
        extreme(m_heard, {1, 1, 0}, false, m_w);
        const double size = std::sqrt(std::norm(m_w[0]) + std::norm(m_w[1]));
        for (D &w : m_w) w /= size;
        m_nullDb = float(10 * std::log10((m_heard.a + m_heard.b) / 2 / std::max(power(m_heard, m_w), 1e-30)));
        m_null = Null::Held;
        return;
    }
    // Never quite sure of the noise, or it would trade all of the signal for a perfect null.
    Cov noise = m_noise;
    noise.a = noise.a * 1.02 + 1e-20;
    noise.b = noise.b * 1.02 + 1e-20;
    Weights w = m_w;
    if (extreme(m_signal, noise, true, w) < 2.5) return;            // nothing to go by: stay as it is
    const double level = power(noise, w);
    if (!(level > 0)) return;
    // The same level of noise as on MAIN, and no jump in phase.
    const D z = std::conj(w[0]) * (m_signal.a * m_w[0] + m_signal.ab * m_w[1])
              + std::conj(w[1]) * (std::conj(m_signal.ab) * m_w[0] + m_signal.b * m_w[1]);
    const D turn = (std::abs(z) > 0 ? z / std::abs(z) : D(1)) * std::sqrt(noise.a / level);
    for (int i = 0; i < 2; ++i) m_w[size_t(i)] = w[size_t(i)] * turn;
}

float Diversity::subShare() const
{
    const double a = std::norm(m_w[0]) * m_signal.a, b = std::norm(m_w[1]) * m_signal.b;
    return m_inStep && a + b > 0 ? float(b / (a + b)) : 0.f;
}
