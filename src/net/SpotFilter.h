#pragma once
#include "cw/SkimmerSpot.h"
#include "net/ClusterClient.h"
#include <QStringList>

enum class SpotMode { Cw, Digital, Voice, Unknown };

// Which spots to pass on. Everything is allowed until it is taken out.
// Lists hold callsigns with * for any characters and ? for one. A callsign also
// covers its portable forms: W1AW matches W1AW/4 and KP4/W1AW.
struct SpotFilter {
    static constexpr const char *kModes[] = {"CW", "Digital", "Voice"};
    static constexpr const char *kContinents[] = {"NA", "SA", "EU", "AF", "AS", "OC"};
    int bandsOff = 0;           // bits as in kBands; the one after the last is every other frequency
    int modesOff = 0, continentsOff = 0;        // bits as above
    QStringList calls, spotters;                // left out
    QStringList onlySpotters;                   // if any, the others are left out
    bool operator==(const SpotFilter &) const = default;

    bool passes(const ClusterSpot &s) const;
    bool passes(const QString &call, qint64 hz, SpotMode mode) const;

    static QStringList readList(const QString &text);           // commas, spaces or lines
    static bool wildcard(QStringView pattern, QStringView text);
    static bool matches(const QStringList &patterns, const QString &call);
    static bool matchesPark(const QStringList &patterns, const QString &comment);
    // From the comment, else from where in the band it is.
    static SpotMode modeOf(const ClusterSpot &s);
    static SpotMode modeOf(const SkimmerSpot &s) { return s.mode == SkimMode::Cw ? SpotMode::Cw : SpotMode::Digital; }
    static int continentOf(const QString &call);                // -1 = unknown
};
