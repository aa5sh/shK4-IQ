#include "net/ScramClient.h"
#include <QCryptographicHash>
#include <QList>
#include <QMessageAuthenticationCode>
#include <QPasswordDigestor>
#include <QRandomGenerator>

namespace {
constexpr int kRounds = 600000;
const QByteArray kGs2 = QByteArrayLiteral("p=tls-server-end-point,,");

QByteArray hmac(const QByteArray &key, const QByteArray &msg)
{
    return QMessageAuthenticationCode::hash(msg, key, QCryptographicHash::Sha256);
}
}

ScramClient::ScramClient(const QByteArray &password, const QByteArray &certSha256)
    : m_password(password), m_binding((kGs2 + certSha256).toBase64())
{
    quint32 r[6];
    QRandomGenerator::system()->fillRange(r);
    m_nonce = QByteArray(reinterpret_cast<const char *>(r), sizeof r).toBase64();
}

QByteArray ScramClient::clientFirst() const { return kGs2 + "n=iq,r=" + m_nonce; }

ScramClient::Proof ScramClient::computeProof(const QByteArray &password, const QByteArray &salt,
                                             int rounds, const QByteArray &authMessage)
{
    const QByteArray salted = QPasswordDigestor::deriveKeyPbkdf2(
        QCryptographicHash::Sha256, password, salt, rounds, 32);
    QByteArray key = hmac(salted, "Client Key");
    const QByteArray sig =
        hmac(QCryptographicHash::hash(key, QCryptographicHash::Sha256), authMessage);
    for (int i = 0; i < key.size(); ++i)
        key[i] = char(key[i] ^ sig[i]);
    return {key, hmac(hmac(salted, "Server Key"), authMessage)};
}

QByteArray ScramClient::clientFinal(const QByteArray &serverFirst)
{
    const QList<QByteArray> f = serverFirst.split(',');
    if (f.size() != 3 || !f[0].startsWith("r=") || !f[1].startsWith("s=") || !f[2].startsWith("i=")) {
        m_error = QStringLiteral("Invalid login response from the radio.");
        return {};
    }
    const QByteArray nonce = f[0].mid(2);
    const QByteArray salt = QByteArray::fromBase64(f[1].mid(2));
    // Refuse weaker parameters than K4-IQ uses, so an impostor cannot ask for
    // an easily cracked proof.
    if (!nonce.startsWith(m_nonce) || nonce.size() <= m_nonce.size() || salt.size() != 16
        || f[2].mid(2).toInt() != kRounds) {
        m_error = QStringLiteral("Unexpected login parameters from the radio.");
        return {};
    }
    const QByteArray bare = "c=" + m_binding + ",r=" + nonce;
    const QByteArray auth = clientFirst().mid(kGs2.size()) + ',' + serverFirst + ',' + bare;
    const Proof p = computeProof(m_password, salt, kRounds, auth);
    m_serverSignature = p.server;
    return bare + ",p=" + p.client.toBase64();
}

bool ScramClient::verifyServer(const QByteArray &serverFinal) const
{
    return !m_serverSignature.isEmpty() && serverFinal == "v=" + m_serverSignature.toBase64();
}
