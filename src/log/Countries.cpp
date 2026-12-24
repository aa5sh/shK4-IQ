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
    static const QRegularExpression extras("[(\\[<{~].*$");       // zones and places that differ
    for (const QByteArray &line : csv.split('\n')) {
        const QStringList f = QString::fromUtf8(line).trimmed().split(',');
        const int dxcc = f.size() == 10 ? f[2].toInt() : 0;
        if (dxcc <= 0) continue;
        // Parts of an entity that count apart in other awards, such as Sicily, start with *.
        if (!f[0].startsWith('*') || !names.contains(dxcc)) names[dxcc] = f[1].trimmed();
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
    return true;
}

namespace { constexpr int kUnitedStates = 291; }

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
