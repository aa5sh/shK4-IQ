#include "voice/SpeechModel.h"
#include "voice/VoiceFilter.h"
#include "voice/VoiceReader.h"
#include <QSignalSpy>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QTest>
#include <cmath>
#include <random>

class VoiceTest : public QObject {
    Q_OBJECT
    // Three voice-like tones above 7.200 MHz in noise, on during the given seconds.
    static void speak(VoiceReader &r, double seconds, const QList<std::pair<double, double>> &on, int channel = 0)
    {
        static std::mt19937 random(7);
        std::normal_distribution<float> noise(0, .003f);
        constexpr int rate = 96000, n = 960;
        for (int k = 0; k * n < seconds * rate; ++k) {
            auto f = std::make_shared<IqFrame>();
            f->channel = channel, f->rate = rate, f->centerHz = 7190000, f->sequence = quint64(k), f->utcMs = 1'000'000 + k * 10;
            for (int i = 0; i < n; ++i) {
                const double t = double(k * n + i) / rate;
                std::complex<float> v(noise(random), noise(random));
                if (std::any_of(on.begin(), on.end(), [t](const auto &o) { return t >= o.first && t < o.second; }))
                    for (const double hz : {10500., 11100., 11900.})
                        v += std::polar(float(.03 * (1 + .8 * std::sin(2 * M_PI * 4 * t))), float(std::fmod(2 * M_PI * hz * t, 2 * M_PI)));
                f->samples.push_back(v);
            }
            r.process(f);
        }
    }
    static VoiceText judged(const QString &text, float sure, double seconds = 3, float snr = 15)
    {
        VoiceText t;
        t.text = text, t.sure = sure, t.seconds = seconds, t.snrDb = snr;
        voice::judge(t);
        return t;
    }
private slots:
    void cutsAtThePauses()
    {
        VoiceReader r;
        QList<VoicePhrasePtr> got;
        connect(&r, &VoiceReader::phraseReady, this, [&](const VoicePhrasePtr &p) { got << p; });
        Tuning t{.tuneHz = 7200000, .mode = 2};
        r.listenTo(0, t);
        speak(r, 11, {{2, 4}, {6, 9}});
        QCOMPARE(got.size(), 2);
        for (int i = 0; i < 2; ++i) {
            QVERIFY2(std::abs(got[i]->seconds() - (i ? 3.5 : 2.5)) < .6, qPrintable(QString::number(got[i]->seconds())));
            QVERIFY2(std::abs(got[i]->startMs - (i ? 1005700 : 1001700)) < 400, qPrintable(QString::number(got[i]->startMs)));
            QCOMPARE(got[i]->hz, 7200000);
        }
        // Somebody who does not stop.
        got.clear();
        r.listenTo(0, std::nullopt);
        r.listenTo(0, t);
        speak(r, 35, {{2, 32}});
        QVERIFY(got.size() >= 3);
        double sum = 0;
        for (const auto &p : got) {
            QVERIFY(p->seconds() <= VoiceReader::kLongest + .1);
            sum += p->seconds();
        }
        QVERIFY2(std::abs(sum - 30.5) < 1, qPrintable(QString::number(sum)));
        // Not the other VFO, and not in CW.
        got.clear();
        speak(r, 5, {{1, 3}}, 1);
        t.mode = 3;
        r.listenTo(0, t);
        speak(r, 5, {{1, 3}});
        QVERIFY(got.isEmpty());
    }
    void holdsBackWhatIsMadeUp()
    {
        QVERIFY(judged("Thank you.", .8f).text.isEmpty());
        QVERIFY(judged("Thank you. Thank you.", .7f).text.isEmpty());
        QVERIFY(judged("I'm going to go two-night. I'm going to go two-night. I'm going to go two-night. I'm going to go two-night.", .9f, 6).text.isEmpty());
        QVERIFY(judged("[Music]", .9f).text.isEmpty());
        QVERIFY(judged("... ... ...", .9f).text.isEmpty());
        QVERIFY(judged("Bye bye then", .9f, 11).text.isEmpty());
        QVERIFY(judged("I know you can see it now.", .36f).text.isEmpty());
        const VoiceText weak = judged("I speak to you earlier in the evening.", .75f, 3, 5), strong = judged("I speak to you earlier in the evening.", .75f);
        QVERIFY(!weak.text.isEmpty() && weak.doubtful && !strong.doubtful);
        QVERIFY(!judged("CQ CQ CQ CQ CQ, this is WA3UKC", .8f).text.isEmpty());
        QVERIFY(judged("CQ CQ CQ CQ CQ CQ CQ CQ CQ CQ", .9f).text.isEmpty());
    }
    void readsSpelledCalls_data()
    {
        QTest::addColumn<QString>("said");
        QTest::addColumn<QString>("text");
        QTest::addColumn<QString>("calls");
        const auto row = [](const char *said, const char *text, const char *calls) { QTest::newRow(said) << said << text << calls; };
        row("This is WA3UKC, Whiskey Alpha 3, Uniform Kilo Charlie. Go", "This is WA3UKC. Go", "WA3UKC");
        row("Kilo Bravo 3, Bravo X-Ray, Lima, WA3, UKC. Thanks", "KB3BXL, WA3UKC. Thanks", "KB3BXL WA3UKC");
        row("This is W-A-3-U-K-C, over", "This is WA3UKC, over", "WA3UKC");
        row("Okay, Whiskey, Bravo 9, Mexico, United Delta. 5x7", "Okay, WB9MUD. 5x7", "WB9MUD");
        row("Charlie Alpha number three Papa Hotel X-ray.", "CA3PHX.", "CA3PHX");
        row("Whiskey one alpha whiskey portable four, hello", "W1AW/4, hello", "W1AW/4");
        row("Okay, Whiskey Bravo 9, Whiskey Bravo 9.", "Okay, Whiskey Bravo 9, Whiskey Bravo 9.", "");
        row("I have 100 watts and a 7300, 5 and 9 in Kentucky", "I have 100 watts and a 7300, 5 and 9 in Kentucky", "");
        row("You are one of the two in Lima", "You are one of the two in Lima", "");
        row("QRZ? QSL, 73, good DX", "QRZ? QSL, 73, good DX", "");
    }
    void readsSpelledCalls()
    {
        QFETCH(QString, said);
        QFETCH(QString, text);
        QFETCH(QString, calls);
        QStringList found;
        QCOMPARE(voice::withCalls(said, &found), text);
        QCOMPARE(found.join(' '), calls);
    }
    void getsTheModel()
    {
        QTemporaryDir dir;
        const QByteArray file(300000, 'w');
        QTcpServer web;
        QVERIFY(web.listen(QHostAddress::LocalHost));
        qsizetype send = file.size();
        connect(&web, &QTcpServer::newConnection, this, [&] {
            auto *s = web.nextPendingConnection();
            connect(s, &QTcpSocket::readyRead, this, [&, s] {
                s->readAll();
                s->write("HTTP/1.1 200 OK\r\nConnection: close\r\nContent-Length: " + QByteArray::number(file.size()) + "\r\n\r\n" + file.left(send));
                if (send == file.size()) s->disconnectFromHost();
            });
        });
        SpeechModel m;
        SpeechModel::Source source{QUrl(QString("http://127.0.0.1:%1/m").arg(web.serverPort())), QByteArray(64, '0'), file.size(), dir.filePath("models/m.bin")};
        m.setSource(source);
        QSignalSpy ready(&m, &SpeechModel::ready), failed(&m, &SpeechModel::failed), progress(&m, &SpeechModel::progress);
        const auto left = [&] { return QDir(dir.filePath("models")).entryList(QDir::Files); };
        m.download();                                       // not what was expected
        QTRY_COMPARE(failed.size(), 1);
        QVERIFY(failed[0][0].toString().contains("damaged") && left().isEmpty() && !m.isDownloading());
        source.sha256 = QCryptographicHash::hash(file, QCryptographicHash::Sha256).toHex();
        m.setSource(source);
        send = 100000;                                      // stopped halfway
        progress.clear();
        m.download();
        QTRY_VERIFY(!progress.isEmpty() && progress.last()[0].toInt() == 33);
        m.cancel();
        QVERIFY(left().isEmpty() && !m.isDownloading() && !m.isThere());
        send = file.size();
        m.download();
        QTRY_COMPARE(ready.size(), 1);
        QVERIFY(m.isThere() && left() == QStringList{"m.bin"} && failed.size() == 1);
    }
};
QTEST_GUILESS_MAIN(VoiceTest)
#include "voice_test.moc"
