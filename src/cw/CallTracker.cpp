#include "cw/CallTracker.h"
#include <QRegularExpression>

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
    if (w == "CQ") m_sinceCq = 0;
    if (looksLikeCall(w)) {
        // The sender follows DE or CQ. A bare call is more often the other station's.
        double points = 1;
        if (m_previous == "DE") points = 3;
        else if (m_previous == "CQ" || m_previous == "TEST" || (m_previous == "DX" && m_sinceCq < 3)) points = 3;
        else if (w == m_previous) points = 2;
        for (double &s : m_score) s *= .93;         // recent words count for more
        m_score[w] += points;
        const auto best = std::max_element(m_score.cbegin(), m_score.cend());
        if (*best >= 2.7) {
            m_call = best.key();
            m_cq = m_sinceCq < 12;
        }
        if (m_score.size() > 30) m_score.erase(std::min_element(m_score.begin(), m_score.end()));
    }
    if (m_sinceCq > 25) m_cq = false;
    m_previous = w;
}
