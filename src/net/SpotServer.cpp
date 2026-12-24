#include "net/SpotServer.h"
#include <QDateTime>
#include <QTcpSocket>
#include <QTimeZone>

SpotServer::SpotServer(QObject *parent) : QObject(parent)
{
    connect(&m_server, &QTcpServer::newConnection, this, &SpotServer::accept);
}

bool SpotServer::start(quint16 port)
{
    stop();
    return m_server.listen(QHostAddress::LocalHost, port);      // this computer only
}

void SpotServer::stop()
{
    m_server.close();
    const auto sockets = m_clients.keys();
    m_clients.clear();
    for (QTcpSocket *s : sockets) {
        s->disconnect(this);
        s->disconnectFromHost();
        s->deleteLater();
    }
    if (!sockets.isEmpty()) emit usersChanged();
}

QStringList SpotServer::users() const
{
    QStringList l;
    for (const Client &c : m_clients) if (!c.user.isEmpty()) l += c.user;
    return l;
}

void SpotServer::accept()
{
    while (QTcpSocket *s = m_server.nextPendingConnection()) {
        m_clients.insert(s, {});
        connect(s, &QTcpSocket::readyRead, this, [this, s] { read(s); });
        connect(s, &QTcpSocket::disconnected, this, [this, s] {
            m_clients.remove(s);
            s->deleteLater();
            emit usersChanged();
        });
        s->write("login: ");
    }
}

void SpotServer::read(QTcpSocket *s)
{
    Client &c = m_clients[s];
    c.input += s->readAll();
    for (qsizetype end; (end = c.input.indexOf('\n')) >= 0;) {
        const QByteArray raw = c.input.first(end).trimmed();
        const QString text = QString::fromLatin1(raw).toUpper();
        c.input.remove(0, end + 1);
        if (text == "BYE" || text == "QUIT" || text == "EXIT") {
            s->disconnectFromHost();                            // may remove c
            return;
        }
        if (text.isEmpty()) continue;
        if (!c.user.isEmpty()) {
            emit commandReceived(raw);
            continue;
        }
        const QString call = text.section('-', 0, 0);           // AA5SH-2
        if (!CallTracker::looksLikeCall(call)) {
            s->write("Please enter your call.\r\nlogin: ");
            continue;
        }
        c.user = call;
        s->write("Hello " + call.toLatin1() + ", here are the spots from your receiver and your clusters.\r\n");
        send(s, c);
        emit joined(s);
        emit usersChanged();
    }
    if (c.input.size() > 1000) s->abort();
}

void SpotServer::relay(const QByteArray &line, QTcpSocket *only)
{
    for (auto i = m_clients.cbegin(); i != m_clients.cend(); ++i) {
        // A logger that stopped reading must not fill the memory.
        if (i->user.isEmpty() || (only && i.key() != only) || i.key()->bytesToWrite() > 1000000) continue;
        i.key()->write(line + "\r\n");
    }
}

void SpotServer::offer(const QList<SkimmerSpot> &spots)
{
    m_spots = spots;
    for (auto i = m_clients.begin(); i != m_clients.end(); ++i)
        if (!i->user.isEmpty()) send(i.key(), *i);
}

void SpotServer::send(QTcpSocket *s, Client &c)
{
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    c.sent.removeIf([now](auto i) { return now - i->ms >= kRepeatMs; });
    for (const SkimmerSpot &p : m_spots) {
        if (!p.active || p.call.isEmpty()) continue;
        const auto [from, to] = c.sent.equal_range(p.call);
        if (std::any_of(from, to, [&p](const Sent &q) { return std::abs(q.hz - p.hz) < (p.slotted() ? 3500 : 300); })) continue;
        c.sent.insert(p.call, {p.hz, now});
        s->write(line(c.user, p));
    }
}

QByteArray SpotServer::line(const QString &spotter, const SkimmerSpot &s)
{
    // The layout DX clusters and the Reverse Beacon Network use.
    QString comment = QString("%1 %2 dB").arg(s.modeName()).arg(s.snrDb, 2);
    if (s.wpm) comment += QString(" %1 WPM").arg(s.wpm, 2);
    if (s.cq) comment += " CQ";
    return QString("DX de %1 %2  %3 %4 %5Z\r\n")
        .arg(spotter + "-#:", -10).arg(double(s.hz) / 1000, 8, 'f', 1).arg(s.call, -13).arg(comment, -30)
        .arg(QDateTime::currentDateTimeUtc().toString("HHmm")).toLatin1();
}
