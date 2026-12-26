#include "voice/VoiceFilter.h"
#include "cw/CallTracker.h"
#include <QHash>
#include <QRegularExpression>
#include <QSet>
#include <algorithm>

namespace {
QString bare(const QString &word)
{
    static const QRegularExpression edges("^[^\\w]+|[^\\w]+$");
    return QString(word).remove(edges).toLower();
}

// The most times in a row that the same one to eight words come.
int repeats(const QStringList &w)
{
    int most = 1;
    for (int n = 1; n <= 8; ++n)
        for (int at = 0; at + 2 * n <= w.size(); ++at) {
            int times = 1;
            while (at + (times + 1) * n <= w.size() && std::equal(w.begin() + at, w.begin() + at + n, w.begin() + at + times * n)) ++times;
            most = std::max(most, times);
        }
    return most;
}

// What a word stands for when spelling, or nothing.
QString spelled(const QString &word)
{
    static const QHash<QString, QString> table = [] {
        QHash<QString, QString> t;
        // The usual words, then those that are often said instead.
        for (const char *w : {"alpha", "bravo", "charlie", "delta", "echo", "foxtrot", "golf", "hotel", "india", "juliet", "kilo", "lima", "mike",
                              "november", "oscar", "papa", "quebec", "romeo", "sierra", "tango", "uniform", "victor", "whiskey", "x-ray", "yankee", "zulu",
                              "alfa", "charly", "juliett", "whisky", "xray", "kilowatt", "america", "boston", "canada", "denmark", "england", "florida",
                              "germany", "honolulu", "italy", "japan", "london", "mexico", "norway", "ontario", "portugal", "queen", "radio", "santiago",
                              "tokyo", "united", "victoria", "washington", "yokohama", "zanzibar", "zebra", "sugar", "baker", "nancy"})
            t[w] = QString(QChar(w[0])).toUpper();
        const char *digits[] = {"zero", "one", "two", "three", "four", "five", "six", "seven", "eight", "nine"};
        for (int i = 0; i < 10; ++i) t[digits[i]] = QString::number(i);
        t["niner"] = "9";
        t["stroke"] = t["slash"] = t["portable"] = "/";
        return t;
    }();
    const QString w = bare(word);
    if (const auto i = table.constFind(w); i != table.constEnd()) return *i;
    // WA3, UKC, W-A-3, 9, W1AW/4: capitals and digits, but not "a" or "I".
    static const QRegularExpression letters("^[A-Z0-9/-]{1,20}$"), edges("^[^A-Z0-9]+|[^A-Z0-9]+$");
    const QString plain = QString(word).remove(edges);
    if (plain.isEmpty() || plain == "I" || !letters.match(plain).hasMatch()) return {};
    return QString(plain).remove('-');
}
}

void voice::judge(VoiceText &t)
{
    static const QSet<QString> stock{"thank you", "thanks", "thank you very much", "thanks for watching", "thank you for watching", "bye", "bye bye",
                                     "you", "yep", "yes", "yeah", "okay", "ok", "all right", "alright", "no problem", "so", "i'm sorry", "hello", "oh"};
    static const QRegularExpression noise("\\[[^\\]]*\\]|\\([^)]*\\)|\\*[^*]*\\*"), letter("\\w");
    t.text = t.text.remove(noise).simplified();
    QStringList words;
    for (const QString &w : t.text.split(' ', Qt::SkipEmptyParts)) if (const QString b = bare(w); !b.isEmpty()) words << b;
    const auto drop = [&t] { t.text.clear(); };
    if (words.isEmpty() || !t.text.contains(letter)) return drop();
    if (repeats(words) >= (words.contains("cq") ? 7 : 4)) return drop();
    if (t.seconds > 5 && double(words.size()) / t.seconds < .5) return drop();         // so much said, so little read
    // Also said over and over: "Thank you. Thank you."
    static const QRegularExpression sentence("[.!?]+\\s*");
    QStringList parts;
    for (const QString &p : t.text.split(sentence, Qt::SkipEmptyParts)) {
        QStringList w;
        for (const QString &x : p.split(' ', Qt::SkipEmptyParts)) if (const QString b = bare(x); !b.isEmpty()) w << b;
        parts << w.join(' ');
    }
    if (t.sure < .92f && (stock.contains(words.join(' ')) || std::all_of(parts.begin(), parts.end(), [](const QString &p) { return stock.contains(p); }))) return drop();
    const float need = .6f + (t.snrDb < 6 ? .2f : 0) + (words.size() < 4 ? .1f : 0);
    if (t.sure < need - .15f) return drop();
    t.doubtful = t.sure < need;
}

QString voice::withCalls(const QString &text, QStringList *calls, const std::function<bool(const QString &)> &known)
{
    const QStringList words = text.split(' ', Qt::SkipEmptyParts);
    QStringList parts;
    for (const QString &w : words) parts << spelled(w);
    // "Alpha number three"
    for (qsizetype i = 1; i + 1 < words.size(); ++i)
        if (bare(words[i]) == "number" && !parts[i - 1].isEmpty() && !parts[i + 1].isEmpty()) parts[i] = " ";

    // "Whiskey Bravo 9, Whiskey Bravo 9" is part of a call said twice, not WB9WB.
    const auto saidTwice = [&parts](qsizetype at, qsizetype n) {
        for (qsizetype p = 2; p < n; ++p) {
            qsizetype from = at, to = at + p;               // parts[from, to) come again every p
            while (to < parts.size() && !parts[to].isEmpty() && parts[to] == parts[to - p]) ++to;
            while (from > 0 && !parts[from - 1].isEmpty() && parts[from - 1] == parts[from - 1 + p]) --from;
            if (to >= at + n && to - from >= 2 * p) return true;
        }
        return false;
    };

    struct Found { qsizetype at, n; QString call; double score; };
    QList<Found> all;
    QHash<QString, int> times;
    for (qsizetype i = 0; i < words.size(); ++i) {
        QString s;
        for (qsizetype j = i; j < words.size() && !parts[j].isEmpty() && s.size() <= 10; ++j) {
            s += parts[j].trimmed();
            if (parts[j] == " " || parts[i] == " " || !CallTracker::looksLikeCall(s)) continue;
            static const QRegularExpression suffix("[0-9][A-Z]{1,3}(/.*)?$"), digit("[0-9]$");
            if (!suffix.match(s).hasMatch() || (s.contains('/') && s.section('/', 0, 0).size() < 3) || saidTwice(i, j - i + 1)) continue;
            all.push_back({i, j - i + 1, s, 0});
            ++times[s];
        }
    }
    for (Found &f : all) {
        const QChar end = words[f.at + f.n - 1].back();
        f.score = double(f.call.section('/', 0, 0).size()) + 3 * (times[f.call] - 1) + (end.isPunct() && end != '-' ? 1 : 0)
                  + (known && known(f.call) ? 10 : 0) + (f.call.contains('/') ? 2 : 0);
        // A lone letter or two left over is more likely the rest of the suffix.
        if (const qsizetype next = f.at + f.n; next < words.size() && !parts[next].isEmpty() && parts[next].size() == 1 && parts[next][0].isLetter()
                                               && !end.isPunct()) f.score -= 2;
    }
    std::stable_sort(all.begin(), all.end(), [](const Found &a, const Found &b) { return a.score > b.score; });
    QList<Found> kept;
    static const QRegularExpression cutShort("[0-9][A-Z](/|$)");
    for (const Found &f : all)
        // One letter at the end is mostly a call that was cut short.
        if ((f.call.size() >= 4 && !cutShort.match(f.call).hasMatch()) || (known && known(f.call)))
            if (std::none_of(kept.begin(), kept.end(), [&f](const Found &k) { return f.at < k.at + k.n && k.at < f.at + f.n; })) kept.push_back(f);
    std::sort(kept.begin(), kept.end(), [](const Found &a, const Found &b) { return a.at < b.at; });

    QStringList out;
    QString last;
    qsizetype lastEnd = -1, i = 0;
    for (const Found &f : kept) {
        while (i < f.at) out << words[i++];
        i = f.at + f.n;
        static const QRegularExpression after("[^\\w]+$");
        const QString tail = after.match(words[i - 1]).captured();
        if (f.call == last && lastEnd == f.at) {        // said once in letters and once in words
            out.back() = f.call + tail;
        } else {
            out << f.call + tail;
        }
        if (calls && !calls->contains(f.call)) *calls << f.call;
        last = f.call;
        lastEnd = i;
    }
    while (i < words.size()) out << words[i++];
    return out.join(' ');
}
