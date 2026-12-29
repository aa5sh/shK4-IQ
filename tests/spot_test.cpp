#include "log/Geo.h"
#include "net/SpotCenter.h"
#include "net/Bands.h"
#include <QFile>
#include <QRegularExpression>
#include <QSignalSpy>
#include <QSqlDatabase>
#include <QSqlQuery>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QTest>
#include <QTimeZone>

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
    void callsBelongToCountries_data()
    {
        QTest::addColumn<int>("dxcc");
        const std::pair<const char *, int> calls[] = {
            {"AA5SH", 291}, {"W1AW/4", 291}, {"W1AW/4KY", 291}, {"AA5SH/M", 291}, {"M/AA5SH", 223}, {"DL/AA5SH", 230}, {"AA5SH/KH6", 110},
            {"KH6XYZ/4", 291}, {"KG4AB", 105}, {"KG4ABC", 291}, {"UA1ABC", 54}, {"UA1ABC/9", 15}, {"IT9ABC", 248}, {"DL1ABC/P", 230},
            {"EA8ABC", 29}, {"EA1ABC/DMR", 281}, {"JA1XYZ-#", 339}, {"DL1ABC/MM", 0}, {"QQ1ABC", 0}};
        for (const auto &[call, dxcc] : calls) QTest::newRow(call) << dxcc;
    }
    void callsBelongToCountries()
    {
        static const Countries c;
        QFETCH(int, dxcc);
        QCOMPARE(c.find(QTest::currentDataTag()), dxcc);
        if (dxcc == 248) QCOMPARE(c.name(dxcc), "Italy");
    }
    void placesAndTheSun()
    {
        static const Countries c;
        const auto close = [](std::optional<GeoPoint> p, double lat, double lon, double within) {
            return p && std::abs(p->lat - lat) < within && std::abs(p->lon - lon) < within;
        };
        QVERIFY(close(c.where("DL1ABC"), 51, 10, 1));
        QVERIFY(close(c.where("JA1XYZ-#"), 36.4, 138.4, 1));        // east is positive
        QVERIFY(close(c.where("LU4AA"), -32.5, -62.1, 1));
        QVERIFY(close(c.where("W6XYZ"), 36.5, -120, .1) && close(c.where("AA5SH"), 32.5, -95, .1));
        QVERIFY(close(c.where("AA5SH/6"), 36.5, -120, .1) && close(c.where("VE3/AA5SH"), 45, -79.5, .1));
        QVERIFY(close(c.where("VE7ABC"), 51, -121.5, .1) && close(c.where("VO1ABC"), 48.5, -56, .1) && close(c.where("VK6RBP"), -28.5, 120, .1));
        QVERIFY(close(c.where("KH6RS"), 21, -157.5, 2) && close(c.where("M/AA5SH"), 52.8, -1.5, 1) && close(c.where("RR9O"), 56, 80, 1));
        QVERIFY(!c.where("QQ1ABC") && !c.where("DL1ABC/MM") && !c.where(""));

        QVERIFY(close(geo::fromLocator("FN31"), 41.5, -73, .001) && close(geo::fromLocator("fn31pr"), 41.729, -72.708, .001));
        QVERIFY(close(geo::fromLocator("RE78"), -41.5, 175, .001));
        QVERIFY(!geo::fromLocator("FN3") && !geo::fromLocator("ZZ99") && !geo::fromLocator("FN31p") && !geo::fromLocator(""));

        // New York to London, and Sydney to Santiago across the date line
        const GeoPoint ny{40.7, -74}, london{51.5, -.1}, sydney{-33.9, 151.2}, santiago{-33.4, -70.7};
        QVERIFY(std::abs(geo::distanceKm(ny, london) - 5570) < 20 && std::abs(geo::bearing(ny, london) - 51.2) < .5);
        QVERIFY(std::abs(geo::distanceKm(sydney, santiago) - 11340) < 40);
        const auto path = geo::shortPath(ny, london, 10);
        QVERIFY(path.size() == 11 && close(path.first(), ny.lat, ny.lon, 1e-6) && close(path.last(), london.lat, london.lon, 1e-6) && path[5].lat > 52);

        // Overhead: the solstices and an equinox, and noon at Greenwich to the equation of time
        const auto sun = [](const char *t) { return geo::sunAt(QDateTime::fromString(t, Qt::ISODate).toMSecsSinceEpoch()); };
        QVERIFY(close(sun("2026-06-21T12:00:00Z"), 23.44, .45, .2));
        QVERIFY(close(sun("2026-12-21T12:00:00Z"), -23.44, -.45, .3));
        QVERIFY(close(sun("2026-03-20T14:46:00Z"), 0, -39.6, .3));
        QVERIFY(close(sun("2026-11-03T00:00:00Z"), -14.9, 175.9, .4));      // the sun is 16 minutes ahead
        // Sunset in New York on December 25, 2026 is at 21:33 UTC, with the sun .8 degrees down.
        QVERIFY(std::abs(geo::sunHeight(ny, sun("2026-12-25T21:33:00Z")) + .8) < .5);
    }
    void logSaysWhatIsNeeded_data()
    {
        QTest::addColumn<QByteArray>("text");
        // Germany on 20 m CW, confirmed, and 40 m FT8; Italy on 2 m, without a country in the log.
        QTest::newRow("log.adi") << QByteArray("Exported <by> a logger\n<ADIF_VER:5>3.1.4 <EOH>\n"
            "<CALL:6>DL1ABC<BAND:3>20M<MODE:2>CW<DXCC:3>230<LOTW_QSL_RCVD:1>Y<NAME:8>J\xc3\xb6rg<x><EOR>\n"
            "<call:6:S>DL2ABC <freq:5>7.074 <mode:3>FT8 <dxcc:3>230 <qsl_rcvd:1>N <eor>\n<CALL:5>IK1AB<BAND:2>2m<MODE:3>SSB<EOR>");
        QTest::newRow("log.adx") << QByteArray("<?xml version=\"1.0\"?><ADX><HEADER><PROGRAMID>x</PROGRAMID></HEADER><RECORDS>"
            "<RECORD><CALL>DL1ABC</CALL><BAND>20m</BAND><MODE>CW</MODE><DXCC>230</DXCC><QSL_RCVD>Y</QSL_RCVD><APP N=\"1\">z</APP></RECORD>"
            "<RECORD><CALL>DL2ABC</CALL><BAND>40m</BAND><MODE>FT8</MODE><DXCC>230</DXCC></RECORD>"
            "<RECORD><CALL>IK1AB</CALL><BAND>2m</BAND><MODE>SSB</MODE></RECORD></RECORDS></ADX>");
        QTest::newRow("qlog.db") << QByteArray();
    }
    void logSaysWhatIsNeeded()
    {
        QFETCH(QByteArray, text);
        QTemporaryDir dir;
        const QString path = dir.filePath(QTest::currentDataTag());
        const auto write = [&](const QByteArray &t) { QFile f(path); return f.open(QIODevice::WriteOnly) && f.write(t) == t.size(); };
        const auto sql = [&](const QStringList &l) {
            { auto db = QSqlDatabase::addDatabase("QSQLITE", "make"); db.setDatabaseName(path); db.open(); QSqlQuery q(db);
              for (const QString &s : l) if (!q.exec(s)) qWarning("bad SQL"); }
            QSqlDatabase::removeDatabase("make");
        };
        if (text.isEmpty())
            sql({"PRAGMA journal_mode=WAL", "CREATE TABLE contacts (callsign TEXT, band TEXT, freq REAL, mode TEXT, dxcc INTEGER, qsl_rcvd TEXT, lotw_qsl_rcvd TEXT)",
                 "INSERT INTO contacts VALUES ('DL1ABC','20m',14.02,'CW',230,'N','Y'), ('DL2ABC','40m',7.074,'FT8',230,'N','N'), ('IK1AB','2m',144.3,'SSB',NULL,'N','N')"});
        else
            QVERIFY(write(text));

        LogBook b;
        QVERIFY(!b.need("3Y0J", 14020000, SpotMode::Cw));       // no log, no needs
        b.setFile(path, false);
        QTRY_VERIFY2(b.isLoaded(), qPrintable(b.status()));
        QCOMPARE(b.status(), "3 contacts, 2 countries worked, 1 confirmed");
        QVERIFY(!b.need("DK5XX", 14020000, SpotMode::Cw));
        QVERIFY(!b.need("DK5XX", 7020000, SpotMode::Cw));       // the band counts in any mode
        const Need band = b.need("DK5XX", 21020000, SpotMode::Voice);
        QVERIFY(band.newBand && band.newMode && !band.newCountry);
        QCOMPARE(band.mark(21020000, SpotMode::Voice), "new 15m");
        QCOMPARE(band.text(21020000, SpotMode::Voice), "Fed. Rep. of Germany, new on 15m and in voice");
        QCOMPARE(b.need("DK5XX", 7100000, SpotMode::Voice).mark(7100000, SpotMode::Voice), "new voice");
        QVERIFY(b.need("I2AAA", 14200000, SpotMode::Voice).newBand);
        QVERIFY(b.need("3Y0J", 14020000, SpotMode::Cw).newCountry);
        QVERIFY(!b.need("3Y0J/MM", 14020000, SpotMode::Cw));

        b.setFile(path, true);                                  // confirmed only
        QVERIFY(!b.need("DK5XX", 14020000, SpotMode::Cw));
        QVERIFY(b.need("DK5XX", 7100000, SpotMode::Cw).newBand);
        QVERIFY(b.need("I2AAA", 14200000, SpotMode::Voice).newCountry);
    }
    void badLogsAreReported()
    {
        QTemporaryDir dir;
        LogBook b;
        for (const auto &[name, text] : {std::pair{"a.adi", "hello"}, {"b.adx", "<?xml version=\"1.0\"?><ADX><RECORD><CALL>DL1ABC"}, {"c.db", "SQLite format 3"}}) {
            QFile f(dir.filePath(name));
            QVERIFY(f.open(QIODevice::WriteOnly) && f.write(text) > 0);
            f.close();
            QSignalSpy changed(&b, &LogBook::changed);
            b.setFile(f.fileName(), false);
            QTRY_VERIFY(changed.size() >= 2);
            QVERIFY(!b.isLoaded() && !b.status().isEmpty() && !b.status().startsWith("Reading"));
        }
        for (const char *n : {"qlog_backup_20260101.adx", "qlog_backup_20260301.db", "qlog_backup_20260201.adx", "other.adx"}) {
            QFile f(dir.filePath(n));
            QVERIFY(f.open(QIODevice::WriteOnly));
        }
        QCOMPARE(LogBook::newest(dir.filePath("qlog_backup_20260101.adx")), dir.filePath("qlog_backup_20260301.db"));
        QCOMPARE(LogBook::newest(dir.filePath("other.adx")), dir.filePath("other.adx"));
    }
    void clustersAreAskedForRecentSpots()
    {
        FakeCluster cluster("login: ");
        QTemporaryDir dir;
        QFile log(dir.filePath("log.adi"));
        QVERIFY(log.open(QIODevice::WriteOnly) && log.write("<EOH><CALL:6>DL1ABC<BAND:3>20m<MODE:2>CW<EOR>") > 0);
        log.close();
        SpotCenter center;
        QSignalSpy alerts(&center, &SpotCenter::wantedHeard);
        SpotSettings v;
        v.logFile = log.fileName();
        center.apply(v);
        QTRY_VERIFY(center.log().isLoaded());
        v.serve = true;
        v.port = freePort();
        v.login = "AA5SH";
        v.nodes = {{true, "Test", cluster.address(), {}}};
        center.apply(v);
        QTRY_VERIFY(cluster.got.contains("AA5SH"));
        Logger logger(v.port, "AA5SH");
        QTRY_VERIFY_WITH_TIMEOUT(cluster.got.contains("sh/dx/100\r\n"), 5000);
        cluster.peer->write("Unknown command\r\n");
        QTRY_VERIFY_WITH_TIMEOUT(cluster.got.contains("sh/dx 100\r\n"), 10000);        // the other way to write it
        const auto line = [](const char *khz, const char *call, int ago) {
            const auto t = QDateTime::currentDateTimeUtc().addSecs(-60 * ago);
            return QString("%1  %2       %3Z  CW up 2          <W3LPL>\r\n").arg(khz, call, QLocale::c().toString(t, "d-MMM-yyyy HHmm")).toLatin1();
        };
        cluster.peer->write(line("14021.0", "3Y0J", 5) + line("14022.0", "VP8AAA", 25) + line("14023.0", "DL5XYZ", 45));
        QTRY_COMPARE(center.recent().size(), 2);        // the last is too old
        QCOMPARE(center.recent()[0].call, "3Y0J");
        QCOMPARE(center.recent()[1].comment, "CW up 2");
        QVERIFY(std::abs(QDateTime::currentMSecsSinceEpoch() - center.recent()[1].heardMs - 25 * 60000) < 65000);
        QCOMPARE(alerts.size(), 1);                     // a new country, and not long ago
        QVERIFY(alerts[0][0].value<WantedSpot>().detail.startsWith("new country, Bouvet"));
        // Live again: from now on.
        cluster.peer->write("DX de K1ABC:     14022.0  VP8AAA       up                             " + QDateTime::currentDateTimeUtc().toString("HHmm").toLatin1() + "Z\r\n");
        QTRY_COMPARE(center.recent()[0].call, "VP8AAA");
        QTRY_VERIFY(logger.got.contains("VP8AAA"));
        QVERIFY(!logger.got.contains("3Y0J"));          // the logger is not sent old ones
        v.keepMinutes = 5;
        center.apply(v);
        QCOMPARE(center.recent().size(), 1);
    }
    void spotsReachALogger()
    {
        SpotServer server;
        QVERIFY2(server.start(0), qPrintable(server.error()));
        SkimmerSpot a, b, unnamed, gone;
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
        SkimmerSpot a, b;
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
        SkimmerSpot cq, contact, unlisted;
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
        SkimmerSpot ft8;                                // checked by its message, so it need not be listed
        ft8.hz = 14074700; ft8.dialHz = 14074000; ft8.call = "LZ911TD"; ft8.snrDb = -12; ft8.mode = SkimMode::Ft8;
        ft8.active = ft8.cq = true;
        v.listedOnly = true;
        center.apply(v);
        center.offer({ft8});
        QTRY_VERIFY(logger.got.contains("14074.7  LZ911TD       FT8 -12 dB CQ"));
        v.filter.modesOff = 1 << int(SpotMode::Digital);
        center.apply(v);
        ft8.call = "3Z0XMAS";
        center.offer({ft8, cq});
        QTest::qWait(200);
        QVERIFY(!logger.got.contains("3Z0XMAS"));
    }
    void listsWhoHearsMe()
    {
        FakeCluster cluster("login: ");
        SpotCenter center;
        QSignalSpy changed(&center, &SpotCenter::reportsChanged);
        SpotSettings v;
        v.login = "AA5SH-2";
        v.nodes = {{true, "test", cluster.address(), {}}};
        v.filter.continentsOff = 1 << 1 | 1 << 2;           // hides spotters elsewhere, but not who hears me
        v.filter.modesOff = 1 << int(SpotMode::Digital);
        center.apply(v);
        QTRY_VERIFY(cluster.got.contains("AA5SH-2"));
        const auto say = [&](const char *spotter, double khz, const char *call, const char *comment) {
            cluster.peer->write(QString("DX de %1 %2  %3 %4 %5Z\r\n").arg(QString(spotter) + ':', -10).arg(khz, 8, 'f', 1).arg(call, -13)
                                    .arg(comment, -30).arg(QDateTime::currentDateTimeUtc().toString("HHmm")).toLatin1());
        };
        say("W3LPL-#", 14025.1, "AA5SH", "CW    23 dB  25 WPM  CQ");
        say("DL8LAS-#", 14025.0, "AA5SH", "CW     7 dB  25 WPM  CQ");
        say("DL8LAS-1-#", 14025.0, "AA5SH", "CW    12 dB  25 WPM  CQ");
        say("JA1ABC-#", 14074.9, "AA5SH", "FT8  -14 dB  CQ");
        say("PY2XYZ", 14025.0, "AA5SH/P", "599 tnx QSO");
        say("W3LPL-#", 14030.0, "AA5SHX", "CW    40 dB  25 WPM  CQ");      // somebody else
        say("W3LPL-#", 7025.0, "AA5SH", "CW    31 dB  24 WPM  CQ");
        QTRY_COMPARE(center.ownReports().size(), 6);
        const auto l = center.ownReports();
        QCOMPARE(l[0].spotter, "W3LPL");
        QCOMPARE(*l[0].snrDb, 31);
        QCOMPARE(l[0].wpm, 24);
        QCOMPARE(l[0].mode, "CW");
        QCOMPARE(kBands[l[0].band].name, "40");
        QCOMPARE(l[2].spotter, "DL8LAS-1");
        QCOMPARE(*l[4].snrDb, -14);
        QCOMPARE(l[4].mode, "FT8");
        QVERIFY(l[5].spotter == "PY2XYZ" && !l[5].snrDb && l[5].mode == "CW");
        const auto best = OwnReports::best(l);
        QCOMPARE(best.size(), 3);                           // NA, EU and AS
        QCOMPARE(SpotFilter::kContinents[best[1].continent], "EU");
        QCOMPARE(*best[1].snrDb, 12);
        QCOMPARE(center.log().countryOf(l[2].spotter.section('-', 0, 0)), "Fed. Rep. of Germany");

        say("W3LPL-#", 14025.1, "AA5SH", "CW    18 dB  25 WPM  CQ");       // the latest counts
        QTRY_COMPARE(center.ownReports()[1].snrDb.value_or(0), 18);
        QCOMPARE(center.ownReports().size(), 6);
        center.clearReports();
        QVERIFY(center.ownReports().isEmpty());
        say("K3LR-#", 14025.1, "AA5SH", "CW    20 dB  25 WPM  CQ");
        QTRY_COMPARE(center.ownReports().size(), 1);
        v.login = "W1AW";
        center.apply(v);
        QVERIFY(center.ownReports().isEmpty());
        QVERIFY(!changed.isEmpty());
    }
    void ownReportsAge()
    {
        OwnReports r;
        r.setCall("aa5sh");
        ClusterSpot s;
        s.call = "AA5SH"; s.spotter = "W3LPL-#"; s.hz = 14025000; s.comment = "CW 10 dB";
        s.history = true;
        const qint64 now = 1'800'000'000'000;
        s.heardMs = now - 30 * 60000;
        QVERIFY(r.add(s, now));
        s.heardMs = now - 40 * 60000;
        QVERIFY(!r.add(s, now));                            // older than what is known
        QCOMPARE(r.list(now).size(), 1);
        QVERIFY(r.list(now + 31 * 60000).isEmpty());
        r.clear(now);
        s.heardMs = now - 60000;
        QVERIFY(!r.add(s, now));                            // from before starting over
    }
    void asksPskReporterWhoHears()
    {
        const QByteArray xml = R"(<?xml version="1.0"?>
<receptionReports >
  <lastSequenceNumber value="76348039727"/>
  <receptionReport receiverCallsign="DL9ABC" receiverLocator="JO62qm" senderCallsign="AA5SH" senderLocator="EM12" frequency="14075123" flowStartSeconds="%1" mode="FT8" isSender="1" sNR="-12" />
  <receptionReport receiverCallsign="VK3XYZ" receiverLocator="?" senderCallsign="AA5SH/4" frequency="14071200" flowStartSeconds="%1" mode="PSK31" />
  <receptionReport receiverCallsign="K1ABC" receiverLocator="FN42" senderCallsign="N1DQ" frequency="14075123" flowStartSeconds="%1" mode="FT8" sNR="3" />
  <receptionReport receiverCallsign="" senderCallsign="AA5SH" frequency="14075123" flowStartSeconds="%1" />
</receptionReports>)";
        const QByteArray answer = QByteArray(xml).replace("%1", QByteArray::number(QDateTime::currentSecsSinceEpoch() - 90));
        QVERIFY(PskReporter::parse("<html>Too many queries", "AA5SH").isEmpty());
        QTcpServer web;
        QVERIFY(web.listen(QHostAddress::LocalHost));
        QList<QByteArray> asked;
        connect(&web, &QTcpServer::newConnection, this, [&] {
            auto *s = web.nextPendingConnection();
            connect(s, &QTcpSocket::readyRead, this, [&, s] {
                asked << s->readAll();
                s->write("HTTP/1.1 200 OK\r\nContent-Type: text/xml\r\nConnection: close\r\nContent-Length: " + QByteArray::number(answer.size()) + "\r\n\r\n" + answer);
                s->disconnectFromHost();
            });
        });
        SpotCenter center;
        center.pskReporter().setServers(QUrl(QString("http://127.0.0.1:%1/query").arg(web.serverPort())), "127.0.0.1", 9);
        SpotSettings v;
        v.login = "AA5SH-2";
        center.apply(v);
        QTest::qWait(200);
        QVERIFY(asked.isEmpty());                           // not unless it is turned on
        v.pskReporter = true;
        center.apply(v);
        QTRY_COMPARE(center.ownReports().size(), 2);
        QVERIFY2(asked[0].contains("senderCallsign=AA5SH&") && !asked[0].contains("lastseqno"), asked[0]);
        const OwnReport r = center.ownReports()[0];
        QVERIFY(r.spotter == "DL9ABC" && r.snrDb == -12 && r.mode == "FT8" && r.locator == "JO62qm" && r.hz == 14075123 && r.band == 5);
        QVERIFY(center.ownReports()[1].locator.isEmpty() && !center.ownReports()[1].snrDb);
        QVERIFY(center.pskReporter().askStatus().startsWith("Connected"));
        // Neither saving again nor turning it off and on asks sooner than allowed.
        center.apply(v);
        v.pskReporter = false;
        center.apply(v);
        v.pskReporter = true;
        center.apply(v);
        QTest::qWait(300);
        QCOMPARE(asked.size(), 1);
    }
    void sharesOnlyWhenToldTo()
    {
        // Reads a datagram by the formats it carries. First the example on pskreporter.info itself.
        struct Record { QMap<int, QByteArray> f; };
        struct Packet { quint32 time = 0, sequence = 0, session = 0; QList<Record> receivers, senders; bool ok = false, formats = false; };
        QMap<int, QList<std::pair<int, int>>> known;         // as the server remembers them
        const auto read = [&known](const QByteArray &d) {
            Packet p;
            const auto n = [&d](qsizetype at, int size) { quint64 v = 0; for (int i = 0; i < size; ++i) v = v << 8 | quint8(d[at + i]); return v; };
            if (d.size() < 16 || n(0, 2) != 10 || n(2, 2) != quint64(d.size()) || d.size() % 4) return p;
            p.time = quint32(n(4, 4)), p.sequence = quint32(n(8, 4)), p.session = quint32(n(12, 4));
            for (qsizetype at = 16; at < d.size();) {
                const int id = int(n(at, 2)), size = int(n(at + 2, 2));
                const qsizetype end = at + size;
                if (size < 4 || end > d.size()) return p;
                qsizetype i = at + 4;
                if (id == 2 || id == 3) {
                    p.formats = true;
                    const int name = int(n(i, 2)), fields = int(n(i + 2, 2));
                    i += id == 3 ? 6 : 4;
                    known[name].clear();
                    for (int k = 0; k < fields; ++k) {
                        const int field = int(n(i, 2)), length = int(n(i + 2, 2));
                        i += 4;
                        if (field & 0x8000) { if (n(i, 4) != 30351) return p; i += 4; }
                        known[name] << std::pair(field & 0x7fff, length);
                    }
                } else {
                    if (!known.contains(id)) return p;
                    while (end - i >= 4) {
                        Record r;
                        for (const auto &[field, length] : known[id]) {
                            const int l = length == 0xffff ? int(n(i++, 1)) : length;
                            r.f[field] = d.mid(i, l);
                            i += l;
                        }
                        if (i > end) return p;
                        (r.f.contains(2) ? p.receivers : p.senders) << r;
                    }
                }
                at = end;
            }
            p.ok = true;
            return p;
        };
        const auto number = [](const QByteArray &b) { quint64 v = 0; for (char c : b) v = v << 8 | quint8(c); return v; };
        const QByteArray receiver = QByteArray::fromHex("99920020 044E3144510646 4E343268 6E0D486F 6D656272 65772076 352E3600 00");
        const QByteArray example = QByteArray::fromHex("000A00AC 47953272 00000001 00000000 00030024 99920003 0001 8002FFFF0000768F 8004FFFF0000768F 8008FFFF0000768F 0000"
            "0002002C 99930005 8001FFFF0000768F 800500040000768F 800AFFFF0000768F 800B00010000768F 00960004") + receiver
            + QByteArray::fromHex("9993002C 044E314451 00D6B327 0350534B 01 47953254 064B42314D4258 00D6B4CB 0350534B 01 47953268 0000");
        const Packet e = read(example);
        QVERIFY(e.ok && e.senders.size() == 2 && e.senders[1].f[1] == "KB1MBX" && number(e.senders[0].f[5]) == 14070567);
        known.clear();
        const QByteArray mine = PskReporter::packet("N1DQ", "FN42hn", "Homebrew v5.6", {{"KB1MBX", "FT8", 14070987, 1200960104000, -7}}, 1200960114, 4, 77, true);
        QVERIFY(mine.contains(receiver) && mine.mid(16, 36) == example.mid(16, 36));
        const Packet m = read(mine);
        QVERIFY(m.ok && m.formats && m.time == 1200960114 && m.sequence == 4 && m.session == 77 && m.senders.size() == 1);
        QVERIFY(qint8(m.senders[0].f[6][0]) == -7 && number(m.senders[0].f[150]) == 1200960104 && m.senders[0].f[10] == "FT8" && m.senders[0].f[11] == QByteArray(1, 1));

        QUdpSocket server;
        QVERIFY(server.bind(QHostAddress::LocalHost));
        SpotCenter center;
        PskReporter &psk = center.pskReporter();
        psk.setServers(QUrl(), "127.0.0.1", server.localPort());
        const qint64 now = QDateTime::currentMSecsSinceEpoch();
        const auto heard = [&](const char *call, SkimMode mode, qint64 hz, bool cq, bool sure) {
            SkimmerSpot s;
            s.call = call; s.mode = mode; s.hz = hz; s.cq = cq; s.known = sure; s.active = true; s.snrDb = 9; s.heardMs = now - 2000;
            if (s.slotted()) s.slotMs = now / 15000 * 15000 - 15000;
            return s;
        };
        const QList<SkimmerSpot> spots{heard("DL1ABC", SkimMode::Ft8, 14075500, false, false), heard("W1AW", SkimMode::Cw, 14030100, true, true),
                                       heard("K1ZZ", SkimMode::Cw, 14031000, false, true),         // in a contact: which of the two?
                                       heard("K1XX", SkimMode::Rtty, 14085000, true, false),       // perhaps misread
                                       heard("AA5SH", SkimMode::Ft8, 14075000, true, true)};       // oneself
        SpotSettings v;
        v.login = "AA5SH-1";
        center.setLocator("em12kx");
        center.apply(v);
        center.offer(spots);
        psk.sendNow(now);
        v.shareHeard = true;
        center.setLocator("nowhere");
        center.apply(v);
        center.offer(spots);
        psk.sendNow(now);
        QVERIFY(psk.shareStatus().contains("locator"));
        QTest::qWait(200);
        QVERIFY(!server.hasPendingDatagrams());             // off, or without a locator

        center.setLocator("em12kx");
        center.offer(spots);
        QTest::qWait(100);
        QVERIFY(!server.hasPendingDatagrams());             // gathered first
        known.clear();
        const auto next = [&] {
            if (!QTest::qWaitFor([&] { return server.hasPendingDatagrams(); }, 3000)) return Packet();
            QByteArray d(server.pendingDatagramSize(), 0);
            server.readDatagram(d.data(), d.size());
            return read(d);
        };
        psk.sendNow(now);
        const Packet p = next();
        QVERIFY(p.ok && p.formats && p.receivers.size() == 1 && p.senders.size() == 2 && p.sequence == 0);
        QVERIFY(p.receivers[0].f[2] == "AA5SH" && p.receivers[0].f[4] == "EM12KX");
        for (const Record &r : p.senders) {
            const bool ft8 = r.f[10] == "FT8";
            QCOMPARE(r.f[1], ft8 ? "DL1ABC" : "W1AW");
            QCOMPARE(number(r.f[150]), quint64((ft8 ? now / 15000 * 15000 - 15000 : now - 2000) / 1000));      // when it began
        }
        // The same stations again: not within the hour. On another band: yes.
        center.offer(spots);
        psk.sendNow(now);
        QTest::qWait(100);
        QVERIFY(!server.hasPendingDatagrams());
        QList<SkimmerSpot> many{heard("W1AW", SkimMode::Cw, 7030100, true, true)};
        for (int i = 0; i < 99; ++i) many << heard(qPrintable(QString("DL%1XYZ").arg(i, 2, 10, QChar('0'))), SkimMode::Ft8, 7075000 + i, false, false);
        center.offer(many);
        psk.sendNow(now);
        int got = 0;
        bool formats = false;
        for (int i = 0; i < 3; ++i) {
            const Packet q = next();
            QVERIFY(q.ok && q.sequence == quint32(2 + got) && q.session == p.session);
            got += int(q.senders.size());
            formats = q.formats;
        }
        QVERIFY(got == 100 && !formats);                    // the formats are in the first three
        v.shareHeard = false;
        center.offer({heard("ZL2ABC", SkimMode::Ft8, 14075500, true, false)});
        center.apply(v);
        psk.sendNow(now);
        QTest::qWait(100);
        QVERIFY(!server.hasPendingDatagrams());
    }
    void pskRechecksQueuedReports()
    {
        QUdpSocket server;
        QVERIFY(server.bind(QHostAddress::LocalHost, 0));
        PskReporter psk;
        psk.setServers({}, "127.0.0.1", server.localPort());
        psk.setCall("AA5SH");
        psk.setSharing(true, "EM12");
        const auto spot = [](QString call, qint64 at) {
            SkimmerSpot s;
            s.call = call;
            s.hz = 14074000;
            s.mode = SkimMode::Ft8;
            s.slotMs = at;
            return s;
        };
        const auto packet = [&] {
            if (!QTest::qWaitFor([&] { return server.hasPendingDatagrams(); }, 2000)) return QByteArray();
            QByteArray data(server.pendingDatagramSize(), 0);
            server.readDatagram(data.data(), data.size());
            return data;
        };
        const qint64 now = QDateTime::currentMSecsSinceEpoch();
        // A connected socket can survive a long sleep. Keep only fresh spots.
        const auto stale = spot("W1AW", now - 7200000);
        psk.offer({stale}, stale.slotMs);
        psk.offer({spot("DL1ABC", now - 1000)}, now);
        psk.sendNow(now);
        const auto first = packet();
        QVERIFY(first.contains("DL1ABC") && !first.contains("W1AW"));
        // A visitor heard from EM12 must not be reported from FN31, even
        // if the skimmer offers it again after the operator changes location.
        const auto old = spot("N7QXB", now - 2000);
        psk.offer({old}, now);
        psk.setSharing(true, "FN31");
        const auto later = QDateTime::currentMSecsSinceEpoch() + 30000;
        psk.offer({old, spot("DL1ABC", later)}, later);
        psk.setSharing(true, "fn31");
        psk.sendNow(later);
        const auto second = packet();
        QVERIFY(second.contains("FN31") && second.contains("DL1ABC") && !second.contains("N7QXB"));
        psk.offer({spot("DL1ABC", later + 1000)}, later + 1000);
        psk.sendNow(later + 1000);
        QTest::qWait(100);
        QVERIFY(!server.hasPendingDatagrams());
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
