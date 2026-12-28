#pragma once
#include <QJsonDocument>
#include <QJsonObject>
#include <QVersionNumber>

namespace ReleaseInfo {
inline QVersionNumber stableVersion(const QByteArray &json)
{
    const auto release = QJsonDocument::fromJson(json).object();
    if (release["draft"].toBool(true) || release["prerelease"].toBool(true)) return {};
    const QString tag = release["tag_name"].toString();
    if (!tag.startsWith('v')) return {};
    const auto version = QVersionNumber::fromString(tag.mid(1));
    if (version.segmentCount() != 3 || version.toString() != tag.mid(1)) return {};
    return version;
}

inline bool due(qint64 last, qint64 now)
{
    return last <= 0 || last > now || now - last >= 86400;
}
}
