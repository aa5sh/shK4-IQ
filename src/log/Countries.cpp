#include "log/Countries.h"
#include <QFile>
#include <QRegularExpression>
#include <algorithm>

Countries::Countries()
{
    if (QFile f(":/country-files/cty.csv"); f.open(QIODevice::ReadOnly)) load(f.readAll());
}

bool Countries::load(const QByteArray &csv)
{
    // Prefix, name, DXCC number, continent, zones, place, UTC offset, "prefixes =calls;"
    QHash<QString, int> calls, prefixes;
    QHash<int, QString> names;
    QHash<int, GeoPoint> places;
    static const QRegularExpression extras("[(\\[<{~].*$");       // zones and places that differ
    for (const QByteArray &line : csv.split('\n')) {
        const QStringList f = QString::fromUtf8(line).trimmed().split(',');
        const int dxcc = f.size() == 10 ? f[2].toInt() : 0;
        if (dxcc <= 0) continue;
        // Parts of an entity that count apart in other awards, such as Sicily, start with *.
        if (!f[0].startsWith('*') || !names.contains(dxcc)) {
            names[dxcc] = f[1].trimmed();
            places[dxcc] = {f[6].toDouble(), -f[7].toDouble()};     // the file has west positive
        }
        for (QString p : QString(f[9]).remove(';').split(' ', Qt::SkipEmptyParts)) {
            p.remove(extras);
            if (p.startsWith('=')) calls[p.mid(1)] = dxcc;
            else if (!p.isEmpty()) prefixes[p] = dxcc;
        }
    }
    if (names.size() < 300) return false;       // the real one has about 340
    m_calls = std::move(calls);
    m_prefixes = std::move(prefixes);
    m_names = std::move(names);
    m_places = std::move(places);
    return true;
}

namespace {
constexpr int kUnitedStates = 291;
struct District { int dxcc; const char *start; GeoPoint at; };      // start: of the callsign, or any with this digit
constexpr District kDistricts[] = {
    {291, "0", {41.5, -97}}, {291, "1", {43.5, -71.5}}, {291, "2", {42, -75}}, {291, "3", {40.5, -76.5}}, {291, "4", {34.5, -83.5}},
    {291, "5", {32.5, -95}}, {291, "6", {36.5, -120}}, {291, "7", {43, -114}}, {291, "8", {40.5, -82.5}}, {291, "9", {41.5, -88.5}},
    {1, "VO2", {53, -61}}, {1, "VO", {48.5, -56}}, {1, "VY0", {65, -90}}, {1, "VY1", {62, -135}}, {1, "VY2", {46.3, -63}},
    {1, "1", {45.5, -64}}, {1, "2", {47, -72}}, {1, "3", {45, -79.5}}, {1, "4", {50.5, -98}}, {1, "5", {51.5, -105.5}},
    {1, "6", {52.5, -114}}, {1, "7", {51, -121.5}}, {1, "8", {64, -115}}, {1, "9", {46.5, -66.5}},
    {150, "1", {-35.3, 149}}, {150, "2", {-33, 148.5}}, {150, "3", {-37, 145}}, {150, "4", {-23, 148}}, {150, "5", {-32, 136.5}},
    {150, "6", {-28.5, 120}}, {150, "7", {-42, 146.8}}, {150, "8", {-19.5, 133.5}},
    {15, "8", {57, 66}}, {15, "9", {56, 80}}, {15, "0", {54, 115}}};
}

int Countries::byPrefix(const QString &call) const
{
    // Guantanamo Bay has KG4 and two letters. With one or three it is the United States.
    static const QRegularExpression notGuantanamo("^KG4([A-Z]|[A-Z]{3})$");
    if (call.contains(notGuantanamo)) return kUnitedStates;
    for (qsizetype n = call.size(); n > 0; --n)
        if (const auto i = m_prefixes.constFind(call.left(n)); i != m_prefixes.constEnd()) return *i;
    return 0;
}

int Countries::find(const QString &text) const
{
    static const QRegularExpression skimmer("-[#0-9]+$"), nowhere("/(MM|AM)(/|$)"), plain("^(P|M|A|B|QRPP?|LH|LGT|J|R|Y)$"),
        digit("^[0-9]$"), lastDigit("[0-9](?=[A-Z]*$)");
    const QString call = text.trimmed().toUpper().remove(skimmer);
    if (call.contains(nowhere)) return 0;       // at sea or in the air counts for nobody
    if (const auto i = m_calls.constFind(call); i != m_calls.constEnd()) return *i;
    if (!call.contains('/')) return byPrefix(call);

    QStringList parts;
    QString area;
    for (const QString &p : call.split('/', Qt::SkipEmptyParts)) {
        if (digit.match(p).hasMatch()) area = p;
        else if (parts.isEmpty() || !plain.match(p).hasMatch()) parts += p;     // M/AA5SH is in England, AA5SH/M is not
    }
    if (parts.isEmpty()) return 0;
    // DL/AA5SH and AA5SH/KH6 are where the shorter part says, if that is a prefix. W1AW/4KY is not in 4K.
    const auto by = [](const QString &a, const QString &b) { return a.size() < b.size(); };
    QString where = *std::min_element(parts.begin(), parts.end(), by), base = *std::max_element(parts.begin(), parts.end(), by);
    static const QRegularExpression anyDigit("[0-9]"), islands("^[AKNW][HLP][0-9]"), state("^[0-9][A-Z]{2}$");
    if (parts.size() > 1 && where != base && !(state.match(where).hasMatch() && call.endsWith(where) && byPrefix(base) == kUnitedStates)
        && (where.size() <= 2 || where.contains(anyDigit)))         // not DMR and the like
        if (const int dxcc = byPrefix(where)) return dxcc;
    if (area.isEmpty()) {
        const auto i = m_calls.constFind(base);
        return i != m_calls.constEnd() ? *i : byPrefix(base);
    }
    if (base.contains(islands)) return kUnitedStates;       // KH6XYZ/4 has gone to the mainland
    // UA1ABC/9 is in Asia: the digit takes the place of the one in the callsign.
    return byPrefix(base.replace(lastDigit, area));
}

std::optional<GeoPoint> Countries::where(const QString &text) const
{
    const int dxcc = find(text);
    const auto place = m_places.constFind(dxcc);
    if (place == m_places.constEnd()) return {};
    static const QRegularExpression skimmer("-[#0-9]+$"), digit("^[0-9]$"), lastDigit("[0-9](?=[A-Z]*$)");
    QString base, area;
    const QStringList parts = text.trimmed().toUpper().remove(skimmer).split('/', Qt::SkipEmptyParts);
    for (const QString &p : parts) {
        if (digit.match(p).hasMatch()) area = p;
        // VE3/AA5SH is where VE3 is: of the parts that belong to this country, the shortest.
        else if (p.contains(lastDigit) && (parts.size() == 1 || byPrefix(p) == dxcc) && (base.isEmpty() || p.size() < base.size())) base = p;
    }
    if (area.isEmpty()) area = lastDigit.match(base).captured();
    for (const District &d : kDistricts)
        if (d.dxcc == dxcc && (d.start[1] ? base.startsWith(d.start) : area == d.start)) return d.at;
    return *place;
}
