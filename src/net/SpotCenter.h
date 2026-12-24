#pragma once
#include "net/ClusterClient.h"
#include "net/PotaClient.h"
#include "net/SpotServer.h"
#include <QHash>
#include <memory>
#include <vector>

struct SpotSettings {
    bool serve = false;         // to logging programs
    int port = SpotServer::kDefaultPort;
    bool listedOnly = true;     // of the skimmer's own calls, only those in Super Check Partial
    QString login;              // the station's callsign, for clusters
    QList<ClusterNode> nodes;
    bool pota = false;
    bool onSpectrum = false;
};

// Brings the skimmer, any number of DX clusters and pota.app together, and
// passes them on to the logger as if they were one cluster.
class SpotCenter : public QObject {
    Q_OBJECT
public:
    explicit SpotCenter(QObject *parent = nullptr);
    ~SpotCenter() override;
    const SpotSettings &settings() const { return m_settings; }
    void apply(const SpotSettings &s);
    void offer(const QList<CwSpot> &spots);
    void receive(const ClusterSpot &spot);
    void receiveLine(const ClusterClient *from, const QByteArray &line);
    QString serverStatus() const;
    QString nodeStatus(const QString &name) const;
    QString potaStatus() const { return m_pota.status(); }
    // Heard in the last 15 minutes, newest first, one for each call and frequency.
    QList<ClusterSpot> recent() const;
    static QList<ClusterNode> suggestedNodes();
signals:
    void statusChanged();
private:
    void joined(QTcpSocket *logger);
    void command(const QByteArray &text);
    ClusterClient *commandCluster() const;
    SpotSettings m_settings;
    SpotServer m_server;
    std::vector<std::unique_ptr<ClusterClient>> m_clients;
    PotaClient m_pota;
    QHash<QByteArray, qint64> m_seen;           // when each was passed on, to drop repeats
    QHash<QString, ClusterSpot> m_recent;
    qint64 m_cleaned = 0, m_replyUntil = 0;
};
