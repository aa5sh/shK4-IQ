#pragma once
#include <QByteArray>
#include <QString>

// SCRAM-SHA-256-PLUS (RFC 5802/7677) bound to the TLS server certificate, as
// K4-IQ requires. Both sides prove knowledge of the password, so the radio's
// self-signed certificate can be trusted once verifyServer() succeeds.
class ScramClient {
public:
    ScramClient(const QByteArray &password, const QByteArray &certSha256);

    QByteArray clientFirst() const;
    // Empty on error; see error(). Slow by design (600,000 PBKDF2 rounds).
    QByteArray clientFinal(const QByteArray &serverFirst);
    bool verifyServer(const QByteArray &serverFinal) const;
    QString error() const { return m_error; }

    struct Proof { QByteArray client, server; };
    static Proof computeProof(const QByteArray &password, const QByteArray &salt, int rounds,
                              const QByteArray &authMessage);
private:
    QByteArray m_password, m_binding, m_nonce, m_serverSignature;
    QString m_error;
};
