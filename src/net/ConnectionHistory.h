#pragma once
#include <QByteArray>
#include <QString>
#include <deque>
#include <vector>

// Two hours of connection quality, a sample a second. It holds measurements and nothing that
// says whose they are, so that it can be sent to somebody: no addresses, names or messages.
class ConnectionHistory {
public:
    static constexpr qint64 kKeepMs = 2 * 3600 * 1000;
    struct Sample {
        qint64 utcMs = 0;
        bool streaming = false, cat = false;
        float mbps = -1;                        // below zero, here and below: not measured
        float pingMs = -1, jitterMs = -1;
        int reserveMs = -1;                     // of audio
        quint32 frames = 0, lost = 0;           // processed, and missing from the stream
        quint64 frameNs = 0, longestNs = 0;     // processing: of all of them, and of the slowest
        quint32 underruns = 0, pauses = 0;      // pauses: the sound ran dry because no I/Q was due
    };
    enum class Kind { Connected, Reconnected, Lost, Failed, Disconnected, CatConnected, CatLost };
    struct Event { qint64 utcMs; Kind kind; };
    static QString name(Kind kind);
    static bool isTrouble(Kind kind) { return kind == Kind::Lost || kind == Kind::Failed || kind == Kind::CatLost; }

    void add(const Sample &s);
    void add(const Event &e);
    bool isEmpty() const { return m_samples.empty() && m_events.empty(); }

    // Some time put together. The worst ping and jitter are kept, so that no spike is averaged away.
    struct Summary {
        int samples = 0, pings = 0;
        bool cat = false;
        float pingMs = -1, jitterMs = -1;       // the worst
        double pingSum = 0;
        quint64 frames = 0, lost = 0, frameNs = 0, longestNs = 0;
        quint32 underruns = 0, pauses = 0;
        void add(const Sample &s);
        double averagePingMs() const { return pings ? pingSum / pings : -1; }
        double averageUs() const { return frames ? double(frameNs) / double(frames) / 1000 : -1; }
        double longestUs() const { return frames ? double(longestNs) / 1000 : -1; }
        double lostPercent() const { return lost ? 100. * double(lost) / double(lost + frames) : 0; }
    };
    Summary summary(qint64 fromMs, qint64 toMs) const;
    // One for each stepMs from fromMs on.
    std::vector<Summary> steps(qint64 fromMs, qint64 stepMs, int count) const;
    std::vector<Event> events(qint64 fromMs, qint64 toMs) const;
    QByteArray csv(qint64 fromMs, qint64 toMs) const;       // samples and events in order of time
private:
    void forget(qint64 nowMs);
    std::deque<Sample> m_samples;
    std::deque<Event> m_events;
};
