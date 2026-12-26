#pragma once
#include "log/Geo.h"
#include <QByteArray>
#include <QHash>
#include <QString>

// Which DXCC entity a callsign belongs to, from AD1C's country file (cty.csv).
class Countries {
public:
    Countries();                                // starts with the file that came with the app
    bool load(const QByteArray &csv);
    int find(const QString &call) const;        // DXCC number, 0 = none or not known
    QString name(int dxcc) const { return m_names.value(dxcc); }
    // About where a station is: the middle of its country, or of its call district in the largest ones.
    std::optional<GeoPoint> where(const QString &call) const;
private:
    int byPrefix(const QString &call) const;
    QHash<QString, int> m_calls, m_prefixes;
    QHash<int, QString> m_names;
    QHash<int, GeoPoint> m_places;
};
