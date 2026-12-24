#pragma once
#include "cw/CwSkimmer.h"
#include <QHash>
#include <QTcpServer>

class QTcpSocket;

// A small DX cluster that offers the skimmer's spots to logging programs on this
// computer. The spotter is whatever callsign the program logs in with.
class SpotServer : public QObject {
    Q_OBJECT
public:
    static constexpr int kDefaultPort = 7300;
    static constexpr qint64 kRepeatMs = 10 * 60 * 1000;     // a station still there is spotted again
    explicit SpotServer(QObject *parent = nullptr);
    ~SpotServer() override { blockSignals(true); stop(); }
    bool start(quint16 port);                               // 0 picks one
    void stop();
    bool isRunning() const { return m_server.isListening(); }
    quint16 port() const { return m_server.serverPort(); }
    QString error() const { return m_server.errorString(); }
    QStringList users() const;
    // The stations heard now. Each program gets the ones that are new to it.
    void offer(const QList<SkimmerSpot> &spots);
    // A cluster line for every logger, or for one.
    void relay(const QByteArray &line, QTcpSocket *only = nullptr);
    static QByteArray line(const QString &spotter, const SkimmerSpot &s);
signals:
    void usersChanged();
    void joined(QTcpSocket *logger);
    void commandReceived(const QByteArray &text);
private:
    struct Sent { qint64 hz, ms; };
    struct Client {
        QString user;                                       // empty until logged in
        QByteArray input;
        QMultiHash<QString, Sent> sent;
    };
    void accept();
    void read(QTcpSocket *s);
    void send(QTcpSocket *s, Client &c);
    QTcpServer m_server;
    QHash<QTcpSocket *, Client> m_clients;
    QList<SkimmerSpot> m_spots;
};
