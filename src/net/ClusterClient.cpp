#include "net/ClusterClient.h"
#include <QDateTime>
#include <QRegularExpression>
#include <QTimeZone>
#include <algorithm>
#include <utility>

namespace {
constexpr int kFirstRetry = 15000, kLastRetry = 10 * 60000;
constexpr int kAskAfter = 2500, kAnswer = 20000;        // when it has said its welcome
constexpr int kSilence = 20 * 60000;        // a dead link; even a quiet cluster says something sooner

// The last time it was as late as "1234Z" says; now if it does not say.
qint64 timeOf(const QByteArray &text, qint64 now)
{
    static const QRegularExpression form("([01]\\d|2[0-3])([0-5]\\d)Z");
    const auto m = form.match(QString::fromLatin1(text));
    if (!m.hasMatch()) return now;
    constexpr qint64 day = 24 * 3600000;
    const qint64 at = now - now % day + (m.captured(1).toInt() * 60 + m.captured(2).toInt()) * 60000LL;
    return at <= now ? at : at - now < 10 * 60000 ? now : at - day;     // clocks differ a little
}
}

ClusterClient::ClusterClient(const ClusterNode &node, const QString &login, const QString &ask, QObject *parent)
    : QObject(parent), m_name(node.name), m_login(login), m_ask(ask.trimmed())
{
    m_host = node.address.section(':', 0, 0).trimmed().toLower();
    m_port = quint16(node.address.section(':', 1).trimmed().toUInt());
    m_retry.setSingleShot(true);
    m_silence.setSingleShot(true);
    m_silence.setInterval(kSilence);
    m_askTimer.setSingleShot(true);
    connect(&m_askTimer, &QTimer::timeout, this, &ClusterClient::askForHistory);
    connect(&m_retry, &QTimer::timeout, this, &ClusterClient::open);
    connect(&m_silence, &QTimer::timeout, this, [this] { m_socket.abort(); lost(tr("no answer")); });
    connect(&m_socket, &QTcpSocket::readyRead, this, &ClusterClient::read);
    connect(&m_socket, &QTcpSocket::connected, this, [this] {
        m_socket.setSocketOption(QAbstractSocket::KeepAliveOption, 1);
        m_status = tr("Logging in");
        emit statusChanged();
    });
    connect(&m_socket, &QTcpSocket::errorOccurred, this, [this] { lost(m_socket.errorString()); });
}

ClusterClient::~ClusterClient()
{
    stop();
    m_socket.disconnect(this);          // closing it must not call back
}

bool ClusterClient::validAddress(const QString &address)
{
    static const QRegularExpression form("^[A-Za-z0-9.\\-]+:(\\d{1,5})$");
    const auto m = form.match(address.trimmed());
    return m.hasMatch() && m.captured(1).toInt() > 0 && m.captured(1).toInt() < 65536;
}

void ClusterClient::start()
{
    m_running = true;
    m_delay = kFirstRetry;
    open();
}

void ClusterClient::stop()
{
    m_running = false;
    m_retry.stop();
    m_silence.stop();
    m_askTimer.stop();
    if (m_loggedIn) {
        m_socket.write("bye\r\n");
        m_socket.flush();
    }
    m_loggedIn = false;
    m_socket.disconnectFromHost();
}

void ClusterClient::open()
{
    m_input.clear();
    m_loggedIn = false;
    m_telnet = 0;
    m_status = tr("Connecting");
    m_silence.start();
    m_socket.abort();
    m_socket.connectToHost(m_host, m_port);
    emit statusChanged();
}

void ClusterClient::lost(const QString &why)
{
    if (!m_running || m_retry.isActive()) return;
    // Wait longer each time, so that two programs using one login do not keep evicting each other.
    m_loggedIn = false;
    m_silence.stop();
    m_askTimer.stop();
    m_retry.start(m_delay);
    m_status = tr("Off: %1; trying again in %2 s").arg(why).arg(m_delay / 1000);
    m_delay = std::min(2 * m_delay, kLastRetry);
    emit statusChanged();
}

QString ClusterClient::status() const
{
    return m_loggedIn ? tr("Connected, %1 spots").arg(m_spots) : m_status;
}

void ClusterClient::send(const QByteArray &command)
{
    if (m_loggedIn) m_socket.write(command + "\r\n");
}

void ClusterClient::read()
{
    m_silence.start();
    for (const char ch : m_socket.readAll()) {
        const auto c = uchar(ch);
        // Telnet negotiation: 255, a command, and an option for 251 to 254.
        if (m_telnet == 1) { m_telnet = c >= 251 && c <= 254 ? 2 : 0; continue; }
        if (m_telnet == 2) { m_telnet = 0; continue; }
        if (c == 255) { m_telnet = 1; continue; }
        if (c == '\n' || c == '\r') {
            if (!m_input.isEmpty()) handle(std::exchange(m_input, {}));
        } else if (c >= 32 && c != 127 && m_input.size() < 2000) {
            m_input += ch;
        }
    }
    if (!m_loggedIn && answerPrompt(m_input)) m_input.clear();      // a prompt has no line end
}

bool ClusterClient::answerPrompt(const QByteArray &text)
{
    const QByteArray t = text.trimmed().toLower();
    if (!t.endsWith(':') || !(t.contains("login") || t.contains("call"))) return false;
    m_socket.write(m_login.toLatin1() + "\r\n");
    m_loggedIn = true;
    m_spots = 0;
    m_answers = 0;
    m_answerUntil = 0;
    m_askedAgain = false;
    if (takesCommands() && !m_ask.isEmpty()) m_askTimer.start(kAskAfter);
    emit statusChanged();
    return true;
}

void ClusterClient::askForHistory()
{
    QString ask = m_ask;
    if (m_answerUntil) {
        if (m_answers || m_askedAgain) return;
        // Some cluster programs want sh/dx 100, not sh/dx/100.
        m_askedAgain = true;
        ask.replace("dx/", "dx ", Qt::CaseInsensitive);
        if (ask == m_ask) return;
    }
    m_answerUntil = QDateTime::currentMSecsSinceEpoch() + kAnswer;
    send(ask.toLatin1());
    if (!m_askedAgain) m_askTimer.start(8000);
}

void ClusterClient::handle(const QByteArray &line)
{
    if (!m_loggedIn) {
        answerPrompt(line);
        return;
    }
    ClusterSpot s;
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    const bool answering = now < m_answerUntil;
    if (answering && parseHistory(line, s)) {
        ++m_answers;
        emit spotReceived(s);
    } else if (parse(line, s)) {
        // Some answer sh/dx with lines like any other, but for the time.
        if (const qint64 at = timeOf(line.right(8), now); answering && now - at > 3 * 60000) {
            s.history = true;
            s.heardMs = at;
            ++m_answers;
        }
        m_delay = kFirstRetry;              // it works
        ++m_spots;
        emit spotReceived(s);
        if (m_spots % 10 == 1) emit statusChanged();
    } else {
        emit lineReceived(line);
    }
}

bool ClusterClient::parseHistory(const QByteArray &line, ClusterSpot &s)
{
    static const QRegularExpression form("^\\s*(\\d+(?:\\.\\d+)?)\\s+([A-Z0-9/]+)\\s+(\\d{1,2})-([A-Z]{3})-(\\d{4})\\s+(\\d{2})(\\d{2})Z\\s*(.*?)\\s*<([A-Z0-9/#\\-]+)>",
                                         QRegularExpression::CaseInsensitiveOption);
    const auto m = form.match(QString::fromUtf8(line));
    if (!m.hasMatch()) return false;
    static const QString months = "JANFEBMARAPRMAYJUNJULAUGSEPOCTNOVDEC";
    const QDateTime t(QDate(m.captured(5).toInt(), int(months.indexOf(m.captured(4).toUpper())) / 3 + 1, m.captured(3).toInt()),
                      QTime(m.captured(6).toInt(), m.captured(7).toInt()), QTimeZone::utc());
    if (!t.isValid()) return false;
    s.hz = qRound64(m.captured(1).toDouble() * 1000);
    s.call = m.captured(2).toUpper();
    s.comment = m.captured(8);
    s.spotter = m.captured(9).toUpper();
    s.skimmer = s.spotter.endsWith('#');
    s.history = true;
    s.heardMs = std::min(t.toMSecsSinceEpoch(), QDateTime::currentMSecsSinceEpoch());
    s.line = line;
    return s.hz > 0;
}

bool ClusterClient::parse(const QByteArray &line, ClusterSpot &s)
{
    static const QRegularExpression form("^DX de\\s+([A-Z0-9/#\\-]+)\\s*:\\s*(\\d+(?:\\.\\d+)?)\\s+([A-Z0-9/]+)\\s+(.*?)\\s*(\\d{4})Z",
                                         QRegularExpression::CaseInsensitiveOption);
    const auto m = form.match(QString::fromUtf8(line));
    if (!m.hasMatch()) return false;
    s.spotter = m.captured(1).toUpper();
    s.hz = qRound64(m.captured(2).toDouble() * 1000);
    s.call = m.captured(3).toUpper();
    s.comment = m.captured(4);
    s.skimmer = s.spotter.endsWith('#');
    s.heardMs = QDateTime::currentMSecsSinceEpoch();
    s.line = line;
    return s.hz > 0;
}
