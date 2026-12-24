#include "net/CatClient.h"
#include <algorithm>

QString RadioState::modeName(int mode)
{
    static const char *names[] = {"—", "LSB", "USB", "CW", "FM", "AM", "DATA", "CW-R", "—", "DATA-R"};
    return QString::fromUtf8(mode >= 0 && mode <= 9 ? names[mode] : "—");
}

QString RadioState::sUnits(double dbm)
{
    const double over = dbm + 73;
    if (over >= 3) return QStringLiteral("S9+%1").arg(qRound(over));
    return QStringLiteral("S%1").arg(std::clamp(qRound(9 + over / 6), 0, 9));
}

std::optional<std::pair<int, int>> RadioState::passband(int i) const
{
    const VfoState &v = vfo[i];
    if (!v.hz || !v.bandwidthHz) return {};
    const int half = v.bandwidthHz / 2;
    int middle = 0;
    switch (v.mode) {
    case 4: case 5: return std::pair{-half, half};
    case 2: case 6: middle = v.pitchHz; break;
    case 1: case 9: middle = -v.pitchHz; break;
    // In CW the VFO reads the carrier, which is heard at the sidetone pitch.
    case 3: middle = v.pitchHz - cwPitchHz; break;
    case 7: middle = cwPitchHz - v.pitchHz; break;
    default: return {};
    }
    const bool cw = v.mode == 3 || v.mode == 7;
    if (!v.pitchHz || (cw && !cwPitchHz)) return {};
    return std::pair{middle - half, middle + half};
}

bool RadioState::apply(const QByteArray &r)
{
    // [#]<letters>[$]<value>, where $ selects VFO B / SUB.
    qsizetype n = r.startsWith('#');
    while (n < r.size() && r[n] >= 'A' && r[n] <= 'Z') ++n;
    const QByteArray cmd = r.left(n);
    const int sub = n < r.size() && r[n] == '$';
    const QByteArray arg = r.mid(n + sub);
    bool ok = false;
    const qint64 value = arg.trimmed().toLongLong(&ok);
    if (!ok) return false;
    VfoState &v = vfo[sub];

    if (cmd == "FA") vfo[0].hz = value;
    else if (cmd == "FB") vfo[1].hz = value;
    else if (cmd == "MD") v.mode = int(value);
    else if (cmd == "BW") v.bandwidthHz = int(value) * 10;
    // "IS0150" is the K4 form, in 10 Hz units, and "IS 1500" the K3 form, in Hz.
    // A K4 has been seen to answer with the space but in 10 Hz units, so go by
    // size as well: no K4 filter is centered above 3 kHz.
    else if (cmd == "IS") v.pitchHz = int(value) * (arg.startsWith(' ') && value > 300 ? 1 : 10);
    else if (cmd == "RT") v.rit = value != 0;
    else if (cmd == "RO") v.ritHz = int(value);
    else if (cmd == "CW") cwPitchHz = int(value) * 10;
    else if (cmd == "SMH") v.dbm = int(value);
    else if (cmd == "SB") subOn = value != 0;
    else if (cmd == "#DPM") panadapters = int(value);
    else if (cmd == "VT") {             // the step as a power of ten, then the mode it is for
        const int power = arg.isEmpty() ? -1 : arg[0] - '0';
        if (power < 0 || power > 5) return false;
        v.stepHz = 1;
        for (int i = 0; i < power; ++i) v.stepHz *= 10;
    }
    else if (cmd == "TQ") transmitting = value != 0;
    else return false;
    return true;
}

CatClient::CatClient(QObject *parent) : QObject(parent)
{
    m_poll.setInterval(100);
    m_retry.setSingleShot(true);
    m_retry.setInterval(3000);
    connect(&m_poll, &QTimer::timeout, this, &CatClient::poll);
    connect(&m_retry, &QTimer::timeout, this, &CatClient::open);
    connect(&m_socket, &QTcpSocket::readyRead, this, &CatClient::onReadyRead);
    connect(&m_socket, &QTcpSocket::connected, this, [this] {
        m_socket.setSocketOption(QAbstractSocket::LowDelayOption, 1);
        m_tick = 0;
        m_awaiting = false;
        m_sinceReply.start();
        m_poll.start();
        poll();
    });
    auto lost = [this] {
        if (!m_running) return;
        m_poll.stop();
        setOnline(false, tr("CAT: %1").arg(m_socket.errorString()));
        m_retry.start();
    };
    connect(&m_socket, &QTcpSocket::errorOccurred, this, lost);
    connect(&m_socket, &QTcpSocket::disconnected, this, lost);
}

// The socket signals "disconnected" as it is destroyed, after the timers are gone.
CatClient::~CatClient() { m_socket.disconnect(this); }

void CatClient::start(const QString &host, quint16 port)
{
    stop();
    m_host = host;
    m_port = port;
    m_running = true;
    open();
}

void CatClient::stop()
{
    m_running = false;
    m_poll.stop();
    m_retry.stop();
    m_socket.abort();
    m_state = {};
    setOnline(false, tr("CAT off"));
}

void CatClient::open()
{
    m_socket.abort();
    m_retry.stop();             // abort() may have re-armed it
    m_buffer.clear();
    m_socket.connectToHost(m_host, m_port);
}

void CatClient::poll()
{
    if (m_sinceReply.elapsed() > 4000) {
        m_poll.stop();
        setOnline(false, tr("CAT: no answer"));
        open();
        return;
    }
    // One request in flight at a time, so a slow link never builds a backlog.
    if (m_awaiting && m_sincePoll.elapsed() < 1000) return;
    QByteArray q = "FA;FB;";
    if (m_tick++ % 5 == 0)
        q += "SB;#DPM;MD;MD$;BW;BW$;IS;IS$;CW;VT;VT$;";
    q += "RT;RO;SMH;";
    if (m_state.subOn) q += "RT$;RO$;SMH$;";
    q += "TQ;";                 // its reply marks the end of the batch
    m_socket.write(q);
    m_awaiting = true;
    m_sincePoll.start();
}

void CatClient::onReadyRead()
{
    m_buffer += m_socket.readAll();
    const RadioState before = m_state;
    qsizetype end;
    while ((end = m_buffer.indexOf(';')) >= 0) {
        const QByteArray r = m_buffer.left(end);
        m_buffer.remove(0, end + 1);
        if (!m_state.apply(r)) continue;
        if (r.startsWith("IS")) m_raw[r.startsWith("IS$")] = r;
        m_sinceReply.start();
        if (r.startsWith("TQ")) m_awaiting = false;
        if (!m_online) setOnline(true, tr("CAT connected"));
    }
    if (m_buffer.size() > 4096) m_buffer.clear();
    if (!(m_state == before)) emit stateChanged(m_state);
}

bool CatClient::tune(int i, qint64 hz)
{
    if (!m_online || m_state.transmitting || hz < 100000 || hz > 54000000) return false;
    m_socket.write((i ? "FB" : "FA") + QByteArray::number(hz).rightJustified(11, '0') + ';');
    return true;
}

bool CatClient::showSub(bool on)
{
    if (!m_online || m_state.transmitting) return false;
    m_socket.write(on ? "SB1;#DPM2;SB;#DPM;" : "SB0;#DPM0;SB;#DPM;");
    return true;
}

void CatClient::setOnline(bool online, const QString &message)
{
    m_online = online;
    if (!online) m_state = {};
    emit onlineChanged(online, message);
    if (!online) emit stateChanged(m_state);
}
