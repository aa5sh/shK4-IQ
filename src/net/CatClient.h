#pragma once
#include <QElapsedTimer>
#include <QObject>
#include <QTcpSocket>
#include <QTimer>
#include <optional>

struct VfoState {
    qint64 hz = 0;
    int mode = 0;                       // K4 MD value
    int bandwidthHz = 0;
    int pitchHz = 0;                    // K4 IS value: audio center of the filter
    std::optional<int> dbm;             // SMH
    bool rit = false;
    int ritHz = 0;
    int stepHz = 0;                     // of the tuning knob; 0 until reported
    qint64 rxHz() const { return hz + (rit ? ritHz : 0); }
    bool operator==(const VfoState &) const = default;
};
struct RadioState {
    VfoState vfo[2];                    // A/MAIN, B/SUB
    int cwPitchHz = 0;
    bool subOn = false;
    int panadapters = -1;               // #DPM: 0 = A only, 1 = B only, 2 = both, -1 = not reported
    bool subShown() const { return subOn && (panadapters == 2 || panadapters < 0); }
    bool transmitting = false;
    bool operator==(const RadioState &) const = default;

    static QString modeName(int mode);
    // "S7" or "S9+20". S9 is -73 dBm and an S unit is 6 dB.
    static QString sUnits(double dbm);
    // Filter edges relative to rxHz(), or nullopt until the radio reports them.
    std::optional<std::pair<int, int>> passband(int vfoIndex) const;
    // Applies one response, without its ';'. Returns false if it is not one we use.
    bool apply(const QByteArray &response);
};
Q_DECLARE_METATYPE(RadioState)

// ASCII CAT over the K4's TCP port 9200. Polls, and leaves AI and K3/K4 meta
// modes as they are.
class CatClient : public QObject {
    Q_OBJECT
public:
    static constexpr quint16 kDefaultPort = 9200;
    explicit CatClient(QObject *parent = nullptr);
    ~CatClient() override;
    void start(const QString &host, quint16 port);
    void stop();
    bool isOnline() const { return m_online; }
    const RadioState &state() const { return m_state; }
    // The filter replies as received, for diagnosing firmware differences.
    QString rawFilterReplies() const { return QString::fromLatin1(m_raw[0] + "; " + m_raw[1]); }
    // Sets VFO A (0) or B (1). Refused when offline or transmitting.
    bool tune(int vfoIndex, qint64 hz);
    // The sub receiver together with its panadapter, which K4-IQ needs to stream
    // it. Off leaves only A's panadapter. Refused like tune().
    bool showSub(bool on);

signals:
    void onlineChanged(bool online, const QString &message);
    void stateChanged(const RadioState &state);

private:
    void open();
    void poll();
    void onReadyRead();
    void setOnline(bool online, const QString &message);

    QTcpSocket m_socket;
    QTimer m_poll, m_retry;
    QElapsedTimer m_sinceReply, m_sincePoll;
    QByteArray m_buffer, m_raw[2];
    QString m_host;
    quint16 m_port = 0;
    RadioState m_state;
    int m_tick = 0;
    bool m_online = false, m_awaiting = false, m_running = false;
};
