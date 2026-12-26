#pragma once
#include "log/Countries.h"
#include "net/SpotFilter.h"
#include <QHash>
#include <QNetworkAccessManager>
#include <QObject>
#include <QTimer>
#include <atomic>
#include <memory>
#include <thread>

// What a contact with a station would add to the log.
struct Need {
    QString country;
    bool newCountry = false, newBand = false, newMode = false;
    explicit operator bool() const { return newCountry || newBand || newMode; }
    QString text(qint64 hz, SpotMode mode) const;       // "new country, Bouvet"
    QString what(qint64 hz, SpotMode mode) const;       // "country", "17m" or "voice"
    QString mark(qint64 hz, SpotMode mode) const;       // "new 17m", short enough for the spectrum
};

// The countries, bands and modes in the station's log. Reads QLog's own database, or a log
// exported as ADIF (.adi or .adx), never writes to it, and reads it again when it changes.
class LogBook : public QObject {
    Q_OBJECT
public:
    explicit LogBook(QObject *parent = nullptr);
    ~LogBook() override;
    void setFile(const QString &path, bool confirmedOnly);      // empty for none
    void refreshCountries();                    // a newer country file, weekly
    Need need(const QString &call, qint64 hz, SpotMode mode) const;
    QString countryOf(const QString &call) const { return m_countries.name(m_countries.find(call)); }
    std::optional<GeoPoint> whereIs(const QString &call) const { return m_countries.where(call); }
    bool isLoaded() const { return m_log && m_log->contacts > 0; }
    QString status() const { return m_status; }
    static QString suggestedFolder();           // where QLog keeps its log, if it does
    // Of QLog's dated backups the newest one in the same folder, else the file itself.
    static QString newest(const QString &path);
signals:
    void changed();
private:
    struct Slots { quint32 bands = 0, modes = 0; };
    struct Log {
        QHash<int, Slots> worked, confirmed;
        int contacts = 0;
        QString problem;
        void add(const Countries &c, const QHash<QByteArray, QString> &fields);
    };
    static void readAdi(const QByteArray &data, Log &log, const Countries &c, const std::atomic<bool> &stop);
    static void readAdx(QIODevice &in, Log &log, const Countries &c, const std::atomic<bool> &stop);
    static void readQLog(const QString &path, Log &log, const Countries &c, const std::atomic<bool> &stop);
    static QString stamp(const QString &path);
    void check();
    void loaded(std::shared_ptr<Log> log);
    Countries m_countries;
    QNetworkAccessManager m_network;
    std::shared_ptr<Log> m_log;
    std::thread m_reader;
    std::atomic<bool> m_stop = false;
    bool m_reading = false, m_confirmedOnly = false, m_asked = false;
    QString m_path, m_stamp, m_status;
    QTimer m_timer;
};
