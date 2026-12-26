#include "net/SpotCenter.h"
#include "net/Bands.h"
#include <QDateTime>
#include <algorithm>

namespace {
constexpr qint64 kRepeat = 10 * 60000, kStale = 10 * 60000, kReply = 20000, kAlertAgain = 30 * 60000;
}

SpotCenter::SpotCenter(QObject *parent) : QObject(parent)
{
    connect(&m_server, &SpotServer::usersChanged, this, &SpotCenter::statusChanged);
    connect(&m_server, &SpotServer::joined, this, &SpotCenter::joined);
    connect(&m_server, &SpotServer::commandReceived, this, &SpotCenter::command);
    connect(&m_pota, &PotaClient::spotReceived, this, &SpotCenter::receive);
    connect(&m_pota, &PotaClient::statusChanged, this, &SpotCenter::statusChanged);
    connect(&m_log, &LogBook::changed, this, &SpotCenter::statusChanged);
    connect(&m_psk, &PskReporter::statusChanged, this, &SpotCenter::statusChanged);
    connect(&m_psk, &PskReporter::reported, this, [this](const OwnReport &r) {
        if (m_own.add(r, QDateTime::currentMSecsSinceEpoch())) emit reportsChanged();
    });
}

SpotCenter::~SpotCenter()
{
    blockSignals(true);
    m_clients.clear();
    m_pota.stop();
    m_server.stop();
}

QList<ClusterNode> SpotCenter::suggestedNodes()
{
    return {{true, "W3LPL", "dxc.w3lpl.net:7373", {}}, {false, "VE7CC", "dxc.ve7cc.net:23", {}},
            {false, "NC7J", "dxc.nc7j.com:7373", {}}, {true, "Reverse Beacon CW", "telnet.reversebeacon.net:7000", {}},
            {false, "Reverse Beacon FT8", "telnet.reversebeacon.net:7001", {}}};
}

void SpotCenter::apply(const SpotSettings &s)
{
    const bool clusters = s.nodes != m_settings.nodes || s.login != m_settings.login || s.ask != m_settings.ask;
    m_settings = s;
    m_own.setCall(s.login);
    if (!s.serve) {
        m_server.stop();
    } else if (!m_server.isRunning() || m_server.port() != s.port) {
        m_server.start(quint16(s.port));
    }
    if (clusters) {
        for (auto &c : m_clients) c->stop();
        m_clients.clear();
        for (const ClusterNode &n : s.nodes) {
            const QString login = n.login.isEmpty() ? s.login : n.login;
            if (!n.on || login.isEmpty() || !ClusterClient::validAddress(n.address)) continue;
            auto &c = m_clients.emplace_back(std::make_unique<ClusterClient>(n, login, s.ask));
            connect(c.get(), &ClusterClient::spotReceived, this, &SpotCenter::receive);
            connect(c.get(), &ClusterClient::lineReceived, this, [this, p = c.get()](const QByteArray &l) { receiveLine(p, l); });
            connect(c.get(), &ClusterClient::statusChanged, this, &SpotCenter::statusChanged);
            c->start();
        }
    }
    m_log.setFile(s.logFile, s.confirmedOnly);
    m_psk.setCall(s.login);
    m_psk.setAsking(s.pskReporter);
    m_psk.setSharing(s.shareHeard, m_locator);
    if (s.pota) {
        m_pota.start();
    } else {
        m_pota.stop();
    }
    emit statusChanged();
}

void SpotCenter::setLocator(const QString &locator)
{
    m_locator = locator;
    m_psk.setSharing(m_settings.shareHeard, locator);
}

void SpotCenter::offer(const QList<SkimmerSpot> &spots)
{
    m_psk.offer(spots, QDateTime::currentMSecsSinceEpoch());
    // Only stations calling CQ: the rest are in a contact, and may be the other half of it.
    QList<SkimmerSpot> l = spots;
    l.removeIf([this](const SkimmerSpot &s) {
        return s.call.isEmpty() || (m_settings.listedOnly && !s.sure()) || !m_settings.filter.passes(s.call, s.hz, SpotFilter::modeOf(s)); });
    for (const SkimmerSpot &s : l) {
        if (!s.active) continue;
        const QString heard = tr("%1 %2 dB, heard by your skimmer").arg(s.modeName()).arg(s.snrDb);
        // A wrong copy looks like a rare country, so only calls that are listed count as needed.
        const SpotMode mode = SpotFilter::modeOf(s);
        const Need n = s.sure() ? need(s.call, s.hz, mode) : Need();
        if (worthTelling(n)) alert({s.call, n.text(s.hz, mode) + ". " + heard, s.tuneHz()});
        else if (SpotFilter::matches(m_settings.wanted, s.call)) alert({s.call, heard, s.tuneHz()});
    }
    l.removeIf([](const SkimmerSpot &s) { return !s.cq; });
    m_server.offer(l);
}

void SpotCenter::receive(const ClusterSpot &s)
{
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    if (now - m_cleaned > 60000) {
        m_cleaned = now;
        m_seen.removeIf([now](auto i) { return now - i.value() > kRepeat; });
        m_recent.removeIf([this, now](auto i) { return now - i->heardMs > keepMs(*i); });
        m_alerted.removeIf([now](auto i) { return now - i.value() > kAlertAgain; });
    }
    if (m_own.add(s, now)) emit reportsChanged();
    // Before anything else, so that a report left out does not count as heard already.
    if (!m_settings.filter.passes(s)) {
        ++m_heldBack;
        return;
    }
    ++m_passed;
    ClusterSpot kept = s;
    if (!s.history) kept.heardMs = now;
    if (now - kept.heardMs > keepMs(s)) return;
    if (now - kept.heardMs < kStale) {
        const SpotMode mode = SpotFilter::modeOf(s);
        const Need n = need(s.call, s.hz, mode);
        const QString from = tr("%1, spotted by %2").arg(s.comment.simplified(), s.spotter);
        if (worthTelling(n)) alert({s.call, n.text(s.hz, mode) + ". " + from, s.hz});
        else if (isWanted(s)) alert({s.call, from, s.hz});
    }
    ClusterSpot &r = m_recent[s.call + QString::number(s.hz / 1000)];
    if (r.heardMs > kept.heardMs) return;       // known already, and newer
    if (!r.pota || s.pota) r = kept;            // the park is worth keeping
    else r.heardMs = kept.heardMs;
    if (s.history) return;                      // a logger would take it for a new one

    // Clusters repeat each other. Machines also hear one station many times over, so those are
    // passed on once per kilohertz and 10 minutes. What people send is kept, with its comment.
    const QByteArray call = s.call.toLatin1();
    const auto key = [&](qint64 khz) {
        return s.pota      ? "pota " + call + ' ' + QByteArray::number(khz) + s.comment.toUtf8()
               : s.skimmer ? "rbn " + call + ' ' + QByteArray::number(khz)
                           : s.spotter.toLatin1() + ' ' + call + ' ' + QByteArray::number(khz) + s.comment.toUtf8();
    };
    const qint64 khz = (s.hz + 500) / 1000;
    for (qint64 k : {khz - 1, khz, khz + 1}) {          // reports of one signal differ a little
        const auto old = m_seen.constFind(key(k));
        if (old != m_seen.constEnd() && now - *old < kRepeat) return;
    }
    m_seen.insert(key(khz), now);
    m_server.relay(s.line);
}

QList<OwnReport> SpotCenter::ownReports() const
{
    return m_own.list(QDateTime::currentMSecsSinceEpoch());
}

void SpotCenter::clearReports()
{
    m_own.clear(QDateTime::currentMSecsSinceEpoch());
    emit reportsChanged();
}

qint64 SpotCenter::keepMs(const ClusterSpot &s) const
{
    // The park list is only gone through again every 10 minutes.
    return std::max(m_settings.keepMinutes, s.pota ? 12 : 1) * 60000LL;
}

Need SpotCenter::need(const QString &call, qint64 hz, SpotMode mode) const
{
    Need n = m_log.need(call, hz, mode);
    n.newCountry &= m_settings.newCountries;
    n.newBand &= m_settings.newBands;
    n.newMode &= m_settings.newModes;
    return n;
}

bool SpotCenter::worthTelling(const Need &n) const
{
    return n && (m_settings.tell == SpotSettings::Everything || (m_settings.tell == SpotSettings::Countries && n.newCountry));
}

bool SpotCenter::isWanted(const ClusterSpot &s) const
{
    return SpotFilter::matches(m_settings.wanted, s.call) || SpotFilter::matchesPark(m_settings.wanted, s.comment);
}

void SpotCenter::alert(const WantedSpot &spot)
{
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    qint64 &last = m_alerted[spot.call + ' ' + QString::number(bandOf(spot.hz))];
    if (last && now - last < kAlertAgain) return;
    last = now;
    emit wantedHeard(spot);
}

void SpotCenter::receiveLine(const ClusterClient *from, const QByteArray &line)
{
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    if (line.startsWith("WCY de") || line.startsWith("WWV de") || line.startsWith("To ALL de")) {
        const auto old = m_seen.constFind(line);
        if (old != m_seen.constEnd() && now - *old < kRepeat) return;
        m_seen.insert(line, now);
        m_server.relay(line);
    } else if (now < m_replyUntil && from == commandCluster()) {
        m_server.relay(line);                   // the answer to a command
    }
}

ClusterClient *SpotCenter::commandCluster() const
{
    for (const auto &c : m_clients) if (c->isReady() && c->takesCommands()) return c.get();
    return nullptr;
}

void SpotCenter::command(const QByteArray &text)
{
    ClusterClient *c = commandCluster();
    if (!c) {
        m_server.relay("No DX cluster is connected to take that.");
        return;
    }
    m_replyUntil = QDateTime::currentMSecsSinceEpoch() + kReply;
    c->send(text);
}

void SpotCenter::joined(QTcpSocket *logger)
{
    // Park activators are only passed on when they change, so a new logger needs the current ones.
    for (const ClusterSpot &s : recent()) if (s.pota) m_server.relay(s.line, logger);
}

QList<ClusterSpot> SpotCenter::recent() const
{
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    QList<ClusterSpot> l;
    for (const ClusterSpot &s : m_recent) if (now - s.heardMs <= keepMs(s) && m_settings.filter.passes(s)) l.push_back(s);
    std::sort(l.begin(), l.end(), [](auto &a, auto &b) { return a.heardMs > b.heardMs; });
    return l;
}

QString SpotCenter::serverStatus() const
{
    if (!m_settings.serve) return {};
    if (!m_server.isRunning()) return tr("Port in use, try another");
    const QStringList users = m_server.users();
    return users.isEmpty() ? tr("Waiting for the logger") : tr("Connected: %1").arg(users.join(", "));
}

QString SpotCenter::nodeStatus(const QString &name) const
{
    for (const auto &c : m_clients) if (c->name() == name) return c->status();
    return {};
}
