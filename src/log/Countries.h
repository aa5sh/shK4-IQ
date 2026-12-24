#pragma once
#include <QByteArray>
#include <QHash>
#include <QString>

// Which DXCC entity a callsign belongs to, from AD1C's country file (cty.csv).
class Countries {
public:
    Countries();                                // starts with the file that came with the app
    bool load(const QByteArray &csv);
    int find(const QString &call) const;        // DXCC number, 0 = none or not known
    QString name(int dxcc) const { return m_names.value(dxcc); }
private:
    int byPrefix(const QString &call) const;
    QHash<QString, int> m_calls, m_prefixes;
    QHash<int, QString> m_names;
};
