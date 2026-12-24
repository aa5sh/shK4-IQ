#pragma once
#include "net/ClusterClient.h"
#include <QHash>
#include <QNetworkAccessManager>

// Parks on the Air activators from pota.app, asked for once a minute.
class PotaClient : public QObject {
    Q_OBJECT
public:
    explicit PotaClient(QObject *parent = nullptr);
    void start();
    void stop();
    const QString &status() const { return m_status; }
    static QList<ClusterSpot> parse(const QByteArray &json);
    void take(const QList<ClusterSpot> &spots);     // passes on what is new
signals:
    void spotReceived(const ClusterSpot &spot);
    void statusChanged();
private:
    void poll();
    QNetworkAccessManager m_network;
    QTimer m_timer;
    QHash<QString, ClusterSpot> m_seen;             // by callsign, as last passed on
    bool m_running = false, m_asking = false;
    QString m_status;
};
