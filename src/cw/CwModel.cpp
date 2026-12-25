#include "cw/CwModel.h"
#include <QCryptographicHash>
#include <QDir>
#include <QFileInfo>
#include <QNetworkReply>
#include <QStandardPaths>
#include <algorithm>

namespace {
// The only published revision, pinned by commit. Same file and hash as shDigital.
constexpr auto kUrl = "https://raw.githubusercontent.com/e04/deepcw-engine/9185d5da7d2344393d4e28352cd66c21ed83cad6/model.onnx";
constexpr auto kSha256 = "ef120799457bca042d4690944f0faf93268eb4654e7f50f28784ad63bdc1fe02";
constexpr qint64 kBytes = 15139839;
}

QString CwModel::path()
{
    return QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) + "/models/deepcw-9185d5da.onnx";
}

bool CwModel::verify(const QString &file)
{
    QFile f(file);
    if (f.size() != kBytes || !f.open(QIODevice::ReadOnly)) return false;
    QCryptographicHash hash(QCryptographicHash::Sha256);
    return hash.addData(&f) && hash.result().toHex() == kSha256;
}

void CwModel::ensure()
{
    if (m_reply) return;
    if (verify(path())) {
        emit ready(path());
        return;
    }
    QDir().mkpath(QFileInfo(path()).path());
    m_part = std::make_unique<QFile>(path() + ".part");
    if (!m_part->open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        emit failed(tr("Cannot write %1").arg(m_part->fileName()));
        return;
    }
    QNetworkRequest request{QUrl(kUrl)};
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
    request.setTransferTimeout(30000);
    m_reply = m_network.get(request);
    connect(m_reply, &QNetworkReply::readyRead, this, [this, r = m_reply.data()] {
        m_part->write(r->readAll());
        emit progress(int(std::min<qint64>(100, 100 * m_part->size() / kBytes)));
        if (m_part->size() > kBytes) r->abort();
    });
    connect(m_reply, &QNetworkReply::finished, this, [this, r = m_reply.data()] { finished(r); });
}

void CwModel::finished(QNetworkReply *reply)
{
    m_reply = nullptr;
    reply->deleteLater();
    m_part->write(reply->readAll());
    m_part->close();
    const QString part = m_part->fileName();
    if (reply->error() != QNetworkReply::NoError) {
        QFile::remove(part);
        emit failed(tr("The DeepCW model did not download: %1").arg(reply->errorString()));
        return;
    }
    if (!verify(part)) {
        QFile::remove(part);
        emit failed(tr("The downloaded DeepCW model is damaged"));
        return;
    }
    QFile::remove(path());
    if (!QFile::rename(part, path())) {
        emit failed(tr("Cannot write %1").arg(path()));
        return;
    }
    emit ready(path());
}
