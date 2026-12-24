#pragma once
#include "net/ClusterClient.h"
#include "net/PotaClient.h"
#include "net/SpotFilter.h"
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
    SpotFilter filter;          // for the logger, the spectrum and the alerts
    QStringList wanted;         // calls, prefixes and parks to be told about, wildcards as in the filter
    bool alertSound = true;
    bool notify = true;         // through the system, while the app is in the background
};

struct WantedSpot {
    QString call, detail;       // who heard it, and what was said
    qint64 hz = 0;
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
    bool isWanted(const ClusterSpot &s) const;
    int passed() const { return m_passed; }     // since the start
    int heldBack() const { return m_heldBack; }
signals:
    void statusChanged();
    // At most every half hour for one station and band.
    void wantedHeard(const WantedSpot &spot);
private:
    void joined(QTcpSocket *logger);
    void command(const QByteArray &text);
    void alert(const WantedSpot &spot);
    ClusterClient *commandCluster() const;
    SpotSettings m_settings;
    SpotServer m_server;
    std::vector<std::unique_ptr<ClusterClient>> m_clients;
    PotaClient m_pota;
    QHash<QByteArray, qint64> m_seen;           // when each was passed on, to drop repeats
    QHash<QString, ClusterSpot> m_recent;
    QHash<QString, qint64> m_alerted;
    int m_passed = 0, m_heldBack = 0;
    qint64 m_cleaned = 0, m_replyUntil = 0;
};
