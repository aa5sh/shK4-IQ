#include "net/PotaClient.h"
#include "cw/CallTracker.h"
#include <QDateTime>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkReply>
#include <QRegularExpression>
#include <QTimeZone>
#include <cmath>

PotaClient::PotaClient(QObject *parent) : QObject(parent)
{
    m_timer.setInterval(60000);
    connect(&m_timer, &QTimer::timeout, this, &PotaClient::poll);
}

void PotaClient::start()
{
    if (m_running) return;
    m_running = true;
    m_status = tr("Asking pota.app");
    m_timer.start();
    poll();
    emit statusChanged();
}

void PotaClient::stop()
{
    m_running = false;
    m_timer.stop();
    m_seen.clear();
    m_status.clear();
}

void PotaClient::poll()
{
    if (m_asking) return;
    m_asking = true;
    QNetworkRequest request(QUrl("https://api.pota.app/spot/activator"));
    request.setTransferTimeout(30000);
    QNetworkReply *reply = m_network.get(request);
    connect(reply, &QNetworkReply::finished, this, [this, reply] {
        reply->deleteLater();
        m_asking = false;
        if (!m_running) return;
        if (reply->error() != QNetworkReply::NoError) {
            m_status = tr("No answer: %1").arg(reply->errorString());
        } else {
            const auto spots = parse(reply->readAll());
            m_status = tr("Connected, %1 activators").arg(spots.size());
            take(spots);
        }
        emit statusChanged();
    });
}

void PotaClient::take(const QList<ClusterSpot> &spots)
{
    QHash<QString, ClusterSpot> now;
    for (const ClusterSpot &s : spots) {
        const auto old = m_seen.constFind(s.call);
        // Again only when they move or change parks, or after 10 minutes; the site repeats itself every minute.
        const bool same = old != m_seen.constEnd() && std::abs(old->hz - s.hz) < 300 && old->comment == s.comment
                          && s.heardMs - old->heardMs < 10 * 60000;
        now.insert(s.call, same ? *old : s);
        if (!same) emit spotReceived(s);
    }
    m_seen = now;
}

QList<ClusterSpot> PotaClient::parse(const QByteArray &json)
{
    static const QRegularExpression call("^[A-Z0-9/]{3,15}$"), notCall("[^A-Z0-9/].*$"), reference("^[A-Z0-9]{1,4}-\\d{4,5}$");
    QList<ClusterSpot> spots;
    for (const QJsonValue &v : QJsonDocument::fromJson(json).array()) {
        const QJsonObject o = v.toObject();
        ClusterSpot s;
        s.call = o["activator"].toString().trimmed().toUpper();
        s.hz = qRound64(o["frequency"].toString().toDouble() * 1000);
        const QString park = o["reference"].toString().trimmed().toUpper();
        if (s.hz <= 0 || !call.match(s.call).hasMatch() || !reference.match(park).hasMatch()
            || o["comments"].toString().contains("QRT", Qt::CaseInsensitive)) continue;
        s.pota = true;
        s.skimmer = o["spotter"].toString().endsWith('#');
        s.spotter = o["spotter"].toString().trimmed().toUpper().remove(notCall);
        if (!CallTracker::looksLikeCall(s.spotter)) s.spotter = s.call;
        auto t = QDateTime::fromString(o["spotTime"].toString().left(19), Qt::ISODate);
        t.setTimeZone(QTimeZone::utc());
        if (!t.isValid()) t = QDateTime::currentDateTimeUtc();
        s.heardMs = t.toMSecsSinceEpoch();
        s.comment = QString("POTA %1 %2").arg(park, o["mode"].toString().left(8).toUpper()).trimmed();
        s.line = QString("DX de %1 %2  %3 %4 %5Z").arg(s.spotter + ":", -10).arg(double(s.hz) / 1000, 8, 'f', 1)
                     .arg(s.call, -13).arg(s.comment, -30).arg(t.toString("HHmm")).toLatin1();
        spots.push_back(s);
    }
    return spots;
}
