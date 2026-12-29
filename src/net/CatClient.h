#pragma once
#include <QElapsedTimer>
#include <QObject>
#include <QMap>
#include <QTcpSocket>
#include <QTimer>
#include <QStringList>
#include <array>
#include <optional>
#include <utility>

struct VfoState {
    qint64 hz = 0;
    int mode = 0;                       // K4 MD value
    int bandwidthHz = 0;
    int pitchHz = 0;                    // K4 IS value: audio center of the filter
    std::optional<int> dbm;             // SMH
    bool rit = false;
    int ritHz = 0;                      // XIT uses the transmitting VFO's as well
    int stepHz = 0;                     // of the tuning knob; 0 until reported
    qint64 rxHz() const { return hz + (rit ? ritHz : 0); }
    bool operator==(const VfoState &) const = default;
};
// Ahead of a receiver, and its AGC. -1 until reported.
struct FrontEnd {
    int preamp = -1;                    // 0 off, 1 10 dB, 2 18 dB or from 12 m up 20 dB, 3 both
    int attenuator = -1;                // dB
    int agc = -1;                       // 0 off, 1 slow, 2 fast
    int antenna = -1;                   // K4 AR value: 2 = as transmit, 5 to 7 = ANT1 to 3, 4 = RX1, 1 = RX2
    int preampKept = 1, attenuatorKept = 0;     // what turning it on again brings back
    bool operator==(const FrontEnd &) const = default;
};
struct RadioState {
    VfoState vfo[2];                    // A/MAIN, B/SUB
    FrontEnd frontEnd[2];
    int txAntenna = 0;                  // 1 to 3; 0 until reported
    std::optional<bool> atu;            // without it there is one transmit antenna
    std::array<QString, 5> antennaNames;        // ANT1 to 3, RX1, RX2; empty until reported
    int power = 0;                      // in tenths of a watt in range L, watts in H, tenths of a milliwatt in X
    char powerRange = 0;                // 0 until reported
    int preampDb(int vfoIndex, int n) const { return n == 1 ? 10 : n == 2 ? (vfo[vfoIndex].hz >= 24000000 ? 20 : 18) : n == 3 ? 30 : 0; }
    // The name given to it in the K4, or "ANT1". `both`: "BEAM (ANT1)".
    QString antennaName(int n, bool both = false) const;        // as in antennaNames, from 1
    QString rxAntennaName(int ar, bool both = false) const;     // by the AR value
    double watts() const { return powerRange == 'H' ? power : power / 10.; }
    int cwPitchHz = 0;
    bool subOn = false;
    int panadapters = -1;               // #DPM: 0 = A only, 1 = B only, 2 = both, -1 = not reported
    bool subShown() const { return subOn && (panadapters == 2 || panadapters < 0); }
    bool transmitting = false;
    bool split = false, xit = false;
    bool txTest = false;                // it goes through the motions without power
    int keyerWpm = 0;
    int txVfo() const { return split ? 1 : 0; }
    qint64 txHz() const { const VfoState &v = vfo[txVfo()]; return v.hz ? v.hz + (xit ? v.ritHz : 0) : 0; }
    bool operator==(const RadioState &) const = default;

    static QString modeName(int mode);
    // "S7" or "S9+20". S9 is -73 dBm and an S unit is 6 dB.
    static QString sUnits(double dbm);
    // Filter edges relative to rxHz(), or nullopt until the radio reports them.
    std::optional<std::pair<int, int>> passband(int vfoIndex) const;
    // The width and center pitch that put the filter's edges there, in steps the
    // K4 has. In AM and FM the edge further out counts and there is no pitch.
    std::pair<int, int> filterFor(int vfoIndex, int lowHz, int highHz) const;
    // Applies one response, without its ';'. Returns false if it is not one we use.
    bool apply(const QByteArray &response);
};
Q_DECLARE_METATYPE(RadioState)

// Each TCP connection gets its own K41 response format and AI5 change notifications.
class CatClient : public QObject {
    Q_OBJECT
public:
    static constexpr quint16 kDefaultPort = 9200;
    explicit CatClient(QObject *parent = nullptr);
    ~CatClient() override;
    void start(const QString &host, quint16 port);
    void settle();              // waits until the radio has every command, before closing
    void stop();
    // Diagnostics only. A K4 identification reply cannot be confused with a pushed VFO or TX update.
    void requestTiming();
    struct Timing {
        double pingMs = -1, jitterMs = -1;   // unavailable until one and two replies, respectively
        void observe(double ms);
    };
    Timing timing() const { return m_timing; }
    quint64 timingReplies() const { return m_timingReplies; }    // to tell a new measurement from the last one
    bool isWanted() const { return m_running; }                  // started, whether or not the radio answers
    bool isOnline() const { return m_online; }
    // What the radio reports, with changes just asked for already in place.
    const RadioState &state() const { return m_state; }
    // The filter replies as received, for diagnosing firmware differences.
    QString rawFilterReplies() const { return QString::fromLatin1(m_raw[0] + "; " + m_raw[1]); }
    // Sets VFO A (0) or B (1). Refused when offline or transmitting.
    bool tune(int vfoIndex, qint64 hz);
    // The middle of the K4's panadapter, and so of what K4-IQ streams. Refused like tune().
    bool setCenter(int vfoIndex, qint64 hz);
    // The sub receiver together with its panadapter, which K4-IQ needs to stream
    // it. Off leaves only A's panadapter. Refused like tune().
    bool showSub(bool on);
    // All refused like tune(), and seen in state() once the radio has done them.
    bool setSplit(bool on);
    bool setRit(int vfoIndex, bool on);
    bool setXit(bool on);
    bool swapVfos();                    // with mode, filter and the rest
    bool copyAToB();                    // likewise
    // Of RIT and XIT, up to 9999 Hz either way. Shown at once.
    bool setOffset(int vfoIndex, int hz);
    // Refused like tune(). The K4 keeps a filter for each mode, and answers with
    // what it really did, which then replaces what was asked for.
    bool setMode(int vfoIndex, int mode);
    // These transmit. Refused offline, while it transmits already, and in a mode that does
    // not fit: CW text needs CW on the transmitting VFO, a voice message a voice mode.
    static constexpr int kMaxCwText = 60;       // one command: with the link gone, it ends by itself
    bool sendCw(const QString &text);
    bool typeCw(QChar c);
    bool typingCw() const { return m_typed && !m_stopped; }
    bool playVoice(int message);                // 1 to 8, as recorded in the K4
    // Ends either, and any other transmission. Never refused while there is a connection.
    bool stopSending();
    // A message of ours is on its way. It lasts through the gaps between words.
    bool sending() const { return m_sending; }
    // What the K4 can send of a text. Some characters are commands to it, among them the end of test mode.
    static QString cwText(const QString &text);
    void setBeaconStepping(bool on) { m_stepping = on; }
    bool beaconProtected() const;
    bool messagesBlocked() const { return beaconProtected() || awaitingConfirmation(); }
    QStringList pendingSettings() const;
    bool awaitingConfirmation() const { return !pendingSettings().isEmpty(); }
    void recheckSettings();
    bool testPending() const { return m_pending.contains("TS"); }
    bool setTxTest(bool on);
    // The K4's own settings. Refused like tune(), and seen in state() once the radio has done them.
    bool setPreamp(int vfoIndex, int n);
    bool setAttenuator(int vfoIndex, int db);
    bool setAgc(int vfoIndex, int n);
    bool setRxAntenna(int vfoIndex, int n);
    bool setTxAntenna(int n);
    bool setPower(double watts);        // 0.1 to 110
    static constexpr int kDefaultPitch = -1;
    bool setFilter(int vfoIndex, int widthHz, int pitchHz);     // 0 leaves that one alone

signals:
    void onlineChanged(bool online, const QString &message);
    void stateChanged(const RadioState &state);
    void confirmationChanged();
    void sendingChanged(bool sending, const QString &problem);      // why nothing was sent, or empty

private:
    void open();
    void onReadyRead();
    void discardChanges();
    void flush();
    bool send(const QByteArray &commands);
    bool change(const QByteArray &key, const QByteArray &value);
    void expect(const QByteArray &key, std::optional<qint64> value);
    struct Confirmation {
        std::optional<qint64> expected;   // empty for an explicit query
        bool needsReadback = false;
    };
    QMap<QByteArray, Confirmation> m_pending;
    QTimer m_readback;
    bool transmit(const QByteArray &command, bool keyboard = false);
    void followSending();
    void endSending(const QString &problem = {});
    void silence();                     // before letting go of the connection
    void overlay();
    void setOnline(bool online, const QString &message);

    QTcpSocket m_socket;
    QTimer m_startup, m_retry, m_expire, m_message;
    QElapsedTimer m_probe;
    quint64 m_timingReplies = 0;
    QByteArray m_buffer, m_raw[2];
    QString m_host;
    quint16 m_port = 0;
    RadioState m_reported, m_state;
    struct Wish {                       // sent, or about to be, and not yet confirmed
        int mode = 0, width = 0, pitch = 0;
        std::optional<int> offset;
        bool sendOffset = false, sendMode = false, sendWidth = false, sendPitch = false;
        QElapsedTimer age;
    } m_wish[2];
    int m_typed = 0;      // characters issued since the last keyboard transmission started
    bool m_stepping = false, m_sending = false, m_keyed = false, m_stopped = false;
    QTimer m_flush;                     // gathers what a drag or a wheel asks for
    Timing m_timing;
    bool m_ai5 = false, m_haveTx = false;
    bool m_haveOffset[2] = {};
    bool m_online = false, m_running = false;
};
