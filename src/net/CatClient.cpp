#include "net/CatClient.h"
#include "cw/BeaconMonitor.h"
#include <algorithm>
#include <cmath>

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

QString RadioState::antennaName(int n, bool both) const
{
    static const char *plain[] = {"ANT1", "ANT2", "ANT3", "RX1", "RX2"};
    if (n < 1 || n > 5) return QStringLiteral("—");
    const QString own = antennaNames[size_t(n - 1)], usual = plain[n - 1];
    return own.isEmpty() || own == usual ? usual : both ? QStringLiteral("%1 (%2)").arg(own, usual) : own;
}

QString RadioState::rxAntennaName(int ar, bool both) const
{
    return ar >= 5 && ar <= 7 ? antennaName(ar - 4, both) : ar == 4 ? antennaName(4, both) : ar == 1 ? antennaName(5, both)
         : ar == 2 ? antennaName(txAntenna, both) : ar == 3 ? QStringLiteral("XVTR") : QStringLiteral("—");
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

std::pair<int, int> RadioState::filterFor(int i, int low, int high) const
{
    const VfoState &v = vfo[i];
    const bool cw = v.mode == 3 || v.mode == 7;
    const auto step = [](int hz, int by) { return int(std::lround(double(hz) / by)) * by; };
    if (v.mode == 4 || v.mode == 5) return {std::clamp(step(2 * std::max(-low, high), 100), 1000, 15000), 0};
    const int width = std::clamp(step(high - low, cw ? 10 : 50), 50, 5000), middle = (low + high) / 2;
    const int pitch = v.mode == 3 ? cwPitchHz + middle : v.mode == 7 ? cwPitchHz - middle : v.mode == 1 || v.mode == 9 ? -middle : middle;
    return {width, std::clamp(step(pitch, 10), std::max(50, cw ? 0 : width / 2), 3000)};
}

bool RadioState::apply(const QByteArray &r)
{
    // [#]<letters>[$]<value>, where $ selects VFO B / SUB.
    qsizetype n = r.startsWith('#');
    while (n < r.size() && r[n] >= 'A' && r[n] <= 'Z') ++n;
    const QByteArray cmd = r.left(n);
    const int sub = n < r.size() && r[n] == '$';
    const QByteArray arg = r.mid(n + sub);
    FrontEnd &f = frontEnd[sub];
    if (cmd == "PC") {                  // PC050H. Without a letter it is the K3's form, which has no range.
        const char range = arg.size() == 4 ? arg[3] : 0;
        bool number = false;
        const int n = arg.left(3).toInt(&number);
        if (!number || (range != 'L' && range != 'H' && range != 'X')) return false;
        power = n;
        powerRange = range;
        return true;
    }
    if (cmd == "ACN") {                 // ACN1DIPOLE
        const int n = arg.isEmpty() ? 0 : arg[0] - '0';
        if (n < 1 || n > 5) return false;
        antennaNames[size_t(n - 1)] = QString::fromLatin1(arg.mid(1, 6)).trimmed();
        return true;
    }
    if (cmd == "OM") {                  // the letters are option modules, A in front the ATU
        const QByteArray modules = arg.trimmed();
        if (modules.isEmpty()) return false;
        atu = modules[0] == 'A';
        return true;
    }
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
    else if (cmd == "FT") split = value != 0;
    else if (cmd == "XT") xit = value != 0;
    else if (cmd == "TQ") transmitting = value != 0;
    else if (cmd == "TS") txTest = value != 0;
    else if (cmd == "KS") keyerWpm = int(value);
    else if (cmd == "PA" && arg.size() == 2) {          // which one, then whether it is on
        if (value / 10 > 0) f.preampKept = int(value / 10);
        f.preamp = value % 10 ? int(value / 10) : 0;
    }
    else if (cmd == "RA" && arg.size() == 3) {          // dB, then whether it is on
        if (value / 10 > 0) f.attenuatorKept = int(value / 10);
        f.attenuator = value % 10 ? int(value / 10) : 0;
    }
    else if (cmd == "GT") {             // 0 to 2, or from a K4 that answers like a K3, 002 fast and 004 slow
        if (arg.size() == 1) f.agc = int(value);
        else if (value == 2 || value == 4) f.agc = value == 2 ? 2 : 1;
        else return false;
    }
    else if (cmd == "AN") txAntenna = int(value);
    else if (cmd == "AR") f.antenna = int(value);
    else return false;
    return true;
}

CatClient::CatClient(QObject *parent) : QObject(parent)
{
    m_startup.setSingleShot(true);
    connect(&m_startup, &QTimer::timeout, this, [this] {
        setOnline(false, tr("CAT: no AI5 confirmation or incomplete radio state"));
        open();
    });
    // AI5 can be silent indefinitely. Neither a rejected setting nor the end of a
    // message can depend on another CAT packet arriving.
    m_expire.setSingleShot(true);
    m_expire.setTimerType(Qt::PreciseTimer);
    connect(&m_expire, &QTimer::timeout, this, [this] {
        const RadioState before = m_state;
        overlay();
        if (!(m_state == before)) emit stateChanged(m_state);
    });
    // AI5 may stay silent for unchanged settings. Ask once, only for missing
    // confirmations. A timeout must never authorize a transmission.
    m_readback.setSingleShot(true);
    connect(&m_readback, &QTimer::timeout, this, [this] {
        if (!m_online) return;
        for (auto it = m_pending.begin(); it != m_pending.end(); ++it) {
            if (!it->needsReadback) continue;
            m_socket.write(it.key() + ';');
            it->needsReadback = false;
        }
    });
    m_message.setSingleShot(true);
    connect(&m_message, &QTimer::timeout, this, [this] {
        const bool missed = !m_keyed && !m_stopped;
        if (missed && m_typed) stopSending();
        endSending(missed ? tr("No transmit confirmation from the K4. Check the radio.") : QString());
    });
    m_flush.setSingleShot(true);
    m_flush.setInterval(50);
    connect(&m_flush, &QTimer::timeout, this, &CatClient::flush);
    m_retry.setSingleShot(true);
    m_retry.setInterval(3000);
    connect(&m_retry, &QTimer::timeout, this, &CatClient::open);
    connect(&m_socket, &QTcpSocket::readyRead, this, &CatClient::onReadyRead);
    connect(&m_socket, &QTcpSocket::connected, this, [this] {
        m_socket.setSocketOption(QAbstractSocket::LowDelayOption, 1);
        m_socket.setSocketOption(QAbstractSocket::KeepAliveOption, 1);
        m_ai5 = m_haveTx = false;
        m_haveOffset[0] = m_haveOffset[1] = false;
        m_pending = {{"FT", {}}, {"XT", {}}, {"TS", {}}};
        m_startup.start(4000);
        // Subscribe before the snapshot so no changes are missed. SMH1 enables
        // automatic high-resolution meter reports. Confirm the per-client AI mode.
        m_socket.write("K41;AI5;SMH1;FA;FB;OM;ACN1;ACN2;ACN3;ACN4;ACN5;"
                       "SB;#DPM;FT;XT;MD;MD$;BW;BW$;IS;IS$;CW;VT;VT$;TS;KS;"
                       "PA;PA$;RA;RA$;GT;GT$;AN;AR;AR$;PCX;RT;RT$;RO;RO$;SMH;SMH$;TQ;AI;");
    });
    auto lost = [this] {
        if (!m_running) return;
        setOnline(false, tr("CAT: %1").arg(m_socket.errorString()));
        m_retry.start();
    };
    connect(&m_socket, &QTcpSocket::errorOccurred, this, lost);
    connect(&m_socket, &QTcpSocket::disconnected, this, lost);
}

// The socket signals "disconnected" as it is destroyed, after the timers are gone.
CatClient::~CatClient()
{
    m_socket.disconnect(this);
    silence();
}

void CatClient::silence()
{
    if (m_sending && stopSending()) settle();
}

void CatClient::settle()
{
    if (!m_online) return;
    flush();
    // Closing at once could drop the last command, so wait for the answer to one after it.
    const QSignalBlocker block(m_socket);
    m_socket.write("KY;");
    QByteArray heard;
    QElapsedTimer t;
    for (t.start(); t.elapsed() < 500 && !heard.contains("KY");) {
        if (!m_socket.waitForReadyRead(int(std::max<qint64>(1, 500 - t.elapsed())))) break;
        heard += m_socket.readAll();
    }
}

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
    silence();
    m_running = false;
    m_retry.stop();
    m_socket.abort();
    setOnline(false, tr("CAT off"));
}

void CatClient::open()
{
    m_socket.abort();
    m_retry.stop();             // abort() may have re-armed it
    m_buffer.clear();
    m_socket.connectToHost(m_host, m_port);
}

void CatClient::Timing::observe(double ms)
{
    if (pingMs >= 0) {
        const double change = std::abs(ms - pingMs);
        // Smooth the absolute change between consecutive probe round trips.
        jitterMs = jitterMs < 0 ? change : jitterMs + (change - jitterMs) / 8;
    }
    pingMs = ms;
}

void CatClient::requestTiming()
{
    if (!m_online) return;
    if (m_probe.isValid()) {
        if (m_probe.elapsed() <= 3000) return;
        m_timing = {};
        // TCP delivers a late reply sooner or later. Asking again now would credit it to
        // the new request, and a long stall would read as a short ping.
        if (m_probe.elapsed() <= 30000) return;
    }
    m_probe.start();
    m_socket.write("K4;");
}

void CatClient::onReadyRead()
{
    bool confirmed = false;
    m_buffer += m_socket.readAll();
    const RadioState before = m_state;
    qsizetype end;
    while ((end = m_buffer.indexOf(';')) >= 0) {
        const QByteArray r = m_buffer.left(end);
        m_buffer.remove(0, end + 1);
        if (r == "K41" && m_probe.isValid()) {
            m_timing.observe(double(m_probe.nsecsElapsed()) / 1e6);
            ++m_timingReplies;
            m_probe.invalidate();
            continue;
        }
        if (r == "AI5") { m_ai5 = true; continue; }
        if (!m_reported.apply(r)) continue;
        if (r.startsWith("RO")) {
            const int i = r.startsWith("RO$");
            if (!m_haveOffset[i]) confirmed = true;
            m_haveOffset[i] = true;
        }
        if (!m_pending.isEmpty()) {
            const int n = r.size() > 2 && r[2] == '$' ? 3 : 2;
            auto it = m_pending.find(r.left(n));
            if (it != m_pending.end() && (!it->expected || *it->expected == r.mid(n).toLongLong())) {
                m_pending.erase(it);
                confirmed = true;
            }
        }
        if (r.startsWith("IS")) m_raw[r.startsWith("IS$")] = r;
        if (r.startsWith("TQ")) {
            m_haveTx = true;
            if (m_reported.transmitting) discardChanges();
            followSending();
        }
    }
    if (m_buffer.size() > 4096) m_buffer.clear();
    if (!m_online && (!m_ai5 || !m_haveTx || !m_reported.vfo[0].hz)) return;
    overlay();
    if (!m_online) {
        m_startup.stop();
        setOnline(true, tr("CAT connected · AI5"));
    }
    if (!(m_state == before)) emit stateChanged(m_state);
    if (confirmed) emit confirmationChanged();
}

void CatClient::expect(const QByteArray &key, std::optional<qint64> value)
{
    m_pending.insert(key, Confirmation{value, value.has_value()});
    if (value) m_readback.start(1000);
    emit confirmationChanged();
}

bool CatClient::change(const QByteArray &key, const QByteArray &value)
{
    if (!send(key + value + ';')) return false;
    expect(key, value.toLongLong());
    return true;
}

bool CatClient::tune(int i, qint64 hz)
{
    if (!m_online || m_state.transmitting || hz < 100000 || hz > 54000000) return false;
    return change(i ? "FB" : "FA", QByteArray::number(hz).rightJustified(11, '0'));
}

bool CatClient::setCenter(int i, qint64 hz)
{
    return hz >= 100000 && hz <= 54000000 && send((i ? "FI$" : "FI") + QByteArray::number(hz).rightJustified(11, '0') + ';');
}

bool CatClient::send(const QByteArray &commands)
{
    if (!m_online || m_state.transmitting) return false;
    m_socket.write(commands);
    return true;
}

QString CatClient::cwText(const QString &text)
{
    // The marks are prosigns: ( KN, + AR, = BT, % AS, * SK, ! VE.
    static const QString kSent = QStringLiteral("ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789 .,?/-(+=%*!");
    QString s;
    for (const QChar c : text.toUpper()) if (kSent.contains(c)) s += c;
    return s.simplified();
}

bool CatClient::sendCw(const QString &text)
{
    const QString s = cwText(text);
    const int mode = m_state.vfo[m_state.txVfo()].mode;
    if (s.isEmpty() || s.size() > kMaxCwText || (mode != 3 && mode != 7)) return false;
    return transmit("KY " + s.toLatin1() + ';');
}

bool CatClient::typeCw(QChar c)
{
    // A single ordinary CW character, never CAT controls, macros or KY repeat.
    const int mode = m_state.vfo[m_state.txVfo()].mode;
    if (!m_online || messagesBlocked() || (mode != 3 && mode != 7)) return false;
    if (c != ' ' && (c.unicode() > 127 || cwText(QString(c)).isEmpty())) return false;
    const QByteArray command = "KY " + QString(c.toUpper()).toLatin1() + ';';
    if (!m_sending) return c != ' ' && transmit(command, true);

    // Only append to our own live keyboard send, even during the gap before
    // the first TQ report. Bound radio-side text without a local retry queue.
    if (!typingCw() || m_typed >= kMaxCwText) return false;
    if (m_socket.write(command) != command.size()) return false;
    ++m_typed;
    if (m_keyed && !m_state.transmitting) m_message.start(1500);
    return true;
}

bool CatClient::playVoice(int message)
{
    const int mode = m_state.vfo[m_state.txVfo()].mode;
    if (message < 1 || message > 8 || (mode != 1 && mode != 2 && mode != 4 && mode != 5)) return false;
    return transmit("PB" + QByteArray::number(message) + ';');
}

bool CatClient::stopSending()
{
    if (m_socket.state() != QAbstractSocket::ConnectedState) return false;
    // The end of a CW message, of a voice message, and of transmitting by whatever means.
    // In a data mode the K4 would send the @ instead.
    const int mode = m_state.vfo[m_state.txVfo()].mode;
    m_socket.write(mode == 3 || mode == 7 ? "KY @;PB0;RX;" : "PB0;RX;");
    m_stopped = true;
    m_socket.flush();
    return true;
}

QStringList CatClient::pendingSettings() const
{
    // Keep unanswered changes on the other VFO in case it becomes the
    // transmitter later. FT itself always blocks while split is unsettled.
    QStringList keys;
    const auto check = [&](const char *key, bool waiting = false) {
        if (waiting || m_pending.contains(key)) keys << QString::fromLatin1(key);
    };
    check("FT");
    check("XT");
    check("TS");
    check("TQ");
    const int tx = m_reported.txVfo();
    check(tx ? "FB" : "FA");
    check(tx ? "MD$" : "MD", m_reported.vfo[tx].mode != m_state.vfo[tx].mode);
    if (m_reported.xit)
        check(tx ? "RO$" : "RO", !m_haveOffset[tx] || m_wish[tx].sendOffset || m_reported.txHz() != m_state.txHz());
    return keys;
}

void CatClient::recheckSettings()
{
    if (!m_online || m_sending || m_reported.transmitting) return;
    // Only an explicit, disarmed recheck may accept different values. Leave
    // normal AI5 changes alone and never infer confirmation from silence.
    flush();
    m_readback.stop();
    m_pending.clear();
    QByteArray query;
    for (const auto key : {"FT", "XT", "TS", "FA", "FB", "MD", "MD$", "RO", "RO$", "TQ"}) {
        m_pending.insert(key, Confirmation{});
        query += QByteArray(key) + ';';
    }
    m_socket.write(query);
    emit confirmationChanged();
}

bool CatClient::beaconProtected() const
{
    // Check both the displayed offset and the one confirmed by the radio.
    if (m_stepping || !m_reported.txHz()) return true;
    for (const auto hz : beacons::kHz)
        if (m_state.txHz() == hz || m_reported.txHz() == hz) return true;
    return false;
}

bool CatClient::transmit(const QByteArray &command, bool keyboard)
{
    if (messagesBlocked()) return false;
    if (m_sending && !m_keyed) return false;            // the last one is yet to start
    if (m_flush.isActive()) flush();     // no delayed writes behind a message
    if (!send(command)) return false;
    m_typed = keyboard ? 1 : 0;
    m_keyed = m_stopped = false;
    m_message.start(3000);
    m_sending = true;
    emit sendingChanged(true, {});
    return true;
}

void CatClient::followSending()
{
    if (!m_sending) return;
    if (m_reported.transmitting) {
        m_keyed = true;
        m_message.stop();
    } else if (m_keyed || m_stopped) {
        m_message.start(1500);     // gaps between words can briefly return to receive
    }
}

void CatClient::endSending(const QString &problem)
{
    if (!m_sending) return;
    m_message.stop();
    m_sending = false;
    m_typed = 0;
    emit sendingChanged(false, problem);
}

bool CatClient::setTxTest(bool on) { return change("TS", on ? "1" : "0"); }
bool CatClient::setSplit(bool on) { return change("FT", on ? "1" : "0"); }
bool CatClient::setXit(bool on) { return change("XT", on ? "1" : "0"); }
bool CatClient::setRit(int i, bool on) { return send(QByteArray(i ? "RT$" : "RT") + (on ? "1;" : "0;")); }
bool CatClient::swapVfos()
{
    if (!send("AB5;FA;FB;MD;MD$;RO;RO$;")) return false;
    for (auto key : {"FA", "FB", "MD", "MD$", "RO", "RO$"}) expect(key, {});
    return true;
}

bool CatClient::copyAToB()
{
    if (!send("AB3;FB;MD$;RO$;")) return false;
    for (auto key : {"FB", "MD$", "RO$"}) expect(key, {});
    return true;
}

bool CatClient::setPreamp(int i, int n)
{
    if (n < 0 || n > 3) return false;
    const QByteArray name = i ? "PA$" : "PA";
    return send(name + QByteArray::number(n ? n : m_state.frontEnd[i].preampKept) + (n ? "1;" : "0;"));
}

bool CatClient::setAttenuator(int i, int db)
{
    if (db < 0 || db > 21 || db % 3) return false;
    const QByteArray name = i ? "RA$" : "RA";
    return send(name + QByteArray::number(db ? db : m_state.frontEnd[i].attenuatorKept).rightJustified(2, '0') + (db ? "1;" : "0;"));
}

bool CatClient::setAgc(int i, int n)
{
    const QByteArray name = i ? "GT$" : "GT";
    return n >= 0 && n <= 2 && send(name + QByteArray::number(n) + ';');
}

bool CatClient::setRxAntenna(int i, int n)
{
    const QByteArray name = i ? "AR$" : "AR";
    if (n < 1 || n > 7 || n == 3 || (n >= 5 && !m_state.atu.value_or(false))) return false;
    return send(name + QByteArray::number(n) + ';');
}

bool CatClient::setTxAntenna(int n)
{
    if (n < 1 || n > 3 || (n > 1 && !m_state.atu.value_or(false))) return false;
    return send("AN" + QByteArray::number(n) + ";");
}

bool CatClient::setPower(double watts)
{
    // In a transverter's range the number would mean something else.
    if (!(watts >= .1 && watts <= 110) || (m_state.powerRange != 'L' && m_state.powerRange != 'H')) return false;
    const bool low = watts < 10.05;
    return send("PC" + QByteArray::number(int(std::lround(low ? watts * 10 : watts))).rightJustified(3, '0') + (low ? "L;" : "H;"));
}

bool CatClient::setOffset(int i, int hz)
{
    if (!m_online || m_state.transmitting || std::abs(hz) > 9999) return false;
    Wish &w = m_wish[i];
    w.offset = hz;
    w.sendOffset = true;
    w.age.start();
    m_expire.start(1050);
    if (!m_flush.isActive()) m_flush.start();
    overlay();
    emit stateChanged(m_state);
    return true;
}

bool CatClient::setMode(int i, int mode)
{
    if (!m_online || m_state.transmitting || mode < 1 || mode > 9 || mode == 8) return false;
    Wish &w = m_wish[i];
    w.width = w.pitch = 0;              // meant for the old mode
    w.sendWidth = w.sendPitch = false;
    w.mode = mode;
    w.sendMode = true;
    w.age.start();
    m_expire.start(1050);
    flush();
    return true;
}

bool CatClient::setFilter(int i, int width, int pitch)
{
    if (!m_online || m_state.transmitting) return false;
    Wish &w = m_wish[i];
    if (width > 0) {
        w.width = width;
        w.sendWidth = true;
    }
    if (pitch) {
        w.pitch = pitch;
        w.sendPitch = true;
    }
    w.age.start();
    m_expire.start(1050);
    if (!m_flush.isActive()) m_flush.start();
    overlay();
    emit stateChanged(m_state);
    return true;
}

void CatClient::discardChanges()
{
    m_flush.stop();
    m_expire.stop();
    for (Wish &w : m_wish) w = {};
}

void CatClient::flush()
{
    m_flush.stop();
    if (!m_online || m_reported.transmitting || m_state.transmitting) {
        discardChanges();
        return;
    }
    for (int i = 0; i < 2; ++i) {
        Wish &w = m_wish[i];
        const QByteArray vfo = i ? "$" : "";
        if (w.sendOffset) {
            const int hz = w.offset.value_or(0);
            m_socket.write("RO" + vfo + (hz < 0 ? '-' : '+') + QByteArray::number(std::abs(hz)).rightJustified(4, '0') + ';');
            w.sendOffset = false;
            expect("RO" + vfo, hz);
        }
        if (!w.sendMode && !w.sendWidth && !w.sendPitch) continue;
        const auto four = [](int hz) { return QByteArray::number(hz / 10).rightJustified(4, '0') + ';'; };
        QByteArray q;
        if (w.sendMode) {
            q += "MD" + vfo + QByteArray::number(w.mode) + ';';
            expect("MD" + vfo, w.mode);
        }
        if (w.sendWidth) q += "BW" + vfo + four(w.width);       // first: it may move the center
        if (w.sendPitch) q += "IS" + vfo + (w.pitch == kDefaultPitch ? QByteArray("9999;") : four(w.pitch));
        w.sendMode = w.sendWidth = w.sendPitch = false;
        m_socket.write(q);
    }
    const RadioState before = m_state;
    overlay();
    if (!(m_state == before)) emit stateChanged(m_state);
}

void CatClient::overlay()
{
    m_state = m_reported;
    for (int i = 0; i < 2; ++i) {
        Wish &w = m_wish[i];
        VfoState &v = m_state.vfo[i];
        // Answers to earlier questions are still arriving. After a second, whatever it says is so.
        const bool late = w.age.isValid() && w.age.elapsed() > 1000;
        const auto settle = [late](int &want, int &is, bool unsent) {
            if (want > 0 && !unsent && (late || want == is)) want = 0;
            if (want > 0) is = want;
        };
        if (w.offset && !w.sendOffset && (late || *w.offset == v.ritHz)) w.offset.reset();
        if (w.offset) v.ritHz = *w.offset;
        settle(w.mode, v.mode, w.sendMode);
        settle(w.width, v.bandwidthHz, w.sendWidth);
        settle(w.pitch, v.pitchHz, w.sendPitch);
    }
}

bool CatClient::showSub(bool on)
{
    if (!m_online || m_state.transmitting) return false;
    m_socket.write(on ? "SB1;#DPM2;" : "SB0;#DPM0;");
    return true;
}

void CatClient::setOnline(bool online, const QString &message)
{
    m_online = online;
    if (!online) {
        m_startup.stop();
        m_readback.stop();
        m_pending.clear();
        m_probe.invalidate();
        m_timing = {};
        m_reported = m_state = {};
        discardChanges();
        endSending();
    }
    emit onlineChanged(online, message);
    if (!online) emit stateChanged(m_state);
}
