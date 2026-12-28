#pragma once
#include "cw/AudioChannel.h"
#include "cw/CallTracker.h"
#include "cw/Psk31.h"
#include "cw/PskFinder.h"
#include "cw/RttyFinder.h"
#include "cw/SkimmerSpot.h"
#include "net/IqProtocol.h"
#include <QObject>
#include <QThreadPool>
#include <deque>
#include <list>
#include <memory>
#include <vector>

struct DigitalSettings {
    bool ft8 = false;           // and FT4
    bool rtty = false;
    bool psk = false;           // PSK31
    bool everywhere = false;    // FT8 and PSK31 outside their usual frequencies too
    bool operator==(const DigitalSettings &) const = default;
};
Q_DECLARE_METATYPE(DigitalSettings)

// Finds and decodes the FT8, FT4, RTTY and PSK31 in both receivers' spans. Lives on
// the skimmer's thread; FT8 and FT4 are decoded in a small pool beside it.
class DigitalSkimmer : public QObject {
    Q_OBJECT
public:
    explicit DigitalSkimmer(QObject *parent = nullptr);
    ~DigitalSkimmer() override;
    bool busy() const { return m_jobs > 0; }        // for tests, which run faster than real time
    struct Usual { int khz10; bool ft4; };
    static const std::vector<Usual> &usual();       // dial frequencies, in 100 Hz
public slots:
    void configure(const DigitalSettings &s);
    void process(const IqFramePtr &frame);
    void restart() { clear(); publish(); }          // the signals now come from elsewhere
signals:
    void spotsChanged(const QList<SkimmerSpot> &spots);
    void workload(int jobs);
    void statusChanged(const QString &text);
private:
    struct Slice {                      // 3 kHz of FT8 or FT4, one period at a time
        int rx;
        qint64 dial;
        bool ft4, usual;
        std::unique_ptr<AudioChannel> channel;
        std::vector<float> audio;
        qint64 slot = -1;
        size_t heard = 0;               // samples that are not filling
    };
    struct Decode { QString text, call; double hz; int snrDb; bool cq; };
    struct Station { SkimmerSpot spot; qint64 slotMs; };
    struct Rtty {
        int rx;
        double hz, start;               // the middle of the pair, now and when it was found
        float snrDb;
        double lastSeen, since;         // on the receiver's sample clock, seconds
        qint64 heardMs;
        std::unique_ptr<AudioChannel> channel;
        struct Side;                    // mark high, and mark low
        std::shared_ptr<Side> sides[2];
        bool active = true;
        bool lowMark() const;           // the mark is the lower tone
    };
    struct Psk {
        int rx;
        double hz, start;               // now, and where its channel is
        float snrDb;
        double lastSeen, since;
        qint64 heardMs;
        std::unique_ptr<AudioChannel> channel;
        std::unique_ptr<Psk31Demodulator> demodulator;
        std::deque<float> last;         // how clear the first characters were; 0 for unlikely ones
        bool steady = false, active = true;
        CallTracker calls;
        QString text;
    };
    struct Receiver {
        int rate = 0;
        qint64 center = 0, utcMs = 0, planned = 0;
        double now = 0;
        RttyFinder finder;
        PskFinder pskFinder;
        std::deque<IqFramePtr> recent;  // so RTTY and PSK31 are decoded from their start
        double recentSeconds = 0;
    };
    void plan(int rx);
    void collect(Slice &s, const IqFrame &f, qint64 utcMs);
    void decode(Slice &s);
    void received(qint64 dial, bool ft4, bool usual, qint64 slotMs, const std::vector<Decode> &found);
    void match(int rx, const std::vector<RttyCandidate> &found);
    void listen(Rtty &t, const IqFrame &f);
    void match(int rx, const std::vector<PskCandidate> &found);
    void listen(Psk &p, const IqFrame &f);
    void clear();
    void publish();

    DigitalSettings m_settings;
    Receiver m_rx[2];
    std::vector<Slice> m_slices;
    std::vector<Station> m_stations;
    std::list<Rtty> m_rtty;
    std::list<Psk> m_psk;
    QThreadPool m_pool;
    int m_jobs = 0, m_run = 0, m_late = 0;
    qint64 m_published = 0;
};
