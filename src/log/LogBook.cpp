#include "log/LogBook.h"
#include "net/Bands.h"
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QLocale>
#include <QNetworkReply>
#include <QSaveFile>
#include <QSqlDatabase>
#include <QSqlError>
#include <QSqlQuery>
#include <QStandardPaths>
#include <QXmlStreamReader>
#include <algorithm>
#include <utility>

namespace {
const char *const kFields[] = {"CALL", "BAND", "FREQ", "MODE", "DXCC", "QSL_RCVD", "LOTW_QSL_RCVD"};
bool isWanted(const QByteArray &name)
{
    return std::any_of(std::begin(kFields), std::end(kFields), [&](const char *f) { return name == f; });
}
QString countriesPath()
{
    return QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) + "/cty.csv";
}
QString bandName(qint64 hz)
{
    const int b = bandOf(hz);
    return b < 0 ? QString() : QString(kBands[b].name) + 'm';
}
QString modeName(SpotMode m)
{
    return m == SpotMode::Cw ? LogBook::tr("CW") : m == SpotMode::Voice ? LogBook::tr("voice") : LogBook::tr("digital");
}
}

QString Need::text(qint64 hz, SpotMode mode) const
{
    if (newCountry) return LogBook::tr("new country, %1").arg(country);
    if (newBand && newMode) return LogBook::tr("%1, new on %2 and in %3").arg(country, bandName(hz), modeName(mode));
    if (newBand) return LogBook::tr("%1, new on %2").arg(country, bandName(hz));
    if (newMode) return LogBook::tr("%1, new in %2").arg(country, modeName(mode));
    return {};
}

QString Need::what(qint64 hz, SpotMode mode) const
{
    return newCountry ? LogBook::tr("country") : newBand ? bandName(hz) : newMode ? modeName(mode) : QString();
}

QString Need::mark(qint64 hz, SpotMode mode) const
{
    return *this ? LogBook::tr("new %1").arg(what(hz, mode)) : QString();
}

LogBook::LogBook(QObject *parent) : QObject(parent)
{
    if (QFile f(countriesPath()); f.open(QIODevice::ReadOnly)) m_countries.load(f.readAll());
    m_timer.setInterval(30000);
    connect(&m_timer, &QTimer::timeout, this, &LogBook::check);
}

LogBook::~LogBook()
{
    m_stop = true;
    if (m_reader.joinable()) m_reader.join();
}

QString LogBook::suggestedFolder()
{
    for (const QString &d : QStandardPaths::standardLocations(QStandardPaths::GenericDataLocation))
        if (const QString q = d + "/hamradio/QLog"; QFileInfo::exists(q)) return q;
    return QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation);
}

QString LogBook::newest(const QString &path)
{
    const QFileInfo f(path);
    if (!f.fileName().startsWith("qlog_backup_")) return path;
    // Their names are dates.
    const QStringList all = f.dir().entryList({"qlog_backup_*.adx", "qlog_backup_*.adi", "qlog_backup_*.db"}, QDir::Files, QDir::Name);
    return all.isEmpty() ? path : f.dir().filePath(all.last());
}

QString LogBook::stamp(const QString &path)
{
    QString s = path;
    for (const QString &p : {path, path + "-wal"})      // where SQLite keeps what is new
        if (const QFileInfo f(p); f.exists()) s += QStringLiteral("|%1 %2").arg(f.size()).arg(f.lastModified().toMSecsSinceEpoch());
    return s;
}

void LogBook::setFile(const QString &path, bool confirmedOnly)
{
    const bool other = path != m_path;
    if (!other && confirmedOnly == m_confirmedOnly) return;
    m_path = path;
    m_confirmedOnly = confirmedOnly;
    if (other) {
        m_log.reset();
        m_stamp.clear();
        m_status.clear();
    }
    if (path.isEmpty()) {
        m_timer.stop();
    } else {
        m_timer.start();
        check();
    }
    emit changed();
}

void LogBook::check()
{
    if (m_reading || m_path.isEmpty()) return;
    const QString path = newest(m_path), now = stamp(path);
    if (now == m_stamp) return;
    m_stamp = now;
    m_reading = true;
    if (!m_log) m_status = tr("Reading the log…");
    if (m_reader.joinable()) m_reader.join();       // it has finished
    m_reader = std::thread([this, path, countries = m_countries] {
        auto log = std::make_shared<Log>();
        QFile f(path);
        if (!f.open(QIODevice::ReadOnly)) {
            log->problem = tr("Cannot read %1").arg(QFileInfo(path).fileName());
        } else if (const QByteArray start = f.peek(400); start.startsWith("SQLite format 3")) {
            readQLog(path, *log, countries, m_stop);
        } else if (start.contains("<?xml") || start.contains("<ADX")) {
            readAdx(f, *log, countries, m_stop);
        } else {
            readAdi(f.readAll(), *log, countries, m_stop);
        }
        if (log->problem.isEmpty() && !log->contacts) log->problem = tr("No contacts found in %1").arg(QFileInfo(path).fileName());
        if (!m_stop) QMetaObject::invokeMethod(this, [this, log, path] {
            m_reading = false;
            // Chosen another in the meantime?
            if (m_path.isEmpty() || newest(m_path) != path) return check();
            loaded(log);
        });
    });
}

void LogBook::loaded(std::shared_ptr<Log> log)
{
    if (!log->problem.isEmpty()) {
        m_status = log->problem;            // and keep what there was
        m_stamp.clear();                    // try again
    } else {
        m_log = log;
        m_status = tr("%1 contacts, %2 countries worked, %3 confirmed")
                       .arg(QLocale().toString(log->contacts)).arg(log->worked.size()).arg(log->confirmed.size());
    }
    emit changed();
}

Need LogBook::need(const QString &call, qint64 hz, SpotMode mode) const
{
    Need n;
    if (!isLoaded() || call.isEmpty()) return n;
    const int dxcc = m_countries.find(call);
    if (!dxcc) return n;
    n.country = m_countries.name(dxcc);
    const auto &log = m_confirmedOnly ? m_log->confirmed : m_log->worked;
    const auto i = log.constFind(dxcc);
    if (i == log.constEnd()) {
        n.newCountry = true;
        return n;
    }
    const int band = bandOf(hz);
    n.newBand = band >= 0 && !(i->bands >> band & 1);
    n.newMode = mode != SpotMode::Unknown && !(i->modes >> int(mode) & 1);
    return n;
}

void LogBook::Log::add(const Countries &c, const QHash<QByteArray, QString> &f)
{
    const QString call = f.value("CALL");
    if (call.isEmpty()) return;
    ++contacts;
    int dxcc = f.value("DXCC").toInt();
    if (!dxcc) dxcc = c.find(call);
    if (!dxcc) return;
    int band = -1;
    for (int i = 0; i < kBandCount; ++i)
        if (f.value("BAND").compare(QString(kBands[i].name) + 'm', Qt::CaseInsensitive) == 0) band = i;
    if (f.value("BAND").isEmpty()) band = bandOf(qRound64(f.value("FREQ").toDouble() * 1e6));
    const QString m = f.value("MODE").toUpper();
    static const QStringList voice{"SSB", "USB", "LSB", "AM", "FM", "PHONE", "DIGITALVOICE", "DSTAR", "C4FM", "DMR", "FUSION"};
    const SpotMode mode = m.isEmpty() ? SpotMode::Unknown : m == "CW" ? SpotMode::Cw : voice.contains(m) ? SpotMode::Voice : SpotMode::Digital;
    const auto put = [&](Slots &s) {
        if (band >= 0) s.bands |= 1u << band;
        if (mode != SpotMode::Unknown) s.modes |= 1u << int(mode);
    };
    put(worked[dxcc]);
    const auto yes = [&](const char *name) { const QString v = f.value(name).toUpper(); return v == "Y" || v == "V"; };
    if (yes("QSL_RCVD") || yes("LOTW_QSL_RCVD")) put(confirmed[dxcc]);      // as DXCC counts them; eQSL does not
}

void LogBook::readAdi(const QByteArray &d, Log &log, const Countries &c, const std::atomic<bool> &stop)
{
    QHash<QByteArray, QString> fields;
    for (qsizetype at = d.indexOf('<'); at >= 0 && !stop; at = d.indexOf('<', at)) {
        const qsizetype end = d.indexOf('>', at);
        if (end < 0) break;
        const QList<QByteArray> tag = d.mid(at + 1, end - at - 1).toUpper().split(':');     // name:length:type
        at = end + 1;
        if (tag[0] == "EOR") log.add(c, fields);
        if (tag[0] == "EOR" || tag[0] == "EOH") fields.clear();
        const qsizetype n = tag.size() > 1 ? tag[1].toLongLong() : 0;
        if (n <= 0 || n > d.size() - at) continue;
        if (isWanted(tag[0])) fields[tag[0]] = QString::fromUtf8(d.mid(at, n)).trimmed();
        at += n;
    }
}

void LogBook::readAdx(QIODevice &in, Log &log, const Countries &c, const std::atomic<bool> &stop)
{
    QXmlStreamReader x(&in);
    QHash<QByteArray, QString> fields;
    bool inRecord = false;
    while (!x.atEnd() && !stop) {
        x.readNext();
        const QByteArray name = x.name().toLatin1().toUpper();
        if (x.isStartElement() && name == "RECORD") {
            inRecord = true;
            fields.clear();
        } else if (x.isStartElement() && inRecord && isWanted(name)) {
            fields[name] = x.readElementText(QXmlStreamReader::SkipChildElements).trimmed();
        } else if (x.isEndElement() && name == "RECORD") {
            inRecord = false;
            log.add(c, fields);
        }
    }
    if (x.hasError() && !stop) log.problem = tr("The log is damaged or still being written: %1").arg(x.errorString());
}

void LogBook::readQLog(const QString &path, Log &log, const Countries &c, const std::atomic<bool> &stop)
{
    const QString name = "log";
    {
        QSqlDatabase db = QSqlDatabase::addDatabase("QSQLITE", name);
        db.setDatabaseName(path);
        db.setConnectOptions("QSQLITE_OPEN_READONLY;QSQLITE_BUSY_TIMEOUT=3000");
        QSqlQuery q(db);
        if (!db.open()) {
            log.problem = tr("Cannot open the log: %1").arg(db.lastError().text());
        } else {
            q = QSqlQuery(db);
            q.setForwardOnly(true);
            if (!q.exec("SELECT callsign, band, freq, mode, dxcc, qsl_rcvd, lotw_qsl_rcvd FROM contacts"))
                log.problem = tr("This is not a QLog log, or a version that is not known yet: %1").arg(q.lastError().text());
            QHash<QByteArray, QString> fields;
            while (log.problem.isEmpty() && q.next() && !stop) {
                for (int i = 0; i < int(std::size(kFields)); ++i) fields[kFields[i]] = q.value(i).toString().trimmed();
                log.add(c, fields);
            }
        }
    }
    QSqlDatabase::removeDatabase(name);
}

void LogBook::refreshCountries()
{
    const QFileInfo saved(countriesPath());
    if (m_path.isEmpty() || (saved.exists() && saved.lastModified().daysTo(QDateTime::currentDateTime()) < 7)) return;
    if (std::exchange(m_asked, true)) return;       // one attempt per run
    QNetworkRequest request(QUrl("https://www.country-files.com/bigcty/cty.csv"));
    request.setTransferTimeout(30000);
    QNetworkReply *reply = m_network.get(request);
    connect(reply, &QNetworkReply::finished, this, [this, reply] {
        reply->deleteLater();
        const QByteArray data = reply->readAll();
        if (reply->error() != QNetworkReply::NoError || !m_countries.load(data)) return;    // the old one still works
        QDir().mkpath(QFileInfo(countriesPath()).path());
        if (QSaveFile f(countriesPath()); f.open(QIODevice::WriteOnly) && f.write(data) == data.size()) f.commit();
        emit changed();
    });
}
