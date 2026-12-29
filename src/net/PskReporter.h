#pragma once
#include "cw/SkimmerSpot.h"
#include "net/OwnReports.h"
#include <QNetworkAccessManager>
#include <QTimer>
#include <QUdpSocket>
#include <QUrl>

// pskreporter.info: asks who heard the station's own call, and, if told to, reports what the skimmer hears.
// Its rules: ask no more than every 5 minutes, send no more than every 5 minutes, and each station once an hour.
class PskReporter : public QObject {
    Q_OBJECT
public:
    static constexpr int kEveryMs = 5 * 60000;
    explicit PskReporter(QObject *parent = nullptr);
    void setCall(const QString &login);
    void setAsking(bool on);
    // Publishes the callsign and the locator. Needs both; without them nothing is sent.
    void setSharing(bool on, const QString &locator);
    bool sharing() const { return m_share && !m_locator.isEmpty() && !m_call.isEmpty(); }
    void offer(const QList<SkimmerSpot> &spots, qint64 now);
    QString askStatus() const { return m_askStatus; }
    QString shareStatus() const;

    static QList<OwnReport> parse(const QByteArray &xml, const QString &call, quint64 *last = nullptr);
    struct Heard { QString call, mode; qint64 hz = 0, startMs = 0; int snrDb = 0; };
    // One datagram (IPFIX). `formats` is needed in the first few and once an hour.
    static QByteArray packet(const QString &call, const QString &locator, const QString &software, const QList<Heard> &heard,
                             quint32 seconds, quint32 sequence, quint32 session, bool formats);
    void setServers(const QUrl &ask, const QString &host, quint16 port);       // for the tests
    void sendNow(qint64 now);
signals:
    void reported(const OwnReport &r);
    void statusChanged();
private:
    void ask();
    QNetworkAccessManager m_network;
    QUdpSocket m_socket;
    QTimer m_askTimer, m_sendTimer;
    QUrl m_url{"https://retrieve.pskreporter.info/query"};
    QString m_host = "report.pskreporter.info";
    quint16 m_port = 4739;
    QString m_call, m_locator, m_askStatus;
    bool m_ask = false, m_share = false, m_asking = false;
    qint64 m_asked = 0, m_formatsSent = 0;      // wall clock
    qint64 m_locationSince = 0;    // ignore old spots still visible in the skimmer after moving
    quint64 m_last = 0;                         // of the reports received
    quint32 m_session, m_sequence = 0;
    int m_packets = 0;
    QHash<QString, Heard> m_waiting;
    QHash<QString, qint64> m_sent;              // by call, band and mode: when it was heard last time
};
