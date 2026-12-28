#include "cw/DigitalSkimmer.h"
#include "ShDigiDecoderCore.h"
#include "shdigi/rtty/RttyDemodulator.hpp"
#include <QDateTime>
#include <QThread>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <numeric>

namespace {
constexpr int kRate = AudioChannel::kRate;
constexpr double kLow = 100, kHigh = 3100;      // Hz of audio searched above a dial frequency
constexpr int kGrid = 2950;                     // between slices when searching everywhere
constexpr double kRttyTone = 1500;              // Hz of audio, the middle of the pair
constexpr double kPause = 6, kTrial = 10;       // s unseen before RTTY is let go, and to produce text
constexpr double kPskTone = 1500, kPskTrial = 30;       // typed by hand, with pauses
constexpr double kLookBack = 9;                 // s: RTTY and PSK31 are noticed up to this long after they start
constexpr size_t kRun = 14;                     // characters
constexpr qint64 kForget = 180000;              // ms a callsign stays listed
qint64 period(bool ft4) { return ft4 ? 7500 : 15000; }
}

struct DigitalSkimmer::Rtty::Side {
    shdigi::rtty::RttyDemodulator demodulator;
    double points = 0;                          // characters, by how clear they were
    double heard = 0;                           // s
    std::deque<std::pair<double, float>> last;  // when each character came, and its cost
    bool steady = false;                        // text this regular is no accident
    CallTracker calls;
    QString text;
    explicit Side(bool reverse) : demodulator({.centerHz = kRttyTone, .shiftHz = RttyFinder::kShift, .reverse = reverse}) {}
    void feed(std::span<const float> audio)
    {
        std::vector<shdigi::rtty::RttyText> out;
        QString s;
        constexpr size_t kPiece = kRate / 50;
        for (; !audio.empty(); audio = audio.subspan(std::min(audio.size(), kPiece))) {
            out.clear();
            demodulator.process(audio.first(std::min(audio.size(), kPiece)), out);
            heard += double(kPiece) / kRate;
            for (const auto &c : out) {
                s += c.text == "\n" ? QStringLiteral(" ") : QString::fromLatin1(c.text);
                points += 1 - double(c.cost);
                last.push_back({heard, c.cost});
                if (last.size() > kRun) last.pop_front();
                // Voice and FT4 yield characters too, but at random and unclear ones.
                if (steady || last.size() < kRun || last.back().first - last.front().first > kRun * 2 * .165) continue;
                double cost = 0;
                for (const auto &l : last) cost += double(l.second);
                if (cost > .56 * kRun) continue;
                steady = true;
                text = text.right(2 * int(kRun));
            }
        }
        for (const QChar c : s) {
            if (c.isSpace() && (text.isEmpty() || text.back().isSpace())) continue;
            text += c;
        }
        text = text.right(200);
        calls.feed(s);
    }
};

bool DigitalSkimmer::Rtty::lowMark() const
{
    return sides[1]->steady || (!sides[0]->steady && sides[1]->points > sides[0]->points);
}

const std::vector<DigitalSkimmer::Usual> &DigitalSkimmer::usual()
{
    static const std::vector<Usual> list = {
        {18400, false}, {35730, false}, {53570, false}, {70740, false}, {101360, false}, {140740, false}, {181000, false},
        {210740, false}, {249150, false}, {280740, false}, {503130, false}, {503230, false},
        {35750, true}, {70475, true}, {101400, true}, {140800, true}, {181040, true}, {211400, true}, {249190, true},
        {281800, true}, {503180, true}};
    return list;
}

DigitalSkimmer::DigitalSkimmer(QObject *parent) : QObject(parent)
{
    m_pool.setMaxThreadCount(std::clamp(QThread::idealThreadCount() / 2, 1, 4));
    m_pool.setThreadPriority(QThread::LowPriority);
}

DigitalSkimmer::~DigitalSkimmer() { m_pool.waitForDone(); }

void DigitalSkimmer::clear()
{
    ++m_run;                            // running jobs report to nobody
    m_slices.clear();
    m_stations.clear();
    m_rtty.clear();
    m_psk.clear();
    for (Receiver &r : m_rx) r = Receiver();
}

void DigitalSkimmer::configure(const DigitalSettings &s)
{
    if (s == m_settings) return;
    const DigitalSettings before = std::exchange(m_settings, s);
    if (s.ft8 != before.ft8 || s.everywhere != before.everywhere) m_slices.clear();
    if (!s.ft8) m_stations.clear();
    if (!s.rtty) m_rtty.clear();
    if (!s.psk) m_psk.clear();
    if (s.rtty != before.rtty)
        for (Receiver &r : m_rx) r.finder.reset();
    if (s.psk != before.psk)
        for (Receiver &r : m_rx) r.pskFinder.reset();
    if (!s.ft8 && !s.rtty && !s.psk) clear();
    publish();
}

void DigitalSkimmer::process(const IqFramePtr &frame)
{
    if (!m_settings.ft8 && !m_settings.rtty && !m_settings.psk) return;
    const IqFrame &f = *frame;
    if (f.rate < 2 * kRate) return;
    Receiver &rx = m_rx[f.channel];
    const qint64 utc = f.utcMs ? f.utcMs : QDateTime::currentMSecsSinceEpoch();
    const bool moved = f.rate != rx.rate || f.centerHz != rx.center;
    if (f.rate != rx.rate) {
        std::erase_if(m_slices, [&f](const Slice &s) { return s.rx == f.channel; });
        for (Rtty &t : m_rtty) if (t.rx == f.channel) t.channel.reset();
        for (Psk &p : m_psk) if (p.rx == f.channel) p.channel.reset();
        rx.recent.clear();
        rx.recentSeconds = 0;
    }
    rx.rate = f.rate;
    rx.center = f.centerHz;
    rx.utcMs = utc;
    const double length = double(f.samples.size()) / f.rate;
    rx.now += length;

    if (m_settings.ft8) {
        if (moved || std::abs(utc - rx.planned) >= 1000) plan(f.channel);
        for (Slice &s : m_slices) if (s.rx == f.channel) collect(s, f, utc);
    }
    if (m_settings.rtty) {
        std::vector<RttyCandidate> found;
        if (rx.finder.process(f, found)) match(f.channel, found);
        for (Rtty &t : m_rtty) if (t.rx == f.channel && t.active) listen(t, f);
    }
    if (m_settings.psk) {
        std::vector<PskCandidate> found;
        if (rx.pskFinder.process(f, m_settings.everywhere, found)) match(f.channel, found);
        for (Psk &p : m_psk) if (p.rx == f.channel && p.active) listen(p, f);
    }
    if (m_settings.rtty || m_settings.psk) {
        rx.recent.push_back(frame);
        rx.recentSeconds += length;
        while (rx.recentSeconds > kLookBack) {
            rx.recentSeconds -= double(rx.recent.front()->samples.size()) / f.rate;
            rx.recent.pop_front();
        }
    }
    if (std::abs(utc - m_published) >= 1000) publish();
}

// Decides which slices of this receiver's span to decode.
void DigitalSkimmer::plan(int rx)
{
    Receiver &r = m_rx[rx], &other = m_rx[1 - rx];
    r.planned = r.utcMs;
    const double reach = r.rate * .48;
    const auto inside = [&](qint64 dial) { return dial + kLow > r.center - reach && dial + kHigh < r.center + reach; };
    std::erase_if(m_slices, [&](const Slice &s) { return s.rx == rx && !inside(s.dial); });
    // A receiver that stopped streaming leaves its slices to the one that has not.
    if (other.utcMs && r.utcMs - other.utcMs > 3000) std::erase_if(m_slices, [rx](const Slice &s) { return s.rx != rx; });
    const auto want = [&](qint64 dial, bool ft4, bool usual) {
        if (!inside(dial) || std::any_of(m_slices.begin(), m_slices.end(),
                                         [&](const Slice &s) { return s.dial == dial && s.ft4 == ft4; })) return;
        m_slices.push_back({rx, dial, ft4, usual, std::make_unique<AudioChannel>(r.rate, (kLow + kHigh) / 2, (kHigh - kLow) / 2), {}});
    };
    for (const Usual &u : usual()) want(u.khz10 * 100LL, u.ft4, true);
    if (m_settings.everywhere)
        for (qint64 dial = qint64((r.center - reach) / kGrid) * kGrid; dial < r.center + reach; dial += kGrid)
            want(dial, false, false);
}

void DigitalSkimmer::collect(Slice &s, const IqFrame &f, qint64 utc)
{
    const qint64 slot = utc / period(s.ft4), into = utc % period(s.ft4);
    if (slot != s.slot) {
        if (s.slot >= 0 && slot > s.slot) decode(s);
        s.slot = slot;
        s.audio.clear();
        s.heard = 0;
    }
    // Where this belongs in the period. Blocks arrive unevenly, so only a clear hole is filled.
    const size_t place = size_t(into) * kRate / 1000;
    if (place > s.audio.size() + (s.audio.empty() ? 0 : kRate * 35 / 100)) s.audio.resize(place);
    const size_t before = s.audio.size();
    s.channel->process(f.samples.data(), f.samples.size(), double(s.dial - f.centerHz) + (kLow + kHigh) / 2, s.audio);
    s.heard += s.audio.size() - before;
}

void DigitalSkimmer::decode(Slice &s)
{
    const size_t length = size_t(period(s.ft4)) * kRate / 1000;
    if (s.heard < length * 7 / 10) return;
    if (m_jobs > int(m_slices.size())) {        // the last period is not done yet
        ++m_late;
        return;
    }
    ++m_jobs;
    std::vector<float> audio = std::exchange(s.audio, {});
    s.audio.reserve(length + 4096);
    m_pool.start([this, run = m_run, dial = s.dial, ft4 = s.ft4, usual = s.usual, slotMs = s.slot * period(s.ft4), length,
                  audio = std::move(audio)]() mutable {
        audio.resize(length);
        float peak = 1e-12f;
        for (float v : audio) peak = std::max(peak, std::abs(v));
        for (float &v : audio) v *= .5f / peak;
        std::vector<Decode> found;
        ShDigiWindowDecodeConfig c{};
        if (shdigi_decoder_default_window_decode_config(ft4 ? SHDIGI_DECODER_MODE_FT4 : SHDIGI_DECODER_MODE_FT8, &c) == SHDIGI_DECODER_OK) {
            c.minimum_frequency_hz = float(kLow);
            c.maximum_frequency_hz = float(kHigh);
            std::vector<ShDigiWindowDecodeResult> results(200);
            uint32_t n = 0, examined = 0;
            if (shdigi_decoder_decode_window_f32(audio.data(), audio.size(), &c, results.data(), results.size(),
                                                 sizeof results[0], &n, &examined) < 0) n = 0;
            for (uint32_t i = 0; i < n; ++i) {
                const auto &r = results[i];
                const QString first = QString::fromLatin1(r.call1);
                found.push_back({QString::fromLatin1(r.text).simplified(), QString::fromLatin1(r.call2),
                                 double(dial) + double(r.base_frequency_hz), int(std::lround(r.estimated_snr_db)),
                                 first == "CQ" || first.startsWith("CQ ") || first.startsWith("CQ_")});
            }
        }
        QMetaObject::invokeMethod(this, [this, run, dial, ft4, usual, slotMs, found = std::move(found)] {
            --m_jobs;
            if (run == m_run) received(dial, ft4, usual, slotMs, found);
        }, Qt::QueuedConnection);
    });
}

void DigitalSkimmer::received(qint64 dial, bool ft4, bool usual, qint64 slotMs, const std::vector<Decode> &found)
{
    const SkimMode mode = ft4 ? SkimMode::Ft4 : SkimMode::Ft8;
    const qint64 wall = QDateTime::currentMSecsSinceEpoch();
    for (const Decode &d : found) {
        // Senders known only by a hash stay unnamed. Special calls may have more digits than most.
        const auto digit = [](QChar c) { return c.isDigit(); };
        const auto letter = [](QChar c) { return c.isLetter(); };
        if (d.call.size() < 3 || d.call.contains('<') || !std::any_of(d.call.begin(), d.call.end(), digit)
            || !std::any_of(d.call.begin(), d.call.end(), letter)) continue;
        auto s = std::find_if(m_stations.begin(), m_stations.end(), [&](const Station &k) {
            return k.spot.call == d.call && k.spot.mode == mode && std::abs(double(k.spot.hz) - d.hz) < 3500; });
        if (s == m_stations.end()) {
            m_stations.push_back({});
            s = std::prev(m_stations.end());
        } else if (s->slotMs == slotMs && !usual) {
            continue;                               // slices overlap; the usual one knows the dial frequency
        }
        SkimmerSpot &p = s->spot;
        p.hz = std::lround(d.hz);
        p.call = d.call;
        p.text = d.text;
        p.cq = d.cq;
        p.snrDb = d.snrDb;
        p.mode = mode;
        p.heardMs = wall;
        p.slotMs = slotMs;
        // Outside the usual places, a dial setting that puts it in the middle of the filter.
        p.dialHz = usual ? dial : (p.hz - 1500 + 50) / 100 * 100;
        s->slotMs = slotMs;
    }
    publish();
}

void DigitalSkimmer::match(int rx, const std::vector<RttyCandidate> &found)
{
    Receiver &r = m_rx[rx];
    const qint64 wall = QDateTime::currentMSecsSinceEpoch();
    for (const RttyCandidate &c : found) {
        Rtty *t = nullptr;
        for (Rtty &k : m_rtty) if (std::abs(k.hz - c.hz) < 120) t = &k;
        if (t && t->rx != rx && t->active) continue;            // the other receiver has it
        if (!t) {
            if (m_rtty.size() >= 40) break;
            m_rtty.push_back({});
            t = &m_rtty.back();
            t->active = false;
            for (int i = 0; i < 2; ++i) t->sides[i] = std::make_shared<Rtty::Side>(i == 1);
        }
        if (!t->active) {                                       // new, or back again
            t->active = true;
            t->rx = rx;
            t->hz = t->start = c.hz;
            t->since = r.now;
            t->channel.reset();
            for (auto &s : t->sides) s->demodulator.configure({.centerHz = kRttyTone, .shiftHz = RttyFinder::kShift,
                                                               .reverse = s->demodulator.settings().reverse});
        }
        t->snrDb = c.snrDb;
        t->lastSeen = r.now;
        t->heardMs = wall;
    }
    for (Rtty &t : m_rtty)
        if (t.rx == rx && r.now - t.lastSeen > kPause) t.active = false;
    std::erase_if(m_rtty, [&](const Rtty &t) {
        const bool steady = t.sides[0]->steady || t.sides[1]->steady;
        const bool named = !t.sides[0]->calls.call().isEmpty() || !t.sides[1]->calls.call().isEmpty();
        return t.rx == rx && ((!steady && r.now - t.since > kTrial) || wall - t.heardMs > (named ? kForget : 15000));
    });
}

void DigitalSkimmer::listen(Rtty &t, const IqFrame &f)
{
    if (std::abs(t.start - double(f.centerHz)) > f.rate * .48) {
        t.active = false;
        return;
    }
    std::vector<float> audio;
    if (!t.channel) {
        t.channel = std::make_unique<AudioChannel>(f.rate, kRttyTone, 250);
        for (const IqFramePtr &old : m_rx[t.rx].recent)
            t.channel->process(old->samples.data(), old->samples.size(), t.start - double(old->centerHz), audio);
    }
    t.channel->process(f.samples.data(), f.samples.size(), t.start - double(f.centerHz), audio);
    for (int i = 0; i < 2; ++i) if (!t.sides[1 - i]->steady) t.sides[i]->feed(audio);
    const auto &better = t.sides[t.lowMark()];
    t.hz = t.start + better->demodulator.centerHz() - kRttyTone;
}

void DigitalSkimmer::match(int rx, const std::vector<PskCandidate> &found)
{
    Receiver &r = m_rx[rx];
    const qint64 wall = QDateTime::currentMSecsSinceEpoch();
    for (const PskCandidate &c : found) {
        Psk *p = nullptr;
        for (Psk &k : m_psk) if (std::abs(k.hz - c.hz) < (p ? std::abs(p->hz - c.hz) : 20)) p = &k;
        if (p && p->rx != rx && p->active) continue;            // the other receiver has it
        if (!p) {
            if (m_psk.size() >= 60) break;
            m_psk.push_back({});
            p = &m_psk.back();
            p->active = false;
        }
        if (!p->active) {                                       // new, or back again
            p->active = true;
            p->rx = rx;
            p->hz = p->start = c.hz;
            p->since = r.now;
            p->channel.reset();
            p->snrDb = c.snrDb;
        } else if (!p->steady && std::abs(p->hz - c.hz) > 5) {   // the first look was off
            p->hz = p->start = c.hz;
            p->channel.reset();
            p->last.clear();
            p->text.clear();
            p->calls = {};
        }
        p->snrDb = std::max(c.snrDb, p->snrDb - .3f);          // it looks weaker as it ends
        p->lastSeen = r.now;
        p->heardMs = wall;
    }
    for (Psk &p : m_psk)
        if (p.rx == rx && r.now - p.lastSeen > kPause) p.active = false;
    std::erase_if(m_psk, [&](const Psk &p) {
        return p.rx == rx && ((!p.steady && (!p.active || r.now - p.since > kPskTrial)) || wall - p.heardMs > (p.calls.call().isEmpty() ? 15000 : kForget));
    });
}

void DigitalSkimmer::listen(Psk &p, const IqFrame &f)
{
    if (std::abs(p.start - double(f.centerHz)) > f.rate * .48) {
        p.active = false;
        return;
    }
    std::vector<float> audio;
    if (!p.channel) {
        p.channel = std::make_unique<AudioChannel>(f.rate, kPskTone, 100);
        p.demodulator = std::make_unique<Psk31Demodulator>(kPskTone);
        for (const IqFramePtr &old : m_rx[p.rx].recent)
            p.channel->process(old->samples.data(), old->samples.size(), p.start - double(old->centerHz), audio);
    }
    p.channel->process(f.samples.data(), f.samples.size(), p.start - double(f.centerHz), audio);
    std::vector<Psk31Demodulator::Char> chars;
    p.demodulator->process(audio, chars);
    p.hz = p.start + p.demodulator->toneHz() - kPskTone;
    QString s;
    for (const auto &[c, quality] : chars) {
        if (quality < .45f) continue;                           // noise, before or after the signal
        const bool blank = c == ' ' || c == '\r' || c == '\n';
        const QString before = p.text + s;
        if (blank && (before.isEmpty() || before.back().isSpace())) continue;
        // What Morse and noise yield now and then is less clear, and has more punctuation.
        if (!p.steady) {
            p.last.push_back(blank || QChar(c).isLetterOrNumber() || (c && strchr(".,?/-=:'", c)) ? quality : 0);
            if (p.last.size() > kRun) p.last.pop_front();
            const auto clear = std::count_if(p.last.begin(), p.last.end(), [](float q) { return q > 0; });
            p.steady = clear >= std::ptrdiff_t(kRun) - 1 && std::accumulate(p.last.begin(), p.last.end(), 0.f) > .62f * float(kRun);
        }
        if (blank) s += ' ';
        else if (c > ' ' && c < 127) s += QLatin1Char(c);
        else if (c == '\b') p.text.chop(1);
    }
    for (const QChar c : s) if (!c.isSpace() || (!p.text.isEmpty() && !p.text.back().isSpace())) p.text += c;
    p.text = p.text.right(200);
    p.calls.feed(s);
}

void DigitalSkimmer::publish()
{
    const qint64 utc = std::max(m_rx[0].utcMs, m_rx[1].utcMs), wall = QDateTime::currentMSecsSinceEpoch();
    m_published = utc;
    std::erase_if(m_stations, [&](const Station &s) { return wall - s.spot.heardMs > kForget; });
    QList<SkimmerSpot> spots;
    for (Station &s : m_stations) {
        // Stations send every other period, and are read at the end of one.
        s.spot.active = utc - s.slotMs < 3 * period(s.spot.mode == SkimMode::Ft4) + 4000;
        spots.push_back(s.spot);
    }
    for (const Rtty &t : m_rtty) {
        const bool low = t.lowMark();
        const Rtty::Side &side = *t.sides[low];
        if (!side.steady) continue;
        SkimmerSpot s;
        s.mode = SkimMode::Rtty;
        s.hz = std::lround((t.hz + (low ? -.5 : .5) * RttyFinder::kShift) / 10) * 10;
        s.call = side.calls.call();
        s.cq = side.calls.callingCq();
        s.text = side.text.trimmed();
        s.active = t.active;
        s.snrDb = int(std::lround(t.snrDb));
        s.heardMs = t.heardMs;
        spots.push_back(s);
    }
    for (const Psk &p : m_psk) {
        if (!p.steady) continue;
        SkimmerSpot s;
        s.mode = SkimMode::Psk31;
        s.hz = std::llround(p.hz);
        s.call = p.calls.call();
        s.cq = p.calls.callingCq();
        s.text = p.text.trimmed();
        s.active = p.active;
        s.snrDb = int(std::lround(p.snrDb));
        s.heardMs = p.heardMs;
        spots.push_back(s);
    }
    std::sort(spots.begin(), spots.end(), [](auto &a, auto &b) { return a.hz < b.hz; });
    emit spotsChanged(spots);
    QStringList status;
    if (m_settings.ft8) {
        const auto count = [&](bool ft4) { return std::count_if(m_slices.begin(), m_slices.end(), [ft4](auto &s) { return s.ft4 == ft4; }); };
        if (m_slices.empty()) status += tr("no FT8 or FT4 frequency in the span");
        else if (m_settings.everywhere) status += tr("FT8 everywhere");
        else status += count(false) && count(true) ? tr("FT8 and FT4") : count(true) ? tr("FT4") : tr("FT8");
    }
    if (m_settings.rtty) status += tr("RTTY");
    if (m_settings.psk) status += tr("PSK31");
    QString text = status.join(", ");
    if (std::exchange(m_late, 0)) text += tr(". This computer cannot keep up with FT8");
    emit workload(m_jobs);
    emit statusChanged(text);
}
