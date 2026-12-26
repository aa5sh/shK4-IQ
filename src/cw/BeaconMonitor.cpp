#include "cw/BeaconMonitor.h"
#include "cw/Fir.h"
#include <algorithm>
#include <cmath>

namespace {
using C = std::complex<float>;
constexpr int kMiddle = 12000, kFine = kMiddle / BeaconMonitor::kRate;
constexpr double kDit = 1200. / 22;             // ms, at 22 words a minute
constexpr int kStep = 5, kStepMs = kStep * 1000 / BeaconMonitor::kRate;     // between levels
constexpr int kLength = int(kDit * BeaconMonitor::kRate / 1000);            // samples a level is taken over: one dit
constexpr float kAlike = .55f, kAlikeLoud = .64f;   // how well the keying must fit, 1 = exactly; noise spoils it only for a weak one

const char *morse(char c)
{
    static const char *letters[] = {".-", "-...", "-.-.", "-..", ".", "..-.", "--.", "....", "..", ".---", "-.-", ".-..", "--",
                                    "-.", "---", ".--.", "--.-", ".-.", "...", "-", "..-", "...-", ".--", "-..-", "-.--", "--.."};
    static const char *digits[] = {"-----", ".----", "..---", "...--", "....-", ".....", "-....", "--...", "---..", "----."};
    return c >= 'A' ? letters[c - 'A'] : digits[c - '0'];
}

// The keying as the levels show it, softened by the length each is taken over.
const std::vector<float> &shape(int beacon)
{
    static const auto all = [] {
        std::vector<std::vector<float>> s;
        for (int b = 0; b < beacons::kCount; ++b) {
            const auto marks = BeaconMonitor::keying(b);
            std::vector<float> f;
            for (double t = -100; t < marks.back().second + 100; t += kStepMs) {
                double in = 0;
                for (const auto &[from, to] : marks) in += std::max(0., std::min(to, t + kDit / 2) - std::max(from, t - kDit / 2));
                f.push_back(float(in / kDit));
            }
            s.push_back(std::move(f));
        }
        return s;
    }();
    return all[size_t(beacon)];
}

// How alike two stretches are, whatever their level: a steady carrier is like nothing.
float alike(const float *x, const std::vector<float> &s)
{
    const float n = float(s.size());
    float sx = 0, ss = 0, xx = 0, qq = 0, xs = 0;
    for (size_t i = 0; i < s.size(); ++i) {
        sx += x[i];
        ss += s[i];
        xx += x[i] * x[i];
        qq += s[i] * s[i];
        xs += x[i] * s[i];
    }
    const float v = (xx - sx * sx / n) * (qq - ss * ss / n);
    return v > 0 ? (xs - sx * ss / n) / std::sqrt(v) : 0;
}
}

std::vector<std::pair<double, double>> BeaconMonitor::keying(int beacon)
{
    std::vector<std::pair<double, double>> marks;
    double t = 0;
    for (const char *c = beacons::kBeacons[beacon].call; *c; ++c, t += 2 * kDit)
        for (const char *m = morse(*c); *m; ++m) {
            const double length = *m == '-' ? 3 * kDit : kDit;
            marks.push_back({t, t + length});
            t += length + kDit;
        }
    return marks;
}

BeaconReport BeaconMonitor::judge(const C *x, size_t n, int beacon)
{
    BeaconReport r;
    r.beacon = beacon;
    // Levels over time, on the frequency and up to 40 Hz beside it.
    constexpr int kSides = 5;
    if (n < size_t(kLength)) return r;
    const size_t steps = (n - size_t(kLength)) / kStep + 1;
    std::vector<std::vector<float>> level;
    std::vector<C> turned(n);
    for (int k = -kSides; k <= kSides; ++k) {
        const double turn = -fir::kTwoPi * k * 8 / kRate;
        for (size_t i = 0; i < n; ++i) turned[i] = x[i] * C(std::polar(1., turn * double(i)));
        std::vector<float> l(steps);
        for (size_t i = 0; i < steps; ++i) {
            C sum;
            for (int j = 0; j < kLength; ++j) sum += turned[i * kStep + size_t(j)];
            l[i] = std::abs(sum) / float(kLength);
        }
        level.push_back(std::move(l));
    }
    const auto best = [&](int which, size_t &at, size_t &side) {
        const auto &s = shape(which);
        float top = 0;
        for (size_t k = 0; k < level.size(); ++k)
            // The shape begins 100 ms before the callsign. Up to 700 ms early or 1.5 s late.
            for (size_t i = 0; i <= size_t((kEarlyMs + 1500 - 100) / kStepMs) && i + s.size() <= steps; ++i)
                if (const float a = alike(&level[k][i], s); a > top) top = a, at = i, side = k;
        return top;
    };
    size_t at = 0, side = 0, a = 0, b = 0;
    const float fit = best(beacon, at, side);
    if (fit < kAlike) return r;
    for (int o = 0; o < beacons::kCount; ++o)
        if (o != beacon && best(o, a, b) >= fit) return r;              // someone else's keying

    const auto &l = level[side];
    // Four dashes of a second follow. The pause between them is not published: take the one that fits best.
    const auto power = [&](double fromMs, double toMs) {
        float sum = 0;
        int k = 0;
        for (double t = fromMs; t < toMs; t += kStepMs, ++k) {
            const size_t i = at + size_t(std::max(0., (t + 100) / kStepMs));
            if (i < l.size()) sum += l[i] * l[i];
        }
        return k ? sum / float(k) : 0;
    };
    const double end = keying(beacon).back().second;
    double pause = 160;
    float sharpest = -1;
    for (double g = 40; g <= 400; g += 20) {
        const float edge = power(end + g + 30, end + g + 970) - power(end + g + 1000, end + g + 1000 + std::max(g, 60.));
        if (edge > sharpest) sharpest = edge, pause = g;
    }
    // Noise power, from the levels while nobody sends: before the callsign, and from the last dash to the next turn.
    const double finish = end + 4 * (1000 + pause);
    std::vector<float> still;
    for (const auto &[from, to] : {std::pair{-350., -60.}, std::pair{finish + 60, std::max(finish + 200, 9950.)}})
        for (double t = from; t < to; t += kStepMs)
            if (const double i = double(at) + (t + 100) / kStepMs; i >= 0 && i < double(steps))
                for (const auto &v : level) still.push_back(v[size_t(i)]);
    float noise = 1e-20f;
    if (!still.empty()) {
        const auto middle = still.begin() + std::ptrdiff_t(still.size() / 2);
        std::nth_element(still.begin(), middle, still.end());
        noise += *middle * *middle / float(std::log(2.));
    }
    const auto &s = shape(beacon);
    float down = 0;
    int count = 0;
    for (size_t i = 0; i < s.size(); ++i)
        if (s[i] > .95f) down += l[at + i] * l[at + i], ++count;
    r.snr = 10 * std::log10(std::max(down / float(std::max(count, 1)) - noise, noise * .1f) / (noise * 500 * kLength / kRate));
    // Loud against the quietest fifth: with other stations about, the pauses above are not quiet.
    std::vector<float> all;
    for (const auto &v : level) all.insert(all.end(), v.begin(), v.end());
    const auto fifth = all.begin() + std::ptrdiff_t(all.size() / 5);
    std::nth_element(all.begin(), fifth, all.end());
    const float quiet = *fifth * *fifth / .223f;
    if (down / float(std::max(count, 1)) > 20 * quiet && fit < kAlikeLoud) return r;
    r.heard = true;
    r.lateMs = int(at) * kStepMs + 100 + int(kDit / 2) - kEarlyMs;
    while (r.dashes < 4) {
        const double from = end + pause + r.dashes * (1000 + pause);
        if (power(from + 150, from + 850) < 2.1f * noise) break;
        ++r.dashes;
    }
    return r;
}

void BeaconMonitor::setOn(bool on)
{
    m_on = on;
    for (Ear &e : m_ear) e = {};
}

void BeaconMonitor::process(const IqFramePtr &frame)
{
    if (!m_on || frame->rate <= 0 || frame->rate % kMiddle || !frame->utcMs) return;
    Ear &e = m_ear[frame->channel];
    const int band = beacons::bandIn(frame->centerHz, frame->rate);
    const double due = e.startMs + double(e.fed) * 1000 / std::max(1, e.rate);
    if (band != e.band || frame->rate != e.rate || frame->centerHz != e.center || frame->discontinuity || std::abs(double(frame->utcMs) - due) > 300) {
        e = {};
        e.rate = frame->rate;
        e.band = band;
        e.center = frame->centerHz;
        e.startMs = double(frame->utcMs);
        e.slot = (frame->utcMs + kEarlyMs) / beacons::kSlotMs + 1;      // the first to be heard from its beginning
        e.coarse = fir::lowpass(8 * e.rate / kMiddle + 1, .25 * kMiddle / e.rate);
    }
    if (band < 0) return;
    e.fed += frame->samples.size();
    if (m_fine.empty()) m_fine = fir::lowpass(661, 150. / kMiddle);
    fir::mix(frame->samples.data(), frame->samples.size(), double(beacons::kHz[band] - e.center) / e.rate, e.phase, e.mixed);
    const auto thin = [](std::vector<C> &from, const std::vector<float> &h, size_t by, std::vector<C> &to) {
        size_t i = 0;
        for (; i + h.size() <= from.size(); i += by) to.push_back(fir::dot(&from[i], h));
        from.erase(from.begin(), from.begin() + std::ptrdiff_t(std::min(i, from.size())));
    };
    thin(e.mixed, e.coarse, size_t(e.rate / kMiddle), e.middle);
    thin(e.middle, m_fine, size_t(kFine), e.slice);

    const auto index = [&](qint64 ms) { return qint64(std::llround((double(ms) - e.startMs) * kRate / 1000)) - qint64(e.dropped); };
    const qint64 turn = e.slot * beacons::kSlotMs;
    const qint64 from = std::max<qint64>(0, index(turn - kEarlyMs)), to = index(turn + beacons::kSlotMs + kLateMs);
    if (to > qint64(e.slice.size())) return;
    BeaconReport r = judge(&e.slice[size_t(from)], size_t(to - from), beacons::sending(band, turn));
    r.band = band;
    r.utcMs = turn;
    ++e.slot;
    const size_t done = size_t(std::max<qint64>(0, index(e.slot * beacons::kSlotMs - kEarlyMs)));
    e.slice.erase(e.slice.begin(), e.slice.begin() + std::ptrdiff_t(std::min(done, e.slice.size())));
    e.dropped += done;
    emit reported(r);
}
