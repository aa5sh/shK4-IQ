#pragma once
#include "net/CatClient.h"
#include "net/IqProtocol.h"
#include <QDateTime>
#include <QElapsedTimer>
#include <QFile>
#include <QObject>
#include <QTimer>
#include <optional>
#include <vector>
#include <utility>

// A recording holds the K4's frames byte for byte, with the radio's state in between, so that
// playing it back is the same to the rest of the app as being connected.
//
//   "SHK4IQ\n1", then records. A frame is stored as it came, 44-byte header first ("K4IQ...").
//   Others are a 4-letter tag, a little-endian 32-bit length, and that many bytes:
//     K4IN  JSON: when it was made      K4ST  JSON: the radio's state, once a second and on change
//     K4IX  index of (seconds, file offset of a K4ST), written at the end
//   Last come the offset of K4IX, 64 bits, and "SHK4END\n". A recording cut short lacks both, and
//   is scanned instead.

// Seconds into the recording, by counting samples. Pauses, as in transmitting, count for a second at most.
class StreamClock {
public:
    double now() const { return m_now; }
    void reset(double at);
    void add(const IqProtocol::Header &h);
private:
    struct Channel { double at = 0; quint64 stampNs = 0; double length = 0; bool seen = false; };
    Channel m_channel[2];
    double m_now = 0;
};

class IqRecorder : public QObject {
    Q_OBJECT
public:
    using QObject::QObject;
    ~IqRecorder() override { stop(); }
    static constexpr qint64 kKeepFree = 2'000'000'000;     // bytes left on the disk
public slots:
    void start(const QString &path, const RadioState &state);
    void stop();
    void setState(const RadioState &state);
    void process(const IqFramePtr &frame);
signals:
    void progress(double seconds, qint64 bytes);
    void stopped(const QString &path, const QString &problem);     // problem is empty if all went well
private:
    void finish(const QString &problem);
    void put(const char *tag, const QByteArray &data);
    QFile m_file;
    StreamClock m_clock;
    RadioState m_state;
    std::vector<std::pair<double, qint64>> m_index;
    double m_reported = 0;
};

// Reads a recording as fast as it is asked to.
class IqRecordingReader {
public:
    struct Item {
        IqFramePtr frame;                   // one of these two, or neither at the end
        std::optional<RadioState> state;
        explicit operator bool() const { return frame || state; }
    };
    bool open(const QString &path, QString *problem);
    void close() { m_file.close(); }
    Item next();
    void seek(double seconds);              // to the second before
    double now() const { return m_clock.now(); }
    double duration() const { return m_duration; }
    QDateTime made() const { return m_made; }
private:
    bool readIndex();
    void scan();
    // The next record's tag and body; false at the end or where the file is damaged.
    bool record(QByteArray &tag, QByteArray &data, bool skipBody = false);
    QFile m_file;
    StreamClock m_clock;
    QDateTime m_made;
    qint64 m_first = 0, m_end = 0;          // of the frames and states
    double m_duration = 0;
    std::vector<std::pair<double, qint64>> m_index;
    std::optional<quint64> m_lastSeq[2], m_firstNs;
};

// Plays a recording at its own speed. Lives on the I/Q worker thread.
class IqPlayer : public QObject {
    Q_OBJECT
public:
    explicit IqPlayer(QObject *parent = nullptr);
public slots:
    void open(const QString &path);         // and starts
    void play();
    void pause();
    void seek(double seconds);
    void close();
signals:
    void opened(double duration, const QDateTime &made);
    void failed(const QString &message);
    void frameReceived(const IqFramePtr &frame);
    void stateChanged(const RadioState &state);
    void positionChanged(double seconds);
    void playingChanged(bool playing);
private:
    void tick();
    IqRecordingReader m_reader;
    QTimer m_timer;
    QElapsedTimer m_clock;
    double m_base = 0, m_reported = 0;
    bool m_open = false, m_ended = false;
};
