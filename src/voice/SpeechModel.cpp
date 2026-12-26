#include "voice/SpeechModel.h"
#include <QDir>
#include <QStandardPaths>
#include <QStorageInfo>
#include <algorithm>

SpeechModel::SpeechModel(QObject *parent) : QObject(parent), m_source(standard(kUsual)) {}

SpeechModel::Source SpeechModel::standard(Size size)
{
    // Pinned by commit.
    const QString from = "https://huggingface.co/ggerganov/whisper.cpp/resolve/5359861c739e955e79d9a303bcbc70fb988958b1/";
    const QString to = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) + "/models/whisper-";
    if (size == Small)
        return {QUrl(from + "ggml-small.en-q5_1.bin"), "bfdff4894dcb76bbf647d56263ea2a96645423f1669176f4844a1bf8e478ad30", 190098681, to + "small.en-q5_1.bin"};
    return {QUrl(from + "ggml-large-v3-turbo-q5_0.bin"), "394221709cd5ad1f40c46e6031ca61bce88931e6e088c188294c6d5a55ffa7e2", 574041195,
            to + "large-v3-turbo-q5_0.bin"};
}

void SpeechModel::download()
{
    if (m_reply) return;
    if (isThere()) {
        emit ready();
        return;
    }
    const QString folder = QFileInfo(m_source.path).path();
    QDir().mkpath(folder);
    m_part = std::make_unique<QFile>(m_source.path + ".part");
    if (!m_part->open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        emit failed(tr("Cannot write %1").arg(QDir::toNativeSeparators(m_part->fileName())));
        return;
    }
    if (const QStorageInfo disk(folder); disk.isValid() && disk.bytesAvailable() < m_source.bytes + 500'000'000) {
        m_part->remove();
        emit failed(tr("There is not enough room on the disk"));
        return;
    }
    m_hash.reset();
    m_full = false;
    QNetworkRequest request(m_source.url);
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
    request.setTransferTimeout(30000);
    m_reply = m_network.get(request);
    connect(m_reply, &QNetworkReply::readyRead, this, [this, r = m_reply.data()] { take(r); });
    connect(m_reply, &QNetworkReply::finished, this, [this, r = m_reply.data()] { finished(r); });
    emit progress(0);
}

void SpeechModel::take(QNetworkReply *r)
{
    const QByteArray data = r->readAll();
    m_hash.addData(data);
    m_full |= m_part->write(data) != data.size();
    emit progress(int(std::min<qint64>(100, 100 * m_part->size() / m_source.bytes)));
    if (m_full || m_part->size() > m_source.bytes) r->abort();
}

void SpeechModel::cancel()
{
    if (!m_reply) return;
    QNetworkReply *r = m_reply;
    m_reply = nullptr;
    r->disconnect(this);
    r->abort();
    r->deleteLater();
    m_part->remove();
}

void SpeechModel::finished(QNetworkReply *r)
{
    if (r->error() == QNetworkReply::NoError) {
        const QByteArray rest = r->readAll();
        m_hash.addData(rest);
        m_full |= m_part->write(rest) != rest.size();
    }
    m_reply = nullptr;
    r->deleteLater();
    m_full |= !m_part->flush();
    const bool good = m_part->size() == m_source.bytes && m_hash.result().toHex() == m_source.sha256;
    m_part->close();
    QString problem;
    if (m_full) problem = tr("The speech model could not be saved");
    else if (r->error() != QNetworkReply::NoError) problem = tr("The speech model did not download: %1").arg(r->errorString());
    else if (!good) problem = tr("The downloaded speech model is damaged");
    if (problem.isEmpty()) {
        QFile::remove(m_source.path);
        if (!m_part->rename(m_source.path)) problem = tr("Cannot write %1").arg(QDir::toNativeSeparators(m_source.path));
    }
    if (!problem.isEmpty()) {
        m_part->remove();
        emit failed(problem);
        return;
    }
    emit ready();
}
