#include "log/Geo.h"
#include <QRegularExpression>
#include <algorithm>
#include <cmath>
#include <numbers>

namespace {
constexpr double kRad = std::numbers::pi / 180;
double sinD(double d) { return std::sin(d * kRad); }
double cosD(double d) { return std::cos(d * kRad); }
double wrap(double lon) { return lon - 360 * std::floor((lon + 180) / 360); }
double angle(GeoPoint a, GeoPoint b)                // between them, seen from the middle of the earth
{
    const double h = std::pow(sinD((b.lat - a.lat) / 2), 2) + cosD(a.lat) * cosD(b.lat) * std::pow(sinD((b.lon - a.lon) / 2), 2);
    return 2 * std::asin(std::min(1., std::sqrt(h)));
}
}

std::optional<GeoPoint> geo::fromLocator(const QString &locator)
{
    static const QRegularExpression form("^[A-R]{2}[0-9]{2}([A-X]{2})?$");
    const QString l = locator.trimmed().toUpper();
    if (!form.match(l).hasMatch()) return {};
    const auto at = [&l](int i, char from) { return double(l[i].toLatin1() - from); };
    GeoPoint p{at(1, 'A') * 10 + at(3, '0') - 90, at(0, 'A') * 20 + at(2, '0') * 2 - 180};
    if (l.size() == 6) return GeoPoint{p.lat + (at(5, 'A') + .5) / 24, p.lon + (at(4, 'A') + .5) / 12};
    return GeoPoint{p.lat + .5, p.lon + 1};
}

GeoPoint geo::sunAt(qint64 utcMs)
{
    // The Astronomical Almanac's short formula
    const double days = double(utcMs) / 86400000. - 10957.5;        // since noon on January 1, 2000
    const double mean = 280.46 + .9856474 * days, anomaly = 357.528 + .9856003 * days;
    const double along = mean + 1.915 * sinD(anomaly) + .02 * sinD(2 * anomaly), tilt = 23.439 - 4e-7 * days;
    const double right = std::atan2(cosD(tilt) * sinD(along), cosD(along)) / kRad;
    const double sidereal = 280.46062 + 360.98564737 * days;
    return {std::asin(sinD(tilt) * sinD(along)) / kRad, wrap(right - sidereal)};
}

double geo::sunHeight(GeoPoint at, GeoPoint sun)
{
    return std::asin(std::clamp(sinD(at.lat) * sinD(sun.lat) + cosD(at.lat) * cosD(sun.lat) * cosD(at.lon - sun.lon), -1., 1.)) / kRad;
}

double geo::distanceKm(GeoPoint a, GeoPoint b) { return 6371 * angle(a, b); }

double geo::bearing(GeoPoint a, GeoPoint b)
{
    const double d = std::atan2(sinD(b.lon - a.lon) * cosD(b.lat), cosD(a.lat) * sinD(b.lat) - sinD(a.lat) * cosD(b.lat) * cosD(b.lon - a.lon)) / kRad;
    return d < 0 ? d + 360 : d;
}

QList<GeoPoint> geo::shortPath(GeoPoint a, GeoPoint b, int steps)
{
    QList<GeoPoint> path;
    const double whole = angle(a, b);
    if (whole < 1e-6 || std::numbers::pi - whole < 1e-6) return {a, b};
    for (int i = 0; i <= steps; ++i) {
        const double f = double(i) / steps, p = std::sin((1 - f) * whole) / std::sin(whole), q = std::sin(f * whole) / std::sin(whole);
        const double x = p * cosD(a.lat) * cosD(a.lon) + q * cosD(b.lat) * cosD(b.lon);
        const double y = p * cosD(a.lat) * sinD(a.lon) + q * cosD(b.lat) * sinD(b.lon);
        path << GeoPoint{std::atan2(p * sinD(a.lat) + q * sinD(b.lat), std::hypot(x, y)) / kRad, std::atan2(y, x) / kRad};
    }
    return path;
}
