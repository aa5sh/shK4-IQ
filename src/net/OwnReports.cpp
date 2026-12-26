#include "net/OwnReports.h"
#include "net/Bands.h"
#include "net/SpotFilter.h"
#include <QRegularExpression>
#include <algorithm>

void OwnReports::setCall(const QString &login)
{
    const QString call = login.trimmed().toUpper().section('-', 0, 0);
    if (call == m_call) return;
    m_call = call;
    m_reports.clear();
    m_since = 0;
}

OwnReport OwnReports::read(const ClusterSpot &s)
{
    OwnReport r;
    // W3LPL-#, or W3LPL-2-# for a second receiver there.
    static const QRegularExpression machine("-?#$");
    r.spotter = QString(s.spotter).remove(machine);
    r.hz = s.hz;
    r.heardMs = s.heardMs;
    r.comment = s.comment.simplified();
    r.band = bandOf(s.hz);
    r.continent = SpotFilter::continentOf(r.spotter.section('-', 0, 0));
    // The Reverse Beacon Network writes "CW    23 dB  25 WPM  CQ".
    static const QRegularExpression level("([+-]?\\d+)\\s*dB\\b", QRegularExpression::CaseInsensitiveOption),
        speed("(\\d+)\\s*WPM\\b", QRegularExpression::CaseInsensitiveOption),
        mode("\\b(CW|RTTY|FT8|FT4|PSK\\d*|SSB|USB|LSB|FM|AM)\\b", QRegularExpression::CaseInsensitiveOption);
    if (const auto m = level.match(r.comment); m.hasMatch()) r.snrDb = m.captured(1).toInt();
    if (const auto m = speed.match(r.comment); m.hasMatch()) r.wpm = m.captured(1).toInt();
    if (const auto m = mode.match(r.comment); m.hasMatch()) r.mode = m.captured(1).toUpper();
    else if (const SpotMode k = SpotFilter::modeOf(s); k != SpotMode::Unknown) r.mode = SpotFilter::kModes[int(k)];
    return r;
}

bool OwnReports::add(const ClusterSpot &s, qint64 now)
{
    if (m_call.isEmpty() || !SpotFilter::matches({m_call}, s.call)) return false;
    OwnReport r = read(s);
    if (!s.history) r.heardMs = now;
    return add(r, now);
}

bool OwnReports::add(OwnReport r, qint64 now)
{
    if (m_call.isEmpty()) return false;
    if (r.heardMs < m_since || now - r.heardMs > kKeepMs) return false;
    m_reports.removeIf([now](auto i) { return now - i->heardMs > kKeepMs; });
    OwnReport &old = m_reports[r.spotter + ' ' + QString::number(r.band) + ' ' + r.mode];
    if (old.heardMs > r.heardMs) return false;
    old = r;
    return true;
}

void OwnReports::clear(qint64 now)
{
    m_reports.clear();
    m_since = now;
}

QList<OwnReport> OwnReports::list(qint64 now) const
{
    QList<OwnReport> l;
    for (const OwnReport &r : m_reports) if (now - r.heardMs <= kKeepMs) l += r;
    std::sort(l.begin(), l.end(), [](auto &a, auto &b) {
        const int x = a.snrDb.value_or(-1000), y = b.snrDb.value_or(-1000);
        return x != y ? x > y : a.spotter != b.spotter ? a.spotter < b.spotter : a.heardMs > b.heardMs;
    });
    return l;
}

QList<OwnReport> OwnReports::best(const QList<OwnReport> &reports)
{
    QList<OwnReport> l;
    for (const OwnReport &r : reports)          // strongest first already
        if (r.continent >= 0 && r.snrDb && std::none_of(l.begin(), l.end(), [&r](auto &k) { return k.continent == r.continent; })) l += r;
    return l;
}
