#pragma once
#include "net/IqProtocol.h"
#include <QObject>
#include <QElapsedTimer>
#include <QTimer>
#include <memory>

class QSslSocket;
class ScramClient;

// Receives the K4-IQ stream. Lives on a worker thread: the radio drops clients
// that stop reading for a second, so the GUI must never be able to stall it.
class IqClient : public QObject {
    Q_OBJECT
public:
    enum class State { Stopped, Connecting, Authenticating, Streaming, Retrying };
    Q_ENUM(State)
    enum class Failure { BadPassword, CertificateChanged, Protocol };
    Q_ENUM(Failure)

    explicit IqClient(QObject *parent = nullptr);
    ~IqClient() override;

public slots:
    // knownCert: SHA-256 seen at an earlier login, or empty for a first connection.
    void start(const QString &host, quint16 port, const QString &password, const QByteArray &knownCert);
    void stop();

signals:
    void stateChanged(IqClient::State state, const QString &message);
    void authenticated(const QByteArray &certSha256);
    void failed(IqClient::Failure why, const QString &message);   // no automatic retry
    void frameReceived(const IqFramePtr &frame);
    void statsUpdated(double mbps, quint64 dropped, quint64 clipped);

private:
    enum class Phase { Tls, Challenge, Verdict, Magic, Frames };
    void open();
    void close();
    void retry(const QString &why);
    void fail(Failure why, const QString &message);
    void setState(State s, const QString &message);
    void onEncrypted();
    void onReadyRead();
    void onClosed();
    bool readLine(QByteArray &line);
    bool readFrame();

    QSslSocket *m_socket = nullptr;
    std::unique_ptr<ScramClient> m_scram;
    QTimer m_retry, m_loginTimeout, m_stats;
    QString m_host;
    quint16 m_port = 0;
    QByteArray m_password, m_knownCert, m_cert;
    Phase m_phase = Phase::Tls;
    int m_attempt = 0;
    std::optional<IqProtocol::Header> m_header;
    QByteArray m_rawHeader;
    std::optional<quint64> m_lastSeq[2];
    StreamTime m_time;
    QElapsedTimer m_interval;
    quint64 m_bytes = 0, m_dropped = 0, m_clipped = 0;
};
