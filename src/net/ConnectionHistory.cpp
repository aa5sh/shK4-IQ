#include "net/ConnectionHistory.h"
#include <QCoreApplication>
#include <QDateTime>
#include <algorithm>

QString ConnectionHistory::name(Kind kind)
{
    const char *text = "";
    switch (kind) {
    case Kind::Connected: text = QT_TRANSLATE_NOOP("ConnectionHistory", "Connected"); break;
    case Kind::Reconnected: text = QT_TRANSLATE_NOOP("ConnectionHistory", "Reconnected"); break;
    case Kind::Lost: text = QT_TRANSLATE_NOOP("ConnectionHistory", "Connection lost"); break;
    case Kind::Failed: text = QT_TRANSLATE_NOOP("ConnectionHistory", "Could not connect"); break;
    case Kind::Disconnected: text = QT_TRANSLATE_NOOP("ConnectionHistory", "Disconnected"); break;
    case Kind::CatConnected: text = QT_TRANSLATE_NOOP("ConnectionHistory", "CAT connected"); break;
    case Kind::CatLost: text = QT_TRANSLATE_NOOP("ConnectionHistory", "CAT lost"); break;
    }
    return QCoreApplication::translate("ConnectionHistory", text);
}

void ConnectionHistory::forget(qint64 nowMs)
{
    // The clock may have been set back: what now lies in the future cannot be put in order.
    const auto stale = [nowMs](const auto &x) { return x.utcMs < nowMs - kKeepMs || x.utcMs > nowMs; };
    while (!m_samples.empty() && stale(m_samples.back())) m_samples.pop_back();
    while (!m_samples.empty() && stale(m_samples.front())) m_samples.pop_front();
    while (!m_events.empty() && stale(m_events.back())) m_events.pop_back();
    while (!m_events.empty() && stale(m_events.front())) m_events.pop_front();
}

void ConnectionHistory::add(const Sample &s)
{
    forget(s.utcMs);
    m_samples.push_back(s);
}

void ConnectionHistory::add(const Event &e)
{
    forget(e.utcMs);
    m_events.push_back(e);
}

void ConnectionHistory::Summary::add(const Sample &s)
{
    ++samples;
    cat |= s.cat;
    if (s.pingMs >= 0) {
        ++pings;
        pingSum += double(s.pingMs);
    }
    pingMs = std::max(pingMs, s.pingMs);
    jitterMs = std::max(jitterMs, s.jitterMs);
    frames += s.frames;
    lost += s.lost;
    frameNs += s.frameNs;
    longestNs = std::max(longestNs, s.longestNs);
    underruns += s.underruns;
    pauses += s.pauses;
}

ConnectionHistory::Summary ConnectionHistory::summary(qint64 from, qint64 to) const
{
    Summary all;
    for (const Sample &s : m_samples) if (s.utcMs >= from && s.utcMs < to) all.add(s);
    return all;
}

std::vector<ConnectionHistory::Summary> ConnectionHistory::steps(qint64 from, qint64 step, int count) const
{
    std::vector<Summary> all(size_t(count), Summary{});
    for (const Sample &s : m_samples)
        if (s.utcMs >= from && (s.utcMs - from) / step < count) all[size_t((s.utcMs - from) / step)].add(s);
    return all;
}

std::vector<ConnectionHistory::Event> ConnectionHistory::events(qint64 from, qint64 to) const
{
    std::vector<Event> some;
    std::copy_if(m_events.begin(), m_events.end(), std::back_inserter(some),
                 [=](const Event &e) { return e.utcMs >= from && e.utcMs < to; });
    return some;
}

QByteArray ConnectionHistory::csv(qint64 from, qint64 to) const
{
    QByteArray out = "utc,stream,iq_mbps,frames,lost_frames,cat,ping_ms,jitter_ms,frame_avg_us,frame_max_us,"
                     "audio_reserve_ms,underruns,expected_pauses,event\r\n";
    const auto time = [](qint64 ms) { return QDateTime::fromMSecsSinceEpoch(ms).toUTC().toString(Qt::ISODateWithMs).toLatin1(); };
    const auto number = [](double v, int digits) { return v < 0 ? QByteArray() : QByteArray::number(v, 'f', digits); };
    // Not translated: whoever reads the file may use another language.
    static constexpr const char *names[] = {"connected", "reconnected", "connection lost", "could not connect",
                                            "disconnected", "CAT connected", "CAT lost"};
    auto e = m_events.begin();
    const auto eventsUntil = [&](qint64 ms) {
        for (; e != m_events.end() && e->utcMs <= ms; ++e)
            if (e->utcMs >= from && e->utcMs < to) out += time(e->utcMs) + ",,,,,,,,,,,,," + names[int(e->kind)] + "\r\n";
    };
    for (const Sample &s : m_samples) {
        if (s.utcMs < from || s.utcMs >= to) continue;
        eventsUntil(s.utcMs);
        Summary one;
        one.add(s);
        out += time(s.utcMs) + ',' + (s.streaming ? '1' : '0') + ',' + number(double(s.mbps), 3) + ','
             + QByteArray::number(s.frames) + ',' + QByteArray::number(s.lost) + ',' + (s.cat ? '1' : '0') + ','
             + number(double(s.pingMs), 1) + ',' + number(double(s.jitterMs), 1) + ',' + number(one.averageUs(), 1) + ','
             + number(one.longestUs(), 1) + ',' + number(s.reserveMs, 0) + ',' + QByteArray::number(s.underruns) + ','
             + QByteArray::number(s.pauses) + ",\r\n";
    }
    eventsUntil(to);
    return out;
}
