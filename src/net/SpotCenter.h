#pragma once
#include "log/LogBook.h"
#include "net/ClusterClient.h"
#include "net/OwnReports.h"
#include "net/PotaClient.h"
#include "net/PskReporter.h"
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
    QString ask = "sh/dx/100";  // for the spots from before, on connecting to a cluster
    int keepMinutes = 30;
    bool pota = false;
    bool pskReporter = false;   // ask it who hears the station
    bool shareHeard = false;    // publish what the skimmer hears there, with the callsign and locator
    bool onSpectrum = false;
    SpotFilter filter;          // for the logger, the spectrum and the alerts
    QStringList wanted;         // calls, prefixes and parks to be told about, wildcards as in the filter
    QString logFile;            // empty: nothing is marked as needed
    bool confirmedOnly = false; // only contacts confirmed by card or LoTW count
    bool newCountries = true, newBands = true, newModes = true;     // which to mark
    bool neededOnly = false;    // on the spectrum, with what is wanted
    enum Tell { Nothing, Countries, Everything };
    int tell = Countries;       // alerts for needed spots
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
    void offer(const QList<SkimmerSpot> &spots);
    void receive(const ClusterSpot &spot);
    void receiveLine(const ClusterClient *from, const QByteArray &line);
    QString serverStatus() const;
    QString nodeStatus(const QString &name) const;
    QString potaStatus() const { return m_pota.status(); }
    PskReporter &pskReporter() { return m_psk; }
    void setLocator(const QString &locator);
    // Heard in the last keepMinutes, newest first, one for each call and frequency.
    QList<ClusterSpot> recent() const;
    static QList<ClusterNode> suggestedNodes();
    bool isWanted(const ClusterSpot &s) const;
    // What it would add to the log, of what the settings ask for.
    Need need(const QString &call, qint64 hz, SpotMode mode) const;
    // Who heard this station in the last hour. The filter does not apply.
    QList<OwnReport> ownReports() const;
    const QString &ownCall() const { return m_own.call(); }
    void clearReports();
    LogBook &log() { return m_log; }
    bool alertsOn() const { return !m_settings.wanted.isEmpty() || (!m_settings.logFile.isEmpty() && m_settings.tell); }
    int passed() const { return m_passed; }     // since the start
    int heldBack() const { return m_heldBack; }
signals:
    void statusChanged();
    void reportsChanged();
    // At most every half hour for one station and band.
    void wantedHeard(const WantedSpot &spot);
private:
    void joined(QTcpSocket *logger);
    void command(const QByteArray &text);
    void alert(const WantedSpot &spot);
    bool worthTelling(const Need &n) const;
    qint64 keepMs(const ClusterSpot &s) const;
    ClusterClient *commandCluster() const;
    SpotSettings m_settings;
    SpotServer m_server;
    std::vector<std::unique_ptr<ClusterClient>> m_clients;
    PotaClient m_pota;
    PskReporter m_psk;
    QString m_locator;
    LogBook m_log;
    OwnReports m_own;
    QHash<QByteArray, qint64> m_seen;           // when each was passed on, to drop repeats
    QHash<QString, ClusterSpot> m_recent;
    QHash<QString, qint64> m_alerted;
    int m_passed = 0, m_heldBack = 0;
    qint64 m_cleaned = 0, m_replyUntil = 0;
};
