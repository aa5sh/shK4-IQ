#include "cw/PileupTracker.h"
#include "cw/CallTracker.h"
#include <QRegularExpression>
#include <algorithm>
#include <cmath>
#include <utility>

namespace {
constexpr qint64 kSameStation = 100;        // Hz from where the user listens
constexpr qint64 kReach = 10000;            // Hz: callers are no further from the station
constexpr qint64 kClear = 120;              // Hz to the nearest signal for a place to be free
constexpr qint64 kSettled = 3500;           // ms without more text: the last word is complete
constexpr qint64 kLag = 3000;               // ms that texts of two signals can be out of step
constexpr qint64 kAnswer = 20000;           // ms in which a caller answers
constexpr qint64 kCallAge = 120000;         // ms a caller's place is believed

bool isReport(const QString &w)
{
    static const QRegularExpression report("^(?:UR|R|TU)?(?:5NN|599|ENN|5[1-8][9N])[0-9A-Z]{0,4}$");
    return report.match(w).hasMatch() && !CallTracker::looksLikeCall(w);
}
}

void PileupTracker::reset()
{
    const QString own = m_own;
    *this = {};
    m_own = own;
}

QStringList PileupTracker::words(Signal &s, const SkimmerSpot &p, qint64 now) const
{
    if (p.typed != s.length) {
        s.length = p.typed;
        s.grewMs = now;
    }
    const QString fresh = p.text.right(std::max<qint64>(0, p.typed - s.typed));
    QStringList all = fresh.split(' ', Qt::SkipEmptyParts), done;
    if (all.isEmpty()) return done;
    const QString last = all.takeLast();
    for (const QString &w : std::as_const(all)) {
        if (w != s.tried) done += w;
        s.tried.clear();
    }
    s.typed = p.typed - last.size();
    if (now - s.grewMs >= kSettled && last != s.tried) {
        s.tried = last;
        done += last;
    }
    // Tight spacing: W1ABC5NN
    static const QRegularExpression both("^(.{3,}?)(5NN|599)$");
    QStringList apart;
    for (const QString &w : std::as_const(done)) {
        const auto m = both.match(w);
        if (m.hasMatch() && CallTracker::looksLikeCall(m.captured(1))) apart << m.captured(1) << m.captured(2);
        else apart << w;
    }
    return apart;
}

void PileupTracker::update(const QList<SkimmerSpot> &spots, qint64 dxHz, qint64 now)
{
    if (std::abs(dxHz - m_listen) > kSameStation) reset();
    if (!m_listen) m_listen = dxHz;
    if (!dxHz) return;

    const SkimmerSpot *dx = nullptr;
    for (const SkimmerSpot &s : spots)
        if (s.mode == SkimMode::Cw && std::abs(s.hz - m_listen) <= kSameStation
            && (!dx || std::abs(s.hz - m_listen) < std::abs(dx->hz - m_listen))) dx = &s;
    if (dx) m_dx = dx->hz;
    const bool first = m_signals.empty();
    for (const SkimmerSpot &s : spots) {
        if (s.mode != SkimMode::Cw || !s.id || std::abs(s.hz - m_listen) > kReach) continue;
        Signal &signal = m_signals[s.id];
        signal.seenMs = now;
        if (first) signal.typed = signal.length = s.typed;      // sent before the user came here: no telling when
        for (const QString &w : words(signal, s, now)) {
            const QString before = std::exchange(signal.before, w);
            if (&s == dx) {
                dxWord(w, before, now);
            } else if (std::abs(s.hz - m_listen) > kSameStation && !s.cq) {     // others run a frequency of their own
                if (CallTracker::looksLikeCall(w)) m_calls[w] = {s.hz, now};
                else if (isReport(w)) m_reports.push_back({s.hz, now});
            }
        }
    }
    if (m_signed.isEmpty() && dx && dx->cq) m_dxCall = dx->call;
    std::erase_if(m_signals, [now](auto &s) { return now - s.second.seenMs > kCallAge; });
    m_calls.removeIf([now](auto c) { return now - c->ms > kCallAge; });
    std::erase_if(m_reports, [now](const Heard &r) { return now - r.ms > 2 * kAnswer; });
    resolve(now);
    advise(spots);
}

void PileupTracker::dxWord(const QString &w, const QString &before, qint64 now)
{
    ++m_sinceNamed;
    ++m_sinceReport;
    if (CallTracker::looksLikeCall(w)) {
        m_named = w;
        m_sinceNamed = 0;
        // It signs after these. Callers it thanks come once each, itself again and again.
        if (before == "TU" || before == "DE" || before == "CQ" || before == "QRZ" || before == "TEST") {
            ++m_signed[w];
            m_dxCall = std::max_element(m_signed.cbegin(), m_signed.cend()).key();
        }
        return;
    }
    if (!isReport(w)) {
        if (w.contains('?')) m_named.clear();       // half a callsign
        return;
    }
    if (std::exchange(m_sinceReport, 0) <= 2) return;                   // 5NN 5NN
    const QString call = m_sinceNamed <= 2 && m_named != m_dxCall ? m_named : QString();
    if (!m_worked.empty()) {
        // The same exchange once more, because it was not copied.
        Worked &last = m_worked.back();
        if (!call.isEmpty() && last.call == call && now - last.ms < 3 * kAnswer) return;
        if ((call.isEmpty() || last.call.isEmpty()) && now - last.ms < 8000) {
            if (last.call.isEmpty()) last.call = call;
            return;
        }
    }
    m_worked.push_back({call, 0, false, now});
    if (m_worked.size() > 200) m_worked.erase(m_worked.begin());
}

void PileupTracker::resolve(qint64 now)
{
    for (size_t i = 0; i < m_worked.size(); ++i) {
        Worked &w = m_worked[i];
        if (now - w.ms > kAnswer + 2 * kLag) continue;
        if (!w.call.isEmpty() && w.call == m_own) continue;             // not heard here
        // By its callsign. A guess gives way to it.
        if (const auto c = m_calls.constFind(w.call); !w.call.isEmpty() && c != m_calls.cend() && (!w.hz || w.guess)) {
            w.hz = c->hz;
            w.guess = false;
        }
        if (w.hz && !w.guess) continue;
        // By its report: only the station that was answered sends one.
        const qint64 end = i + 1 < m_worked.size() ? std::min(w.ms + kAnswer, m_worked[i + 1].ms - kLag) : w.ms + kAnswer;
        qint64 hz = 0;
        bool several = false;
        for (const Heard &r : m_reports) {
            if (r.ms < w.ms - kLag || r.ms > end) continue;
            several |= hz && std::abs(r.hz - hz) > kSameStation;
            hz = r.hz;
        }
        w.hz = several ? 0 : hz;
        w.guess = w.hz;
        if (!w.hz || !w.call.isEmpty()) continue;
        qint64 latest = 0;              // who called there
        for (auto c = m_calls.cbegin(); c != m_calls.cend(); ++c)
            if (std::abs(c->hz - w.hz) <= 60 && c->ms > std::max(latest, w.ms - 2 * kAnswer)) {
                w.call = c.key();
                latest = c->ms;
            }
    }
    // Neither a callsign nor a place: nothing to show for it.
    std::erase_if(m_worked, [now](const Worked &w) { return w.call.isEmpty() && !w.hz && now - w.ms > kAnswer + kLag; });
}

void PileupTracker::advise(const QList<SkimmerSpot> &spots)
{
    std::vector<qint64> at;
    for (const Worked &w : m_worked) if (w.hz) at.push_back(w.hz);
    m_pattern = Pattern::Unknown;
    m_step = 0;
    if (at.empty() || !m_dx) {
        m_target = m_suggested = 0;
        return;
    }
    if (at.size() > 5) at.erase(at.begin(), at.end() - 5);
    qint64 target = at.back();
    if (at.size() >= 3) {
        std::vector<qint64> steps;
        for (size_t i = 1; i < at.size(); ++i) steps.push_back(at[i] - at[i - 1]);
        const auto all = [&steps](auto what) { return std::all_of(steps.end() - 2, steps.end(), what); };
        m_pattern = Pattern::Around;
        if (all([](qint64 d) { return std::abs(d) <= 80; })) {
            m_pattern = Pattern::Stays;
        } else if (all([](qint64 d) { return d > 40 && d <= 1500; }) || all([](qint64 d) { return d < -40 && d >= -1500; })) {
            m_pattern = Pattern::Steps;
            // The middle one of those in this direction.
            const bool up = steps.back() > 0;
            std::erase_if(steps, [up](qint64 d) { return (d > 0) != up || std::abs(d) > 1500; });
            std::nth_element(steps.begin(), steps.begin() + std::ptrdiff_t(steps.size() / 2), steps.end());
            m_step = int(steps[steps.size() / 2]);
            target += m_step;
        }
    }
    // On the callers' side of the station, never on top of it.
    const qint64 side = at.back() > m_dx ? 1 : -1;
    if ((target - m_dx) * side < 500) target = m_dx + 500 * side;
    const auto free = [&](qint64 hz) {
        return (hz - m_dx) * side >= 500 && std::none_of(spots.begin(), spots.end(), [hz](const SkimmerSpot &s) {
            return s.active && s.mode == SkimMode::Cw && std::abs(s.hz - hz) < kClear;
        });
    };
    // Stays put while it is still good, or it would jump about as callers come and go.
    if (target == m_target && m_suggested && free(m_suggested)) return;
    m_target = target;
    m_suggested = target;
    for (qint64 off = 0; off <= 400; off += 20)
        for (const qint64 hz : {target + off * side, target - off * side})
            if (free(hz)) {
                m_suggested = (hz + 5) / 10 * 10;
                return;
            }
}
