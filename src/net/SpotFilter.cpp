#include "net/SpotFilter.h"
#include "net/Bands.h"
#include <QHash>
#include <QRegularExpression>
#include <algorithm>

namespace {
// The callsign itself and any prefix it is used with, without /P, /4 and the like.
QStringList parts(const QString &call)
{
    static const QRegularExpression skimmer("-[#0-9]+$");
    static const QRegularExpression suffix("^([0-9]+|[A-Z]|MM|AM|QRPP?|[0-9][A-Z]{2})$");      // the last: W1AW/4KY, a state
    QStringList l;
    for (const QString &p : QString(call).remove(skimmer).split('/', Qt::SkipEmptyParts))
        if (!suffix.match(p).hasMatch()) l += p;
    return l;
}

// ITU series by the continent of the station, after the ARRL's DXCC list.
const QHash<QString, int> &prefixes()
{
    static const QHash<QString, int> table = [] {
        const char *series[] = {
            // North America
            "K W N AA-AL VA-VG VO VY CF-CK CY CZ XA-XO TI TE TG TD HR HQ YN HT H6 H7 YS HU HP HO H3 H8 H9 V3 CL CM CO T4 HH 4V HI 6Y "
            "C6 V4 V2 J3 J6 J7 J8 8P FG FM FJ FS FP PJ5 PJ6 PJ7 VP2 VP5 VP9 ZF OX XP",
            // South America
            "PP-PY ZV-ZZ LO-LW AY AZ L2-L9 CA-CE XQ XR 3G HC HD HJ HK 5J 5K OA-OC 4T CP CV-CX ZP YV-YY 4M 8R PZ FY 9Y 9Z P4 PJ VP8",
            // Europe
            "G M 2 F DA-DR I EA-EH AM-AO CQ-CU PA-PI ON-OT OE HB HE LX OU-OZ 5P 5Q LA-LN JW JX SA-SM 7S 8S OF-OJ ES LY YL SN-SR HF 3Z OK "
            "OL OM HA HG YO-YR LZ S5 9A E7 YT YU YZ 4O Z3 Z6 ZA SV-SZ J4 9H 4U T7 HV 3A C3 EI EJ TF TK R UA-UI UR-UZ EM-EO EU-EW ER ZB",
            // Africa
            "ZR-ZU SU 5R-5V 5X-5Z 5A 5C-5I 5N 5O 3B 3C 3D 3V 3X 6O T5 6V 6W 7P 7Q 7R 7T-7Y 9G 9I 9J 9L 9Q-9U 9X A2 A8 C5 C8 C9 CN D2-D4 D6 E3 "
            "EL ET J2 J5 S0 S7 S9 ST TJ TL TN TR TT TU TY TZ V5 XT Z2 Z8 ZD FH FR FT CT3 CQ3 CQ9",
            // Asia
            "JA-JS 7J-7N 8J-8N B VR XX HL DS DT 6K-6N D7-D9 HM P5 VU AT-AW 8T-8Y AP S2 4P-4S 9N A4-A7 A9 HZ 7Z 8Z 9K YI EP EQ 9B-9D OD YK 6C "
            "JY 4X 4Z E4 5B C4 H2 P3 EK 4J 4K 4L EX EY EZ UJ-UQ JT-JV XV 3W XU XW XY XZ HS E2 9M 9W 9V S6 8Q TA-TC 7O ZC4",
            // Oceania
            "VK VH-VN VZ AX ZK-ZM YB-YH 7A-7I 8A-8I DU-DZ 4D-4I P2 H4 YJ 3D2 5W A3 T2 T3 T8 V6-V8 C2 E5 E6 AH KH NH WH FK FO FW VP6 9M6 9M8"};
        QHash<QString, int> t;
        for (int c = 0; c < 6; ++c)
            for (const QString &s : QString(series[c]).split(' ')) {
                if (!s.contains('-')) { t[s] = c; continue; }
                for (char16_t last = s[1].unicode(); last <= s[4].unicode(); ++last) t[QString(s[0]) + QChar(last)] = c;
            }
        return t;
    }();
    return table;
}
}

QStringList SpotFilter::readList(const QString &text)
{
    static const QRegularExpression gap("[\\s,;]+");
    QStringList l = text.toUpper().split(gap, Qt::SkipEmptyParts);
    l.removeDuplicates();
    return l;
}

bool SpotFilter::wildcard(QStringView p, QStringView t)
{
    qsizetype i = 0, k = 0, star = -1, from = 0;
    while (k < t.size()) {
        if (i < p.size() && p[i] == u'*') {
            star = i++;
            from = k;
        } else if (i < p.size() && (p[i] == u'?' || p[i] == t[k])) {
            ++i;
            ++k;
        } else if (star >= 0) {         // let the last * take one more
            i = star + 1;
            k = ++from;
        } else {
            return false;
        }
    }
    while (i < p.size() && p[i] == u'*') ++i;
    return i == p.size();
}

bool SpotFilter::matches(const QStringList &patterns, const QString &call)
{
    if (patterns.isEmpty()) return false;
    const QStringList forms = QStringList{call} + parts(call);
    for (const QString &p : patterns)
        for (const QString &f : forms)
            if (wildcard(p, f)) return true;
    return false;
}

bool SpotFilter::matchesPark(const QStringList &patterns, const QString &comment)
{
    static const QRegularExpression park("\\b[A-Z0-9]{1,4}-\\d{4,5}\\b");
    for (const QString &p : patterns)
        if (p.contains('-'))
            for (auto i = park.globalMatch(comment.toUpper()); i.hasNext();)
                if (wildcard(p, i.next().capturedView())) return true;
    return false;
}

SpotMode SpotFilter::modeOf(const ClusterSpot &s)
{
    static const QRegularExpression digital("\\b(FT8|FT4|FT2|RTTY|B?PSK\\d*|JS8|JT\\d+|MSK144|Q65|FST4W?|MFSK|OLIVIA|VARA|SSTV|DIGI\\w*|DATA)\\b"),
        cw("\\bCW\\b"), voice("\\b(SSB|USB|LSB|FM|PHONE)\\b");
    const QString c = s.comment.toUpper();
    if (c.contains(digital)) return SpotMode::Digital;
    if (c.contains(cw)) return SpotMode::Cw;
    if (c.contains(voice)) return SpotMode::Voice;
    // Where CW gives way to digital, and digital to voice.
    static constexpr int edge[][2] = {{1838, 1843}, {3570, 3600}, {5354, 5362}, {7040, 7080}, {10130, 10150}, {14070, 14100},
                                      {18095, 18110}, {21070, 21150}, {24910, 24930}, {28070, 28190}, {50100, 50100}};
    static_assert(std::size(edge) == kBandCount);
    const int b = bandOf(s.hz);
    if (b < 0) return SpotMode::Unknown;
    if (s.hz >= 50310000 && s.hz < 50330000) return SpotMode::Digital;          // FT8 and FT4 on 6 m
    return s.hz < edge[b][0] * 1000LL ? SpotMode::Cw : s.hz < edge[b][1] * 1000LL ? SpotMode::Digital : SpotMode::Voice;
}

int SpotFilter::continentOf(const QString &call)
{
    if (call.contains("/MM") || call.contains("/AM")) return -1;
    QStringList l = parts(call);
    if (l.isEmpty()) return -1;
    // DL/AA5SH and AA5SH/KH6 are where the shorter part says.
    const QString p = *std::min_element(l.begin(), l.end(), [](auto &a, auto &b) { return a.size() < b.size(); });
    static const QRegularExpression canary("^(E[A-H]|A[MNO])[89]"), siberia("^(R[A-Z]?|U[A-I])[890]");
    if (p.contains(canary)) return 3;
    if (p.contains(siberia)) return 4;
    for (int n = 3; n > 0; --n)
        if (const auto i = prefixes().constFind(p.left(n)); p.size() >= n && i != prefixes().constEnd()) return *i;
    return -1;
}

bool SpotFilter::passes(const QString &call, qint64 hz, SpotMode mode) const
{
    const int band = bandOf(hz);
    if (bandsOff >> (band < 0 ? kBandCount : band) & 1) return false;
    if (mode != SpotMode::Unknown && modesOff >> int(mode) & 1) return false;
    return !matches(calls, call);
}

bool SpotFilter::passes(const ClusterSpot &s) const
{
    if (!passes(s.call, s.hz, modesOff ? modeOf(s) : SpotMode::Unknown) || matches(spotters, s.spotter)) return false;
    if (s.pota) return true;            // the park list says who is on, not who can hear them
    if (!onlySpotters.isEmpty() && !matches(onlySpotters, s.spotter)) return false;
    const int c = continentsOff ? continentOf(s.spotter) : -1;
    return c < 0 || !(continentsOff >> c & 1);
}
