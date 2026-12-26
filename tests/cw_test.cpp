#include "cw/BeaconMonitor.h"
#include "cw/CwModel.h"
#include "cw/CwSkimmer.h"
#include "cw/DigitalSkimmer.h"
#include "cw/PileupTracker.h"
#include "cw/SuperCheckPartial.h"
#include <QElapsedTimer>
#include <QStandardPaths>
#include <QTest>
#include <ctime>
#include <map>
#include <numbers>
#include <random>
#include <tuple>

using C = std::complex<float>;
constexpr double kTwoPi = 2 * std::numbers::pi;

namespace {
const std::map<char, const char *> kMorse{{'A', ".-"}, {'B', "-..."}, {'C', "-.-."}, {'D', "-.."}, {'E', "."},
    {'F', "..-."}, {'G', "--."}, {'H', "...."}, {'I', ".."}, {'J', ".---"}, {'K', "-.-"}, {'L', ".-.."}, {'M', "--"},
    {'N', "-."}, {'O', "---"}, {'P', ".--."}, {'Q', "--.-"}, {'R', ".-."}, {'S', "..."}, {'T', "-"}, {'U', "..-"},
    {'V', "...-"}, {'W', ".--"}, {'X', "-..-"}, {'Y', "-.--"}, {'Z', "--.."}, {'0', "-----"}, {'1', ".----"},
    {'2', "..---"}, {'3', "...--"}, {'4', "....-"}, {'5', "....."}, {'6', "-...."}, {'7', "--..."}, {'8', "---.."},
    {'9', "----."}};

// Key-down intervals in seconds, repeating the text for the whole duration.
std::vector<std::pair<double, double>> keying(const std::string &text, double wpm, double seconds, double start)
{
    std::vector<std::pair<double, double>> k;
    const double dit = 1.2 / wpm;
    double t = start;
    while (t < seconds) {
        for (char c : text + ' ') {
            if (c == ' ') { t += 4 * dit; continue; }
            for (const char *p = kMorse.at(c); *p; ++p) {
                const double d = *p == '-' ? 3 * dit : dit;
                k.push_back({t, t + d});
                t += d + dit;
            }
            t += 2 * dit;
        }
        t += 1;
    }
    return k;
}

void addTone(std::vector<C> &x, int rate, double hz, double amplitude, const std::vector<std::pair<double, double>> &on)
{
    for (auto [a, b] : on)
        for (size_t i = size_t(a * rate); i < std::min(x.size(), size_t((b + .005) * rate)); ++i) {
            const double t = double(i) / rate, e = std::clamp(std::min((t - a) / .005, (b + .005 - t) / .005), 0., 1.);
            x[i] += std::polar(float(amplitude * (.5 - .5 * std::cos(std::numbers::pi * e))), float(std::fmod(kTwoPi * hz * t, kTwoPi)));
        }
}

struct Band {
    int kRate = 96000;
    static constexpr qint64 kCenter = 14040000;
    static constexpr double kNoise = 1e-3;                      // rms per component
    // Amplitude for a key-down SNR in 500 Hz.
    double amplitude(double snrDb) const { return kNoise * std::sqrt(2. * 500 / kRate) * std::pow(10, snrDb / 20); }
    std::vector<C> x;
    explicit Band(double seconds, int rate = 96000) : kRate(rate), x(size_t(seconds * kRate))
    {
        std::mt19937 rng(7 + unsigned(qEnvironmentVariableIntValue("BAND_NOISE")));      // another noise, as other systems have
        std::normal_distribution<float> g(0, float(kNoise));
        for (C &v : x) v = {g(rng), g(rng)};
    }
    QList<SkimmerSpot> skim(const SkimmerSettings &settings, const QList<qint64> &preferred = {}) const
    {
        CwSkimmer s;
        QList<SkimmerSpot> last;
        QObject::connect(&s, &CwSkimmer::spotsChanged, &s, [&](const QList<SkimmerSpot> &l) { last = l; });
        s.configure(settings);
        s.prefer(preferred);
        constexpr size_t kBlock = 4096;
        for (size_t at = 0; at + kBlock <= x.size(); at += kBlock) {
            auto f = std::make_shared<IqFrame>();
            f->rate = kRate;
            f->centerHz = kCenter;
            f->samples.assign(x.begin() + std::ptrdiff_t(at), x.begin() + std::ptrdiff_t(at + kBlock));
            s.process(f);
            while (s.busy()) QCoreApplication::processEvents(QEventLoop::WaitForMoreEvents, 50);
        }
        return last;
    }
};

// Continuous-phase tones, as (Hz from center, seconds).
void addFsk(Band &band, double start, double amplitude, const std::vector<std::pair<double, double>> &pieces)
{
    double at = start, phase = 0;
    size_t i = size_t(std::ceil(at * band.kRate));
    for (auto [hz, seconds] : pieces) {
        at += seconds;
        for (; i < size_t(at * band.kRate) && i < band.x.size(); ++i) {
            band.x[i] += std::polar(float(amplitude), float(phase));
            phase = std::remainder(phase + kTwoPi * hz / band.kRate, kTwoPi);
        }
    }
}

std::vector<std::pair<double, double>> ft8(double hz, const char *tones)
{
    std::vector<std::pair<double, double>> l;
    for (; *tones; ++tones) l.push_back({hz + 6.25 * (*tones - '0'), .16});
    return l;
}

std::vector<std::pair<double, double>> rtty(double mark, double space, const std::string &text)
{
    static const std::string kLetters = " E\nA SIU\rDRJNFCKTZLWHYPQOBG_MXV";
    std::vector<std::pair<double, double>> l;
    const double bit = 1 / 45.45;
    const auto code = [&](int c) {
        l.push_back({space, bit});
        for (int b = 0; b < 5; ++b) l.push_back({c >> b & 1 ? mark : space, bit});
        l.push_back({mark, 1.5 * bit});
    };
    for (char c : text) {
        if (c == '5') { code(27); code(16); code(31); }
        else code(c == ' ' ? 4 : int(kLetters.find(c, 1)));
    }
    return l;
}

// BPSK31: `drift` in Hz per second. A one is no reversal, and characters are two zeros apart.
void addPsk31(Band &band, double start, double hz, double amplitude, const std::string &text, double drift = 0)
{
    std::string bits(40, '0');
    for (char c : text) bits += std::string(varicode::of(c)) + "00";
    bits += std::string(24, '1');
    const double symbol = 1 / 31.25;
    int sign = 1;
    double phase = 0;
    size_t i = size_t(start * band.kRate);
    for (size_t b = 0; b < bits.size(); ++b) {
        const int next = bits[b] == '0' ? -sign : sign;
        for (; i < size_t((start + double(b + 1) * symbol) * band.kRate) && i < band.x.size(); ++i) {
            const double t = double(i) / band.kRate - start, into = t / symbol - double(b);
            const double a = next == sign ? sign : sign * std::cos(kTwoPi / 2 * into);
            band.x[i] += std::polar(float(amplitude), float(phase)) * float(a);
            phase = std::remainder(phase + kTwoPi * (hz + drift * t) / band.kRate, kTwoPi);
        }
        sign = next;
    }
}

QList<SkimmerSpot> skimDigital(const Band &band, const DigitalSettings &settings, double startsAt = 0)
{
    DigitalSkimmer s;
    QList<SkimmerSpot> last;
    QObject::connect(&s, &DigitalSkimmer::spotsChanged, &s, [&](const QList<SkimmerSpot> &l) { last = l; });
    s.configure(settings);
    constexpr size_t kBlock = 4096;
    for (size_t at = 0; at + kBlock <= band.x.size(); at += kBlock) {
        auto f = std::make_shared<IqFrame>();
        f->rate = band.kRate;
        f->centerHz = Band::kCenter;
        f->utcMs = 1766620800000 + qint64((startsAt + double(at) / band.kRate) * 1000);
        f->samples.assign(band.x.begin() + std::ptrdiff_t(at), band.x.begin() + std::ptrdiff_t(at + kBlock));
        s.process(f);
        while (s.busy()) QCoreApplication::processEvents(QEventLoop::WaitForMoreEvents, 50);
    }
    return last;
}
}

class CwTest : public QObject {
    Q_OBJECT
private slots:
    void knowsTheBeaconSchedule()
    {
        using namespace beacons;
        const auto who = [](int band, int minute, int second) {
            return QString(kBeacons[sending(band, (qint64(490000) * 3600 + minute * 60 + second) * 1000 + 500)].call);
        };
        // From the table on ncdxf.org
        QCOMPARE(who(0, 0, 0), "4U1UN");
        QCOMPARE(who(1, 0, 0), "YV5B");
        QCOMPARE(who(4, 0, 40), "4U1UN");
        QCOMPARE(who(0, 2, 10), "OH2B");
        QCOMPARE(who(4, 2, 50), "OH2B");
        QCOMPARE(who(4, 0, 0), "CS3B");
        QCOMPARE(who(3, 0, 0), "LU4AA");
        QCOMPARE(who(2, 57, 20), "4U1UN");
        QVERIFY(bandIn(14080000, 192000) == 0 && bandIn(14080000, 24000) == -1 && bandIn(28200000, 48000) == 4 && bandIn(7000000, 192000) == -1);
    }
    void hearsBeacons()
    {
        // Slices as the monitor cuts them. Noise power is 1 per sample, that is, in 500 Hz.
        std::mt19937 rng(11);
        std::normal_distribution<float> noise(0, std::sqrt(.5f));
        constexpr int kRate = BeaconMonitor::kRate, kLength = (beacons::kSlotMs + BeaconMonitor::kEarlyMs + BeaconMonitor::kLateMs) * kRate / 1000;
        const auto slice = [&](int beacon, double snrDb, double hz, double lateMs, double pauseMs = 160) {
            std::vector<C> x(kLength);
            for (C &v : x) v = {noise(rng), noise(rng)};
            if (beacon < 0) return x;
            auto marks = BeaconMonitor::keying(beacon);
            std::vector<double> amp(marks.size(), std::pow(10, snrDb / 20));
            for (int k = 0; k < 4; ++k) {
                const double from = marks.back().second + pauseMs;
                marks.push_back({from, from + 1000});
                amp.push_back(std::pow(10, (snrDb - 10 * k) / 20));
            }
            for (size_t m = 0; m < marks.size(); ++m)
                for (int i = 0; i < kLength; ++i)
                    if (const double t = i * 1000. / kRate - BeaconMonitor::kEarlyMs - lateMs; t >= marks[m].first && t < marks[m].second)
                        x[size_t(i)] += C(std::polar(amp[m], kTwoPi * hz * i / kRate));
            return x;
        };
        for (int b = 0; b < beacons::kCount; ++b) {
            const double hz = b * 4 - 34, late = b * 90 - 400;
            const auto x = slice(b, 22, hz, late, 60 + b * 10);
            const BeaconReport r = BeaconMonitor::judge(x.data(), x.size(), b);
            const QString what = QStringLiteral("%1: %2 dB, %3 dashes, %4 ms").arg(beacons::kBeacons[b].call).arg(r.snr).arg(r.dashes).arg(r.lateMs);
            QVERIFY2(r.heard && std::abs(r.snr - 22) < 2.5 && std::abs(r.lateMs - late) < 60, qPrintable(what));
            QVERIFY2(r.dashes == 3 || r.dashes == 4, qPrintable(what));        // 0.1 W is 8 dB under the noise in 500 Hz
            // Out of turn it is not taken for the one due.
            QVERIFY(!BeaconMonitor::judge(x.data(), x.size(), (b + 1) % beacons::kCount).heard);
        }
        // Weak ones, 5 dB under the noise in 500 Hz; and the power heard follows the strength.
        int weak = 0, dashes = 0;
        for (int i = 0; i < 40; ++i) {
            auto x = slice(i % beacons::kCount, -5, 10, 200);
            weak += BeaconMonitor::judge(x.data(), x.size(), i % beacons::kCount).heard;
            x = slice(i % beacons::kCount, 3, 10, 200);
            const BeaconReport r = BeaconMonitor::judge(x.data(), x.size(), i % beacons::kCount);
            QVERIFY(r.heard);
            dashes += r.dashes;
        }
        // Noise, a carrier, and another station's Morse are no beacons.
        int wrong = 0;
        QElapsedTimer t;
        t.start();
        for (int i = 0; i < 400; ++i) {
            auto x = slice(-1, 0, 0, 0);
            const int kind = i % 4;
            if (kind == 1) for (int k = 0; k < kLength; ++k) x[size_t(k)] += C(std::polar(3., kTwoPi * 7 * k / kRate));
            if (kind > 1)
                for (const auto &[a, z] : keying(i % 8 < 4 ? "CQ DE W1AW W1AW K" : "599 TU 73 DE K1ABC", 16 + i % 13, 12.4, .01 * (i % 90)))
                    for (int k = int(a * kRate); k < std::min(kLength, int(z * kRate)); ++k) x[size_t(k)] += C(std::polar(2., kTwoPi * 7 * k / kRate));
            wrong += BeaconMonitor::judge(x.data(), x.size(), i % beacons::kCount).heard;
        }
        qInfo("weak: %d of 40, dashes at 3 dB: %.1f, wrong: %d of 400, %.1f ms each", weak, dashes / 40., wrong, double(t.elapsed()) / 400);
        QVERIFY(weak >= 32 && dashes >= 40 && dashes <= 110);
        QVERIFY(wrong <= 1);
    }
    void followsBeaconsInTheStream()
    {
        // 14.100 MHz at the side of a 48 kHz span, for three turns, then a gap as when transmitting.
        constexpr int kRate = 48000, kBlock = 4096;
        const qint64 start = qint64(1766700000) * 1000 + 4000;      // in the turn of the first beacon
        std::mt19937 rng(4);
        std::normal_distribution<float> noise(0, 1e-3f);
        BeaconMonitor m;
        QList<BeaconReport> got;
        connect(&m, &BeaconMonitor::reported, &m, [&](const BeaconReport &r) { got << r; });
        m.setOn(true);
        for (qint64 n = 0; n * 1000 < qint64(76000) * kRate; n += kBlock) {
            const double seconds = double(n) / kRate;
            if (seconds > 40 && seconds < 45) continue;
            auto f = std::make_shared<IqFrame>();
            f->rate = kRate;
            f->centerHz = 14081000;
            f->utcMs = start + qint64(seconds * 1000);
            f->samples.resize(kBlock);
            for (int i = 0; i < kBlock; ++i) {
                const double t = double(start % 1000000) + double(n + i) * 1000 / kRate;        // ms
                C v{noise(rng), noise(rng)};
                const qint64 turn = qint64(t) / beacons::kSlotMs * beacons::kSlotMs + (start - start % 1000000);
                const int who = beacons::sending(0, turn);
                const double in = t + double(start - start % 1000000 - turn);
                static std::map<int, std::vector<std::pair<double, double>>> marks;
                if (!marks.count(who)) marks[who] = BeaconMonitor::keying(who);
                for (const auto &[a, z] : marks[who])
                    if (in >= a && in < z) v += C(std::polar(3e-3, kTwoPi * 19000 * double(n + i) / kRate));
                f->samples[size_t(i)] = v;
            }
            m.process(f);
        }
        // Whole turns only: from the 2nd to the 4th, and again from the one after the gap.
        const qint64 first = (start / beacons::kSlotMs + 1) * beacons::kSlotMs;
        QList<qint64> turns;
        for (const BeaconReport &r : got) {
            QVERIFY2(r.heard && r.band == 0 && r.beacon == beacons::sending(0, r.utcMs), qPrintable(QString::number(r.utcMs - first)));
            QVERIFY2(std::abs(r.lateMs) < 80, qPrintable(QString::number(r.lateMs)));
            turns << (r.utcMs - first) / 10000;
        }
        QVERIFY2(turns == (QList<qint64>{0, 1, 2, 4, 5}) || turns == (QList<qint64>{0, 1, 2, 5, 6}) || turns == (QList<qint64>{0, 1, 2, 4, 5, 6}), qPrintable(QString::number(turns.size())));
    }
    void initTestCase()
    {
        QCoreApplication::setOrganizationName("AA5SH");
        QCoreApplication::setApplicationName("shK4-IQ");
    }
    void recognizesCallsigns()
    {
        for (const char *c : {"AA5SH", "W1AW", "N5CS", "K1A", "DL1ABC", "2E0XYZ", "E73M", "VE9APR", "F/G4ABC", "AA5SH/P", "OK1ABC/QRP"})
            QVERIFY2(CallTracker::looksLikeCall(c), c);
        for (const char *c : {"5NN", "599", "TEST", "TU", "73", "QRZ", "PARIS", "K", "ABC", "1ABC", "R5", ""})
            QVERIFY2(!CallTracker::looksLikeCall(c), c);
    }
    void namesTheSender_data()
    {
        QTest::addColumn<QString>("text");
        QTest::addColumn<QString>("call");
        QTest::addColumn<bool>("cq");
        QTest::newRow("cq") << "CQ CQ DE AA5SH AA5SH K " << "AA5SH" << true;
        QTest::newRow("contest") << "CQ TEST K1ABC K1ABC " << "K1ABC" << true;
        QTest::newRow("cq contest de") << "CQ CONTEST DE K1ABC " << "K1ABC" << true;
        QTest::newRow("cq pota de") << "CQ CQ POTA DE N5CS N5CS K " << "N5CS" << true;
        QTest::newRow("cq pota") << "CQ POTA N5CS " << "N5CS" << true;
        QTest::newRow("cq several words") << "CQ DX EU ONLY PSE DE AA5SH K " << "AA5SH" << true;
        QTest::newRow("cq bad copy between") << "CQ T?ST E DE K1ABC " << "K1ABC" << true;
        QTest::newRow("cq run together") << "CQCQ CQTEST K1ABC " << "K1ABC" << true;
        QTest::newRow("portuguese") << "W1AW DE CQ7ABC " << "CQ7ABC" << false;
        QTest::newRow("cq answered") << "CQ DE K1ABC K K1ABC DE W1AW W1AW K1ABC DE W1AW W1AW K " << "W1AW" << false;
        QTest::newRow("cq far away") << "CQ E T I E 5 A N T DE K1ABC K1ABC " << "K1ABC" << false;
        QTest::newRow("later in a contact") << "CQ DE K1ABC K UR RST IS 599 599 NAME IS BOB BOB QTH IS MAINE MAINE WX IS COLD AND SNOW HERE TODAY SO HW CPY BK DE K1ABC " << "K1ABC" << false;
        QTest::newRow("answering") << "W1AW DE N5CS UR 5NN IN TX K " << "N5CS" << false;
        QTest::newRow("run together") << "CQ CQ DEAA5SH K " << "AA5SH" << true;
        QTest::newRow("bad copy first") << "CQ DE E9APR CQ DE VE9APR VE9APR CQ DE VE9APR K " << "VE9APR" << true;
        QTest::newRow("mentioned once") << "TU W1AW 73 " << "" << false;
        QTest::newRow("cut off") << "CQ DE AA5S" << "" << false;
    }
    void namesTheSender()
    {
        QFETCH(QString, text);
        CallTracker t;
        for (QChar c : text) t.feed(c);
        QTEST(t.call(), "call");
        QTEST(t.callingCq(), "cq");
    }
    void checksTheCallsignList()
    {
        SuperCheckPartial s;
        QVERIFY(!s.load("<html>Not found</html>"));
        QByteArray list = "!!Order,1,1\r\n# comment\r\nAA5SH\r\n";
        for (int i = 0; i < 1200; ++i) list += "K" + QByteArray::number(i % 10) + "A" + char('A' + i / 10 % 26) + char('A' + i / 260) + "\r\n";
        QVERIFY(s.load(list));
        for (const char *c : {"AA5SH", "AA5SH/P", "G/AA5SH"}) QVERIFY2(s.contains(c), c);
        for (const char *c : {"AA5S", "N5CS/P", "", "#"}) QVERIFY2(!s.contains(c), c);
    }
    void timesTheKeying_data()
    {
        QTest::addColumn<QString>("text");
        QTest::addColumn<double>("wpm");
        QTest::addColumn<double>("pause");
        QTest::newRow("slow") << "CQ CQ DE AA5SH AA5SH K" << 14. << 1.;
        QTest::newRow("fast") << "CQ CQ DE AA5SH AA5SH K" << 38. << 1.;
        QTest::newRow("many dashes") << "CQ TEST K1MO K1MO" << 22. << 1.;
        QTest::newRow("many dots") << "CQ DE 5H5EE 5H5EE" << 22. << 1.;
        QTest::newRow("long pauses") << "CQ DE OK2XYZ OK2XYZ K" << 22. << 10.;
    }
    void timesTheKeying()
    {
        QFETCH(QString, text);
        QFETCH(double, wpm);
        QFETCH(double, pause);
        Band band(36, 48000);
        for (double at = 4; at < 34;) {         // noise before, between and after
            const auto k = keying(text.toStdString(), wpm, at + .1, at);
            addTone(band.x, band.kRate, 5000, band.amplitude(14), k);
            at = k.back().second + pause;
        }
        SkimChannel channel(band.kRate, 3200, CwDecoder::kToneHz);
        std::vector<float> audio;
        int readings = 0;
        for (size_t at = 0; at + 4800 <= band.x.size(); at += 4800) {
            channel.process(&band.x[at], 4800, 5000, audio);
            const int got = channel.wpm();
            if (double(at) / band.kRate < 5 || !got) continue;
            ++readings;
            QVERIFY2(std::abs(got - wpm) <= 1 + .05 * wpm, qPrintable(QString("%1 at %2 s").arg(got).arg(double(at) / band.kRate)));
        }
        QVERIFY2(readings > 150, qPrintable(QString::number(readings)));
    }
    void timesWeakFadingStations()
    {
        // As on a real evening: by hand, fading 8 dB slowly and 5 dB fast, 4 to 12 dB above the noise at best.
        SkimmerSettings s;
        s.on = s.light = true;
        const double seconds = 45;
        Band band(seconds, 96000);
        std::mt19937 rng(5);
        std::normal_distribution<double> jitter(0, .12);
        std::vector<double> speeds;
        for (int i = 0; i < 12; ++i) {
            speeds.push_back(14 + 2 * i);
            auto k = keying("CQ CQ DE AA5SH AA5SH K", speeds.back(), seconds, .5 + .3 * i);
            for (auto &[from, to] : k) {
                const double d = (to - from) * std::clamp(jitter(rng), -.3, .3) / 2;
                from -= d;
                to += d;
            }
            const size_t n = band.x.size();
            std::vector<C> own(n);
            addTone(own, band.kRate, -20000 + 3000 * i, band.amplitude(4 + i % 5 * 2), k);
            for (size_t j = 0; j < n; ++j) {
                const double t = double(j) / band.kRate + i;
                band.x[j] += own[j] * float(std::pow(10, -((1 - std::cos(kTwoPi * t / 3.1)) * 4 + (1 - std::cos(kTwoPi * t / .83)) * 2.5) / 20));
            }
        }
        int shown = 0, wrong = 0, seen = 0;
        for (const auto &p : band.skim(s)) {
            const int i = int(std::lround((double(p.hz - Band::kCenter) + 20000) / 3000));
            QVERIFY(i >= 0 && i < 12);
            ++seen;
            qInfo("sent %2.0f, read %2d, %d dB", speeds[size_t(i)], p.wpm, p.snrDb);
            shown += p.wpm > 0;
            wrong += p.wpm && std::abs(p.wpm - speeds[size_t(i)]) > 1 + .1 * speeds[size_t(i)];
        }
        QCOMPARE(wrong, 0);
        QVERIFY2(shown >= 8, qPrintable(QString("%1 of %2").arg(shown).arg(seen)));
    }
    void decodesTheTunedStationBeyondTheLimit()
    {
        SkimmerSettings s;
        s.on = s.light = true;
        s.maxSignals = 1;
        Band band(25, 48000);
        for (const auto &[offset, call, snr] : {std::tuple{-5000., "W1AW", 35.}, {5000., "AA5SH", 20.}})
            addTone(band.x, band.kRate, offset, band.amplitude(snr), keying(std::string("CQ CQ DE ") + call + " " + call + " K", 25, 25, .5));
        QCOMPARE(band.skim(s).size(), 1);
        const auto spots = band.skim(s, {Band::kCenter + 5040});
        QCOMPARE(spots.size(), 2);
        QCOMPARE(spots[1].call, "AA5SH");
    }
    void decodesFt8()
    {
        Band band(16);                              // 14.040 in the middle, 14.074 inside
        const double dial = 34000;
        const auto put = [&](double hz, double snr, const char *tones) {        // SNR in 2500 Hz
            addFsk(band, .7, band.amplitude(snr + 7), ft8(dial + hz, tones));
        };
        put(700, 5, "3140652000000001061111312405044532463140652754626617437434710577532125313140652");       // CQ AA5SH EM10
        put(1500, -14, "3140652000577647506151673605047320733140652720167044247412133035124700523140652");    // CQ POTA N5CS EM13
        put(2300, -8, "3140652032247523607556257417461432613140652160475613210650066374101457723140652");     // K1ABC JA7XYZ -12
        auto spots = skimDigital(band, {.ft8 = true});
        QCOMPARE(spots.size(), 3);
        QCOMPARE(spots[0].call, "AA5SH");
        QCOMPARE(spots[0].text, "CQ AA5SH EM10");
        QVERIFY(spots[0].cq && spots[0].active && spots[0].sure());
        QVERIFY(spots[0].mode == SkimMode::Ft8);
        QVERIFY(std::abs(spots[0].hz - 14074700) <= 2);
        QCOMPARE(spots[0].tuneHz(), 14074000);
        QVERIFY2(std::abs(spots[0].snrDb - 5) <= 4, qPrintable(QString::number(spots[0].snrDb)));
        QCOMPARE(spots[1].call, "N5CS");
        QVERIFY(spots[1].cq);                       // CQ POTA
        QCOMPARE(spots[2].call, "JA7XYZ");          // the sender, not the one called
        QVERIFY(!spots[2].cq);
        QVERIFY(skimDigital(band, {.rtty = true}).isEmpty());
        QVERIFY(skimDigital(band, {.ft8 = true}, 7).isEmpty());        // no whole period
    }
    void decodesFt8AwayFromItsUsualPlaces()
    {
        Band band(16, 48000);
        addFsk(band, .5, band.amplitude(10), ft8(-9000, "3140652000000001006774623106034423003140652734564663621004325777226765323140652"));
        QVERIFY(skimDigital(band, {.ft8 = true}).isEmpty());
        const auto spots = skimDigital(band, {.ft8 = true, .everywhere = true});
        QCOMPARE(spots.size(), 1);
        QCOMPARE(spots[0].call, "W1AW");
        QVERIFY(std::abs(spots[0].hz - 14031000) <= 2);
        QVERIFY(std::abs(spots[0].tuneHz() - 14029500) <= 50);
    }
    void decodesRtty()
    {
        Band band(20);
        std::string text;
        for (int i = 0; i < 6; ++i) text += "CQ TEST AA5SH AA5SH CQ  ";
        addFsk(band, 1, band.amplitude(3), rtty(-20000, -20170, text));
        addFsk(band, 1, band.amplitude(12), rtty(10000, 10170, text));                 // upside down
        // Things that are not RTTY: Morse, a carrier, two carriers 170 Hz apart, FT8.
        addTone(band.x, band.kRate, 0, band.amplitude(20), keying("CQ CQ DE W1AW W1AW K", 25, 20, .5));
        addTone(band.x, band.kRate, -30000, band.amplitude(20), {{0, 20}});
        addTone(band.x, band.kRate, 20000, band.amplitude(20), {{0, 20}});
        addTone(band.x, band.kRate, 20170, band.amplitude(20), {{0, 20}});
        addFsk(band, 2, band.amplitude(20), ft8(30000, "3140652000000001061111312405044532463140652754626617437434710577532125313140652"));
        const auto spots = skimDigital(band, {.rtty = true});
        QCOMPARE(spots.size(), 2);
        for (const auto &s : spots) {
            QVERIFY(s.mode == SkimMode::Rtty);
            QCOMPARE(s.call, "AA5SH");
            QVERIFY(s.cq);
            QVERIFY2(s.text.contains("CQ TEST AA5SH AA5SH"), qPrintable(s.text));
        }
        QVERIFY2(std::abs(spots[0].hz - (Band::kCenter - 20000)) <= 20, qPrintable(QString::number(spots[0].hz)));    // the mark
        QVERIFY2(std::abs(spots[1].hz - (Band::kCenter + 10000)) <= 20, qPrintable(QString::number(spots[1].hz)));
    }
    void decodesPsk31()
    {
        const std::string text = "CQ CQ CQ de AA5SH AA5SH AA5SH pse k\rThe quick brown fox, 599 599 in Texas? CQ de AA5SH AA5SH k";
        Band band(32);                                      // 14.040 in the middle
        addPsk31(band, 1, 30700, band.amplitude(15), text);
        addPsk31(band, 2.3, 31500.4, band.amplitude(2), text);
        addPsk31(band, 1.7, 31562, band.amplitude(12), text);           // 62 Hz beside it
        addPsk31(band, 1.1, 32300, band.amplitude(10), text, .1);       // drifts
        // Things that are not PSK31: Morse, a carrier, FT8, RTTY
        addTone(band.x, band.kRate, 31000, band.amplitude(20), keying("CQ CQ DE W1AW W1AW K CQ CQ DE W1AW W1AW K", 25, 30, .5));
        addTone(band.x, band.kRate, 33000, band.amplitude(20), {{0, 32}});
        addFsk(band, 2, band.amplitude(10), ft8(33200, "3140652000000001061111312405044532463140652754626617437434710577532125313140652"));
        addFsk(band, 1, band.amplitude(10), rtty(29500, 29330, "CQ TEST AA5SH AA5SH CQ  CQ TEST AA5SH AA5SH CQ  "));
        const auto spots = skimDigital(band, {.psk = true});
        for (const auto &s : spots) qInfo("%lld %s %d dB: %s", s.hz, qPrintable(s.call), s.snrDb, qPrintable(s.text));
        QCOMPARE(spots.size(), 4);
        const double hz[] = {30700, 31500.4, 31562, 32300}, snr[] = {15, 2, 12, 10};
        for (int i = 0; i < 4; ++i) {
            QVERIFY(spots[i].mode == SkimMode::Psk31 && spots[i].modeName() == "PSK31" && !spots[i].slotted());
            QCOMPARE(spots[i].call, "AA5SH");
            QVERIFY(spots[i].cq);
            QVERIFY2(std::abs(double(spots[i].hz - Band::kCenter) - hz[i]) <= (i == 3 ? 4 : 1), qPrintable(QString::number(spots[i].hz)));
            QVERIFY2(std::abs(spots[i].snrDb - snr[i]) <= (i == 1 ? 6 : 3), qPrintable(QString::number(spots[i].snrDb)));
            if (i != 1) QVERIFY2(spots[i].text.contains("CQ CQ CQ de AA5SH AA5SH AA5SH pse k The quick brown fox, 599 599 in Texas? CQ de AA5SH AA5SH k"), qPrintable(spots[i].text));
        }
        QVERIFY(skimDigital(band, {.rtty = true}).size() == 1);
        Band away(20, 48000);                               // not where PSK31 usually is
        addPsk31(away, 1, 5000, away.amplitude(10), text);
        QVERIFY(skimDigital(away, {.psk = true}).isEmpty());
        QCOMPARE(skimDigital(away, {.psk = true, .everywhere = true}).size(), 1);
    }
    void tellsStrongPsk31FromItsShadows()
    {
        const std::string text = "CQ CQ CQ de AA5SH AA5SH AA5SH pse k The quick brown fox jumps over the lazy dog";
        Band band(30, 48000);
        addPsk31(band, 1, -9000, band.amplitude(45), text);
        addPsk31(band, 1, 3000, band.amplitude(30), text);
        addPsk31(band, 1.4, 3075, band.amplitude(8), text);
        addPsk31(band, 1, 9000, band.amplitude(12), std::string(100, ' '));        // says nothing
        const auto spots = skimDigital(band, {.psk = true, .everywhere = true});
        for (const auto &s : spots) qInfo("%lld %s %d dB: %s", s.hz, qPrintable(s.call), s.snrDb, qPrintable(s.text));
        QCOMPARE(spots.size(), 3);
        for (const auto &s : spots) QCOMPARE(s.call, "AA5SH");
        QVERIFY2(std::abs(spots[0].snrDb - 45) <= 3 && std::abs(spots[2].snrDb - 8) <= 4, qPrintable(QString::number(spots[2].snrDb)));
    }
    void pskSweep()
    {
        if (!qEnvironmentVariableIsSet("PSK_SWEEP")) QSKIP("set PSK_SWEEP=1 to measure");
        const std::string text = "CQ CQ CQ de AA5SH AA5SH AA5SH pse k The quick brown fox jumps over the lazy dog";
        for (double snr : {6., 3., 1., 0., -1., -2., -3., -4., -5.}) {
            Band band(30, 48000);
            for (int i = 0; i < 10; ++i) addPsk31(band, 1 + i * .13, -18000 + i * 3601.3, band.amplitude(snr), text);
            int named = 0, letters = 0;
            const auto spots = skimDigital(band, {.psk = true, .everywhere = true});
            for (const auto &s : spots) {
                named += s.call == "AA5SH";
                const QString want = "The quick brown fox jumps over the lazy dog";
                for (const QString &w : want.split(' ')) letters += s.text.contains(w);
            }
            qInfo("%+.0f dB: %d of 10 found, %d named, %d of 90 words", snr, int(spots.size()), named, letters);
        }
    }
    void findsNoPsk31WhereThereIsNone()
    {
        // Only noise, and a band full of other things
        for (int rate : {48000, 192000}) {
            Band band(60, rate);
            for (int i = 0; i < 12; ++i) addTone(band.x, band.kRate, -20000 + i * 900, band.amplitude(10 + i), keying("CQ CQ DE W1AW W1AW K TEST W1AW", 18 + 2 * i, 60, .5));
            for (int i = 0; i < 4; ++i)
                addFsk(band, 1 + 15 * i, band.amplitude(15), ft8(5000 + i * 60, "3140652000000001061111312405044532463140652754626617437434710577532125313140652"));
            QElapsedTimer t;
            t.start();
            const auto spots = skimDigital(band, {.psk = true, .everywhere = true});
            qInfo("%d kHz: %.1f %% of a core", rate / 1000, double(t.elapsed()) / 600);
            QVERIFY2(spots.isEmpty(), qPrintable(spots.isEmpty() ? QString() : spots[0].text));
        }
    }
    void decodesFromTheStartAfterAPause()
    {
        SkimmerSettings s;
        s.on = true;
        s.modelPath = CwModel::path();
        if (!CwDecoderFactory::deepCwAvailable() || !CwModel::verify(s.modelPath)) QSKIP("needs the DeepCW model");
        Band band(54, 48000);              // long enough for the second to be finished too
        for (double at : {1., 28.}) {           // one CQ, a long pause, another
            auto k = keying("CQ CQ DE AA5SH AA5SH K", 25, at + 1, at);
            addTone(band.x, band.kRate, 5000, band.amplitude(20), k);
        }
        const auto spots = band.skim(s);
        QCOMPARE(spots.size(), 1);
        qInfo("%s", qPrintable(spots[0].text));
        QCOMPARE(spots[0].call, "AA5SH");
        QCOMPARE(spots[0].text.count("CQ CQ DE AA5SH AA5SH K"), 2);
        QVERIFY(spots[0].text.contains("K CQ"));
    }
    void load()
    {
        // How much computer a busy band takes. Set CW_LOAD to the number of stations.
        const int n = qEnvironmentVariableIntValue("CW_LOAD");
        if (!n) QSKIP("set CW_LOAD=40 to measure");
        SkimmerSettings s;
        s.on = true;
        s.maxSignals = 80;
        s.light = qEnvironmentVariableIsSet("CW_LIGHT");
        s.modelPath = CwModel::path();
        const double seconds = 40;
        Band band(seconds, 192000);
        std::mt19937 rng(3);
        std::vector<std::string> calls;
        for (int i = 0; i < n; ++i) {
            calls.push_back(std::string("K") + char('0' + i % 10) + char('A' + rng() % 26) + char('A' + rng() % 26));
            addTone(band.x, band.kRate, -39000 + i * 72000. / n, band.amplitude(5 + rng() % 25),
                    keying("CQ CQ DE " + calls.back() + " " + calls.back() + " K", 18 + rng() % 15, seconds, .1 * i));
        }
        const std::clock_t from = std::clock();
        const auto spots = band.skim(s);
        const double cpu = double(std::clock() - from) / CLOCKS_PER_SEC;
        int right = 0, wrong = 0;
        for (const auto &p : spots) {
            if (p.call.isEmpty()) continue;
            const int i = int(std::lround((p.hz - Band::kCenter + 39000) * n / 72000.));
            (i >= 0 && i < n && p.call.toStdString() == calls[size_t(i)] ? right : wrong)++;
        }
        qInfo("%d stations: %d right, %d wrong; %.0f%% of one core", n, right, wrong, 100 * cpu / seconds);
    }
    void readsThePileup()
    {
        constexpr qint64 dx = 14023000;
        struct Bench {
            PileupTracker t;
            qint64 now = 1000000;
            std::map<qint64, SkimmerSpot> on;
            Bench() { for (qint64 up : {0, 1000, 1500, 2000, 2500, 3000}) says(up, "EE"); }
            void says(qint64 up, const QString &text, double seconds = 1)
            {
                SkimmerSpot &s = on[up];
                s.hz = dx + up;
                s.id = quint64(up + 1);
                s.active = true;
                s.text = (s.text + (s.text.isEmpty() ? "" : " ") + text).right(200);
                s.typed += text.size() + (s.typed ? 1 : 0);
                wait(seconds);
            }
            void wait(double seconds)
            {
                QList<SkimmerSpot> l;
                for (auto &[up, s] : on) l += s;
                for (; seconds > 0; seconds -= 1) t.update(l, dx + 10, now += 1000);
            }
            void contact(const QString &call, qint64 up)
            {
                says(up, call);
                says(0, call + " 5NN");
                says(up, "5NN TU");
                says(0, "TU 3Y0J UP", 12);
            }
        };
        {   // One frequency, and a place beside it while someone sends there.
            Bench b;
            QCOMPARE(b.t.suggestedHz(), 0);
            for (const char *c : {"W1AW", "K4RUM", "DL1ABC"}) b.contact(c, 2000);
            QCOMPARE(b.t.worked().size(), 3);
            QCOMPARE(b.t.dxCall(), "3Y0J");
            QCOMPARE(b.t.pattern(), PileupTracker::Pattern::Stays);
            QCOMPARE(b.t.suggestedHz(), dx + 2120);
            b.on[2000].active = false;
            b.wait(1);
            QCOMPARE(b.t.suggestedHz(), dx + 2120);         // still good: stays put
            b.t.update({}, dx + 5000, b.now);               // another station
            QVERIFY(b.t.worked().empty() && !b.t.suggestedHz() && b.t.dxCall().isEmpty());
        }
        {   // Here and there; down; and the same exchange twice is one contact.
            Bench b;
            b.contact("W1AW", 1000);
            b.contact("K4RUM", 3000);
            b.contact("DL1ABC", 1500);
            QCOMPARE(b.t.pattern(), PileupTracker::Pattern::Around);
            b.contact("N5CS", 3000);
            b.contact("G4FON", 2500);
            b.contact("JA7XYZ", 2000);
            QCOMPARE(b.t.pattern(), PileupTracker::Pattern::Steps);
            QCOMPARE(b.t.stepHz(), -500);
            b.says(0, "JA7XYZ 5NN 5NN", 5);
            QCOMPARE(b.t.worked().size(), 6);
        }
        {   // Half a callsign: whoever then sends a report is the one, and has called there.
            Bench b;
            b.says(1500, "OK2QRP");
            b.says(1000, "F5IN F5IN");
            b.says(0, "OK2? 5NN");
            b.says(1500, "5NN TU", 4);
            QCOMPARE(b.t.worked().size(), 1);
            QCOMPARE(b.t.worked()[0].call, "OK2QRP");
            QCOMPARE(b.t.worked()[0].hz, dx + 1500);
        }
        {   // Not heard calling: by its report alone, unless two send one.
            Bench b;
            b.says(0, "W1AW 5NN", 5);
            QCOMPARE(b.t.worked().size(), 1);
            QCOMPARE(b.t.worked()[0].hz, 0);
            b.says(2500, "R 5NN TU", 2);
            QCOMPARE(b.t.worked()[0].hz, dx + 2500);
            QVERIFY(b.t.worked()[0].guess);
            b.says(3000, "5NN TU", 2);
            QCOMPARE(b.t.worked()[0].hz, 0);
            b.says(3000, "W1AW", 5);                        // its last word, not yet followed by another
            QCOMPARE(b.t.worked()[0].hz, dx + 3000);
            QVERIFY(!b.t.worked()[0].guess);
        }
        {   // A station that runs a frequency of its own there is no caller, and old text no news.
            Bench b;
            b.on[2000].cq = true;
            b.says(2000, "W1AW 5NN TU");
            b.says(0, "W1AW 5NN", 5);
            QCOMPARE(b.t.worked()[0].hz, 0);
            b.t.reset();
            b.wait(10);
            QVERIFY(b.t.worked().empty());
        }
    }
    // Real Morse in noise: a station works six callers while others go on calling.
    void followsAPileup()
    {
        if (qEnvironmentVariableIsSet("SKIP_SLOW")) QSKIP("CTest runs this one by itself");
        const QList<int> offsets{1000, 1300, 1600, 1900, 2200, 2500};
        SkimmerSettings s;
        s.on = true;
        s.modelPath = CwModel::path();
        if (!CwDecoderFactory::deepCwAvailable() || !CwModel::verify(s.modelPath)) QSKIP("needs the DeepCW model");
        const std::string calls[] = {"W1AW", "K4RUM", "DL1ABC", "N5CS", "G4FON", "JA7XYZ"};
        constexpr double kStart = 8, kCycle = 17;
        const double seconds = kStart + 6 * kCycle + 12;
        Band band(seconds, 48000);
        const auto send = [&band](double at, double offset, double snr, const std::string &text, double wpm) {
            const auto k = keying(text, wpm, at + .1, at);          // once
            addTone(band.x, band.kRate, offset, band.amplitude(snr), k);
            return k.back().second;
        };
        send(1, 0, 25, "TU 3Y0J UP", 28);
        for (int i = 0; i < 6; ++i) {
            const double t = kStart + i * kCycle;
            const std::string &call = calls[i];
            send(t, offsets[i], 20, call + " " + call, 26);
            const double answered = send(t + 6.5, 0, 25, call + " 5NN", 28);
            const double end = send(answered + .5, offsets[i], 20, "5NN TU", 26);
            send(end + .4, 0, 25, "TU 3Y0J UP", 28);
            // Nobody else sends a report. These call in every round, one of them over the answer.
            send(t + .5, 3600, 18, "K9LA K9LA", 24);
            send(t + 1, 700, 15, "F5IN F5IN", 25);
            send(t + 6, 4300, 15, "SM5XYZ SM5XYZ", 27);
        }

        CwSkimmer skimmer;
        PileupTracker tracker;
        double now = 0;
        connect(&skimmer, &CwSkimmer::spotsChanged, &skimmer, [&](const QList<SkimmerSpot> &l) { tracker.update(l, Band::kCenter + 10, 1000000 + qint64(now * 1000)); });
        skimmer.configure(s);
        for (size_t at = 0; at + 4096 <= band.x.size(); at += 4096) {
            auto f = std::make_shared<IqFrame>();
            f->rate = band.kRate;
            f->centerHz = Band::kCenter;
            f->samples.assign(band.x.begin() + std::ptrdiff_t(at), band.x.begin() + std::ptrdiff_t(at + 4096));
            now = double(at) / band.kRate;
            skimmer.process(f);
            while (skimmer.busy()) QCoreApplication::processEvents(QEventLoop::WaitForMoreEvents, 50);
        }
        for (const auto &w : tracker.worked())
            qInfo("%5.1f s  %-7s %5lld%s", double(w.ms - 1000000) / 1000, qPrintable(w.call), w.hz ? w.hz - Band::kCenter : 0, w.guess ? " ~" : "");
        qInfo("%s: pattern %d, step %d, call at %lld", qPrintable(tracker.dxCall()), int(tracker.pattern()), tracker.stepHz(), tracker.suggestedHz() - Band::kCenter);
        QCOMPARE(tracker.dxCall(), "3Y0J");
        QCOMPARE(tracker.worked().size(), 6);
        for (size_t i = 0; i < 6; ++i) {
            QCOMPARE(tracker.worked()[i].call.toStdString(), calls[i]);
            QVERIFY(std::abs(tracker.worked()[i].hz - Band::kCenter - offsets[int(i)]) <= 30);
        }
        QCOMPARE(tracker.pattern(), PileupTracker::Pattern::Steps);
        QVERIFY(std::abs(tracker.suggestedHz() - Band::kCenter - 2800) <= 40);
    }
    void skimsACrowdedBand_data()
    {
        QTest::addColumn<bool>("light");
        QTest::newRow("ggmorse") << true;
        QTest::newRow("DeepCW") << false;
    }
    void skimsACrowdedBand()
    {
        if (qEnvironmentVariableIsSet("SKIP_SLOW")) QSKIP("CTest runs this one by itself");
        QFETCH(bool, light);
        SkimmerSettings s;
        s.on = true;
        s.light = light;
        s.modelPath = CwModel::path();
        if (!light && (!CwDecoderFactory::deepCwAvailable() || !CwModel::verify(s.modelPath)))
            QSKIP("DeepCW needs ONNX Runtime and the model, which the app downloads");

        struct Station { const char *call; double offset, snr, wpm; };
        const Station stations[] = {{"AA5SH", -30000, 25, 25}, {"W1AW", -21000, 15, 18}, {"DL1ABC", -20800, 25, 28},
                                    {"K1ABC", -9000, 45, 32}, {"JA7XYZ", 3000, 12, 22}, {"N5CS", 12000, 12, 30},
                                    {"VE9APR", 20000, 6, 25}, {"OK2QRP", 21500, 3, 20}};
        const double seconds = 45;
        Band band(seconds);
        double start = .3;
        for (const auto &q : stations) {
            const std::string c = q.call;
            addTone(band.x, band.kRate, q.offset, band.amplitude(q.snr), keying("CQ CQ DE " + c + " " + c + " K", q.wpm, seconds, start));
            start += .7;
        }
        // Not Morse: a carrier, FT8 (15 s periods of steady 8-tone FSK), and voice-like noise 2.4 kHz wide.
        addTone(band.x, band.kRate, -15000, band.amplitude(40), {{0, seconds}});
        std::mt19937 rng(11);
        for (double t = 0; t < seconds; t += .16)
            if (std::fmod(t, 15) < 12.6) addTone(band.x, band.kRate, 7000 + 6.25 * double(rng() % 8), band.amplitude(25), {{t, t + .155}});
        for (int k = 0; k < 60; ++k) {
            std::vector<std::pair<double, double>> syllables;
            for (double t = 0; t < seconds; t += .25) if (int(t * 4) * 7 % 5 > 1) syllables.push_back({t, t + .2});
            addTone(band.x, band.kRate, 30000 + k * 40 + double(rng() % 20), band.amplitude(15), syllables);
        }

        const auto spots = band.skim(s);
        int right = 0, wrong = 0;
        for (const auto &p : spots) {
            const Station *match = nullptr;
            for (const auto &q : stations) if (std::abs(double(p.hz - Band::kCenter) - q.offset) <= 20) match = &q;
            qInfo("%lld %-7s %s %2d wpm %3d dB  %s", p.hz - Band::kCenter, qPrintable(p.call), p.cq ? "CQ" : "  ", p.wpm, p.snrDb, qPrintable(p.text.right(60)));
            if (p.call.isEmpty()) continue;
            if (!match || p.call != match->call) { ++wrong; continue; }
            ++right;
            QVERIFY(p.cq);
            QVERIFY2(std::abs(p.wpm - match->wpm) <= 3, match->call);
            QVERIFY2(std::abs(p.snrDb - match->snr) <= 4, match->call);
        }
        QCOMPARE(wrong, 0);
        QVERIFY2(right >= (light ? 5 : 8), qPrintable(QString::number(right)));
    }
};
QTEST_GUILESS_MAIN(CwTest)
#include "cw_test.moc"
