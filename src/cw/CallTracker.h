#pragma once
#include <QMap>
#include <QString>

// Reads the running text of one signal and works out who is sending.
class CallTracker {
public:
    void feed(const QString &text);     // any split; words end at spaces
    QString call() const { return m_call; }
    // The station named by call() sent "CQ <anything> DE call", or the same without DE, not long ago.
    bool callingCq() const { return !m_call.isEmpty() && m_call == m_caller && m_sinceCq <= 25; }
    static bool looksLikeCall(const QString &word);
private:
    void word(QString w);
    QString m_partial, m_previous, m_call, m_caller;
    QMap<QString, double> m_score;
    bool m_cqOpen = false;              // a CQ whose sender has not been named yet
    int m_sinceCq = 1000;               // words
};
