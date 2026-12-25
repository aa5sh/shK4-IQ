// Adapted from shDigital (GPL-3.0-or-later).
#include "cw/SuperCheckPartial.h"
#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QNetworkReply>
#include <QSaveFile>
#include <QStandardPaths>
#include <algorithm>
#include <utility>

QString SuperCheckPartial::path()
{
    return QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) + "/MASTER.SCP";
}

bool SuperCheckPartial::load(const QByteArray &data)
{
    QSet<QString> calls;
    for (const QByteArray &raw : data.split('\n')) {
        const QByteArray line = raw.trimmed();
        // Comments start with '#', and "!!Order" lines describe the file.
        if (line.isEmpty() || line.size() > 15 || line[0] == '#' || line[0] == '!') continue;
        if (std::all_of(line.begin(), line.end(), [](char c) {
                return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '/'; }))
            calls.insert(QString::fromLatin1(line).toUpper());
    }
    if (calls.size() < 1000) return false;      // the real one has tens of thousands
    m_calls = std::move(calls);
    emit changed();
    return true;
}

bool SuperCheckPartial::contains(const QString &call) const
{
    if (call.isEmpty()) return false;
    if (m_calls.contains(call)) return true;
    QString base;                               // the longest part of G/AA5SH/P
    for (const QString &part : call.split('/')) if (part.size() > base.size()) base = part;
    return base != call && m_calls.contains(base);
}

void SuperCheckPartial::ensure()
{
    const QFileInfo saved(path());
    if (m_calls.isEmpty())
        if (QFile f(path()); f.open(QIODevice::ReadOnly)) load(f.readAll());
    if (m_calls.isEmpty() || saved.lastModified().daysTo(QDateTime::currentDateTime()) >= 7) download();
}

void SuperCheckPartial::download()
{
    if (std::exchange(m_asked, true)) return;
    QNetworkRequest request(QUrl("https://www.supercheckpartial.com/MASTER.SCP"));
    request.setTransferTimeout(30000);
    QNetworkReply *reply = m_network.get(request);
    connect(reply, &QNetworkReply::finished, this, [this, reply] {
        reply->deleteLater();
        const QByteArray data = reply->readAll();
        if (reply->error() != QNetworkReply::NoError || !load(data)) return;    // the skimmer works without it
        QDir().mkpath(QFileInfo(path()).path());
        if (QSaveFile f(path()); f.open(QIODevice::WriteOnly) && f.write(data) == data.size()) f.commit();
    });
}
