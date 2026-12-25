#pragma once
#include "cw/SkimmerSpot.h"
#include <QMap>
#include <QStringList>
#include <map>
#include <vector>

// Follows a station working a pileup in split, from what the skimmer reads: whom it
// gave a report, where that caller was, and where it may listen next. CW only.
class PileupTracker {
public:
    struct Worked {
        QString call;           // empty if only the caller's own report was heard
        qint64 hz = 0;          // 0 until the caller has been found
        bool guess = false;     // found by its report, as the only one who sent one then
        qint64 ms = 0;
    };
    enum class Pattern { Unknown, Stays, Steps, Around };

    // `dxHz` is where the user listens to the station. Moving away from it starts over.
    void update(const QList<SkimmerSpot> &spots, qint64 dxHz, qint64 nowMs);
    void reset();
    void setOwnCall(const QString &call) { m_own = call; }

    qint64 dxHz() const { return m_dx; }        // its signal, 0 until it has been heard
    QString dxCall() const { return m_dxCall; }
    const std::vector<Worked> &worked() const { return m_worked; }      // oldest first
    Pattern pattern() const { return m_pattern; }
    int stepHz() const { return m_step; }       // with Steps: from one caller to the next
    qint64 suggestedHz() const { return m_suggested; }                  // 0: too early to tell
private:
    struct Signal {
        qint64 typed = 0;       // how much of its text has been read, up to the start of its last word
        QString tried, before;  // the last word, taken as it was during a pause; the word before
        qint64 grewMs = 0, length = 0;
        qint64 seenMs = 0;
    };
    struct Heard { qint64 hz, ms; };
    QStringList words(Signal &s, const SkimmerSpot &p, qint64 now) const;
    void dxWord(const QString &w, const QString &before, qint64 now);
    void resolve(qint64 now);
    void advise(const QList<SkimmerSpot> &spots);

    QString m_own, m_dxCall, m_named;
    qint64 m_listen = 0, m_dx = 0;
    int m_sinceNamed = 100, m_sinceReport = 100;    // words
    QMap<QString, int> m_signed;                    // what the station seems to call itself
    std::map<quint64, Signal> m_signals;
    QMap<QString, Heard> m_calls;                   // callers, where last heard
    std::vector<Heard> m_reports;                   // sent by callers
    std::vector<Worked> m_worked;
    Pattern m_pattern = Pattern::Unknown;
    int m_step = 0;
    qint64 m_target = 0, m_suggested = 0;
};
