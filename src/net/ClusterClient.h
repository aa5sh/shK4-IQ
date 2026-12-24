#pragma once
#include <QObject>
#include <QTcpSocket>
#include <QTimer>

struct ClusterNode {
    bool on = false;
    QString name, address;      // host:port
    QString login;              // empty: the station's callsign
    bool operator==(const ClusterNode &) const = default;
};

// A spot from a cluster or from pota.app.
struct ClusterSpot {
    qint64 hz = 0;
    QString call, spotter, comment;
    bool skimmer = false;       // sent by a machine, such as the Reverse Beacon Network
    bool pota = false;
    qint64 heardMs = 0;         // wall clock
    QByteArray line;            // as a DX cluster writes it, without the line end
};

// One telnet connection to a DX cluster. Logs in, and reconnects while started.
class ClusterClient : public QObject {
    Q_OBJECT
public:
    ClusterClient(const ClusterNode &node, const QString &login, QObject *parent = nullptr);
    ~ClusterClient() override;
    void start();
    void stop();
    void send(const QByteArray &command);
    const QString &name() const { return m_name; }
    QString status() const;
    bool isReady() const { return m_loggedIn; }
    // The Reverse Beacon Network only sends; it takes no commands.
    bool takesCommands() const { return !m_host.contains("reversebeacon"); }
    static bool parse(const QByteArray &line, ClusterSpot &spot);
    static bool validAddress(const QString &address);
signals:
    void spotReceived(const ClusterSpot &spot);
    void lineReceived(const QByteArray &line);      // anything else after the login
    void statusChanged();
private:
    void open();
    void read();
    void handle(const QByteArray &line);
    bool answerPrompt(const QByteArray &text);
    void lost(const QString &why);
    QString m_name, m_host, m_login, m_status;
    quint16 m_port = 0;
    QTcpSocket m_socket;
    QTimer m_retry, m_silence;
    QByteArray m_input;
    bool m_running = false, m_loggedIn = false;
    int m_delay = 0, m_telnet = 0, m_spots = 0;
};
