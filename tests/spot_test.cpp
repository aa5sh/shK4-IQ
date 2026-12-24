#include "net/SpotCenter.h"
#include <QRegularExpression>
#include <QSignalSpy>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTest>

namespace {
// A DX cluster that greets, asks for a login the telnet way, and says what the test tells it to.
struct FakeCluster : QTcpServer {
    QTcpSocket *peer = nullptr;
    QByteArray got;
    explicit FakeCluster(const QByteArray &prompt)
    {
        listen(QHostAddress::LocalHost);
        connect(this, &QTcpServer::newConnection, this, [this, prompt] {
            peer = nextPendingConnection();
            connect(peer, &QTcpSocket::readyRead, this, [this] { got += peer->readAll(); });
            peer->write("\xff\xfb\x01Welcome. Your callsign is your login\r\n" + prompt);
        });
    }
    QString address() const { return QString("localhost:%1").arg(serverPort()); }
};
struct Logger : QTcpSocket {
    QByteArray got;
    explicit Logger(int port, const QByteArray &login)
    {
        connect(this, &QTcpSocket::readyRead, this, [this] { got += readAll(); });
        connectToHost("localhost", quint16(port));
        if (!QTest::qWaitFor([&] { return got.contains("login"); }, 3000)) qWarning("no login prompt");
        write(login + "\r\n");
    }
};
int freePort() { QTcpServer s; s.listen(QHostAddress::LocalHost); return s.serverPort(); }
}

class SpotTest : public QObject {
    Q_OBJECT
private slots:
    void spotsReachALogger()
    {
        SpotServer server;
        QVERIFY2(server.start(0), qPrintable(server.error()));
        CwSpot a, b, unnamed, gone;
        a.hz = 14016040; a.call = "AA5SH"; a.cq = a.active = true; a.wpm = 25; a.snrDb = 23;
        b.hz = 1820000; b.call = "DL1ABC/P"; b.active = true; b.snrDb = -2;
        unnamed.hz = 14020000; unnamed.active = true;
        gone.hz = 14021000; gone.call = "W1AW";
        server.offer({a, b, unnamed, gone});

        // A logger does what QLog does: answers "login", then reads spots.
        QTcpSocket s;
        s.connectToHost("localhost", server.port());
        QByteArray got;
        const auto until = [&](const QByteArray &what) { return QTest::qWaitFor([&] { got += s.readAll(); return got.contains(what); }, 3000); };
        QVERIFY(until("login"));
        s.write("nonsense\r\n");
        QVERIFY(until("enter your call"));
        QVERIFY(!got.contains("DX de"));
        s.write("n5cs\r\n");
        QVERIFY(until("DL1ABC/P"));
        QVERIFY(until("Hello N5CS"));
        QCOMPARE(server.users(), QStringList("N5CS"));

        // How QLog reads a spot: spotter, kHz, call, comment, time.
        static const QRegularExpression spot("^DX de ([a-zA-Z0-9\\/]+).*:\\s+([0-9|.]+)\\s+([a-zA-Z0-9\\/]+)[^\\s]*\\s+(.*)\\s+(\\d{4}Z)");
        const auto spots = [&] {
            QList<QStringList> l;
            for (const QByteArray &x : got.split('\n'))
                if (const auto m = spot.match(QString::fromLatin1(x)); m.hasMatch()) l.push_back(m.capturedTexts().mid(1, 4));
            for (auto &x : l) x[3] = x[3].trimmed();
            return l;
        };
        QCOMPARE(spots(), (QList<QStringList>{{"N5CS", "14016.0", "AA5SH", "CW 23 dB 25 WPM CQ"}, {"N5CS", "1820.0", "DL1ABC/P", "CW -2 dB"}}));

        // The same station is not repeated, unless it moves.
        server.offer({a, b});
        a.hz += 100;
        server.offer({a, b});
        a.hz += 5000;
        server.offer({a, b});
        QVERIFY(until("14021.1"));
        QCOMPARE(spots().size(), 3);

        s.write("bye\r\n");
        QTRY_VERIFY(server.users().isEmpty());
        QTRY_COMPARE(s.state(), QAbstractSocket::UnconnectedState);
        SpotServer second;
        QVERIFY(!second.start(server.port()));
    }
    void readsClusterLines()
    {
        ClusterSpot s;
        QVERIFY(ClusterClient::parse("DX de W3LPL-#:   14025.3  JA1ABC       CW    23 dB  25 WPM  CQ      1234Z", s));
        QCOMPARE(s.hz, 14025300);
        QCOMPARE(s.call, "JA1ABC");
        QCOMPARE(s.spotter, "W3LPL-#");
        QVERIFY(s.skimmer);
        QVERIFY(ClusterClient::parse("DX de N9EN/4:    18077.0  OS5Z         op. Marc; tnx QSO!             1359Z EM79", s));
        QCOMPARE(s.comment, "op. Marc; tnx QSO!");
        QVERIFY(!s.skimmer);
        QVERIFY(ClusterClient::parse("DX de K1TTT:10368100.0  W1AW                                        0001Z", s));
        QVERIFY(!ClusterClient::parse("To ALL de K1ABC: DX de nothing", s));
        for (const char *a : {"dxc.w3lpl.net:7373", "localhost:23"}) QVERIFY(ClusterClient::validAddress(a));
        for (const char *a : {"", "host", "host:", "host:0", "host:70000", "a b:23"}) QVERIFY(!ClusterClient::validAddress(a));
    }
    void combinesClusters()
    {
        FakeCluster people("login: "), rbn("Please enter your call: ");
        SpotCenter center;
        SpotSettings v;
        v.serve = true;
        v.port = freePort();
        v.login = "AA5SH";
        v.nodes = {{true, "People", people.address(), {}}, {true, "RBN", rbn.address(), "AA5SH-2"}, {false, "Off", "localhost:1", {}}};
        center.apply(v);
        QTRY_COMPARE(people.got, "AA5SH\r\n");         // once, although the greeting mentions a login
        QTRY_COMPARE(rbn.got, "AA5SH-2\r\n");
        Logger logger(v.port, "aa5sh");
        QTRY_VERIFY(logger.got.contains("Hello AA5SH"));

        const QByteArray human = "DX de K1ABC:     14025.0  3Y0J         up 2                           1234Z";
        people.peer->write(human + "\a\a\r\n");
        rbn.peer->write(human + "\r\n");                                                       // the same again
        rbn.peer->write("DX de W3LPL-#:   14025.1  3Y0J           CW    23 dB  25 WPM  CQ      1234Z\r\n"
                        "DX de DL8LAS-#:  14024.9  3Y0J           CW    11 dB  25 WPM  CQ      1234Z\r\n"
                        "DX de DL8LAS-#:  14031.0  3Y0J           CW    11 dB  25 WPM  CQ      1235Z\r\n");
        people.peer->write("WWV de W0MU <18Z> :   SFI=150, A=5, K=2, No Storms -> No Storms\r\nDX de N5CS:      7005.0  W1AW         last    1236Z\r\n");
        QTRY_VERIFY(logger.got.contains("last"));
        QTRY_VERIFY(logger.got.contains("14031.0"));
        QCOMPARE(logger.got.count("up 2"), 1);
        QCOMPARE(logger.got.count("-#"), 2);            // one signal, then the other frequency
        QCOMPARE(logger.got.count("WWV de"), 1);
        QVERIFY(!logger.got.contains('\a'));
        QCOMPARE(center.recent().size(), 4);

        // A command goes to the cluster people use, and its answer comes back.
        people.peer->write("chatter\r\n");
        people.got.clear();
        rbn.got.clear();
        QTest::qWait(100);
        logger.write("dx 14025.0 K1ABC Tnx\r\n");
        QTRY_COMPARE(people.got, "dx 14025.0 K1ABC Tnx\r\n");
        people.peer->write("Spot accepted\r\n");
        QTRY_VERIFY(logger.got.contains("Spot accepted"));
        QVERIFY(!logger.got.contains("chatter"));
        QVERIFY(rbn.got.isEmpty());

        // A lost cluster is reported and does not disturb the rest.
        rbn.peer->disconnectFromHost();
        QTRY_VERIFY(center.nodeStatus("RBN").contains("trying again"));
        QVERIFY(center.nodeStatus("People").startsWith("Connected"));

        v.nodes[0].on = false;
        center.apply(v);
        QTRY_VERIFY(people.got.endsWith("bye\r\n"));
        QCOMPARE(logger.state(), QAbstractSocket::ConnectedState);
    }
    void filterMatchesCallsAndPlaces()
    {
        const auto hit = [](const char *pattern, const char *call) { return SpotFilter::matches({pattern}, call); };
        for (const char *c : {"W1AW", "W1AW/4", "W1AW/0", "W1AW/KH6", "W1AW/4KY", "KP4/W1AW", "W1AW/P"}) QVERIFY2(hit("W1AW", c), c);
        for (const char *c : {"W1AWX", "KW1AW", "W1A"}) QVERIFY2(!hit("W1AW", c), c);
        QVERIFY(hit("W1AW/*", "W1AW/4") && !hit("W1AW/*", "W1AW"));
        QVERIFY(hit("K?D", "K2D") && !hit("K?D", "K22D") && hit("*AW*", "W1AW/4") && hit("KH6*", "W1AW/KH6"));
        QVERIFY(hit("W3LPL", "W3LPL-#") && hit("DL8*", "DL8LAS-#") && !hit("M*", "W1AW/M"));
        QCOMPARE(SpotFilter::readList(" w1aw, k2d;K2D\nvp8* "), (QStringList{"W1AW", "K2D", "VP8*"}));
        QVERIFY(SpotFilter::matchesPark({"US-03*"}, "POTA US-0346 CW") && !SpotFilter::matchesPark({"US-0346"}, "POTA US-03461 CW"));
        QVERIFY(!SpotFilter::matchesPark({"CW"}, "POTA US-0346 CW"));

        const QStringList names{"NA", "SA", "EU", "AF", "AS", "OC"};
        const std::pair<const char *, const char *> places[] = {{"W3LPL-#", "NA"}, {"AA5SH", "NA"}, {"VE7CC", "NA"}, {"KH6LC", "OC"}, {"KP4AA", "NA"},
            {"KL7RA", "NA"}, {"XE2X", "NA"}, {"PY2ABC", "SA"}, {"LU1AA", "SA"}, {"PJ2T", "SA"}, {"PJ7AA", "NA"}, {"DL8LAS-#", "EU"}, {"G4ABC", "EU"},
            {"2E0ABC", "EU"}, {"EA5AA", "EU"}, {"EA8AA", "AF"}, {"RA3AA", "EU"}, {"RA9AA", "AS"}, {"R9AB", "AS"}, {"UA0ZK", "AS"}, {"UR5AA", "EU"}, {"JA1ABC", "AS"},
            {"BH4AA", "AS"}, {"VU2AA", "AS"}, {"A71AA", "AS"}, {"4X1AA", "AS"}, {"5B4AA", "AS"}, {"ZS6AA", "AF"}, {"3B8CF", "AF"}, {"3D2AA", "OC"}, {"CT3AA", "AF"},
            {"CT1AA", "EU"}, {"VK4CT", "OC"}, {"ZL2AA", "OC"}, {"DU1AA", "OC"}, {"YB1AA", "OC"}, {"9M2AA", "AS"}, {"9M6AA", "OC"}, {"DL/AA5SH", "EU"},
            {"AA5SH/KH6", "OC"}, {"W1AW/4", "NA"}, {"SV9AA", "EU"}, {"TF4X", "EU"}, {"HB9DCO", "EU"}, {"FY5KE", "SA"}, {"FK8AA", "OC"}, {"9A1AA", "EU"}};
        for (auto [call, where] : places) QVERIFY2(names.value(SpotFilter::continentOf(call)) == where, call);
        QCOMPARE(SpotFilter::continentOf("AA5SH/MM"), -1);

        const auto mode = [](double khz, const char *comment) { ClusterSpot s; s.hz = qRound64(khz * 1000); s.comment = comment; return SpotFilter::modeOf(s); };
        QCOMPARE(mode(14025, "CW    23 dB  25 WPM  CQ"), SpotMode::Cw);
        QCOMPARE(mode(14074, "FT8 -10 dB"), SpotMode::Digital);
        QCOMPARE(mode(14035, "RTTY"), SpotMode::Digital);
        QCOMPARE(mode(7030, "tnx QSO"), SpotMode::Cw);
        QCOMPARE(mode(14074, ""), SpotMode::Digital);
        QCOMPARE(mode(14250, "59 in TX"), SpotMode::Voice);
        QCOMPARE(mode(50313, ""), SpotMode::Digital);
        QCOMPARE(mode(144200, ""), SpotMode::Unknown);
    }
    void filterAndAlerts()
    {
        SpotCenter center;
        SpotSettings v;
        v.serve = true;
        v.port = freePort();
        v.filter.calls = {"W1AW"};
        v.filter.spotters = {"K9BAD"};
        v.filter.continentsOff = 1 << 2;                // Europe
        v.wanted = {"3Y0J", "US-0346"};
        center.apply(v);
        Logger logger(v.port, "AA5SH");
        QTRY_VERIFY(logger.got.contains("Hello"));
        QSignalSpy alerts(&center, &SpotCenter::wantedHeard);
        const auto spot = [&](const char *line) {
            ClusterSpot s;
            QVERIFY(ClusterClient::parse(line, s));
            center.receive(s);
        };
        spot("DX de K1ABC:     14045.0  W1AW/4       CW                             1234Z");
        spot("DX de K9BAD:     14025.0  3Y0J         nonsense                       1234Z");
        spot("DX de DL8LAS-#:  14025.0  3Y0J         CW    11 dB  25 WPM  CQ        1234Z");
        QCOMPARE(center.heldBack(), 3);
        QVERIFY(center.recent().isEmpty() && alerts.isEmpty());
        // The report left out must not count as a repeat of this one.
        spot("DX de W3LPL-#:   14025.0  3Y0J         CW    23 dB  25 WPM  CQ        1234Z");
        spot("DX de K3LR-#:    14025.1  3Y0J         CW    20 dB  25 WPM  CQ        1234Z");
        QTRY_VERIFY(logger.got.contains("W3LPL"));
        QCOMPARE(alerts.size(), 1);
        QCOMPARE(alerts[0][0].value<WantedSpot>().hz, 14025000);
        spot("DX de W3LPL-#:   21025.0  3Y0J         CW    23 dB  25 WPM  CQ        1234Z");
        QCOMPARE(alerts.size(), 2);                     // another band
        ClusterSpot park;
        park.hz = 7032000; park.call = park.spotter = "DL1ABC"; park.comment = "POTA US-0346 CW"; park.pota = true; park.line = "DX de DL1ABC: park";
        center.receive(park);
        QCOMPARE(alerts.size(), 3);
        QTRY_VERIFY(logger.got.contains("park"));       // whoever reported it
        QVERIFY(!logger.got.contains("W1AW") && !logger.got.contains("DL8LAS") && !logger.got.contains("K9BAD"));

        // The skimmer's own: filtered the same way, and announced also when not calling CQ.
        CwSpot a, b;
        a.hz = 10110000; a.call = "3Y0J"; a.active = a.known = true;
        b.hz = 10112000; b.call = "W1AW/0"; b.active = b.known = b.cq = true;
        center.offer({a, b});
        QCOMPARE(alerts.size(), 4);
        center.offer({a, b});
        QCOMPARE(alerts.size(), 4);
        // Changing the filter also clears what is already on the spectrum.
        QCOMPARE(center.recent().size(), 3);
        v.filter.bandsOff = 1 << 7;                     // 15 m
        v.filter.modesOff = 0;
        center.apply(v);
        QCOMPARE(center.recent().size(), 2);
        QTest::qWait(100);
        QVERIFY(!logger.got.contains("W1AW"));
    }
    void sendsOnlyStationsCallingCq()
    {
        SpotCenter center;
        SpotSettings v;
        v.serve = true;
        v.port = freePort();
        center.apply(v);
        Logger logger(v.port, "AA5SH");
        QTRY_VERIFY(logger.got.contains("Hello"));
        CwSpot cq, contact, unlisted;
        cq.hz = 14010000; cq.call = "K1ABC"; cq.active = cq.known = cq.cq = true;
        contact.hz = 14012000; contact.call = "W1AW"; contact.active = contact.known = true;
        unlisted.hz = 14014000; unlisted.call = "N5CS"; unlisted.active = unlisted.cq = true;
        center.offer({cq, contact, unlisted});
        QTRY_VERIFY(logger.got.contains("K1ABC"));
        QVERIFY(!logger.got.contains("W1AW") && !logger.got.contains("N5CS"));
        v.listedOnly = false;
        center.apply(v);
        contact.cq = true;                              // finished, and calls again
        center.offer({cq, contact, unlisted});
        QTRY_VERIFY(logger.got.contains("W1AW") && logger.got.contains("N5CS"));
        QCOMPARE(logger.got.count("K1ABC"), 1);
    }
    void readsParkActivators()
    {
        const QByteArray json = R"([
            {"activator":"W1AW/4KY","frequency":"14062.5","mode":"CW","reference":"US-0346","spotTime":"2026-12-24T05:19:30","spotter":"W5ZN-#","comments":"RBN 13 dB"},
            {"activator":"N5CS","frequency":"7200","mode":"SSB","reference":"US-1234","spotTime":"2026-12-24T05:20:00","spotter":"N5CS","comments":"QRT, thanks"},
            {"activator":"K1 ABC","frequency":"7200","mode":"SSB","reference":"US-1234","spotTime":"","spotter":"","comments":null},
            {"activator":"DL1ABC","frequency":"7032","mode":"CW","reference":"DE-0001","spotTime":"bad","spotter":"some app","comments":null}])";
        const auto spots = PotaClient::parse(json);
        QCOMPARE(spots.size(), 2);
        QCOMPARE(spots[0].line.simplified(), "DX de W5ZN: 14062.5 W1AW/4KY POTA US-0346 CW 0519Z");
        QCOMPARE(spots[1].spotter, "DL1ABC");
        QVERIFY(PotaClient::parse("<html>").isEmpty());

        PotaClient p;
        QSignalSpy news(&p, &PotaClient::spotReceived);
        p.take(spots);
        p.take(spots);                                  // a minute later, unchanged
        QCOMPARE(news.size(), 2);
        auto moved = spots;
        moved[0].hz += 2000;
        p.take(moved);
        QCOMPARE(news.size(), 3);
    }
};
QTEST_GUILESS_MAIN(SpotTest)
#include "spot_test.moc"
