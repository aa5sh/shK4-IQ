#pragma once
#include <QCryptographicHash>
#include <QFile>
#include <QFileInfo>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QObject>
#include <QPointer>
#include <QUrl>
#include <memory>

// A Whisper model: downloaded once, when asked to, and checked against a pinned SHA-256.
class SpeechModel : public QObject {
    Q_OBJECT
public:
    struct Source { QUrl url; QByteArray sha256; qint64 bytes; QString path; };
    enum Size { Large, Small };         // the best; several times faster, and worse
    static Source standard(Size size);
    // Only on a Mac does the graphics chip do the work.
#ifdef Q_OS_MACOS
    static constexpr Size kUsual = Large;
#else
    static constexpr Size kUsual = Small;
#endif
    explicit SpeechModel(QObject *parent = nullptr);
    ~SpeechModel() override { cancel(); }
    const Source &source() const { return m_source; }
    void setSource(const Source &s) { cancel(); m_source = s; }
    bool isThere() const { return QFileInfo(m_source.path).size() == m_source.bytes; }
    bool isDownloading() const { return m_reply; }
    void download();
    void cancel();
signals:
    void ready();
    void progress(int percent);
    void failed(const QString &message);
private:
    void take(QNetworkReply *r);
    void finished(QNetworkReply *r);
    Source m_source;
    QNetworkAccessManager m_network;
    QPointer<QNetworkReply> m_reply;
    std::unique_ptr<QFile> m_part;
    QCryptographicHash m_hash{QCryptographicHash::Sha256};
    bool m_full = false;                // the disk
};
