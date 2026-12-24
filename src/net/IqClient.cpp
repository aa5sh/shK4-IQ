#include "net/IqClient.h"
#include "net/ScramClient.h"
#include <QSslCertificate>
#include <QSslConfiguration>
#include <QSslSocket>
#include <algorithm>
#if defined(Q_OS_MACOS) || defined(Q_OS_LINUX)
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/socket.h>
#endif

IqClient::IqClient(QObject *parent)
    : QObject(parent), m_retry(this), m_loginTimeout(this), m_stats(this)
{
    m_retry.setSingleShot(true);
    m_loginTimeout.setSingleShot(true);
    m_stats.setInterval(1000);
    connect(&m_retry, &QTimer::timeout, this, &IqClient::open);
    connect(&m_loginTimeout, &QTimer::timeout, this,
            [this] { retry(tr("The radio did not answer")); });
    connect(&m_stats, &QTimer::timeout, this, [this] {
        emit statsUpdated(8e-6 * double(m_bytes), m_dropped, m_clipped);
        m_bytes = 0;
    });
}

IqClient::~IqClient() { close(); }

void IqClient::start(const QString &host, quint16 port, const QString &password,
                     const QByteArray &knownCert)
{
    stop();
    // The K4 panel only accepts printable ASCII, which needs no SASLprep.
    const bool ok = !password.isEmpty()
        && std::all_of(password.begin(), password.end(),
                       [](QChar c) { return c >= u' ' && c <= u'~'; });
    if (!ok) {
        emit failed(Failure::BadPassword, tr("Enter the IQ password set on the K4."));
        return;
    }
    m_host = host;
    m_port = port;
    m_password = password.toLatin1();
    m_knownCert = knownCert;
    m_attempt = 0;
    m_dropped = m_clipped = 0;
    open();
}

void IqClient::stop()
{
    m_retry.stop();
    close();
    m_password.clear();
    setState(State::Stopped, tr("Disconnected"));
}

void IqClient::open()
{
    close();
    setState(State::Connecting, tr("Connecting to %1…").arg(m_host));
    m_phase = Phase::Tls;
    m_header.reset();
    m_lastSeq[0].reset();
    m_lastSeq[1].reset();
    m_bytes = 0;

    m_socket = new QSslSocket(this);
    QSslConfiguration cfg = QSslConfiguration::defaultConfiguration();
    cfg.setProtocol(QSsl::TlsV1_2OrLater);
    cfg.setAllowedNextProtocols({IqProtocol::kAlpn});
    // The radio signs its own certificate, so there is no CA to check against.
    // It is authenticated by the channel-bound SCRAM exchange, then pinned.
    cfg.setPeerVerifyMode(QSslSocket::VerifyNone);
    m_socket->setSslConfiguration(cfg);
    connect(m_socket, &QSslSocket::encrypted, this, &IqClient::onEncrypted);
    connect(m_socket, &QSslSocket::readyRead, this, &IqClient::onReadyRead);
    connect(m_socket, &QSslSocket::errorOccurred, this, &IqClient::onClosed);
    connect(m_socket, &QSslSocket::disconnected, this, &IqClient::onClosed);
    m_socket->connectToHostEncrypted(m_host, m_port);
    m_loginTimeout.start(6000);
}

void IqClient::close()
{
    m_loginTimeout.stop();
    m_stats.stop();
    m_scram.reset();
    if (m_socket) {
        m_socket->disconnect(this);
        m_socket->abort();
        m_socket->deleteLater();
        m_socket = nullptr;
    }
}

void IqClient::retry(const QString &why)
{
    close();
    const int seconds = std::min(15, 2 << std::min(m_attempt++, 3));
    setState(State::Retrying, tr("%1. Retrying in %2 s").arg(why).arg(seconds));
    m_retry.start(seconds * 1000);
}

void IqClient::fail(Failure why, const QString &message)
{
    m_retry.stop();
    close();
    setState(State::Stopped, message);
    emit failed(why, message);
}

void IqClient::setState(State s, const QString &message) { emit stateChanged(s, message); }

void IqClient::onEncrypted()
{
    if (m_socket->sslConfiguration().nextNegotiatedProtocol() != IqProtocol::kAlpn) {
        fail(Failure::Protocol, tr("Port %1 on %2 is not a K4-IQ service.").arg(m_port).arg(m_host));
        return;
    }
    m_cert = m_socket->peerCertificate().digest(QCryptographicHash::Sha256);
    if (!m_knownCert.isEmpty() && m_knownCert != m_cert) {
        fail(Failure::CertificateChanged, tr("The radio's certificate has changed."));
        return;
    }
#if defined(Q_OS_MACOS) || defined(Q_OS_LINUX)
    // No frames arrive while the K4 transmits, so silence is normal. Let TCP
    // keepalive tell us about a radio that has really gone away.
    const int fd = int(m_socket->socketDescriptor());
    const int on = 1, idle = 10, interval = 3, count = 3;
    ::setsockopt(fd, SOL_SOCKET, SO_KEEPALIVE, &on, sizeof on);
#ifdef Q_OS_MACOS
    ::setsockopt(fd, IPPROTO_TCP, TCP_KEEPALIVE, &idle, sizeof idle);
#else
    ::setsockopt(fd, IPPROTO_TCP, TCP_KEEPIDLE, &idle, sizeof idle);
#endif
    ::setsockopt(fd, IPPROTO_TCP, TCP_KEEPINTVL, &interval, sizeof interval);
    ::setsockopt(fd, IPPROTO_TCP, TCP_KEEPCNT, &count, sizeof count);
#else
    m_socket->setSocketOption(QAbstractSocket::KeepAliveOption, 1);
#endif
    setState(State::Authenticating, tr("Logging in…"));
    m_scram = std::make_unique<ScramClient>(m_password, m_cert);
    m_phase = Phase::Challenge;
    m_loginTimeout.start(12000);
    m_socket->write(m_scram->clientFirst() + '\n');
}

bool IqClient::readLine(QByteArray &line)
{
    if (!m_socket->canReadLine()) {
        if (m_socket->bytesAvailable() > 512)
            fail(Failure::Protocol, tr("Invalid login response from the radio."));
        return false;
    }
    line = m_socket->readLine();
    line.chop(1);
    return true;
}

void IqClient::onReadyRead()
{
    // Handlers may close the socket, so re-check it on every step.
    while (m_socket) {
        QByteArray line;
        switch (m_phase) {
        case Phase::Tls:
            return;
        case Phase::Challenge: {
            if (!readLine(line)) return;
            const QByteArray reply = m_scram->clientFinal(line);
            if (reply.isEmpty()) {
                fail(Failure::Protocol, m_scram->error());
                return;
            }
            m_phase = Phase::Verdict;
            m_socket->write(reply + '\n');
            break;
        }
        case Phase::Verdict:
            if (!readLine(line)) return;
            if (!m_scram->verifyServer(line)) {
                fail(Failure::Protocol, tr("The radio could not prove its identity."));
                return;
            }
            m_phase = Phase::Magic;
            break;
        case Phase::Magic:
            if (m_socket->bytesAvailable() < 4) return;
            if (m_socket->read(4) != "IQ01") {
                fail(Failure::Protocol, tr("Unsupported K4-IQ stream version."));
                return;
            }
            m_scram.reset();
            m_loginTimeout.stop();
            m_knownCert = m_cert;
            m_attempt = 0;
            m_phase = Phase::Frames;
            m_stats.start();
            emit authenticated(m_cert);
            setState(State::Streaming, tr("Connected"));
            break;
        case Phase::Frames:
            if (!readFrame()) return;
            break;
        }
    }
}

bool IqClient::readFrame()
{
    if (!m_header) {
        if (m_socket->bytesAvailable() < IqProtocol::kHeaderSize) return false;
        m_header = IqProtocol::parseHeader(m_socket->read(IqProtocol::kHeaderSize).constData());
        if (!m_header) {
            retry(tr("Lost sync with the stream"));
            return false;
        }
    }
    if (m_socket->bytesAvailable() < m_header->payloadBytes) return false;
    const QByteArray payload = m_socket->read(m_header->payloadBytes);
    const IqProtocol::Header h = *m_header;
    m_header.reset();

    auto frame = std::make_shared<IqFrame>();
    frame->channel = h.channel;
    frame->bits = 8 * h.width;
    frame->rate = h.rate;
    frame->centerHz = h.centerHz;
    frame->sequence = h.sequence;
    frame->timestampNs = h.timestampNs;
    frame->clips = h.clips;
    frame->discontinuity = h.discontinuity;
    auto &last = m_lastSeq[h.channel];
    if (last && h.sequence != *last + 1) {
        frame->discontinuity = true;
        // The radio skips blocks on purpose while transmitting or changing
        // rate, and flags the restart. Only unflagged jumps are losses.
        if (!h.discontinuity && h.sequence > *last)
            m_dropped += h.sequence - *last - 1;
    }
    last = h.sequence;
    m_clipped += h.clips;
    m_bytes += quint64(IqProtocol::kHeaderSize + payload.size());
    frame->samples = IqProtocol::decode(h.width, payload.constData(), int(payload.size()));
    emit frameReceived(frame);
    return true;
}

void IqClient::onClosed()
{
    if (!m_socket) return;
    const QString error = m_socket->errorString();
    const bool remoteClosed = m_socket->error() == QAbstractSocket::RemoteHostClosedError
                           || m_socket->error() == QAbstractSocket::UnknownSocketError;
    onReadyRead();              // a verdict or final frames may still be buffered
    if (!m_socket) return;
    switch (m_phase) {
    case Phase::Challenge:
        // K4-IQ hangs up before the challenge if another client holds the one
        // slot, or after five failed logins within a minute.
        retry(remoteClosed ? tr("Radio is busy (another IQ client?) or refusing logins") : error);
        break;
    case Phase::Verdict:
        // Never retry here: repeated failures lock this address out.
        if (remoteClosed) fail(Failure::BadPassword, tr("The K4 rejected the IQ password."));
        else retry(error);
        break;
    case Phase::Magic:
        retry(tr("Another client took the IQ stream"));
        break;
    default:
        retry(remoteClosed ? tr("The radio closed the connection") : error);
    }
}
