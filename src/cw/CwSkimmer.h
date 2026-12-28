#pragma once
#include "cw/CallTracker.h"
#include "cw/CwDecoder.h"
#include "cw/SignalFinder.h"
#include "cw/SkimChannel.h"
#include "cw/SkimmerSpot.h"
#include <QList>
#include <QObject>
#include <QThreadPool>
#include <deque>
#include <list>
#include <memory>

struct SkimmerSettings {
    bool on = false;
    bool light = false;         // ggmorse instead of DeepCW
    int maxSignals = 24;
    bool cwSegmentsOnly = true;
    QString modelPath;          // DeepCW; empty while it is not there yet
};
Q_DECLARE_METATYPE(SkimmerSettings)

// Finds and decodes every CW signal in both receivers' spans. Lives on its own
// thread; the decoding itself runs in a small pool beside it.
class CwSkimmer : public QObject {
    Q_OBJECT
public:
    explicit CwSkimmer(QObject *parent = nullptr);
    ~CwSkimmer() override;
    bool busy() const { return m_jobs > 0; }        // for tests, which run faster than real time
public slots:
    void configure(const SkimmerSettings &s);
    void process(const IqFramePtr &frame);
    // Signals here are decoded whatever the limit.
    void prefer(const QList<qint64> &hz) { m_preferred = hz; }
    void restart() { clear(); publish(); }      // the signals now come from elsewhere
signals:
    void spotsChanged(const QList<SkimmerSpot> &spots);
    void workload(int active, int waiting, int jobs, const QString &decoder);
    void statusChanged(const QString &text);
private:
    struct Track {
        quint64 id;
        int rx;
        double hz;
        float snrDb;
        double lastSeen;                // on the receiver's sample clock, seconds
        qint64 heardMs;
        std::unique_ptr<SkimChannel> filter;
        std::shared_ptr<CwDecoder> decoder;
        std::vector<float> pending;
        bool active = true, busy = false, finishing = false;
        double fed = 0;                 // seconds of audio since the start
        std::deque<int> speeds;         // the last good readings, one a second
        int letters = 0, dull = 0;      // dull: E, I, S, H, T, which noise decodes to
        CallTracker calls;
        QString text;
        qint64 typed = 0;               // characters since the start
    };
    struct Receiver {
        SignalFinder finder;
        double now = 0;
        int rate = 0;
        qint64 center = 0;
        std::deque<IqFramePtr> recent;      // so a new signal is decoded from its start
        double recentSeconds = 0;
    };
    struct Ignored { double hz; int rx; double until; };
    void match(int rx, const std::vector<CwCandidate> &found);
    void run(Track &t, bool finish);
    void listen(Track &t, const IqFrame &f);
    void received(quint64 id, const std::string &text, bool finished);
    void retire(int rx);
    void clear();
    void publish();
    int activeCount() const;

    SkimmerSettings m_settings;
    std::shared_ptr<CwDecoderFactory> m_factory;
    Receiver m_rx[2];
    std::list<Track> m_tracks;
    std::vector<Ignored> m_ignored;
    QList<qint64> m_preferred;
    QThreadPool m_pool;
    quint64 m_nextId = 1;
    int m_jobs = 0, m_waiting = 0, m_late = 0;
};
