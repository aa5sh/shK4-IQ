#pragma once
#include "net/ClusterClient.h"
#include <QHash>
#include <optional>

// One station, person or machine, that heard this one.
struct OwnReport {
    QString spotter;            // without the marks machines add
    QString mode, comment;
    QString locator;            // empty if not said
    qint64 hz = 0, heardMs = 0;
    std::optional<int> snrDb;
    int wpm = 0;                // 0 = not said
    int band = -1, continent = -1;      // as in kBands and SpotFilter::kContinents
};

// Who has reported hearing the station's own call: the latest from each, by band and mode.
class OwnReports {
public:
    static constexpr qint64 kKeepMs = 60 * 60000;
    void setCall(const QString &login);             // such as AA5SH or AA5SH-2; another one starts over
    const QString &call() const { return m_call; }
    bool add(OwnReport r, qint64 now);              // one that is known to be about this station
    bool add(const ClusterSpot &s, qint64 now);     // false if it is about someone else, or no news
    void clear(qint64 now);                         // and take no reports from before now
    QList<OwnReport> list(qint64 now) const;        // strongest first; those without a level last
    // The strongest on each continent, strongest first.
    static QList<OwnReport> best(const QList<OwnReport> &reports);
    static OwnReport read(const ClusterSpot &s);
private:
    QString m_call;
    qint64 m_since = 0;
    QHash<QString, OwnReport> m_reports;
};
