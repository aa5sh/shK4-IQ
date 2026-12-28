#include "cw/CwSkimmer.h"
#include <QDateTime>
#include <QThread>
#include <algorithm>
#include <cmath>

namespace {
constexpr double kSame = 60;            // Hz: closer than this is one signal
constexpr double kPause = 4;            // s unseen before its decoder is let go (the finder itself lags by 5)
constexpr double kLookBack = 5;         // s: a signal is noticed up to this long after it starts
constexpr double kForget = 180;         // s a callsign stays listed after that
constexpr double kTrial = 28, kIgnore = 60;     // s to produce text, and to be left alone after failing
}

CwSkimmer::CwSkimmer(QObject *parent) : QObject(parent)
{
    // Leave most of the computer to everything else.
    m_pool.setMaxThreadCount(std::clamp(QThread::idealThreadCount() / 2, 1, 4));
    m_pool.setThreadPriority(QThread::LowPriority);
}

CwSkimmer::~CwSkimmer() { m_pool.waitForDone(); }

void CwSkimmer::clear()
{
    m_waiting = 0;
    m_tracks.clear();                   // running jobs keep their decoder and report to nobody
    m_ignored.clear();
    for (auto &r : m_rx) {
        r.finder.reset();
        r.recent.clear();
        r.recentSeconds = 0;
    }
}

void CwSkimmer::configure(const SkimmerSettings &s)
{
    const bool other = s.on != m_settings.on || s.light != m_settings.light || s.modelPath != m_settings.modelPath;
    m_settings = s;
    for (auto &r : m_rx) r.finder.setCwSegmentsOnly(s.cwSegmentsOnly);
    if (s.cwSegmentsOnly)
        m_tracks.remove_if([](const Track &t) { return !SignalFinder::inCwSegment(t.hz); });
    if (other) {
        clear();
        m_factory.reset();
        if (s.on) {
            if (s.light) m_factory = CwDecoderFactory::ggmorse();
            else if (!s.modelPath.isEmpty()) m_factory = CwDecoderFactory::deepCw(s.modelPath.toStdString());
            if (!m_factory && !s.modelPath.isEmpty()) emit statusChanged(tr("The DeepCW model did not load"));
        }
    }
    publish();
}

int CwSkimmer::activeCount() const
{
    return int(std::count_if(m_tracks.begin(), m_tracks.end(), [](const Track &t) { return t.active; }));
}

void CwSkimmer::process(const IqFramePtr &frame)
{
    if (!m_settings.on || !m_factory) return;
    const IqFrame &f = *frame;
    Receiver &rx = m_rx[f.channel];
    if (f.rate != rx.rate) {
        rx.rate = f.rate;
        for (Track &t : m_tracks) if (t.rx == f.channel) t.filter.reset();
        rx.recent.clear();
        rx.recentSeconds = 0;
    }
    rx.center = f.centerHz;
    rx.now += double(f.samples.size()) / f.rate;

    std::vector<CwCandidate> found;
    const bool fresh = rx.finder.process(f, found);
    if (fresh) match(f.channel, found);
    for (Track &t : m_tracks) {
        if (t.rx != f.channel || !t.active) continue;
        const double offset = t.hz - double(f.centerHz);
        if (std::abs(offset) > f.rate * .49) {              // tuned away from it
            t.active = false;
            run(t, true);
            continue;
        }
        if (!t.decoder) t.decoder = m_factory->create();
        const int rate = t.decoder->rate();
        if (!t.filter) {
            t.filter = std::make_unique<SkimChannel>(f.rate, rate, CwDecoder::kToneHz);
            for (const IqFramePtr &old : rx.recent) listen(t, *old);
        }
        listen(t, f);
        if (t.pending.size() > size_t(20 * rate)) {         // the computer cannot keep up
            t.pending.clear();
            ++m_late;
        }
        if (!t.busy && double(t.pending.size()) >= t.decoder->hopSeconds() * rate) run(t, false);
    }
    rx.recent.push_back(frame);
    rx.recentSeconds += double(f.samples.size()) / f.rate;
    while (rx.recentSeconds > kLookBack) {
        rx.recentSeconds -= double(rx.recent.front()->samples.size()) / f.rate;
        rx.recent.pop_front();
    }
    if (fresh) {
        retire(f.channel);
        publish();
    }
}

void CwSkimmer::listen(Track &t, const IqFrame &f)
{
    const double offset = t.hz - double(f.centerHz);
    if (std::abs(offset) > f.rate * .49) return;
    const size_t before = t.pending.size();
    t.filter->process(f.samples.data(), f.samples.size(), offset, t.pending);
    t.fed += double(t.pending.size() - before) / t.decoder->rate();
}

void CwSkimmer::match(int rx, const std::vector<CwCandidate> &found)
{
    const double now = m_rx[rx].now;
    const qint64 wall = QDateTime::currentMSecsSinceEpoch();
    std::erase_if(m_ignored, [&](const Ignored &i) { return i.rx == rx && i.until < now; });
    int active = activeCount();
    m_waiting = 0;
    for (const CwCandidate &c : found) {
        const bool full = active >= m_settings.maxSignals
            && std::none_of(m_preferred.begin(), m_preferred.end(), [&](qint64 hz) { return std::abs(double(hz) - c.hz) < 100; });
        Track *t = nullptr;
        for (Track &k : m_tracks)
            if (std::abs(k.hz - c.hz) < kSame && (!t || std::abs(k.hz - c.hz) < std::abs(t->hz - c.hz))) t = &k;
        if (t && t->rx != rx && t->active) continue;        // the other receiver has it
        if (t && !t->active) {                              // back again
            if (full || t->busy) { ++m_waiting; continue; }
            t->rx = rx;
            t->active = true;
            t->filter.reset();
            t->pending.clear();
            ++active;
        }
        if (!t) {
            if (std::any_of(m_ignored.begin(), m_ignored.end(), [&](auto &i) { return std::abs(i.hz - c.hz) < 40; })) continue;
            if (full) { ++m_waiting; continue; }
            Track n{};
            n.id = m_nextId++;
            n.rx = rx;
            n.hz = c.hz;
            m_tracks.push_back(std::move(n));
            t = &m_tracks.back();
            t->active = true;
            ++active;
        }
        t->hz += .3 * (c.hz - t->hz);
        t->snrDb = std::max(c.snrDb, t->letters ? t->snrDb - 1 : c.snrDb);  // hold through pauses
        t->lastSeen = now;
        t->heardMs = wall;
    }
}

void CwSkimmer::run(Track &t, bool finish)
{
    if (!t.decoder) return;
    if (t.busy) {
        t.finishing |= finish;
        return;
    }
    t.busy = true;
    ++m_jobs;
    auto work = [this, id = t.id, decoder = t.decoder, audio = std::exchange(t.pending, {}), finish] {
        std::string text = decoder->decode(audio);
        if (finish) text += decoder->finish();
        QMetaObject::invokeMethod(this, [this, id, text, finish] { received(id, text, finish); }, Qt::QueuedConnection);
    };
    m_pool.start(std::move(work));
}

void CwSkimmer::received(quint64 id, const std::string &text, bool finished)
{
    --m_jobs;
    const auto t = std::find_if(m_tracks.begin(), m_tracks.end(), [id](const Track &k) { return k.id == id; });
    if (t == m_tracks.end()) return;
    t->busy = false;
    const QString s = QString::fromLatin1(text);
    for (const QChar c : s) {
        if (c.isSpace() && (t->text.isEmpty() || t->text.back().isSpace())) continue;
        t->text += c;
        ++t->typed;
        if (c.isSpace()) continue;
        ++t->letters;
        t->dull += QStringLiteral("EISHT5").contains(c);
    }
    t->text = t->text.right(200);
    t->calls.feed(s);
    if (std::exchange(t->finishing, false) && !finished) run(*t, true);
}

void CwSkimmer::retire(int rx)
{
    const double now = m_rx[rx].now;
    for (auto t = m_tracks.begin(); t != m_tracks.end();) {
        if (t->rx != rx) { ++t; continue; }
        const double quiet = now - t->lastSeen;
        const bool nonsense = t->letters < 4 || (t->letters >= 12 && t->dull > .8 * t->letters);
        if (t->active && t->fed > kTrial && nonsense && t->calls.call().isEmpty()) {
            m_ignored.push_back({t->hz, rx, now + kIgnore});
            t = m_tracks.erase(t);
            continue;
        }
        if (t->active && quiet > kPause) {
            t->active = false;
            run(*t, true);
        }
        if (!t->active && !t->busy && quiet > (t->calls.call().isEmpty() ? 3 * kPause : kForget)) t = m_tracks.erase(t);
        else ++t;
    }
}

void CwSkimmer::publish()
{
    QList<SkimmerSpot> spots;
    for (Track &t : m_tracks) {
        SkimmerSpot s;
        s.hz = std::lround(t.hz / 10) * 10;
        s.call = t.calls.call();
        s.cq = t.calls.callingCq();
        s.text = t.text.trimmed();
        s.id = t.id;
        s.typed = t.typed - (!t.text.isEmpty() && t.text.back().isSpace() ? 1 : 0);
        s.active = t.active;
        if (const int now = t.filter && t.active ? t.filter->wpm() : 0) {
            t.speeds.push_back(now);
            if (t.speeds.size() > 9) t.speeds.pop_front();
        }
        if (t.speeds.size() > 1) {      // the middle one, held while the signal is too weak to time
            std::vector<int> v(t.speeds.begin(), t.speeds.end());
            std::nth_element(v.begin(), v.begin() + std::ptrdiff_t(v.size() / 2), v.end());
            s.wpm = v[v.size() / 2];
        }
        s.snrDb = int(std::lround(t.snrDb));
        s.heardMs = t.heardMs;
        spots.push_back(s);
    }
    std::sort(spots.begin(), spots.end(), [](auto &a, auto &b) { return a.hz < b.hz; });
    emit spotsChanged(spots);
    emit workload(activeCount(), m_waiting, m_jobs, !m_settings.on ? tr("Off") : !m_factory ? tr("Unavailable")
                                                      : m_settings.light ? "ggmorse" : "DeepCW");
    if (!m_settings.on) emit statusChanged({});
    else if (m_factory) {
        QString s = tr("CW: %1").arg(activeCount());
        if (m_waiting) s += tr(", %1 more waiting").arg(m_waiting);
        if (std::exchange(m_late, 0)) s += tr(". This computer cannot keep up: lower the limit");
        emit statusChanged(s);
    }
}
