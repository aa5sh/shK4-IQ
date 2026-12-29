#include "dsp/SpectrumEngine.h"
#include "net/CatClient.h"
#include "net/ConnectionHistory.h"
#include "net/IqClient.h"
#include "net/ScramClient.h"
#include <QProcess>
#include <QSignalSpy>
#include <QTcpServer>
#include <QTest>
#include <algorithm>

// Runs tools/k4sim.py on free ports.
struct Sim {
    QProcess p;
    quint16 iq = 0, cat = 0;
    explicit Sim(QStringList args = {})
    {
        p.setProcessChannelMode(QProcess::ForwardedErrorChannel);
        p.start(PYTHON, QStringList{K4SIM, "--iq-port", "0", "--cat-port", "0"} + args);
        while (!p.canReadLine() && p.waitForReadyRead(30000)) {}
        const auto f = p.readLine().trimmed().split(' ');
        if (f.size() == 3) { iq = f[1].toUShort(); cat = f[2].toUShort(); }
    }
    ~Sim() { p.closeWriteChannel(); if (!p.waitForFinished(3000)) p.kill(), p.waitForFinished(); }
};

static double peakHz(const SpectrumRow &r)
{
    const auto k = std::max_element(r.db.begin(), r.db.end()) - r.db.begin();
    return r.lowEdgeHz() + (double(k) + .5) * r.binHz();
}

class CoreTest : public QObject {
    Q_OBJECT
private slots:
    void scramMatchesRfc7677()
    {
        const QByteArray nonce = "rOprNGfwEbeRWgbNEkqO%hvYDpWUa2RaTCAfuxFIlj)hNlF$k0";
        const auto p = ScramClient::computeProof(
            "pencil", QByteArray::fromBase64("W22ZaJ0SNY7soEsUEjb6gQ=="), 4096,
            "n=user,r=rOprNGfwEbeRWgbNEkqO,r=" + nonce + ",s=W22ZaJ0SNY7soEsUEjb6gQ==,i=4096,c=biws,r=" + nonce);
        QCOMPARE(p.client.toBase64(), "dHzbZapWIk4jUhN+Ute9ytag9zjfMHgsqmmiz7AndVQ=");
        QCOMPARE(p.server.toBase64(), "6rriTRBi23WpRR/wtup+mMhUZUn/dB5nLTJRsjl95G4=");
    }
    void scramRejectsWeakParameters()
    {
        ScramClient c("x", QByteArray(32, 'c'));
        const QByteArray nonce = c.clientFirst().mid(c.clientFirst().indexOf("r=") + 2);
        QVERIFY(c.clientFinal("r=" + nonce + "abc,s=W22ZaJ0SNY7soEsUEjb6gQ==,i=1").isEmpty());
        QVERIFY(c.clientFinal("r=someoneelse,s=W22ZaJ0SNY7soEsUEjb6gQ==,i=600000").isEmpty());
        QVERIFY(!c.verifyServer("v="));
    }
    void decodesAllWidths()
    {
        using V = std::vector<std::complex<float>>;
        const V half{{.5f, -.5f}};
        QCOMPARE(IqProtocol::decode(2, "\x00\x40\x00\xc0", 4), half);
        QCOMPARE(IqProtocol::decode(3, "\x00\x00\x08\x00\x00\xf8", 6), half);
        QCOMPARE(IqProtocol::decode(4, "\x00\x00\x08\x00\x00\x00\xf8\xff", 8), half);
    }
    void toneLandsOnFrequencyAndLevel()
    {
        IqFrame f;
        f.rate = 192000;
        f.centerHz = 14080000;
        f.samples.resize(65536);
        f.clips = 128;
        for (size_t i = 0; i < f.samples.size(); ++i) {
            const double a = 2 * std::numbers::pi * -30000. * double(i) / f.rate;
            f.samples[i] = {float(.1 * std::cos(a)), float(.1 * std::sin(a))};
        }
        SpectrumAnalyzer a(4096, 30);
        std::vector<SpectrumRowPtr> rows;
        a.process(f, [&](const SpectrumRowPtr &r) { rows.push_back(r); });
        QCOMPARE(rows[0]->clipped, .01f);   // of the 12800 values in a row
        QCOMPARE(rows[1]->clipped, 0.f);
        QCOMPARE(rows.size(), 9);       // 31 half-overlapped windows * 2048 / 6400 per row
        QVERIFY(std::abs(peakHz(*rows[0]) - 14050000) < 1);
        QVERIFY(std::abs(*std::max_element(rows[0]->db.begin(), rows[0]->db.end()) + 20) < .1);
    }
    void parsesCat()
    {
        RadioState s;
        for (auto r : {"FA00014074000", "FB00014030000", "MD2", "MD$3", "BW0270", "BW$0050", "IS0150",
                       "IS$0060", "CW60", "SB1", "SMH-073", "SMH$+005", "TQ1"})
            QVERIFY2(s.apply(r), r);
        QCOMPARE(s.vfo[0].hz, 14074000);
        QCOMPARE(s.vfo[1].hz, 14030000);
        QCOMPARE(*s.vfo[0].dbm, -73);
        QCOMPARE(*s.vfo[1].dbm, 5);
        QVERIFY(s.subOn && s.transmitting);
        QCOMPARE(*s.passband(0), std::pair(150, 2850));
        QCOMPARE(*s.passband(1), std::pair(-250, 250));
        QCOMPARE(s.vfo[0].stepHz, 0);
        QVERIFY(s.apply("VT12") && s.apply("VT$33") && !s.apply("VT92"));
        QCOMPARE(s.vfo[0].stepHz, 10);
        QCOMPARE(s.vfo[1].stepHz, 1000);
        QVERIFY(s.subShown());                  // the panadapters are not known yet
        QVERIFY(s.apply("#DPM0") && !s.subShown());
        QVERIFY(s.apply("#DPM2") && s.subShown());
        s.apply("MD1");
        QCOMPARE(*s.passband(0), std::pair(-2850, -150));
        s.apply("IS 1400");             // K3 form, Hz
        QCOMPARE(s.vfo[0].pitchHz, 1400);
        s.apply("IS 0150");             // K4 units with a space
        QCOMPARE(s.vfo[0].pitchHz, 1500);
        QCOMPARE(s.vfo[0].rxHz(), 14074000);
        s.apply("RO-0120");
        QCOMPARE(s.vfo[0].rxHz(), 14074000);
        s.apply("RT1");
        QCOMPARE(s.vfo[0].rxHz(), 14073880);
        QCOMPARE(RadioState::sUnits(-73), "S9");
        QCOMPARE(RadioState::sUnits(-79), "S8");
        QCOMPARE(RadioState::sUnits(-103), "S4");
        QCOMPARE(RadioState::sUnits(-140), "S0");
        QCOMPARE(RadioState::sUnits(-53), "S9+20");
        QVERIFY(!s.apply("ZZ?"));
        QVERIFY(!s.apply("FA"));
    }
    void streamsBothReceivers_data()
    {
        QTest::addColumn<int>("bits");
        QTest::addColumn<int>("rate");
        QTest::newRow("16-bit 192k") << 16 << 192000;
        QTest::newRow("24-bit 96k") << 24 << 96000;
        QTest::newRow("32-bit 384k") << 32 << 384000;
    }
    void streamsBothReceivers()
    {
        QFETCH(int, bits);
        QFETCH(int, rate);
        Sim sim({"--bits", QString::number(bits), "--rate", QString::number(rate)});
        QVERIFY(sim.iq);
        IqClient c;
        SpectrumEngine e;
        connect(&c, &IqClient::frameReceived, &e, &SpectrumEngine::process);
        SpectrumRowPtr row[2];
        connect(&e, &SpectrumEngine::rowReady, this, [&](const SpectrumRowPtr &r) { row[r->channel] = r; });
        QSignalSpy auth(&c, &IqClient::authenticated), stats(&c, &IqClient::statsUpdated);
        c.start("127.0.0.1", sim.iq, "test", {});
        QTRY_VERIFY_WITH_TIMEOUT(row[0] && row[1] && stats.size() >= 2, 15000);
        QCOMPARE(auth.size(), 1);
        QVERIFY(std::abs(peakHz(*row[0]) - 14100000) <= row[0]->binHz());
        QVERIFY(std::abs(peakHz(*row[1]) - 14010000) <= row[1]->binHz());
        QCOMPARE(row[0]->bits, bits);
        QCOMPARE(row[0]->rate, rate);
        const double expected = 2 * 2 * bits * rate * 1e-6;
        QVERIFY(std::abs(stats.last()[0].toDouble() / expected - 1) < .1);
        QCOMPARE(stats.last()[1].toULongLong(), 0);
    }
    void wrongPasswordStopsAndDoesNotRetry()
    {
        Sim sim({"--receivers", "1"});
        IqClient c;
        QSignalSpy failed(&c, &IqClient::failed), state(&c, &IqClient::stateChanged);
        c.start("127.0.0.1", sim.iq, "wrong", {});
        QTRY_COMPARE_WITH_TIMEOUT(failed.size(), 1, 15000);
        QCOMPARE(failed[0][0].value<IqClient::Failure>(), IqClient::Failure::BadPassword);
        const auto n = state.size();
        QTest::qWait(3000);
        QCOMPARE(state.size(), n);
    }
    void changedCertificateIsRefused()
    {
        Sim sim({"--receivers", "1"});
        IqClient c;
        QSignalSpy failed(&c, &IqClient::failed);
        c.start("127.0.0.1", sim.iq, "test", QByteArray(32, 'x'));
        QTRY_COMPARE_WITH_TIMEOUT(failed.size(), 1, 10000);
        QCOMPARE(failed[0][0].value<IqClient::Failure>(), IqClient::Failure::CertificateChanged);
    }
    void secondClientWaitsThenTakesOver()
    {
        Sim sim({"--receivers", "1"});
        IqClient a, b;
        QSignalSpy authA(&a, &IqClient::authenticated), authB(&b, &IqClient::authenticated);
        QSignalSpy failed(&b, &IqClient::failed);
        a.start("127.0.0.1", sim.iq, "test", {});
        QTRY_COMPARE_WITH_TIMEOUT(authA.size(), 1, 10000);
        b.start("127.0.0.1", sim.iq, "test", {});
        QTest::qWait(1000);
        QCOMPARE(authB.size(), 0);
        a.stop();
        QTRY_COMPARE_WITH_TIMEOUT(authB.size(), 1, 15000);
        QCOMPARE(failed.size(), 0);
    }
    void catAutoInfoAndTuning()
    {
        CatClient::Timing timing;
        timing.observe(10);
        QCOMPARE(timing.pingMs, 10.);
        QCOMPARE(timing.jitterMs, -1.);
        timing.observe(2);
        QCOMPARE(timing.jitterMs, 8.);
        timing.observe(2);
        QCOMPARE(timing.jitterMs, 7.);
        timing.observe(17);
        QCOMPARE(timing.jitterMs, 8.);
        Sim sim({"--receivers", "1"});
        CatClient cat;
        QVERIFY(!cat.tune(0, 14100000));
        cat.start("127.0.0.1", sim.cat);
        QTRY_COMPARE_WITH_TIMEOUT(cat.state().vfo[0].hz, 14074000, 5000);
        QTRY_VERIFY(cat.state().passband(1).has_value());
        QVERIFY(cat.tune(0, 14101230));
        QTRY_COMPARE(cat.state().vfo[0].hz, 14101230);
        QVERIFY(!cat.tune(0, 60000000));
        QCOMPARE(cat.timing().pingMs, -1.);
        cat.requestTiming();
        QTRY_VERIFY(cat.timing().pingMs >= 0);
        cat.requestTiming();
        QTRY_VERIFY(cat.timing().jitterMs >= 0);
        cat.stop();
        QCOMPARE(cat.timing().pingMs, -1.);
        QCOMPARE(cat.timing().jitterMs, -1.);
    }
    void readsTheFrontEnd()
    {
        RadioState s;
        QVERIFY(s.apply("PA20") && s.frontEnd[0].preamp == 0 && s.frontEnd[0].preampKept == 2);
        QVERIFY(s.apply("PA$31") && s.frontEnd[1].preamp == 3 && s.frontEnd[0].preamp == 0);
        QVERIFY(s.apply("RA091") && s.frontEnd[0].attenuator == 9);
        QVERIFY(s.apply("RA090") && s.frontEnd[0].attenuator == 0 && s.frontEnd[0].attenuatorKept == 9);
        QVERIFY(s.apply("GT$2") && s.frontEnd[1].agc == 2);
        QVERIFY(s.apply("GT004") && s.frontEnd[0].agc == 1);        // as a K3 says slow
        QVERIFY(s.apply("PC050H") && s.watts() == 50);
        QVERIFY(s.apply("PC075L") && s.watts() == 7.5);
        QVERIFY(!s.apply("PC050") && !s.apply("PC05AH") && s.watts() == 7.5);
        QVERIFY(s.apply("ACN1DIPOLE") && s.antennaNames[0] == "DIPOLE");
        QVERIFY(s.apply("ACN240") && s.antennaNames[1] == "40" && !s.apply("ACN7X") && !s.apply("ACN"));
        QVERIFY(!s.atu && s.apply("OM AP-S---4----") && s.atu == true);
        QVERIFY(s.apply("OM -P-----4----") && s.atu == false);
        QVERIFY(s.apply("AN2") && s.txAntenna == 2 && s.apply("AR$5") && s.frontEnd[1].antenna == 5);
    }
    void remembersTheConnection()
    {
        using Kind = ConnectionHistory::Kind;
        ConnectionHistory h;
        QVERIFY(h.isEmpty());
        constexpr qint64 t0 = 1800000000000;
        h.add({t0 - 500, Kind::Connected});
        for (int i = 0; i < 60; ++i) {
            ConnectionHistory::Sample s;
            s.utcMs = t0 + i * 1000;
            s.streaming = s.cat = true;
            s.pingMs = i == 31 ? 400.f : i % 2 ? -1.f : 10.f;       // one spike, and replies still on their way
            s.jitterMs = 2;
            s.frames = 50;
            s.frameNs = 50 * 200000;
            s.longestNs = i == 40 ? 9000000 : 300000;
            s.lost = i == 31 ? 50 : 0;
            s.underruns = i == 31;
            s.pauses = i == 50;
            h.add(s);
        }
        h.add({t0 + 59500, Kind::Lost});
        const auto all = h.summary(t0, t0 + 60000);
        QCOMPARE(all.samples, 60);
        QCOMPARE(all.pingMs, 400.f);
        QVERIFY(std::abs(all.averagePingMs() - (30 * 10 + 400) / 31.) < .001);
        QCOMPARE(all.averageUs(), 200.);
        QCOMPARE(all.longestUs(), 9000.);
        QVERIFY(all.lost == 50 && all.underruns == 1 && all.pauses == 1);
        QVERIFY(std::abs(all.lostPercent() - 100 * 50 / 3050.) < .001);
        // A spike survives being put together with its neighbors, in the right step.
        const auto steps = h.steps(t0, 6000, 12);
        QCOMPARE(int(steps.size()), 12);
        QVERIFY(steps[5].pingMs == 400 && steps[4].pingMs == 10 && steps[9].samples == 6 && steps[10].samples == 0);
        QCOMPARE(int(h.events(t0, t0 + 60000).size()), 1);

        const auto lines = h.csv(t0 - 1000, t0 + 60000).trimmed().split('\n');
        QCOMPARE(int(lines.size()), 63);            // the names, two events and the samples
        for (const auto &l : lines) QCOMPARE(l.count(','), 13);
        QVERIFY(lines[1].contains(",connected") && lines.last().contains(",connection lost"));
        QVERIFY(lines[2].startsWith("2027-01-15T08:00:00.000Z,1,,50,0,1,10.0,2.0,200.0,300.0,,0,0,"));

        // Two hours, and nothing from a clock that has since been set back.
        ConnectionHistory::Sample late;
        late.utcMs = t0 + ConnectionHistory::kKeepMs + 30000;
        h.add(late);
        QCOMPARE(h.summary(0, late.utcMs + 1).samples, 31);
        late.utcMs = t0 + 45500;
        h.add(late);
        QCOMPARE(h.summary(0, late.utcMs + ConnectionHistory::kKeepMs).samples, 17);
        QVERIFY(h.events(0, late.utcMs * 2).empty());
    }
    void catPushesWithoutPolling()
    {
        QTcpServer radio;
        QVERIFY(radio.listen(QHostAddress::LocalHost));
        CatClient cat;
        cat.start("127.0.0.1", radio.serverPort());
        QTRY_VERIFY(radio.hasPendingConnections());
        auto *peer = radio.nextPendingConnection();
        QByteArray request;
        QTRY_VERIFY((request += peer->readAll()).endsWith("TQ;AI;"));
        QVERIFY(request.startsWith("K41;AI5;SMH1;FA;FB;"));
        QCOMPARE(request.count("FA;"), 1);
        peer->write("FA00014074000;MD2;BW0270;TQ0;AI");
        QTest::qWait(60);
        QVERIFY(!cat.isOnline() && !cat.tune(0, 7030000));
        peer->write("5;");
        QTRY_VERIFY(cat.isOnline());
        // Even a perfectly quiet radio is still connected after the old 4 s timeout.
        QTest::qWait(4400);
        QVERIFY(cat.isOnline() && !radio.hasPendingConnections());
        QCOMPARE(peer->bytesAvailable(), 0);
        peer->write("FA00007030000;MD3;BW0035;IS0065;FB00014250000;MD$2;BW$0240;IS$0140;SMH-079;SMH$-085;TQ1;");
        const RadioState &s = cat.state();
        QTRY_VERIFY(s.transmitting);
        QCOMPARE(s.vfo[0].hz, 7030000);
        QCOMPARE(s.vfo[0].mode, 3);
        QCOMPARE(s.vfo[0].bandwidthHz, 350);
        QCOMPARE(s.vfo[0].pitchHz, 650);
        QCOMPARE(s.vfo[0].dbm.value_or(0), -79);
        QCOMPARE(s.vfo[1].hz, 14250000);
        QCOMPARE(s.vfo[1].mode, 2);
        QCOMPARE(s.vfo[1].bandwidthHz, 2400);
        QCOMPARE(s.vfo[1].pitchHz, 1400);
        QCOMPARE(s.vfo[1].dbm.value_or(0), -85);
        QVERIFY(!cat.tune(0, 7031000));
        peer->write("TQ0;");
        QTRY_VERIFY(!s.transmitting);
        QVERIFY(cat.setFilter(0, 450, 0));
        QCOMPARE(s.vfo[0].bandwidthHz, 450);
        // No reply at all to a rejected setting.
        QTRY_COMPARE(s.vfo[0].bandwidthHz, 350);
        QCOMPARE(peer->readAll(), QByteArray("BW0045;"));
        cat.requestTiming();
        cat.requestTiming();
        QTRY_VERIFY(peer->bytesAvailable() > 0);
        QCOMPARE(peer->readAll(), QByteArray("K4;"));
        peer->write("TQ1;SMH-077;");
        QTRY_VERIFY(s.transmitting);
        QCOMPARE(cat.timing().pingMs, -1.);
        peer->write("K41;");
        QTRY_VERIFY(cat.timing().pingMs >= 0);
        cat.requestTiming();
        QTRY_VERIFY(peer->bytesAvailable() > 0);
        QCOMPARE(peer->readAll(), QByteArray("K4;"));
        QTest::qWait(3100);
        cat.requestTiming();
        QCOMPARE(cat.timing().pingMs, -1.);
        // A late reply counts in full. A second request would have claimed it.
        QTest::qWait(50);
        QCOMPARE(peer->bytesAvailable(), 0);
        const auto replies = cat.timingReplies();
        peer->write("K41;");
        QTRY_VERIFY(cat.timing().pingMs > 3000);
        QCOMPARE(cat.timingReplies(), replies + 1);
        QCOMPARE(cat.timing().jitterMs, -1.);
        cat.requestTiming();
        QTRY_VERIFY(peer->bytesAvailable() > 0);
        QCOMPARE(peer->readAll(), QByteArray("K4;"));
    }

    void catResubscribes()
    {
        QTcpServer radio;
        QVERIFY(radio.listen(QHostAddress::LocalHost));
        CatClient cat;
        cat.start("127.0.0.1", radio.serverPort());
        for (int i = 0; i < 2; ++i) {
            QTRY_VERIFY_WITH_TIMEOUT(radio.hasPendingConnections(), 6000);
            auto *peer = radio.nextPendingConnection();
            QByteArray request;
            QTRY_VERIFY((request += peer->readAll()).endsWith("TQ;AI;"));
            QVERIFY(request.startsWith("K41;AI5;SMH1;"));
            peer->write("FA00014074000;TQ0;");
            QTest::qWait(100);
            QVERIFY(!cat.isOnline());
            peer->write("AI5;");
            QTRY_VERIFY(cat.isOnline());
            peer->disconnectFromHost();
            QTRY_VERIFY(!cat.isOnline());
            QCOMPARE(cat.state().vfo[0].hz, 0);
        }
    }

    void catDropsPendingChangesOnTransmit()
    {
        QTcpServer radio;
        QVERIFY(radio.listen(QHostAddress::LocalHost));
        CatClient cat;
        cat.start("127.0.0.1", radio.serverPort());
        QTRY_VERIFY(radio.hasPendingConnections());
        auto *peer = radio.nextPendingConnection();
        peer->write("FA00014074000;BW$0270;IS$0150;RO+0010;TQ0;AI5;");
        QTRY_VERIFY(cat.isOnline());
        QVERIFY(cat.setOffset(0, 123));
        QVERIFY(cat.setFilter(1, 2000, 1400));
        QCOMPARE(cat.state().vfo[0].ritHz, 123);
        peer->write("TQ1;");
        peer->flush();
        QTRY_VERIFY(cat.state().transmitting);
        QCOMPARE(cat.state().vfo[0].ritHz, 10);
        QCOMPARE(cat.state().vfo[1].bandwidthHz, 2700);
        QCOMPARE(cat.state().vfo[1].pitchHz, 1500);
        peer->write("TQ0;");
        QTRY_VERIFY(!cat.state().transmitting);
        QTest::qWait(100);
        const auto sent = peer->readAll();
        QVERIFY(!sent.contains("RO+0123") && !sent.contains("BW$0200") && !sent.contains("IS$0140"));
    }

    void catProtectsBeacons()
    {
        QTcpServer radio;
        QVERIFY(radio.listen(QHostAddress::LocalHost));
        CatClient cat;
        cat.start("127.0.0.1", radio.serverPort());
        QTRY_VERIFY(radio.hasPendingConnections());
        auto *peer = radio.nextPendingConnection();
        peer->write("FA00014100000;FB00018109900;MD2;MD$3;FT0;XT0;TS0;TQ0;AI5;");
        QTRY_VERIFY(cat.isOnline());
        QVERIFY(!cat.playVoice(1));
        peer->write("FT1;XT1;");
        QTRY_VERIFY(cat.state().split && cat.state().xit);
        QVERIFY(cat.awaitingConfirmation() && !cat.typeCw('K'));
        peer->write("RO$+0100;");
        QTRY_COMPARE(cat.state().txHz(), 18110000);
        QVERIFY(!cat.sendCw("TEST"));
        QVERIFY(!cat.typeCw('A'));
        QVERIFY(cat.setOffset(1, 0));       // still on the beacon until confirmed
        QVERIFY(!cat.sendCw("TEST"));
        QTRY_VERIFY(peer->peek(peer->bytesAvailable()).contains("RO$+0000;"));
        peer->write("RO$+0000;");
        QTRY_VERIFY(!cat.messagesBlocked());
        QVERIFY(cat.tune(1, 18110000));
        QVERIFY(!cat.typeCw('K') && !cat.sendCw("TEST"));
        peer->write("FB00018110000;");
        QTRY_VERIFY(!cat.awaitingConfirmation());
        QVERIFY(cat.messagesBlocked()); // now confirmed on the beacon
        QVERIFY(cat.tune(1, 18109000));
        peer->write("FB00018109000;");
        QTRY_VERIFY(!cat.messagesBlocked());
        QVERIFY(cat.setMode(1, 7));
        QVERIFY(!cat.typeCw('K'));
        peer->write("MD$7;");
        QTRY_VERIFY(!cat.messagesBlocked());
        QVERIFY(cat.setSplit(false));
        QVERIFY(!cat.typeCw('K') && !cat.playVoice(1));
        peer->write("FA00014025000;RO+0000;FT0;");
        QTRY_VERIFY(!cat.messagesBlocked());
        QVERIFY(cat.setXit(false));
        QVERIFY(!cat.playVoice(1));
        peer->write("XT0;");
        QTRY_VERIFY(!cat.messagesBlocked());
        QVERIFY(cat.setSplit(true));
        peer->write("FT1;");
        QTRY_VERIFY(!cat.messagesBlocked());
        // A rejected change on the receive-only VFO must not lock out
        // messages. Switching TX to that VFO needs fresh confirmation.
        QVERIFY(cat.tune(0, 14026000));
        peer->write("FA00014025000;");
        QVERIFY(!cat.messagesBlocked());
        QVERIFY(cat.setSplit(false));
        peer->write("FT0;");
        QTRY_VERIFY(!cat.state().split);
        QVERIFY(cat.pendingSettings().contains("FA"));
        QVERIFY(!cat.playVoice(1));
        peer->readAll();
        QTRY_VERIFY(peer->peek(peer->bytesAvailable()).contains("FA;"));
        peer->write("FA00014025000;");
        QTest::qWait(100);
        QVERIFY(cat.messagesBlocked()); // mismatched automatic readback is not consent
        cat.recheckSettings();
        QTRY_VERIFY(peer->peek(peer->bytesAvailable()).contains("RO$;TQ;"));
        peer->write("FT0;XT0;TS0;FA00014025000;MD2;");
        QTRY_COMPARE(cat.pendingSettings(), QStringList{"TQ"});
        QVERIFY(!cat.playVoice(1));
        peer->write("TQ0;");
        QTRY_VERIFY(!cat.messagesBlocked());
        QVERIFY(cat.setSplit(true));
        peer->write("FT1;FB00018109000;MD$7;RO$+0000;");
        QTRY_VERIFY(!cat.messagesBlocked());
        QVERIFY(cat.setTxTest(true));
        QVERIFY(cat.testPending() && !cat.typeCw('K') && !cat.sendCw("TEST"));
        peer->write("TS0;");
        QTest::qWait(1100);
        QVERIFY(cat.testPending() && !cat.typeCw('K'));
        QVERIFY(!peer->readAll().contains("KY "));
        peer->write("TS1;");
        QTRY_VERIFY(!cat.messagesBlocked() && cat.state().txTest);
        cat.setBeaconStepping(true);
        QVERIFY(!cat.sendCw("TEST"));
        QVERIFY(cat.stopSending());
        cat.setBeaconStepping(false);
        QVERIFY(cat.sendCw("TEST"));
        peer->write("TQ1;TQ0;");
        cat.stopSending();
    }

    void catSetsModeAndFilter()
    {
        Sim sim({"--receivers", "1"});
        CatClient cat;
        QVERIFY(!cat.setMode(0, 3));
        QVERIFY(!cat.setFilter(0, 2000, 1500));
        cat.start("127.0.0.1", sim.cat);
        QTRY_VERIFY_WITH_TIMEOUT(cat.state().passband(1).has_value(), 5000);

        // Shown at once, and still so when the radio has answered and the wish has lapsed.
        QVERIFY(cat.setFilter(0, 2000, 1400));
        QCOMPARE(cat.state().vfo[0].bandwidthHz, 2000);
        QTest::qWait(1500);
        QCOMPARE(*cat.state().passband(0), std::pair(400, 2400));

        // Each mode has its own filter, and the other VFO is left alone.
        QVERIFY(cat.setMode(0, 3));
        QCOMPARE(cat.state().vfo[0].mode, 3);
        QTRY_COMPARE(cat.state().vfo[0].bandwidthHz, 500);
        QVERIFY(cat.setMode(0, 2));
        QTRY_COMPARE(*cat.state().passband(0), std::pair(400, 2400));
        QCOMPARE(cat.state().vfo[1].bandwidthHz, 500);
        QVERIFY(cat.setFilter(0, 0, CatClient::kDefaultPitch));
        QTRY_COMPARE(cat.state().vfo[0].pitchHz, 1500);

        // What the radio refuses goes back to what it has.
        QVERIFY(cat.setFilter(0, 20000, 0));
        QCOMPARE(cat.state().vfo[0].bandwidthHz, 20000);
        QTRY_COMPARE_WITH_TIMEOUT(cat.state().vfo[0].bandwidthHz, 2000, 3000);
        QVERIFY(!cat.setMode(0, 8));
    }
    void catSplitsAndOffsets()
    {
        Sim sim({"--receivers", "1"});
        CatClient cat;
        QVERIFY(!cat.setSplit(true) && !cat.setOffset(0, 100) && !cat.swapVfos());
        cat.start("127.0.0.1", sim.cat);
        QTRY_VERIFY_WITH_TIMEOUT(cat.state().passband(1).has_value(), 5000);
        const RadioState &s = cat.state();
        QCOMPARE(s.txHz(), 14074000);
        QVERIFY(cat.setSplit(true));
        QTRY_VERIFY(s.split);
        QCOMPARE(s.txHz(), 14030000);

        // RIT moves the receiver, XIT the transmitter, each by its own VFO's offset.
        QVERIFY(cat.setOffset(0, -120) && cat.setOffset(1, 1500));
        QCOMPARE(s.vfo[0].ritHz, -120);
        QTest::qWait(1300);
        QCOMPARE(s.vfo[0].ritHz, -120);
        QCOMPARE(s.vfo[1].ritHz, 1500);
        QCOMPARE(s.vfo[0].rxHz(), 14074000);
        QVERIFY(cat.setRit(0, true) && cat.setXit(true));
        QTRY_VERIFY(s.vfo[0].rit && s.xit);
        QVERIFY(!s.vfo[1].rit);
        QCOMPARE(s.vfo[0].rxHz(), 14073880);
        QCOMPARE(s.txHz(), 14031500);
        QVERIFY(cat.setOffset(1, 0));
        QTest::qWait(1300);
        QCOMPARE(s.txHz(), 14030000);
        QVERIFY(!cat.setOffset(0, 10000));

        QVERIFY(cat.swapVfos());
        QTRY_COMPARE(s.vfo[0].hz, 14030000);
        QTRY_COMPARE(s.vfo[1].mode, 2);
        QCOMPARE(s.vfo[0].mode, 3);
        QCOMPARE(s.vfo[1].hz, 14074000);
        QVERIFY(cat.copyAToB());
        QTRY_COMPARE(s.vfo[1].hz, 14030000);
        QTRY_COMPARE(s.vfo[1].bandwidthHz, 500);
        QVERIFY(cat.setSplit(false));
        QTRY_VERIFY(!s.split);
    }
    void catSendsAndStopsMessages()
    {
        {
            QTcpServer radio;
            QVERIFY(radio.listen(QHostAddress::LocalHost));
            CatClient c;
            c.start("127.0.0.1", radio.serverPort());
            QTRY_VERIFY(radio.hasPendingConnections());
            auto *peer = radio.nextPendingConnection();
            peer->write("FA00014025000;MD3;FT0;XT0;TS0;TQ0;AI5;");
            QTRY_VERIFY(c.isOnline());
            QSignalSpy changes(&c, &CatClient::sendingChanged);
            QVERIFY(c.typeCw('C'));
            QTest::qWait(1700);
            QVERIFY(c.typeCw('Q'));
            QTRY_VERIFY_WITH_TIMEOUT(!c.sending(), 1900);
            QVERIFY(!c.typingCw() && !changes.last()[1].toString().isEmpty());
            QTRY_VERIFY(peer->peek(peer->bytesAvailable()).contains("KY @;PB0;RX;"));
            peer->disconnectFromHost();
            QTRY_VERIFY(!c.isOnline());
        }
        // Nothing gets through that means something else to the K4: a command, test mode, the end.
        QCOMPARE(CatClient::cwText("cq;TX; <de>\n aa5sh/p @|{?} +"), QString("CQTX DE AA5SH/P ? +"));
        Sim sim({"--receivers", "1"});
        QTcpSocket log;
        const auto sent = [&] {
            log.connectToHost("127.0.0.1", sim.cat);
            QByteArray r;
            if (log.waitForConnected(3000)) {
                log.write("LOG;");
                while (!r.contains(';') && log.waitForReadyRead(3000)) r += log.readAll();
            }
            log.abort();
            return QString(r).remove("LOG").remove(';').split('|', Qt::SkipEmptyParts);
        };
        auto cat = std::make_unique<CatClient>();
        QString problem;
        connect(cat.get(), &CatClient::sendingChanged, this, [&](bool, const QString &p) { problem = p; });
        QVERIFY(!cat->sendCw("TEST") && !cat->playVoice(1) && !cat->stopSending());
        cat->start("127.0.0.1", sim.cat);
        const RadioState &s = cat->state();
        QTRY_VERIFY_WITH_TIMEOUT(s.keyerWpm == 25 && s.vfo[0].mode == 2, 5000);

        // In USB only voice, in CW only text.
        QVERIFY(!cat->sendCw("TEST") && !cat->playVoice(0) && !cat->playVoice(9) && !cat->sending());
        QVERIFY(cat->playVoice(2) && cat->sending());
        QVERIFY(!cat->playVoice(3));                    // a double click
        QTRY_VERIFY(s.transmitting);
        QVERIFY(!cat->playVoice(3) && !cat->tune(0, 14100000));
        QVERIFY(cat->stopSending());
        QTRY_VERIFY(!s.transmitting);
        QTRY_VERIFY(!cat->sending());
        QCOMPARE(sent(), QStringList({"PB2", "PB0", "RX"}));
        QVERIFY(problem.isEmpty());

        QVERIFY(cat->playVoice(8) && cat->sending());   // nothing is recorded there
        QTRY_VERIFY_WITH_TIMEOUT(!cat->sending(), 6000);
        QVERIFY(!problem.isEmpty());

        QVERIFY(cat->setMode(0, 3));
        QTRY_COMPARE(s.vfo[0].mode, 3);
        QVERIFY(!cat->playVoice(1) && !cat->sendCw(QString(61, 'E')) && !cat->sendCw(";"));
        QTRY_VERIFY(!cat->awaitingConfirmation());
        QVERIFY(cat->sendCw("cq de aa5sh"));
        QVERIFY(!cat->typeCw('A')); // never append to presets
        QTRY_VERIFY(s.transmitting);
        QVERIFY(cat->stopSending());
        QTRY_VERIFY(!s.transmitting);
        QCOMPARE(sent().mid(3), QStringList({"KY CQ DE AA5SH", "KY @", "PB0", "RX"}));
        QTRY_VERIFY(!cat->sending());

        for (QChar c : QString(" ;@<>|")) QVERIFY(!cat->typeCw(c));
        QVERIFY(cat->typeCw('c'));
        QVERIFY(cat->typeCw('q'));   // before TQ arrives
        QTRY_VERIFY(s.transmitting);
        QVERIFY(cat->typeCw(' '));
        QVERIFY(cat->typeCw('d'));
        QVERIFY(cat->typeCw('e'));
        for (int i = 5; i < CatClient::kMaxCwText; ++i) QVERIFY(cat->typeCw('E'));
        QVERIFY(!cat->typeCw('E'));
        QVERIFY(cat->stopSending());
        QVERIFY(!cat->typeCw('K'));
        QTRY_VERIFY(!s.transmitting);
        QCOMPARE(sent().mid(7, 5), QStringList({"KY C", "KY Q", "KY  ", "KY D", "KY E"}));
        QTRY_VERIFY(!cat->sending());

        QVERIFY(cat->setTxTest(true));
        QTRY_VERIFY(s.txTest);

        // Letting go of the connection in the middle ends it too, either way.
        QVERIFY(cat->sendCw("CQ CQ CQ CQ CQ CQ"));      // not even on its way yet
        cat->stop();
        QCOMPARE(sent().last(), QString("RX"));
        QVERIFY(!cat->sending());
        cat->start("127.0.0.1", sim.cat);
        QTRY_COMPARE(s.vfo[0].mode, 3);
        QVERIFY(cat->sendCw("CQ CQ CQ CQ"));
        QTRY_VERIFY(s.transmitting);
        const auto before = sent().size();
        cat.reset();
        QCOMPARE(sent().size(), before + 3);
        QCOMPARE(sent().last(), QString("RX"));
    }
    void filterEdgesBecomeWidthAndPitch()
    {
        RadioState s;
        s.cwPitchHz = 600;
        s.vfo[0].hz = 14000000;
        for (int mode : {1, 2, 3, 6, 7, 9}) {
            VfoState &v = s.vfo[0];
            v.mode = mode;
            v.bandwidthHz = 400;
            v.pitchHz = 700;
            const auto p = *s.passband(0);
            QCOMPARE(s.filterFor(0, p.first, p.second), std::pair(400, 700));
        }
        s.vfo[0].mode = 5;
        QCOMPARE(s.filterFor(0, -3000, 4000).first, 8000);
    }
};
QTEST_GUILESS_MAIN(CoreTest)
#include "core_test.moc"
