#include "cw/CallTracker.h"
#include <QRegularExpression>
#include <algorithm>
#include <utility>

bool CallTracker::looksLikeCall(const QString &w)
{
    // Prefix, one or two digits, one to four letters; optional parts with a slash.
    static const QRegularExpression call(
        R"(^(?:[A-Z0-9]{1,3}/)?(?:[A-Z]{1,2}|[A-Z][0-9]|[0-9][A-Z])[0-9]{1,2}[A-Z]{1,4}(?:/(?:[0-9]|P|M|MM|QRP))?$)");
    return call.match(w).hasMatch();
}

void CallTracker::feed(const QString &text)
{
    for (const QChar c : text) {
        if (!c.isSpace()) {
            m_partial += c.toUpper();
        } else if (!m_partial.isEmpty()) {
            word(m_partial);
            m_partial.clear();
        }
    }
    if (m_partial.size() > 40) m_partial.clear();
}

void CallTracker::word(QString w)
{
    // Tight spacing runs words together.
    for (const QString &lead : {QStringLiteral("DE"), QStringLiteral("CQ"), QStringLiteral("TEST")})
        if (w.startsWith(lead) && looksLikeCall(w.mid(lead.size())) && !looksLikeCall(w)) {
            word(lead);
            w = w.mid(lead.size());
        }
    ++m_sinceCq;
    // Also CQCQ, CQTEST and CQPOTA, but not a Portuguese CQ7ABC.
    if (w.startsWith("CQ") && !looksLikeCall(w)) {
        m_sinceCq = 0;
        m_cqOpen = true;
    } else if (m_sinceCq > 7) {
        m_cqOpen = false;               // too many words between: that was not its name
    }
    if (looksLikeCall(w)) {
        // The first callsign after a CQ is the caller, whatever stands between: DE, TEST DE, POTA...
        const bool caller = std::exchange(m_cqOpen, false);
        if (caller) m_caller = w;
        // The sender follows DE or CQ. A bare call is more often the other station's.
        double points = 1;
        if (caller || m_previous == "DE" || m_previous == "TEST") points = 3;
        else if (w == m_previous) points = 2;
        for (double &s : m_score) s *= .93;         // recent words count for more
        m_score[w] += points;
        const auto best = std::max_element(m_score.cbegin(), m_score.cend());
        if (*best >= 2.7) m_call = best.key();
        if (m_score.size() > 30) m_score.erase(std::min_element(m_score.begin(), m_score.end()));
    }
    m_previous = w;
}
