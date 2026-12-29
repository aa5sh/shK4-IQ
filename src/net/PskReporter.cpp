#include "net/PskReporter.h"
#include "cw/CallTracker.h"
#include "log/Geo.h"
#include "net/Bands.h"
#include "net/SpotFilter.h"
#include <QCoreApplication>
#include <QDateTime>
#include <QNetworkReply>
#include <QRandomGenerator>
#include <QUrlQuery>
#include <QXmlStreamReader>
#include <QtEndian>
#include <algorithm>

namespace {
constexpr qint64 kHour = 3600000, kFresh = 10 * 60000;
constexpr int kPerPacket = 40;                  // about 1.2 kB, which fits any network
QString software() { return QCoreApplication::applicationName() + ' ' + QCoreApplication::applicationVersion(); }
QString plainCall(const QString &login) { return login.trimmed().toUpper().section('-', 0, 0); }
template<class T> void put(QByteArray &b, T v)
{
    v = qToBigEndian(v);
    b.append(reinterpret_cast<const char *>(&v), sizeof v);
}
void put(QByteArray &b, const QString &s)
{
    const QByteArray t = s.toUtf8().left(254);
    b += char(t.size());
    b += t;
}
// A set: its number, its length with the padding, what is in it.
void set(QByteArray &b, quint16 id, QByteArray in)
{
    while (in.size() % 4) in += '\0';
    put(b, id);
    put(b, quint16(in.size() + 4));
    b += in;
}
}

PskReporter::PskReporter(QObject *parent) : QObject(parent), m_session(QRandomGenerator::global()->generate())
{
    m_askTimer.setSingleShot(true);
    connect(&m_askTimer, &QTimer::timeout, this, &PskReporter::ask);
    connect(&m_sendTimer, &QTimer::timeout, this, [this] { sendNow(QDateTime::currentMSecsSinceEpoch()); });
}

void PskReporter::setServers(const QUrl &ask, const QString &host, quint16 port)
{
    m_url = ask;
    m_host = host;
    m_port = port;
}

void PskReporter::setCall(const QString &login)
{
    const QString call = plainCall(login);
    if (call == m_call) return;
    m_call = CallTracker::looksLikeCall(call) ? call : QString();
    m_last = 0;
    m_waiting.clear();
    m_sent.clear();
}

void PskReporter::setAsking(bool on)
{
    on = on && !m_call.isEmpty();
    if (on == m_ask) return;
    m_ask = on;
    m_last = 0;                         // what came before may have been cleared
    if (!on) {
        m_askTimer.stop();
        m_askStatus.clear();
        return;
    }
    // Turning it off and on does not ask sooner.
    const qint64 since = QDateTime::currentMSecsSinceEpoch() - m_asked;
    m_askStatus = tr("Asking");
    m_askTimer.start(m_asked && since >= 0 && since < kEveryMs ? int(kEveryMs - since) : 0);
}

void PskReporter::ask()
{
    if (m_asking || !m_ask) return;
    m_asking = true;
    m_asked = QDateTime::currentMSecsSinceEpoch();
    m_askTimer.start(kEveryMs);
    QUrl url = m_url;
    QUrlQuery q{{"senderCallsign", m_call}, {"flowStartSeconds", "-3600"}, {"rronly", "1"}, {"noactive", "1"}};
    if (m_last) q.addQueryItem("lastseqno", QString::number(m_last));       // only what is new
    url.setQuery(q);
    QNetworkRequest request(url);
    request.setTransferTimeout(60000);
    request.setHeader(QNetworkRequest::UserAgentHeader, software());
    QNetworkReply *reply = m_network.get(request);
    connect(reply, &QNetworkReply::finished, this, [this, reply, call = m_call] {
        reply->deleteLater();
        m_asking = false;
        if (!m_ask || call != m_call) return;
        if (reply->error() != QNetworkReply::NoError) {
            m_askStatus = tr("No answer, trying again in 5 minutes");
        } else {
            const auto reports = parse(reply->readAll(), call, &m_last);
            m_askStatus = tr("Connected, asked at %1").arg(QDateTime::fromMSecsSinceEpoch(m_asked).toUTC().toString("HH:mm'Z'"));
            for (const OwnReport &r : reports) emit reported(r);
        }
        emit statusChanged();
    });
}

QList<OwnReport> PskReporter::parse(const QByteArray &xml, const QString &call, quint64 *last)
{
    QList<OwnReport> l;
    QXmlStreamReader x(xml);
    while (!x.atEnd()) {
        if (x.readNext() != QXmlStreamReader::StartElement) continue;
        const auto a = x.attributes();
        const auto text = [&a](const char *name) { return a.value(QLatin1String(name)).toString().trimmed(); };
        if (last && x.name() == QLatin1String("lastSequenceNumber")) *last = std::max(*last, text("value").toULongLong());
        if (x.name() != QLatin1String("receptionReport")) continue;
        OwnReport r;
        r.spotter = text("receiverCallsign").toUpper().left(20);
        r.hz = text("frequency").toLongLong();
        r.heardMs = text("flowStartSeconds").toLongLong() * 1000;
        if (r.spotter.isEmpty() || r.hz <= 0 || r.heardMs <= 0 || !SpotFilter::matches({call}, text("senderCallsign").toUpper())) continue;
        r.locator = text("receiverLocator").left(6);
        if (!geo::fromLocator(r.locator)) r.locator.clear();
        r.mode = text("mode").toUpper().left(10);
        bool ok = false;
        if (const int db = text("sNR").toInt(&ok); ok) r.snrDb = db;
        r.band = bandOf(r.hz);
        r.continent = SpotFilter::continentOf(r.spotter.section('-', 0, 0));
        r.comment = tr("PSK Reporter: %1").arg(r.mode);
        l += r;
    }
    return l;
}

void PskReporter::setSharing(bool on, const QString &locator)
{
    const QString place = geo::fromLocator(locator) ? locator.trimmed().toUpper() : QString();
    if (on == m_share && place == m_locator) return;
    if (place != m_locator) {
        // The locator is written once per packet, not saved with each spot.
        if (sharing() || m_locationSince) m_locationSince = QDateTime::currentMSecsSinceEpoch();
        m_waiting.clear();
        m_sent.clear();
    }
    m_share = on;
    m_locator = place;
    if (!sharing()) {
        m_sendTimer.stop();
        m_waiting.clear();
        m_socket.abort();
    } else if (!m_sendTimer.isActive()) {
        m_sendTimer.start(kEveryMs + QRandomGenerator::global()->bounded(20000));      // not all stations at once
        m_socket.connectToHost(m_host, m_port);         // keeps one port, as the server asks
    }
    emit statusChanged();
}

QString PskReporter::shareStatus() const
{
    if (!m_share) return {};
    if (m_call.isEmpty()) return tr("Needs your callsign");
    if (m_locator.isEmpty()) return tr("Needs your locator, on the Map");
    return m_sequence ? tr("%1 reports sent").arg(m_sequence) : tr("On, sends every 5 minutes");
}

void PskReporter::offer(const QList<SkimmerSpot> &spots, qint64 now)
{
    if (!sharing()) return;
    m_sent.removeIf([now](auto i) { return now - i.value() > 2 * kHour; });
    for (const SkimmerSpot &s : spots) {
        // FT8 and FT4 name the sender. Otherwise it is only sure who sends when it calls CQ.
        if (s.call.isEmpty() || !s.sure() || !(s.cq || s.slotted()) || s.call == m_call) continue;
        const int band = bandOf(s.hz);
        const qint64 start = s.slotMs ? s.slotMs : s.heardMs;
        if (band < 0 || start < m_locationSince || now - start > kFresh || start > now) continue;
        const QString key = s.call + ' ' + QString::number(band) + ' ' + s.modeName();
        if (start - m_sent.value(key, 0) < kHour) continue;
        m_waiting.insert(key, {s.call, s.modeName(), s.hz, start, s.snrDb});
    }
}

void PskReporter::sendNow(qint64 now)
{
    if (!sharing()) return;
    // The host may have slept or the clock may have changed while connected.
    m_waiting.removeIf([now](auto i) { return i->startMs > now || now - i->startMs > kFresh; });
    if (m_waiting.isEmpty()) return;
    if (m_socket.state() != QAbstractSocket::ConnectedState) {          // the network was away; next time
        if (m_socket.state() == QAbstractSocket::UnconnectedState) m_socket.connectToHost(m_host, m_port);
        return;
    }
    const QStringList keys = m_waiting.keys();
    for (qsizetype at = 0; at < keys.size(); at += kPerPacket) {
        QList<Heard> part;
        for (const QString &k : keys.mid(at, kPerPacket)) part += m_waiting[k];
        const bool formats = m_packets < 3 || now - m_formatsSent > kHour - kEveryMs;
        if (m_socket.write(packet(m_call, m_locator, software(), part, quint32(now / 1000), m_sequence, m_session, formats)) < 0) break;
        if (formats) m_formatsSent = now;
        ++m_packets;
        m_sequence += quint32(part.size());
        for (const QString &k : keys.mid(at, kPerPacket)) m_sent[k] = m_waiting.take(k).startMs;
    }
    emit statusChanged();
}

QByteArray PskReporter::packet(const QString &call, const QString &locator, const QString &software, const QList<Heard> &heard,
                               quint32 seconds, quint32 sequence, quint32 session, bool formats)
{
    constexpr quint16 kReceiver = 0x9992, kSenders = 0x9994, kAnyLength = 0xffff;
    QByteArray body;
    if (formats) {
        const auto field = [](QByteArray &b, quint16 id, quint16 size) {
            put(b, quint16(0x8000 | id));
            put(b, size);
            put(b, quint32(30351));             // PSK Reporter's own fields
        };
        QByteArray f;
        for (const quint16 v : {kReceiver, quint16(3), quint16(1)}) put(f, v);      // three fields, of one receiver
        for (const quint16 id : {2, 4, 8}) field(f, id, kAnyLength);                // callsign, locator, software
        set(body, 3, f);
        f.clear();
        for (const quint16 v : {kSenders, quint16(6)}) put(f, v);
        field(f, 1, kAnyLength);                // callsign
        field(f, 5, 4);                         // Hz
        field(f, 6, 1);                         // dB
        field(f, 10, kAnyLength);               // mode
        field(f, 11, 1);                        // how it was found
        put(f, quint16(150));                   // when it started
        put(f, quint16(4));
        set(body, 2, f);
    }
    QByteArray r;
    for (const QString &s : {call, locator, software}) put(r, s);
    set(body, kReceiver, r);
    r.clear();
    for (const Heard &h : heard) {
        put(r, h.call);
        put(r, quint32(h.hz));
        put(r, qint8(std::clamp(h.snrDb, -128, 127)));
        put(r, h.mode);
        put(r, quint8(1));                      // automatically
        put(r, quint32(h.startMs / 1000));
    }
    set(body, kSenders, r);
    QByteArray all;
    put(all, quint16(10));
    put(all, quint16(body.size() + 16));
    for (const quint32 v : {seconds, sequence, session}) put(all, v);
    return all + body;
}
