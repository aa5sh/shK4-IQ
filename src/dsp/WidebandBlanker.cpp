#include "dsp/WidebandBlanker.h"
#include <algorithm>

namespace { constexpr int kLearnFrames = 8; }

void WidebandBlanker::setLevel(float s)
{
    // Multiple of the RMS noise in the flattened signal. Gaussian noise passes
    // 4 about once in ten million samples.
    const float t = 12 * std::pow(4.f / 12.f, std::clamp(s, 0.f, 1.f));
    m_threshold = t * t;
}

void WidebandBlanker::configure(const IqFrame &f)
{
    if (f.rate != m_rate) {
        m_rate = f.rate;
        m_n = 256 * (m_rate / 48000);       // 5.3 ms at any rate
        m_hop = m_n / 2;
        m_order = std::min(64, m_n / 8);
        m_guard = std::max(2, m_rate / 50000);
        m_back = m_rate / 12000;
        m_maxLength = m_rate / 2000;        // longer than 0.5 ms is not an impulse
        m_fft = Fft(m_n);
        m_window.resize(size_t(m_n));
        for (int i = 0; i < m_n; ++i)       // half-overlapped Hann adds up to 1
            m_window[size_t(i)] = float(.5 - .5 * std::cos(2 * std::numbers::pi * i / m_n));
        m_work.resize(size_t(m_n));
    }
    m_psd.assign(size_t(m_n), 0.f);
    m_x.clear();
    m_residual.clear();
    m_fftAt = m_scanAt = m_learnAt = m_emitAt = m_learned = 0;
    m_variance = 0;
    m_modelStale = m_first = true;
}

void WidebandBlanker::process(const IqFrame &f, const Sink &sink)
{
    if (f.discontinuity || f.rate != m_rate || f.centerHz != m_meta.centerHz || f.bits != m_meta.bits) {
        flush(sink);
        configure(f);
    }
    const quint32 pendingClips = m_meta.clips;
    m_meta = {f.channel, f.bits, f.rate, f.centerHz, f.sequence, f.timestampNs, f.utcMs, f.clips + pendingClips, false, {}, {}};
    if (!f.samples.empty())
        m_stamps.push_back({f.timestampNs, f.sequence, f.utcMs, int(f.samples.size()), 0});
    m_x.insert(m_x.end(), f.samples.begin(), f.samples.end());
    m_residual.resize(m_x.size());

    while (m_fftAt + m_n <= int(m_x.size())) {
        if (m_learned >= kLearnFrames) whiten();
        m_fftAt += m_hop;                   // the residual is now final below here
        detect();
        learnSpectrum();
    }
    const int ready = m_scanAt - m_back - m_guard - 1;
    emitUpTo(m_emitAt + (ready - m_emitAt) / 8 * 8, sink);          // whole samples after any decimation
    compact();
}

void WidebandBlanker::flush(const Sink &sink)
{
    if (m_rate) emitUpTo(int(m_x.size()), sink);
    discard();
}

void WidebandBlanker::discard()
{
    m_stamps.clear();
    m_x.clear();
    m_residual.clear();
    m_meta.clips = 0;
    m_meta.centerHz = -1;                   // the next frame starts afresh
}

void WidebandBlanker::whiten()
{
    for (int i = 0; i < m_n; ++i)
        m_work[size_t(i)] = m_x[size_t(m_fftAt + i)] * m_window[size_t(i)];
    m_fft.forward(m_work.data());
    for (int k = 0; k < m_n; ++k) {
        // The band edges, where the radio's filter leaves nothing, stay small.
        const float scale = 1 / std::sqrt(std::max(m_psd[size_t(k)], .25f * m_floor) + 1e-30f);
        const float power = std::norm(m_work[size_t(k)]) * scale * scale;
        const float cap = power > 16 ? 4 / std::sqrt(power) : 1.f;
        m_work[size_t(k)] = std::conj(m_work[size_t(k)]) * (scale * cap);
    }
    m_fft.forward(m_work.data());           // inverse, by conjugation
    for (int i = 0; i < m_n; ++i)
        m_residual[size_t(m_fftAt + i)] += std::conj(m_work[size_t(i)]);
}

void WidebandBlanker::detect()
{
    const int limit = m_fftAt - m_maxLength - m_guard - 8;
    if (m_learned < kLearnFrames) {
        m_scanAt = std::max(m_scanAt, m_fftAt);
        return;
    }
    const auto power = [&](int i) { return std::norm(m_residual[size_t(i)]); };
    if (m_variance <= 0) {                  // start from the median of the first block
        if (limit <= m_scanAt + m_hop / 2) return;
        m_sorted.clear();
        for (int i = m_scanAt; i < limit; ++i) m_sorted.push_back(power(i));
        std::nth_element(m_sorted.begin(), m_sorted.begin() + std::ptrdiff_t(m_sorted.size() / 2), m_sorted.end());
        m_variance = m_sorted[m_sorted.size() / 2] / .693f + 1e-30f;
    }
    const float track = 200.f / float(m_rate);          // 5 ms
    while (m_scanAt < limit) {
        const float p = power(m_scanAt);
        if (p <= m_threshold * m_variance) {
            m_variance += track * (std::min(p, 4 * m_variance) - m_variance);
            ++m_scanAt;
            continue;
        }
        // Follow the pulse down into the noise on both sides.
        const float low = 6 * m_variance;
        const int quiet = std::max(3, m_rate / 48000);
        int last = m_scanAt;
        for (int i = m_scanAt + 1; i <= last + quiet && i <= m_scanAt + m_maxLength + 1; ++i)
            if (power(i) > low) last = i;
        if (last - m_scanAt > m_maxLength) {            // too long: a signal, leave it
            m_variance = std::max(m_variance, p / m_threshold);
            ++m_scanAt;
            continue;
        }
        int first = m_scanAt;
        while (first > m_scanAt - m_back && first > 0 && power(first - 1) > low) --first;
        first = std::max(first - m_guard, m_emitAt);
        last += m_guard;
        repair(first, last);
        for (int pass = 0; pass < 6 && widen(first, last); ++pass) repair(first, last);
        ++m_pulses;
        m_scanAt = last + 1;
    }
}

void WidebandBlanker::learnSpectrum()
{
    // Learns from repaired samples, so frequent pulses do not raise the average.
    while (m_learnAt + m_n <= m_scanAt - m_back - m_guard) {
        for (int i = 0; i < m_n; ++i)
            m_work[size_t(i)] = m_x[size_t(m_learnAt + i)] * m_window[size_t(i)];
        m_fft.forward(m_work.data());
        const float rate = std::max(1.f / float(m_learned + 1), .04f);      // about 70 ms
        for (int k = 0; k < m_n; ++k)
            m_psd[size_t(k)] += rate * (std::norm(m_work[size_t(k)]) - m_psd[size_t(k)]);
        ++m_learned;
        m_sorted = m_psd;
        std::nth_element(m_sorted.begin(), m_sorted.begin() + m_n / 2, m_sorted.end());
        m_floor = m_sorted[size_t(m_n / 2)];
        m_modelStale = true;
        m_learnAt += m_hop;
    }
}

void WidebandBlanker::fitModel()
{
    m_modelStale = false;
    // Autocorrelation from the average spectrum, then Levinson-Durbin.
    for (int k = 0; k < m_n; ++k) m_work[size_t(k)] = m_psd[size_t(k)];
    m_fft.forward(m_work.data());
    std::vector<D> r(size_t(m_order + 1)), a(size_t(m_order + 1)), next;
    for (int k = 0; k <= m_order; ++k) r[size_t(k)] = std::conj(D(m_work[size_t(k)]));
    r[0] = r[0].real() * (1 + 1e-7) + 1e-30;
    a[0] = 1;
    double error = r[0].real();
    for (int m = 1; m <= m_order; ++m) {
        D sum = 0;
        for (int k = 0; k < m; ++k) sum += a[size_t(k)] * r[size_t(m - k)];
        const D reflect = -sum / error;
        next = a;
        for (int k = 1; k <= m; ++k) next[size_t(k)] = a[size_t(k)] + reflect * std::conj(a[size_t(m - k)]);
        a = next;
        error *= 1 - std::norm(reflect);
        if (error <= 0) break;
    }
    double window = 0;
    for (float w : m_window) window += double(w) * w;
    m_error = std::max(error, 0.) / (window * m_n);
    m_a = a;
    m_b.assign(size_t(m_order + 1), 0);
    for (int l = 0; l <= m_order; ++l)
        for (int k = 0; k + l <= m_order; ++k)
            m_b[size_t(l)] += std::conj(a[size_t(k)]) * a[size_t(k + l)];
}

bool WidebandBlanker::widen(int &first, int &last) const
{
    // The cap hides the weak skirts of a very strong pulse. With its core
    // repaired, they show as samples the model cannot predict.
    const auto odd = [&](int i) {
        D e = 0;
        for (int k = 0; k <= std::min(m_order, i); ++k) e += m_a[size_t(k)] * D(m_x[size_t(i - k)]);
        return std::norm(e) > 16 * m_error;
    };
    const int left = std::max(first - m_guard - 2, m_emitAt);
    const int right = std::min({last + m_back / 2 + m_guard, m_fftAt - 1, first + m_maxLength + 2 * m_guard});
    int a = first, b = last;
    for (int i = left; i < first && a == first; ++i) if (odd(i)) a = i;
    for (int i = right; i > last && b == last; --i) if (odd(i)) b = i;
    if (a == first && b == last) return false;
    first = a;
    last = b;
    return true;
}

void WidebandBlanker::repair(int first, int last)
{
    if (m_modelStale) fitModel();
    const int n = last - first + 1, p = m_order;
    const auto b = [&](int l) { return l >= 0 ? m_b[size_t(l)] : std::conj(m_b[size_t(-l)]); };
    std::vector<D> y(static_cast<size_t>(n));
    for (int i = 0; i < n; ++i) {
        const int at = first + i;
        for (int j = std::max(at - p, 0); j < first; ++j) y[size_t(i)] -= b(at - j) * D(m_x[size_t(j)]);
        for (int j = last + 1; j <= std::min(at + p, int(m_x.size()) - 1); ++j)
            y[size_t(i)] -= b(at - j) * D(m_x[size_t(j)]);
    }
    // Banded Cholesky; L(i, j) is stored at i * (p + 1) + (i - j).
    std::vector<D> L(size_t(n) * size_t(p + 1));
    const auto at = [&](int i, int j) -> D & { return L[size_t(i) * size_t(p + 1) + size_t(i - j)]; };
    for (int i = 0; i < n; ++i) {
        for (int j = std::max(0, i - p); j <= i; ++j) {
            D s = b(i - j);
            for (int k = std::max(0, i - p); k < j; ++k) s -= at(i, k) * std::conj(at(j, k));
            at(i, j) = i == j ? D(std::sqrt(std::max(s.real(), 1e-12))) : s / at(j, j).real();
        }
    }
    for (int i = 0; i < n; ++i) {
        for (int k = std::max(0, i - p); k < i; ++k) y[size_t(i)] -= at(i, k) * y[size_t(k)];
        y[size_t(i)] /= at(i, i).real();
    }
    for (int i = n - 1; i >= 0; --i) {
        for (int k = i + 1; k <= std::min(n - 1, i + p); ++k) y[size_t(i)] -= std::conj(at(k, i)) * y[size_t(k)];
        y[size_t(i)] /= at(i, i).real();
        m_x[size_t(first + i)] = C(y[size_t(i)]);
    }
}

void WidebandBlanker::emitUpTo(int end, const Sink &sink)
{
    const int count = end - m_emitAt;
    if (count <= 0) return;
    auto out = std::make_shared<IqFrame>(m_meta);
    // Output blocks straddle input frames. Timestamp the first emitted
    // sample from its own frame, even for the final partial block.
    const auto &start = m_stamps.front();
    out->sequence = start.sequence;
    out->timestampNs = start.ns + quint64(std::llround(double(start.used) * 1e9 / m_rate));
    out->utcMs = start.utc ? start.utc + qRound64(double(start.used) * 1000 / m_rate) : 0;
    for (int left = count; left > 0;) {
        auto &stamp = m_stamps.front();
        const int n = std::min(left, stamp.samples - stamp.used);
        stamp.used += n;
        left -= n;
        if (stamp.used == stamp.samples) m_stamps.pop_front();
    }
    out->discontinuity = m_first;
    out->samples.assign(m_x.begin() + m_emitAt, m_x.begin() + m_emitAt + count);
    m_first = false;
    m_meta.clips = 0;
    m_emitAt += count;
    sink(out);
}

void WidebandBlanker::compact()
{
    const int drop = std::min({m_emitAt, m_learnAt, m_scanAt - m_order - m_back - m_guard - 1});
    if (drop < 4 * m_n) return;
    m_x.erase(m_x.begin(), m_x.begin() + drop);
    m_residual.erase(m_residual.begin(), m_residual.begin() + drop);
    m_fftAt -= drop;
    m_scanAt -= drop;
    m_learnAt -= drop;
    m_emitAt -= drop;
}
