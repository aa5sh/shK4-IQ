#pragma once
#include <QNetworkAccessManager>
#include <QObject>
#include <QSet>

// The Super Check Partial database: callsigns active in contests. A match is
// good evidence of a correct copy. A miss proves nothing; many stations are not listed.
class SuperCheckPartial : public QObject {
    Q_OBJECT
public:
    using QObject::QObject;
    static QString path();
    void ensure();                              // loads the saved list, and renews it weekly
    bool contains(const QString &call) const;   // also with a portable designator
    bool load(const QByteArray &data);
    qsizetype size() const { return m_calls.size(); }
signals:
    void changed();
private:
    void download();
    QNetworkAccessManager m_network;
    QSet<QString> m_calls;
    bool m_asked = false;                       // one download attempt per run
};
