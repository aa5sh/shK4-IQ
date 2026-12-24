#pragma once
#include <QMap>
#include <QString>

// Reads the running text of one signal and works out who is sending.
class CallTracker {
public:
    void feed(const QString &text);     // any split; words end at spaces
    QString call() const { return m_call; }
    bool callingCq() const { return m_cq; }
    static bool looksLikeCall(const QString &word);
private:
    void word(QString w);
    QString m_partial, m_previous, m_call;
    QMap<QString, double> m_score;
    bool m_cq = false;
    int m_sinceCq = 1000;               // words
};
