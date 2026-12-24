#pragma once
#include <QFile>
#include <QNetworkAccessManager>
#include <QObject>
#include <QPointer>
#include <memory>

class QNetworkReply;

// The DeepCW model file: downloaded once, checked against a pinned SHA-256.
class CwModel : public QObject {
    Q_OBJECT
public:
    using QObject::QObject;
    static QString path();
    void ensure();                              // answers with ready() or failed()
    static bool verify(const QString &file);
signals:
    void ready(const QString &path);
    void progress(int percent);
    void failed(const QString &message);
private:
    void finished(QNetworkReply *reply);
    QNetworkAccessManager m_network;
    QPointer<QNetworkReply> m_reply;
    std::unique_ptr<QFile> m_part;
};
