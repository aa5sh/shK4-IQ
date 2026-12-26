#pragma once
#include <QList>
#include <QString>
#include <optional>

// Degrees, north and east positive.
struct GeoPoint {
    double lat = 0, lon = 0;
    bool operator==(const GeoPoint &) const = default;
};

namespace geo {
// The middle of a Maidenhead locator of 4 or 6 characters.
std::optional<GeoPoint> fromLocator(const QString &locator);
// Where the sun is overhead, to about half a degree.
GeoPoint sunAt(qint64 utcMs);
// Of the sun over the horizon there, in degrees.
double sunHeight(GeoPoint at, GeoPoint sun);
double distanceKm(GeoPoint a, GeoPoint b);
double bearing(GeoPoint from, GeoPoint to);         // 0 to 360, the short way
QList<GeoPoint> shortPath(GeoPoint a, GeoPoint b, int steps);
}
