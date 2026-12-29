#include "audio/AudioEngine.h"
#include <QScopeGuard>
#include "dsp/BandActivity.h"
#include "dsp/ClearFrequency.h"
#include "dsp/SnapToSignal.h"
#include "dsp/WidebandBlanker.h"
#include <QElapsedTimer>
#include <QTest>
#include <numbers>
#include <numeric>
#include <random>

using C = std::complex<float>;
constexpr double kTwoPi = 2 * std::numbers::pi;

// Level in dB of one audio frequency; amplitude 1 reads 0 dB.
static double level(const std::vector<float> &x, double hz, size_t skip = 9600)
{
    std::complex<double> s;
    double w = 0;
    for (size_t i = skip; i < x.size(); ++i) {
        const double h = .5 - .5 * std::cos(kTwoPi * double(i - skip) / double(x.size() - skip));
        s += h * x[i] * std::polar(1., -kTwoPi * hz * double(i) / 48000);
        w += h;
    }
    return 20 * std::log10(2 * std::abs(s) / w + 1e-12);
}

template <class F> static std::vector<float> demodulate(int rate, const Tuning &t, F signal, const ToneSettings &tones = {},
                                                        int seconds = 1, ToneFilters *after = nullptr)
{
    Demodulator d;
    d.setTuning(t);
    d.tones().set(tones);
    std::vector<float> audio;
    const int block = 4096;
    for (int n = 0; n < rate * seconds; n += block) {
        IqFrame f;
        f.rate = rate;
        f.centerHz = 14080000;
        for (int i = 0; i < block; ++i) f.samples.push_back(C(signal(double(n + i) / rate)));
        d.process(f, audio);
    }
    if (after) *after = d.tones();
    return audio;
}
static std::complex<double> tone(double amp, double hz, double t) { return std::polar(amp, kTwoPi * hz * t); }

// Two antennas, SUB 149 samples at 192 kHz behind MAIN, stamped 3 ms wrong. `at` gives what each hears of the
// station and of the local noise, which is as strong as `local` against the 1 of each receiver's own.
// Returns the audio of MAIN alone and of both, at the end of the same stretch.
struct Heard { std::vector<float> alone, both; };
template <class F> static Heard twoAntennas(Diversity &d, double local, bool station, int seconds, F at, int nullAt = -1)
{
    constexpr int kLate = 149, kFs = 192000, kBlock = 4096;
    const Tuning t{14080000, 2, 150, 2850, 600};
    Demodulator front[2], alone, both;
    for (auto *x : {&front[0], &front[1], &alone, &both}) x->setTuning(t);
    d.setChannel(t.tuneHz, t.lowHz, t.highHz);
    const int total = kFs * seconds / kBlock * kBlock;
    std::mt19937 rng(3);
    std::normal_distribution<float> gauss(0, 1);
    // Common to both: the local noise, and two other stations of 3 kHz.
    std::vector<C> noise, others;
    C slow[2][4]{};                 // with skirts as steep as a station's
    for (int i = 0; i < total; ++i) {
        const double s = double(i) / kFs;
        noise.push_back(C(gauss(rng), gauss(rng)) * float(1e-3 * local));
        for (auto &poles : slow) {
            C in = C(gauss(rng), gauss(rng)) * 2e-2f;
            for (C &c : poles) in = c += .06f * (in - c);
        }
        others.push_back(slow[0][3] * C(tone(1, 9000, s)) + slow[1][3] * C(tone(1, -8000, s)));
    }
    Heard h;
    std::vector<C> base, out;
    for (int n = 0; n + kBlock <= total; n += kBlock) {
        if (nullAt >= 0 && n / kFs >= nullAt && !d.nulling()) d.setNull(true);
        for (int ch = 0; ch < 2; ++ch) {
            IqFrame f;
            f.rate = kFs;
            f.centerHz = 14080000;
            for (int i = n; i < n + kBlock; ++i) {
                const int k = i - (ch ? kLate : 0);
                const double s = double(k) / kFs;
                C x = C(gauss(rng), gauss(rng)) * 1e-3f;
                if (k >= 0) {
                    const auto [signal, hum] = at(ch, s);
                    x += C(signal) * C(tone(station ? 1e-3 : 0, 1000, s)) + C(hum) * noise[size_t(k)] + others[size_t(k)] * (ch ? C(0, .8f) : C(1, 0));
                }
                f.samples.push_back(x);
            }
            base.clear();
            out.clear();
            front[ch].tune(f, base);
            d.add(ch, base, quint64(1e9 * n / kFs) + (ch ? 3000000 : 0), n == 0, false, out);
            if (!ch) alone.hear(base, h.alone);
            if (!out.empty()) both.hear(out, h.both);
        }
    }
    return h;
}
// How far the 1 kHz tone is over the rest, in dB, from second to second.
static double toneOver(const std::vector<float> &x, double from, double to)
{
    const std::vector<float> part(x.begin() + std::ptrdiff_t(from * 48000), x.begin() + std::ptrdiff_t(std::min<double>(to * 48000, double(x.size()))));
    double all = 0;
    for (float v : part) all += double(v) * v;
    std::complex<double> s;
    for (size_t i = 0; i < part.size(); ++i) s += double(part[i]) * std::polar(1., -kTwoPi * 1000 * double(i) / 48000);
    const double tone = 2 * std::norm(s) / double(part.size()), rest = all - tone;
    return 10 * std::log10(tone / rest);
}

class DspTest : public QObject {
    Q_OBJECT
private slots:
    void diversityFillsFades()
    {
        // The station fades on one antenna while it is strong on the other.
        Diversity d;
        const auto h = twoAntennas(d, 0, true, 8, [](int ch, double s) {
            const double a = kTwoPi * s / 8;
            return std::pair(std::complex<double>(ch ? std::polar(std::sin(a), 2.) : std::cos(a)), std::complex<double>());
        });
        QVERIFY(d.inStep() && !d.missing(0) && !d.missing(1));
        double worst = 99, alone = 99;
        for (double s = 3; s < 7.4; s += .25) {
            worst = std::min(worst, toneOver(h.both, s, s + .25));
            alone = std::min(alone, toneOver(h.alone, s, s + .25));
        }
        qInfo("worst quarter second: MAIN alone %.1f dB, diversity %.1f dB", alone, worst);
        QVERIFY(worst > 8 && worst > alone + 8);
    }
    void diversityCancelsLocalNoise()
    {
        // Local noise 20 dB over the receivers' own, heard by both, and a station from elsewhere.
        const auto at = [](int ch, double) {
            return std::pair(ch ? std::polar(.9, 1.) : std::complex<double>(1), ch ? std::polar(1.3, -1.2) : std::complex<double>(1));
        };
        Diversity d;
        const auto h = twoAntennas(d, 10, true, 6, at);
        const double alone = toneOver(h.alone, 4, 5.5), both = toneOver(h.both, 4, 5.5);
        qInfo("local noise: MAIN alone %.1f dB, diversity %.1f dB", alone, both);
        QVERIFY(both > alone + 10);
        // By hand, without a station, it cancels what there is, and tuning ends it.
        Diversity n;
        const auto quiet = twoAntennas(n, 10, false, 6, at, 3);
        QVERIFY(n.nulled());
        qInfo("null: %.1f dB", double(n.nullDb()));
        QVERIFY(n.nullDb() > 15);
        n.setChannel(14081000, 150, 2850);
        QVERIFY(!n.nulling());
    }
    void diversityWithoutSub()
    {
        // MAIN goes on when SUB is not there, and what does not match is not mixed in.
        Diversity d;
        std::vector<C> out, x(1024, C(.1f, 0));
        for (int i = 0; i < 100; ++i) d.add(0, x, quint64(i) * 1024 * 1000000000 / 48000, i == 0, false, out);
        QVERIFY(d.missing(1) && out.size() == 102400 && out[50000] == x[0]);
        std::mt19937 rng(1);
        std::normal_distribution<float> gauss(0, .01f);
        Diversity apart;
        out.clear();
        for (int i = 0; i < 300; ++i)
            for (int ch = 0; ch < 2; ++ch) {
                for (C &c : x) c = C(gauss(rng), gauss(rng)) + C(ch ? 0.f : .1f, 0);
                apart.add(ch, x, quint64(i) * 1024 * 1000000000 / 48000, i == 0, false, out);
            }
        QVERIFY(!apart.inStep() && !apart.missing(1));
        double sum = 0;
        for (const C &c : out) sum += c.real();
        QVERIFY(std::abs(sum / double(out.size()) - .1) < .001);
    }
    void sidebands_data()
    {
        QTest::addColumn<int>("rate");
        for (int r : {48000, 96000, 192000, 384000}) QTest::addRow("%d", r) << r;
    }
    void sidebands()
    {
        QFETCH(int, rate);
        // VFO 10 kHz above center. 1000 Hz above it is USB, 1700 Hz below it LSB.
        auto s = [](double t) { return tone(.1, 11000, t) + tone(.1, 8300, t); };
        const auto usb = demodulate(rate, {14090000, 2, 150, 2850, 600}, s);
        QVERIFY(std::abs(level(usb, 1000) + 14) < .3);
        QVERIFY2(level(usb, 1700) < -80, qPrintable(QString::number(level(usb, 1700))));
        const auto lsb = demodulate(rate, {14090000, 1, -2850, -150, 600}, s);
        QVERIFY(std::abs(level(lsb, 1700) + 14) < .3);
        QVERIFY(level(lsb, 1000) < -80);
    }
    void strongSignalOutsideDoesNotAlias()
    {
        // 48 kHz away folds onto the wanted channel if decimation leaks.
        const auto a = demodulate(192000, {14080000, 2, 150, 2850, 600}, [](double t) { return tone(.5, 49000, t); });
        QVERIFY2(level(a, 1000) < -75, qPrintable(QString::number(level(a, 1000))));
    }
    void cwIsHeardAtThePitch()
    {
        for (int mode : {3, 7}) {
            const auto a = demodulate(192000, {14070000, mode, -250, 250, 650}, [](double t) { return tone(.1, -10000, t); });
            QVERIFY(std::abs(level(a, 650) + 14) < .3);
        }
    }
    void amAndFm()
    {
        const auto am = demodulate(192000, {14090000, 5, -4000, 4000, 600}, [](double t) {
            return tone(.1 * (1 + .5 * std::cos(kTwoPi * 1000 * t)), 10000, t);
        });
        QVERIFY(std::abs(level(am, 1000) + 26) < .5);
        QVERIFY(level(am, 2000) < -70);
        const auto fm = demodulate(192000, {14090000, 4, -6000, 6000, 600}, [](double t) {
            return std::polar(.1, kTwoPi * 10000 * t + 2.5 * std::sin(kTwoPi * 1000 * t));     // 2.5 kHz deviation
        });
        QVERIFY2(level(fm, 1000) > -15, qPrintable(QString::number(level(fm, 1000))));
        QVERIFY(level(fm, 2000) < level(fm, 1000) - 35);
    }
    void manualNotchStaysOnItsFrequency()
    {
        // Carriers 1000 and 1300 Hz up; the notch is on the first, whatever the VFO does.
        const auto s = [](double t) { return tone(.1, 11000, t) + tone(.1, 11300, t); };
        const ToneSettings n{{{14091000, 100}}};
        for (qint64 vfo : {14090000, 14089800}) {
            const auto a = demodulate(96000, {vfo, 2, 150, 2850, 600}, s, n, 2);
            const double up = double(14091000 - vfo);
            QVERIFY2(level(a, up) < -60, qPrintable(QString::number(level(a, up))));
            QVERIFY2(std::abs(level(a, up + 300) + 14) < 1, qPrintable(QString::number(level(a, up + 300))));
        }
        const auto off = demodulate(96000, {14090000, 2, 150, 2850, 600}, [](double t) { return tone(.1, 11030, t); }, n, 2);
        QVERIFY2(level(off, 1030) < -34, qPrintable(QString::number(level(off, 1030))));      // flat bottom
    }
    void autoNotchTakesCarriersOnly()
    {
        std::mt19937 rng(3);
        std::normal_distribution<double> g(0, .01);
        // Two carriers, one strong, and a tone keyed like speech: 300 ms on, 200 ms off.
        const auto s = [&](double t) {
            return tone(.3, 10700.4, t) + tone(.01, 11904, t) + (std::fmod(t, .5) < .3 ? tone(.1, 11300, t) : 0.)
                 + std::complex<double>(g(rng), g(rng));
        };
        ToneFilters after;
        const auto a = demodulate(96000, {14090000, 2, 150, 2850, 600}, s, {{}, true}, 5, &after);
        QCOMPARE(after.carriers(), (std::vector<qint64>{14090700, 14091904}));
        const size_t skip = 48000 * 3;
        QVERIFY2(level(a, 700.4, skip) < -4.4 - 40, qPrintable(QString::number(level(a, 700.4, skip))));
        QVERIFY2(level(a, 1904, skip) < -34 - 15, qPrintable(QString::number(level(a, 1904, skip))));
        QVERIFY2(std::abs(level(a, 1300, skip) + 14 + 4.4) < 1.5, qPrintable(QString::number(level(a, 1300, skip))));
        // AM keeps its own carrier and loses a whistle; CW is left alone.
        demodulate(96000, {14090000, 5, -4000, 4000, 600}, [&](double t) { return tone(.1, 10000, t) + tone(.03, 11500, t)
            + std::complex<double>(g(rng), g(rng)); }, {{}, true}, 3, &after);
        QCOMPARE(after.carriers(), std::vector<qint64>{14091500});
        demodulate(96000, {14090000, 3, -250, 250, 600}, s, {{}, true}, 3, &after);
        QVERIFY(after.carriers().empty());
    }
    void autoNotchRetuning()
    {
        for (int mode : {2, 5}) {
            ToneFilters tones;
            tones.set({{}, true});
            const int low = mode == 5 ? -4000 : 150;
            tones.setChannel(14000000, mode, low, 3000);
            std::mt19937 rng(3);
            std::normal_distribution<float> g(0, .001f);
            std::vector<C> x(1024);
            for (int j = 0; j < 150; ++j) {
                for (int i = 0; i < 1024; ++i)
                    x[size_t(i)] = C(tone(.1, 1500, (j * 1024 + i) / 48000.)) + C(g(rng), g(rng));
                tones.listen(x.data(), 1024);
                tones.apply(x.data(), 1024);
            }
            QCOMPARE(tones.carriers(), std::vector<qint64>{14001500});
            tones.setChannel(14000010, mode, low, 3000);
            QCOMPARE(tones.carriers(), std::vector<qint64>{14001500}); // same RF whistle
            // The old notch must neither alias back at +48 kHz nor suppress AM's own carrier.
            tones.setChannel(mode == 5 ? 14001500 : 14048000, mode, low, 3000);
            QVERIFY(tones.carriers().empty());
            const auto before = x;
            tones.apply(x.data(), 1024);
            QVERIFY(x == before);
        }
    }

    void widebandTime()
    {
        for (int rate : {48000, 96000, 192000, 384000}) {
            WidebandBlanker w;
            IqFrame f;
            f.rate = rate;
            f.centerHz = 14080000;
            int sent = 0, got = 0;
            const auto stamp = [=](int start) { return 1000000000ull + quint64(std::llround(1e9 * start / rate)); };
            const auto check = [&](const IqFramePtr &out) {
                QVERIFY(std::abs(qint64(out->timestampNs) - qint64(stamp(got))) <= 1);
                QVERIFY(std::abs(out->utcMs - qRound64(stamp(got) * 1e-6)) <= 1);
                QCOMPARE(out->discontinuity, got == 0);
                got += int(out->samples.size());
            };
            for (int i = 0; i < 40 && !QTest::currentTestFailed(); ++i) {
                f.samples.assign(size_t(1024 << (i % 3)) + (i == 39 ? 7 : 0), C{});
                f.timestampNs = stamp(sent);
                f.utcMs = qRound64(f.timestampNs * 1e-6);
                sent += int(f.samples.size());
                w.process(f, check);
            }
            w.flush(check);
            QCOMPARE(got, sent);
        }
    }

    void remembersBandActivity()
    {
        // Noise and stations as the spectrum gives them, through ClearFrequency as in the app.
        std::mt19937 rng(7);
        std::gamma_distribution<float> chi(3, 1 / 3.f);
        BandActivity a;
        ClearFrequency c;
        const qint64 start = 29000000 * qint64(60000);
        qint64 ms = start;
        const auto listen = [&](qint64 center, int seconds, std::vector<std::pair<double, float>> carriers) {
            for (int i = 0; i < 10 * seconds; ++i, ms += 100) {
                SpectrumRow r;
                r.rate = 192000;
                r.centerHz = center;
                r.utcMs = ms;
                for (int k = 0; k < 4096; ++k) {
                    const double hz = center - 96000 + k * 192000 / 4096.;
                    float p = chi(rng);
                    for (const auto &[at, db] : carriers)
                        if (std::abs(hz - at) < 47) p += std::pow(10.f, db / 10);
                    r.db.push_back(-110 + 10 * std::log10(p + 1e-9f));
                }
                if (c.add(r)) a.add(ms, c.firstHz(), ClearFrequency::kCell, c.over(), c.heard());
            }
        };
        const int b20 = bandOf(14030000), b40 = bandOf(7030000);
        const auto level = [&](int band, qint64 minute, qint64 hz) {
            const auto &all = a.minutes(band);
            const auto i = all.find(start / 60000 + minute);
            return i == all.end() ? 0 : i->second.at(hz / BandActivity::kCell);
        };
        listen(14080000, 60, {{14030250, 20}});
        listen(14080000, 60, {{14030250, 20}, {14060250, 30}});
        listen(14080000, 30, {});
        QCOMPARE(a.minutes(b20).size(), size_t(3));         // the one under way too
        QVERIFY(level(b20, 0, 14030250) > 12 && level(b20, 1, 14030250) > 12);
        QVERIFY(level(b20, 1, 14060250) > level(b20, 1, 14030250) + 6);
        QCOMPARE(level(b20, 0, 14060250), 1);
        QCOMPARE(level(b20, 2, 14030250), 1);
        QCOMPARE(level(b20, 0, 14250000), 0);               // outside the span: not known
        QCOMPARE(level(b20, 0, 13995000), 0);               // and outside the band
        QVERIFY(a.minutes(b20).begin()->second.busy() > 0 && a.minutes(b20).begin()->second.busy() < .03);
        // Noise alone leaves nearly nothing.
        QVERIFY(a.minutes(b20).rbegin()->second.busy() < .01);

        // Tuned about within a minute, and to another band and back.
        listen(14200000, 15, {{14250250, 20}});
        listen(7100000, 10, {{7030250, 20}});
        QVERIFY(level(b20, 2, 14250250) > 12 && level(b20, 2, 14020000) == 1);
        QVERIFY(level(b40, 2, 7030250) > 12);

        // Kept in a file, in time with the clock.
        const QByteArray file = a.save();
        BandActivity b;
        QVERIFY(!b.load("nonsense", ms) && !b.load({}, ms) && !b.load(qCompress("nonsense"), ms));
        QVERIFY(b.load(file, ms));
        QCOMPARE(b.minutes(b20).size(), size_t(3));
        QCOMPARE(b.minutes(b20).begin()->second.level, a.minutes(b20).begin()->second.level);
        QVERIFY(b.load(file, ms) && b.minutes(b20).size() == 3);    // twice changes nothing
        BandActivity later;
        QVERIFY(later.load(file, start + qint64(BandActivity::kKept + 1) * 60000));
        QCOMPARE(later.minutes(b20).size(), size_t(1));
        // A minute from before a restart and after it is one.
        std::vector<float> over(1000, 1.f);
        std::vector<bool> heard(1000);
        over[300] = 100;
        heard[300] = true;                                  // 14.030 MHz
        for (int i = 0; i < 10; ++i) b.add(start + i * 500, 14000000, 100, over, heard);
        QVERIFY(b.minutes(b20).size() == 3 && b.minutes(b20).begin()->second.at(28060) == 21);
        QVERIFY(b.minutes(b20).begin()->second.at(28120) == 1);
        // Never more than a day.
        for (int i = 0; i < 2000; ++i)
            for (int k = 0; k < 6; ++k) b.add(start + (qint64(i) * 60 + k) * 1000, 14000000, 100, over, heard);
        QCOMPARE(b.minutes(b20).size(), size_t(BandActivity::kKept));
        QVERIFY(b.save().size() < 200000);
    }
    void findsClearFrequencies()
    {
        // Noise as 4096 points at 192 kHz give it, 30 rows a second, and stations: from, to, dB over the noise, and
        // the seconds it sends out of ten.
        struct Station { double low, high; float db; int on; };
        std::mt19937 rng(5);
        std::gamma_distribution<float> chi(3, 1 / 3.f);
        qint64 ms = 1000000;
        const auto listen = [&](ClearFrequency &c, qint64 center, const std::vector<Station> &stations, int seconds, float crash = 0) {
            for (int i = 0; i < 30 * seconds; ++i) {
                ms += 33 + i % 3 / 2;
                SpectrumRow r;
                r.rate = 192000;
                r.centerHz = center;
                r.utcMs = ms;
                for (int k = 0; k < 4096; ++k) {
                    const double hz = r.centerHz - 96000 + (k + .5) * 192000 / 4096;
                    float p = 1;
                    for (const Station &s : stations)
                        if (hz >= s.low && hz <= s.high && i / 30 % 10 < s.on) p += std::pow(10.f, s.db / 10);
                    if (crash > 0 && i % 60 < 3) p *= crash;
                    r.db.push_back(-110 + 10 * std::log10(p * chi(rng) + 1e-9f));
                }
                c.add(r);
            }
        };
        const auto hits = [](const ClearSpot &s, std::pair<int, int> w, const Station &t) { return s.hz + w.second > t.low && s.hz + w.first < t.high; };

        // A phone band: a station every 4 kHz but for two gaps, some rarely sending, one weak.
        ClearFrequency c;
        std::vector<Station> band;
        for (int khz = 14150; khz < 14350; khz += 4)
            if (khz != 14202 && khz != 14258) band.push_back({khz * 1e3 + 100, khz * 1e3 + 2900, khz % 3 ? 20.f : 8.f, khz % 5 ? 6 : 2});
        const Station weak{14257100, 14259900, 2.5, 10};
        band.push_back(weak);
        ClearFrequency::Query q{2, 14250000, {}, {}, {}};
        listen(c, 14250000, band, 5);
        QCOMPARE(c.find(q).size(), size_t(0));          // too early to say
        QVERIFY(c.listened() < ClearFrequency::kNeeded);
        listen(c, 14250000, band, 25, 300);             // with crashes of static
        QCOMPARE(c.listened(), int(ClearFrequency::kNeeded));
        auto found = c.find(q);
        QCOMPARE(found.size(), size_t(1));              // not on the weak voice, although no part of it stands out
        QCOMPARE(found[0].hz, 14202000);
        QVERIFY(found[0].quietSeconds >= 28 && found[0].roomHz >= 700 && found[0].roomHz <= 1200);
        QVERIFY(c.check(14206000, q)->quietSeconds < 10);
        q.spotted = {14202500};                         // others hear a station there
        QVERIFY(c.find(q).empty());
        q.spotted.clear();

        // Tuned on, what is known of the part still in the span stays; the rest is new.
        listen(c, 14230000, band, 1);
        QVERIFY(c.find(q).size() == 1 && c.find(q)[0].quietSeconds >= 29);
        QVERIFY(c.listened() <= 1);
        // Someone starts there: gone at once.
        band.push_back({14202100, 14204900, 15, 10});
        listen(c, 14230000, band, 1);
        QVERIFY(c.find(q).empty());

        // An empty band: noise alone is never taken for a station, and nothing is suggested off its place.
        ClearFrequency e;
        listen(e, 14080000, {{14030000, 14030040, 25, 5}}, 60);
        for (qint64 hz = 14000000; hz < 14160000; hz += 500)
            if (std::abs(hz - 14030000) > 500) QVERIFY2(e.check(hz, {3, 0, {}, {}, {}})->quietSeconds >= 58, qPrintable(QString::number(hz)));
        for (const int mode : {1, 2, 3, 5, 6, 7}) {
            const ClearFrequency::Query any{mode, 14031000, {}, {}, {}};
            const auto w = *ClearFrequency::width(any);
            const auto list = e.find(any);
            QVERIFY(!list.empty());
            for (const ClearSpot &s : list) {
                const qint64 low = s.hz + w.first, high = s.hz + w.second;
                QVERIFY(!hits(s, w, {14030000, 14030040, 0, 0}));
                if (mode == 3 || mode == 7) QVERIFY((low >= 14000000 && high <= 14070000) || (low >= 14112000 && high <= 14150000));
                else if (mode == 6) QVERIFY(low >= 14070000 && high <= 14112000 && (high <= 14074000 || low >= 14077000) && (high <= 14099500 || low >= 14100500));
                else QVERIFY(low >= 14150000 && high <= 14350000);
            }
        }
        QVERIFY(e.find({4, 14031000, {}, {}, {}}).empty());             // FM has channels
        // The same ones stay while they are as good.
        ClearFrequency::Query cw{3, 14031000, {}, {}, {}};
        const auto before = e.find(cw);
        for (const ClearSpot &s : before) cw.shown.push_back(s.hz);
        cw.nearHz = 14045000;
        listen(e, 14080000, {{14030000, 14030040, 25, 5}}, 2);
        const auto after = e.find(cw);
        for (const ClearSpot &s : before) QVERIFY(std::any_of(after.begin(), after.end(), [&s](auto &o) { return o.hz == s.hz; }));
        // The K4 streams nothing while it transmits, which does not count as quiet.
        const int quiet = e.check(14020000, cw)->quietSeconds;
        ms += 60000;
        listen(e, 14080000, {}, 1);
        QVERIFY(e.check(14020000, cw)->quietSeconds <= quiet + 2);
        ms -= 100000;                                   // a recording wound back
        listen(e, 14080000, {}, 1);
        QVERIFY(!e.check(14020000, cw));
    }
    void snapFindsCarriersAndVoices()
    {
        std::mt19937 rng(1);
        std::normal_distribution<float> noise(0, .8f);
        const auto band = [&](double from, double to) {         // voice, falling off with pitch
            SpectrumSlice s{14192000, 46.875, std::vector<float>(341)};
            for (size_t i = 0; i < s.db.size(); ++i) {
                const double hz = s.firstHz + double(i) * s.binHz;
                const bool in = hz > std::min(from, to) && hz < std::max(from, to);
                s.db[i] = -100 + noise(rng) + (in ? 25 - float(std::abs(hz - from)) / 150 : 0);
            }
            return s;
        };
        // USB at 14200 and LSB at 14200, clicked all over them.
        for (int off = 0; off <= 2700; off += 150) {
            QCOMPARE(snapToSignal(band(14200100, 14202800), 14200000 + off, 2, 150).value_or(0), 14200000);
            QCOMPARE(snapToSignal(band(14199900, 14197200), 14200000 - off, 1, 150).value_or(0), 14200000);
        }
        // Away from the round kHz, to the nearest 100 Hz or so.
        QVERIFY(std::abs(snapToSignal(band(14200430, 14203130), 14201500, 2, 150).value_or(0) - 14200330) <= 170);
        QVERIFY(!snapToSignal(band(14200100, 14202800), 14206500, 2, 150));
        QVERIFY(!snapToSignal(band(14200100, 14202800), 14201000, 6, 150));
        QVERIFY(!snapToSignal(band(0, 0), 14201000, 2, 150));
        QVERIFY(!snapToSignal(band(0, 0), 14201000, 3, 1500));
    }
    void advancedAudioDynamics()
    {
        const auto weakLevel = [](int hang, int release) {
            AudioChain chain;
            chain.setDynamics({hang, release, 50});
            chain.setTuning({14080000, 2, 150, 2850, 600});
            IqFrame f;
            f.rate = 48000;
            f.centerHz = 14080000;
            for (int i = 0; i < 24000; ++i)
                f.samples.push_back(C(tone(i < 12000 ? .1 : .001, 750, double(i) / 48000)));
            std::vector<float> out;
            chain.process(f, out);
            return *std::max_element(out.end() - 1000, out.end());
        };
        QVERIFY(weakLevel(0, 50) > 10 * weakLevel(500, 50));
        QVERIFY(weakLevel(0, 50) > 10 * weakLevel(0, 500));

        const auto muted = [](int tail) {
            NoiseBlanker nb;
            nb.setTail(tail);
            std::vector<C> data(10000, C(.01f, 0));
            data[6000] = C(1, 0);
            nb.process(data.data(), data.size(), 192000);
            return std::count(data.begin() + 5900, data.end(), C{});
        };
        QVERIFY(muted(500) > muted(50) + 80);
    }

    void advancedToneFilters()
    {
        ToneFilters filters;
        filters.setChannel(14090000, 3, -500, 500);
        ToneSettings t;
        t.peak = true;
        filters.set(t);
        std::vector<C> data;
        for (int i = 0; i < 96000; ++i) data.push_back(C(tone(.1, 175, double(i) / 48000)));
        filters.listen(data.data(), int(data.size()));
        QVERIFY(std::abs(filters.peakHz() - 14090175) < 5);
        t.searchHz = 75;
        t.backgroundPercent = 100;
        filters.set(t);
        filters.listen(data.data(), int(data.size()));
        QVERIFY(std::abs(filters.peakHz() - 14090000) <= 75);
        auto copy = data;
        filters.apply(copy.data(), int(copy.size()));
        QVERIFY(copy == data);

        const auto response = [&](int width) {
            ToneFilters notch;
            ToneSettings settings;
            settings.autoNotch = true;
            settings.notchWidthHz = width;
            notch.set(settings);
            notch.setChannel(14090000, 2, 150, 2850);
            notch.listen(data.data(), int(data.size()));
            auto nearby = data;
            for (int i = 0; i < int(data.size()); ++i) nearby[i] = C(tone(.1, 200, double(i) / 48000));
            notch.apply(nearby.data(), int(nearby.size()));
            return std::abs(nearby.back());
        };
        QVERIFY(response(100) < .5f * response(10));
    }

    void peakStaysInsidePassband()
    {
        ToneFilters filters;
        filters.set({{}, false, true});
        constexpr qint64 dial = 14025000;
        filters.setChannel(dial, 3, -250, 250);
        std::vector<C> tone175;
        for (int i = 0; i < 96000; ++i) tone175.push_back(C(tone(.1, 175, double(i) / 48000)));
        filters.listen(tone175.data(), int(tone175.size()));
        QVERIFY(std::abs(filters.peakHz() - dial - 175) < 5);
        auto previous = tone175;
        filters.apply(previous.data(), int(previous.size()));
        filters.setChannel(dial, 3, -50, 50);
        QCOMPARE(filters.peakHz(), dial);
        std::vector<C> samples(48000, C{});
        filters.apply(samples.data(), int(samples.size()));
        QCOMPARE(samples.front(), C{});
        filters.listen(tone175.data(), int(tone175.size()));
        QVERIFY(std::abs(filters.peakHz() - dial) <= 50);
        samples.assign(48000, C(.1f, 0));
        filters.apply(samples.data(), int(samples.size()));
        QVERIFY(std::abs(samples.back()) > .095f);
        // Shift away from zero. Bypass until a peak inside the filter is found.
        filters.setChannel(dial, 3, 125, 225);
        QCOMPARE(filters.peakHz(), 0);
        auto bypass = tone175;
        filters.apply(bypass.data(), int(bypass.size()));
        QVERIFY(bypass == tone175);
        filters.listen(tone175.data(), int(tone175.size()));
        QVERIFY(std::abs(filters.peakHz() - dial - 175) < 5);
    }

    void peakFollowsCw()
    {
        std::mt19937 rng(4);
        std::normal_distribution<double> g(0, .2);
        const auto noise = [&](double) { return std::complex<double>(g(rng), g(rng)); };
        // 25 WPM dits, 60 Hz off the VFO, 7 dB over the noise in 500 Hz.
        const auto s = [&](double t) { return (std::fmod(t, .096) < .048 ? tone(.05, 10060, t) : 0.) + noise(t); };
        ToneFilters after;
        const Tuning cw{14090000, 3, -250, 250, 600};
        const ToneSettings peak{{}, false, true};
        const auto on = demodulate(96000, cw, s, peak, 6, &after), off = demodulate(96000, cw, s, {}, 6);
        QVERIFY2(std::abs(after.peakHz() - 14090060) <= 6, qPrintable(QString::number(after.peakHz())));
        QVERIFY(std::abs(level(on, 660, 96000) - level(off, 660, 96000)) < 1);
        const auto power = [](const std::vector<float> &x) {
            return 10 * std::log10(std::inner_product(x.begin() + 96000, x.end(), x.begin() + 96000, 0.) / double(x.size() - 96000));
        };
        const double less = power(demodulate(96000, cw, noise, {}, 6)) - power(demodulate(96000, cw, noise, peak, 6));
        qInfo("CW peak: %.1f dB less noise", less);
        QVERIFY(less > 5);
    }
    void outsideSpanIsSilent()
    {
        Demodulator d;
        d.setTuning({14300000, 2, 150, 2850, 600});
        IqFrame f;
        f.rate = 192000;
        f.centerHz = 14080000;
        f.samples.assign(4096, C(.5f, .5f));
        std::vector<float> a;
        QVERIFY(!d.process(f, a));
        QCOMPARE(a, std::vector<float>(1024, 0.f));
    }
    void deepFilterCanBeLeftOut()
    {
        const bool there = NoiseReducer::available(NrMethod::DeepFilter);
        qputenv("K4IQ_NO_DEEPFILTER", "1");
        QVERIFY(!NoiseReducer::available(NrMethod::DeepFilter) && !NoiseReducer::create(NrMethod::DeepFilter));
        QVERIFY(NoiseReducer::available(NrMethod::RnNoise));
        qunsetenv("K4IQ_NO_DEEPFILTER");
        QCOMPARE(NoiseReducer::available(NrMethod::DeepFilter), there);
    }
    void reducers_data()
    {
        QTest::addColumn<int>("method");
        for (NrMethod m : allNrMethods)
            if (m != NrMethod::Off && NoiseReducer::available(m)) QTest::newRow(NoiseReducer::label(m)) << int(m);
    }
    void reducers()
    {
        QFETCH(int, method);
        const auto nr = NoiseReducer::create(NrMethod(method));
        QVERIFY(nr);
        nr->setStrength(.7f);
        // Noise alone, in the odd block sizes the stream produces.
        std::mt19937 rng(1);
        std::normal_distribution<float> gauss(0, .03f);
        double in = 0, out = 0;
        for (int n = 0, size = 512; n < 48000 * 6; n += size, size = size == 512 ? 1024 : size == 1024 ? 333 : 512) {
            std::vector<float> x(static_cast<size_t>(size));
            for (float &v : x) { v = gauss(rng); if (n > 48000 * 3) in += v * v; }
            nr->process(x.data(), size);
            for (float v : x) { QVERIFY(std::isfinite(v)); if (n > 48000 * 3) out += v * v; }
        }
        const double reduction = 10 * std::log10(in / out);
        qInfo("%s: %.1f dB less noise", NoiseReducer::label(NrMethod(method)), reduction);
        QVERIFY(reduction > 10);
    }
    void blankerRemovesPulses_data()
    {
        QTest::addColumn<int>("rate");
        for (int r : {96000, 192000, 384000}) QTest::addRow("%d", r) << r;
    }
    void blankerRemovesPulses()
    {
        // A signal under line noise: 40 us bursts, 40 dB up, 120 times a second.
        QFETCH(int, rate);
        auto run = [&](bool pulses, bool blank) {
            std::mt19937 rng(5);
            std::normal_distribution<float> gauss(0, 1);
            NoiseBlanker nb;
            nb.setLevel(.5f);
            Demodulator d;
            d.setTuning({14090000, 2, 150, 2850, 600});
            std::vector<float> audio;
            for (int n = 0; n < rate * 2; n += 4096) {
                IqFrame f;
                f.rate = rate;
                f.centerHz = 14080000;
                for (int i = 0; i < 4096; ++i) {
                    const double t = double(n + i) / rate;
                    C z = C(tone(.01, 11000, t)) + .002f * C(gauss(rng), gauss(rng));
                    if (pulses && std::fmod(t, 1 / 120.) < 40e-6) z += 1.f * C(gauss(rng), gauss(rng));
                    f.samples.push_back(z);
                }
                if (blank) nb.process(f.samples.data(), f.samples.size(), rate);
                d.process(f, audio);
            }
            return audio;
        };
        auto noise = [](const std::vector<float> &x) {     // everything but the 1 kHz tone
            std::complex<double> s;
            const size_t a = x.size() / 2;
            double p = 0;
            for (size_t i = a; i < a + 24000; ++i) {
                s += double(x[i]) * std::polar(1., -kTwoPi * 1000 * double(i) / 48000);
                p += x[i] * x[i];
            }
            return 10 * std::log10(p / 24000 - 2 * std::norm(s / 24000.));
        };
        const double clean = noise(run(false, false)), dirty = noise(run(true, false)), fixed = noise(run(true, true));
        const double untouched = noise(run(false, true));
        qInfo("%d: noise clean %.1f, pulses %.1f, blanked %.1f, blanker without pulses %.1f dB",
              rate, clean, dirty, fixed, untouched);
        QVERIFY(dirty > clean + 10);
        QVERIFY(fixed < dirty - 10);
        QVERIFY(std::abs(untouched - clean) < .1);
        QVERIFY(std::abs(level(run(true, true), 1000) - level(run(false, false), 1000)) < .5);
    }
    void blankerLeavesSignalsAlone()
    {
        // Several strong carriers beating, then one coming up suddenly by 40 dB.
        NoiseBlanker nb;
        nb.setLevel(.5f);
        std::vector<C> x(192000);
        for (size_t i = 0; i < x.size(); ++i) {
            const double t = double(i) / 192000;
            x[i] = C(tone(.05, 9000, t) + tone(.05, -31000, t) + tone(.05, 52100, t) + tone(.05, 71300, t));
        }
        nb.process(x.data(), x.size(), 192000);
        QCOMPARE(nb.activity(), 0.f);
        for (size_t i = 0; i < x.size(); ++i) x[i] = C(tone(i > 96000 ? .5 : .005, 9000, double(i) / 192000));
        nb.reset();
        nb.process(x.data(), x.size(), 192000);
        double p = 0;
        for (size_t i = 98000; i < x.size(); ++i) p += std::norm(x[i]);
        QVERIFY(std::abs(std::sqrt(p / double(x.size() - 98000)) - .5) < .001);     // back within 10 ms
    }
    void widebandBlanker_data()
    {
        QTest::addColumn<int>("rate");
        QTest::addColumn<double>("pulse");
        for (int r : {48000, 96000, 192000, 384000}) {
            QTest::addRow("%d strong", r) << r << .3;
            QTest::addRow("%d weak", r) << r << .03;
        }
    }
    void widebandBlanker()
    {
        // The hard case for the plain blanker: strong signals all over the span
        // hide the pulses. One is keyed. We listen to an empty channel.
        QFETCH(int, rate);
        QFETCH(double, pulse);
        std::mt19937 rng(5);
        std::normal_distribution<float> gauss(0, 1);
        std::vector<C> clean, dirty;
        for (int n = 0; n < rate * 2; ++n) {
            const double t = double(n) / rate;
            // Keyed at 20 WPM with 5 ms edges, as transmitters shape them.
            const double u = std::fmod(t, .12);
            const double key = .5 - .5 * std::cos(std::numbers::pi * std::clamp(std::min(u, .065 - u) / .005, 0., 1.));
            C z = C(tone(.2, -9000, t) + tone(.1, 17000, t) + tone(.1 * key, -14500, t)
                    + tone(.05 * (1 + .8 * std::sin(kTwoPi * 400 * t)), 13000, t));
            z += 2e-4f * std::sqrt(float(rate) / 48000) * C(gauss(rng), gauss(rng));
            clean.push_back(z);
            if (std::fmod(t, 1 / 120.) < 40e-6) z += float(pulse) * C(gauss(rng), gauss(rng));
            dirty.push_back(z);
        }
        quint64 pulses = 0;
        auto noise = [&](const std::vector<C> &x, int method) {
            WidebandBlanker w;
            w.setLevel(.5f);
            NoiseBlanker nb;
            nb.setLevel(.5f);
            Demodulator d;
            d.setTuning({14084000, 2, 150, 2850, 600});
            std::vector<float> audio;
            size_t total = 0;
            auto listen = [&](const IqFramePtr &f) { total += f->samples.size(); d.process(*f, audio); };
            for (size_t at = 0; at + 1024 <= x.size(); at += 1024) {
                auto f = std::make_shared<IqFrame>();
                f->rate = rate;
                f->centerHz = 14080000;
                f->samples.assign(x.begin() + std::ptrdiff_t(at), x.begin() + std::ptrdiff_t(at + 1024));
                if (method == 1) nb.process(f->samples.data(), 1024, rate);
                if (method == 2) w.process(*f, listen); else listen(f);
            }
            if (method == 2) w.flush(listen);
            if (total != x.size() / 1024 * 1024) return 999.;       // lost or added samples
            pulses = w.pulses();
            double p = 0;
            for (size_t i = audio.size() / 2; i < audio.size() - 4800; ++i) p += audio[i] * audio[i];
            return 10 * std::log10(p / double(audio.size() / 2 - 4800));
        };
        const double c = noise(clean, 0), d = noise(dirty, 0), nb = noise(dirty, 1), wc = noise(clean, 2);
        const quint64 falsePulses = pulses;
        const double w = noise(dirty, 2);
        qInfo("clean %.1f | pulses %.1f | NB %.1f | WNB %.1f, found %d of 240 | WNB on clean %.1f, %d false",
              c, d, nb, w, int(pulses), wc, int(falsePulses));
        QVERIFY(d > c + 3);
        QVERIFY(w < c + 1.5);
        QVERIFY(std::abs(wc - c) < .5);
        QVERIFY(falsePulses < 5);
    }
    void loudnessMatchRestoresSpeechNotNoise()
    {
        // A pretend reducer: halves "words" (0.4 s), cuts "pauses" (0.4 s) by 23 dB.
        LoudnessMatch m;
        const int late = 1920;
        m.reset(late);
        m.setStrength(.5f);
        std::mt19937 rng(3);
        std::normal_distribution<float> g(0, 1);
        const auto word = [](int i) { return i / 19200 % 2 == 0; };
        std::vector<float> in(48000 * 10);
        for (size_t i = 0; i < in.size(); ++i) in[i] = g(rng) * (word(int(i)) ? .1f : .01f);
        double before = 0, after = 0;
        for (int i = late; i < int(in.size()); ++i) {
            const int k = i - late;
            const float y = m.process(in[size_t(i)], in[size_t(k)] * (word(k) ? .5f : .07f));
            if (i < 48000 * 6 || !word(k)) continue;
            before += in[size_t(k)] * in[size_t(k)];
            after += y * y;
        }
        QVERIFY(std::abs(10 * std::log10(after / before)) < 1);
        // Noise alone, at any strength, stays as quiet as the reducer made it.
        for (float s : {0.f, .5f, 1.f}) {
            m.reset(late);
            m.setStrength(s);
            const float cut = std::pow(10.f, -(6 + 34 * s) / 20);
            for (int i = late; i < 48000 * 4; ++i) m.process(in[size_t(i)], in[size_t(i - late)] * cut);
            QVERIFY(m.gain() < 1.05f);
        }
    }
    void neuralMethodsKeepWhatIsClearlyThere_data()
    {
        QTest::addColumn<float>("amplitude");
        QTest::newRow("strong") << .1f;
        QTest::newRow("3 dB under the noise") << .005f;
    }
    void neuralMethodsKeepWhatIsClearlyThere()
    {
        QFETCH(float, amplitude);
        // The networks erase a keyed tone, as they do some real voices.
        for (NrMethod m : {NrMethod::RnNoise, NrMethod::DeepFilter, NrMethod::NnrStandard, NrMethod::NnrPremium}) {
            if (!NoiseReducer::available(m)) continue;
            auto nr = NoiseReducer::create(m);
            QVERIFY(nr);
            nr->setStrength(.5f);
            std::mt19937 rng(5);
            std::normal_distribution<float> g(0, .005f);
            const auto on = [](int i) { return i % 24000 < 7200; };
            std::vector<float> x(48000 * 6);
            for (int i = 0; i < int(x.size()); ++i)
                x[size_t(i)] = g(rng) + (on(i) ? amplitude * float(std::sin(kTwoPi * 700 * i / 48000)) : 0);
            const auto in = x;
            nr->process(x.data(), int(x.size()));
            const int late = nr->latency();
            C tone;
            int count = 0;
            double nin = 0, nout = 0;
            for (int i = 48000 * 3; i + late < int(x.size()); ++i) {
                const int p = i % 24000;
                const double a = in[size_t(i)], b = x[size_t(i + late)];
                if (p > 3000 && p < 6000) { tone += float(b) * std::polar(1.f, float(-kTwoPi * 700 * (i % 48000) / 48000)); ++count; }
                if (p > 16000 && p < 22000) { nin += a * a; nout += b * b; }
            }
            QVERIFY2(20 * std::log10(2 * std::abs(tone) / float(count) / amplitude) > -3, NoiseReducer::label(m));
            QVERIFY2(10 * std::log10(nout / nin) < -10, NoiseReducer::label(m));
        }
    }
    void mnrStrengthAndMute()
    {
        auto nr = NoiseReducer::create(NrMethod::Mnr);
        QVERIFY(nr);
        QCOMPARE(nr->latency(), 1024);
        std::mt19937 rng(29);
        std::normal_distribution<float> noise(0, .02f);
        std::vector<float> input(96 * 512);
        for (float &v : input) v = noise(rng);
        auto dry = input;
        nr->setStrength(0);
        for (int i = 0; i < int(dry.size()); i += 311)
            nr->process(dry.data() + i, std::min(311, int(dry.size()) - i));
        for (int i = 0; i < int(dry.size()); ++i) {
            const float expected = i < nr->latency() ? 0.f : input[i - nr->latency()];
            QVERIFY(std::abs(dry[i] - expected) < 1e-6f);
        }

        // Zero strength should keep learning. A long mute should not teach
        // the estimator that the background noise has disappeared.
        nr->setStrength(1);
        std::vector<float> mute(128 * 512);
        nr->process(mute.data(), int(mute.size()));
        auto wet = input;
        // A short signal arriving just after the mute should stand out.
        for (int i = 0; i < 4800; ++i)
            wet[i] += .08f * float(std::sin(kTwoPi * 750 * i / 48000));
        nr->process(wet.data(), int(wet.size()));
        double projection = 0, before = 0, after = 0;
        for (int i = 0; i < 9600; ++i) {
            const float y = wet[i + nr->latency()];
            QVERIFY(std::isfinite(y));
            if (i >= 2400 && i < 4800) projection += y * std::sin(kTwoPi * 750 * i / 48000);
            if (i >= 6000) {
                before += input[i] * input[i];
                after += y * y;
            }
        }
        QVERIFY(2 * projection / 2400 > .05);
        QVERIFY(after < .025 * before);
    }

    void nnrCw()
    {
        for (NrMethod m : {NrMethod::NnrStandard, NrMethod::NnrPremium}) {
            auto nr = NoiseReducer::create(m, true);
            QVERIFY(nr);
            nr->setStrength(.8f);
            std::mt19937 rng(123);
            std::normal_distribution<float> noise(0, .02f);
            // Alternate marks and spaces, leaving the edges out of the power measurements.
            constexpr int half = 9600;
            std::vector<float> x(16 * half);
            for (int i = 0; i < int(x.size()); ++i)
                x[i] = noise(rng) + (i / half % 2 ? 0.f : float(.08 * std::sin(2 * std::numbers::pi * 700 * i / 48000)));
            for (int i = 0; i < int(x.size()); i += 337)
                nr->process(x.data() + i, std::min(337, int(x.size()) - i));
            double marks = 0, spaces = 0, reference = 0, cross = 0;
            for (int i = 4 * half; i < 16 * half - nr->latency(); ++i) {
                if (i % half < 2400 || i % half >= half - 2400) continue;
                const double v = x[i + nr->latency()];
                QVERIFY(std::isfinite(v));
                if (i / half % 2) spaces += v * v;
                else {
                    const double s = .08 * std::sin(2 * std::numbers::pi * 700 * i / 48000);
                    marks += v * v;
                    reference += s * s;
                    cross += s * v;
                }
            }
            const double correlation = cross / std::sqrt(reference * marks);
            qInfo("%s CW: mark power %.2f, space power %.4f, correlation %.3f",
                  NoiseReducer::label(m), marks / reference, spaces / reference, correlation);
            QVERIFY(marks > .25 * reference);
            QVERIFY(spaces < .01 * reference);
            QVERIFY(correlation > .9);
        }
    }
    void discontinuityClearsAudio()
    {
        for (auto method : {NrMethod::Off, NrMethod::Mnr, NrMethod::Spectral}) {
            AudioChain chain;
            chain.setTuning({14080000, 2, 150, 2850, 600});
            chain.setNoiseReduction(method, .5f);
            chain.setNoiseBlanker(true, .5f);
            for (bool gap : {true, false}) {
                IqFrame f;
                f.rate = 48000;
                f.centerHz = 14080000;
                for (int i = 0; i < 48000; ++i)
                    f.samples.push_back(C(tone(.05, 750, double(i) / 48000)));
                std::vector<float> out, plain;
                chain.process(f, out, &plain);
                const auto audible = [](float x) { return !(std::abs(x) < 1e-6f); };
                QVERIFY(std::any_of(plain.begin(), plain.end(), audible));
                out.clear();
                plain.clear();
                f.samples.assign(9600, C{});
                f.discontinuity = gap;
                if (!gap) chain.resetOnNextFrame();
                chain.process(f, out, &plain);
                QCOMPARE(chain.activeMethod(), method);
                QVERIFY(!out.empty() && !plain.empty());
                QVERIFY(std::none_of(out.begin(), out.end(), audible));
                QVERIFY(std::none_of(plain.begin(), plain.end(), audible));
            }
        }
        DriftBuffer<float> buffer;
        std::vector<float> sink(512);
        buffer.push(std::vector<float>(1024, 1), 512, 0);
        buffer.read(sink.data(), 512);
        buffer.clear();
        buffer.push(std::vector<float>(1024), 512, 0);
        QCOMPARE(buffer.read(sink.data(), 512), 512);
        for (float x : sink) QCOMPARE(x, 0.f);
    }

    void failedReduction()
    {
        const auto old = qgetenv("K4IQ_NO_DEEPFILTER");
        qputenv("K4IQ_NO_DEEPFILTER", "1");
        const auto restore = qScopeGuard([&] {
            if (old.isNull()) qunsetenv("K4IQ_NO_DEEPFILTER");
            else qputenv("K4IQ_NO_DEEPFILTER", old);
        });
        AudioEngine engine;
        engine.setTapped(true);
        AudioSettings a;
        a.rx[0] = {true, {14080000, 2, 150, 2850, 600}, NrMethod::DeepFilter, .5f};
        engine.configure(a);
        QVERIFY(engine.reductionStatus().contains("loading"));
        auto f = std::make_shared<IqFrame>();
        f->channel = 0;
        f->centerHz = 14080000;
        f->rate = 48000;
        f->samples.resize(1024);
        QTRY_VERIFY((engine.process(f), engine.reductionStatus().contains("failed, NR off")));
        engine.configure(a);
        QVERIFY(engine.reductionStatus().contains("failed"));
        a.rx[0].nr = NrMethod::Mnr;
        a.rx[1] = {true, {14080000, 3, 150, 2850, 600}, NrMethod::DeepFilter, .5f};
        engine.configure(a);
        QVERIFY(engine.reductionStatus().section('\n', 0, 0).contains("(active)"));
        QVERIFY(engine.reductionStatus().section('\n', 1, 1).contains("(bypassed)"));
    }

    void nnrSwitch()
    {
        AudioChain chain;
        chain.setTuning({14080000, 3, 150, 2850, 600});
        IqFrame f;
        f.rate = 48000;
        f.centerHz = 14080000;
        f.samples.assign(1024, C(.01f, 0));
        std::vector<float> out;
        // Leave a speech load pending while selecting the CW model of the same quality.
        chain.setNoiseReduction(NrMethod::NnrStandard, .5f);
        chain.setNoiseReduction(NrMethod::NnrStandard, .7f, true);
        QTRY_VERIFY((chain.process(f, out), chain.activeMethod() == NrMethod::NnrStandard));
        chain.setNoiseReduction(NrMethod::NnrStandard, .7f);
        QCOMPARE(chain.activeMethod(), NrMethod::Off); // the CW model was retired immediately
        chain.setNoiseReduction(NrMethod::NnrPremium, .5f);
        QTRY_VERIFY((chain.process(f, out), chain.activeMethod() == NrMethod::NnrPremium));
        chain.setNoiseReduction(NrMethod::NnrPremium, .7f, true);
        QCOMPARE(chain.activeMethod(), NrMethod::Off);
        chain.setNoiseReduction(NrMethod::Off, .5f);
        chain.process(f, out);
        QCOMPARE(chain.activeMethod(), NrMethod::Off);
    }
    void dfnrControls()
    {
        if (!NoiseReducer::available(NrMethod::DeepFilter)) QSKIP("DeepFilterNet unavailable");
        AudioChain chain;
        chain.setNoiseReduction(NrMethod::DeepFilter, 0, false, .3f);
        QCOMPARE(chain.activeMethod(), NrMethod::Off);

        // Compare identical streams through the speech safeguard with and without
        // post-filtering. Include a changing harmonic signal over steady noise.
        auto a = NoiseReducer::create(NrMethod::DeepFilter);
        auto b = NoiseReducer::create(NrMethod::DeepFilter);
        QVERIFY(a && b);
        a->setStrength(.4f);
        b->setStrength(.4f);
        a->setPostFilterBeta(0);
        b->setPostFilterBeta(.3f);
        std::mt19937 rng(123);
        std::normal_distribution<float> noise(0, .02f);
        std::vector<float> x(48000);
        for (int i = 0; i < int(x.size()); ++i) {
            const double t = double(i) / 48000;
            const double phase = kTwoPi * (140 * t + 30 * t * t);
            x[i] = noise(rng) + float(.04 * std::sin(20 * t) * (std::sin(phase) + std::sin(3 * phase)));
        }
        auto y = x;
        a->process(x.data(), int(x.size()));
        b->process(y.data(), int(y.size()));
        double diff = 0;
        for (size_t i = 0; i < x.size(); ++i) {
            QVERIFY(std::isfinite(x[i]) && std::isfinite(y[i]));
            diff += (x[i] - y[i]) * (x[i] - y[i]);
        }
        QVERIFY(diff > 1e-8);
    }

    void slowMethodLoadsInTheBackground()
    {
        if (!NoiseReducer::available(NrMethod::DeepFilter)) QSKIP("DeepFilterNet is not in this build");
        AudioChain chain;
        chain.setTuning({14080000, 2, 150, 2850, 600});
        IqFrame f;
        f.rate = 192000;
        f.centerHz = 14080000;
        f.samples.assign(4096, C(.01f, 0));
        std::vector<float> out;
        chain.setNoiseReduction(NrMethod::Spectral, .5f);
        QElapsedTimer timer;
        timer.start();
        chain.setNoiseReduction(NrMethod::DeepFilter, .5f);
        chain.process(f, out);
        QVERIFY(timer.elapsed() < 50);                          // the audio did not wait
        QCOMPARE(chain.activeMethod(), NrMethod::Spectral);
        QTRY_VERIFY((chain.process(f, out), chain.activeMethod() == NrMethod::DeepFilter));
        chain.setNoiseReduction(NrMethod::DeepFilter, .2f, false, .15f);
        QCOMPARE(chain.activeMethod(), NrMethod::DeepFilter);
        chain.setNoiseReduction(NrMethod::DeepFilter, 0);
        QCOMPARE(chain.activeMethod(), NrMethod::Off);
        // Changing one's mind while it loads must not bring it back.
        chain.setNoiseReduction(NrMethod::Off, .5f);
        chain.setNoiseReduction(NrMethod::DeepFilter, .5f);
        chain.setNoiseReduction(NrMethod::RnNoise, .5f);
        for (int i = 0; i < 60; ++i) { QTest::qWait(10); chain.process(f, out); }
        QCOMPARE(chain.activeMethod(), NrMethod::RnNoise);
    }
    void agcLevelsWeakAndStrongAlike()
    {
        double rms[2];
        for (int k = 0; k < 2; ++k) {
            AudioChain chain;
            chain.setTuning({14090000, 2, 150, 2850, 600});
            std::vector<float> out;
            for (int n = 0; n < 192000 * 2; n += 4096) {
                IqFrame f;
                f.rate = 192000;
                f.centerHz = 14080000;
                for (int i = 0; i < 4096; ++i)
                    f.samples.push_back(C(tone(k ? .3 : .0003, 11000, double(n + i) / 192000)));
                chain.process(f, out);
            }
            rms[k] = level(out, 1000, 48000);
        }
        QVERIFY(rms[0] > -14 && rms[0] < -8);
        QVERIFY(std::abs(rms[0] - rms[1]) < .5);
    }
    void equalizerFollowsItsCurve()
    {
        EqSettings s;
        s.on = true;
        s.bands = {EqBand{EqBand::LowCut, 150, 0, .7}, EqBand{EqBand::LowShelf, 300, -6, .7}, EqBand{EqBand::Peak, 1000, 12, 2},
                   EqBand{EqBand::HighShelf, 2500, 6, .7}, EqBand{EqBand::HighCut, 5000, 0, .7}};
        QVERIFY(std::abs(EqSettings().responseDb(700)) < 1e-6);
        EqSettings one;
        one.bands[2] = {EqBand::Peak, 1200, 9, 2};
        QVERIFY(std::abs(one.responseDb(1200) - 9) < .01 && one.responseDb(300) < 1);
        one.bands[2] = {EqBand::LowShelf, 400, -8, .7};
        QVERIFY(std::abs(one.responseDb(50) + 8) < .3 && std::abs(one.responseDb(4000)) < .2);
        one.bands[2] = {EqBand::HighCut, 2000, 0, .707};
        QVERIFY(std::abs(one.responseDb(2000) + 3) < .1 && one.responseDb(8000) < -23);
        for (const double hz : {100., 300., 1000., 2500., 6000.}) {
            Equalizer e;
            e.set(s);
            std::vector<float> x;
            for (int i = 0; i < 48000; ++i) x.push_back(e.process(float(.01 * std::sin(kTwoPi * hz * i / 48000))));
            QVERIFY2(std::abs(level(x, hz) + 40 - s.responseDb(hz)) < .2, qPrintable(QString::number(hz)));
        }
        // Lifted into the limiter it stays clean, and off it is untouched.
        Equalizer e;
        e.set(s);
        std::vector<float> loud, off;
        for (int i = 0; i < 48000; ++i) loud.push_back(e.process(float(.4 * std::sin(kTwoPi * 1000 * i / 48000))));
        QVERIFY(std::abs(level(loud, 1000) - 20 * std::log10(.6)) < .5);
        QVERIFY2(level(loud, 3000) < -50, qPrintable(QString::number(level(loud, 3000))));
        s.on = false;
        e.set(s);
        for (int i = 0; i < 2000; ++i) e.process(.1f);
        QCOMPARE(e.process(.123f), .123f);
    }
    void analyzerReadsLevels()
    {
        AudioSpectrum a;
        std::array<float, AudioLevels::kBands> db{};
        for (const double hz : {150., 700., 2400.}) {
            for (int i = 0; i < 9000; ++i) if (a.push(float(.1 * std::sin(kTwoPi * hz * i / 48000)))) a.bands(db);
            double sum = 0;                                 // it may fall between two bands
            int best = 0;
            for (int b = 0; b < AudioLevels::kBands; ++b) {
                sum += std::pow(10., double(db[size_t(b)]) / 10);
                if (db[size_t(b)] > db[size_t(best)]) best = b;
            }
            QVERIFY(std::abs(10 * std::log10(sum) + 20) < .5);
            QVERIFY(AudioLevels::edgeHz(best) < hz * 1.02 && AudioLevels::edgeHz(best + 1) > hz * .98);
        }
    }
    void spectrumShowsWhereThingsAreHeard()
    {
        // A tone at some offset from the VFO is seen where the tuning says that it is heard.
        struct Case { int mode, low, high; double offset, at; };
        for (const Case c : {Case{2, 150, 2850, 1200, 1200}, Case{1, -2850, -150, -900, 900}, Case{9, -2850, -150, -2100, 2100},
                             Case{3, -250, 250, 120, 720}, Case{7, -250, 250, 120, 480}}) {
            const Tuning t{14080000, c.mode, c.low, c.high, 600};
            const auto heard = t.heard(c.offset, c.offset);
            QVERIFY(heard && std::abs(heard->first - c.at) < .01);
            AudioChain chain;
            chain.setTuning(t);
            chain.setWatched(true);
            std::vector<float> out, fine;
            for (int n = 0; n < 96000; n += 4096) {
                IqFrame f;
                f.rate = 96000;
                f.centerHz = 14080000;
                for (int i = 0; i < 4096; ++i) f.samples.push_back(C(tone(.01, c.offset, double(n + i) / 96000)));
                chain.process(f, out);
                if (const auto l = chain.takeLevels()) fine = l->fine;
            }
            QCOMPARE(int(fine.size()), AudioLevels::kFine);
            const auto best = std::max_element(fine.begin(), fine.end());
            QVERIFY(std::abs(double(best - fine.begin()) * AudioLevels::kFineHz - c.at) <= AudioLevels::kFineHz);
            QVERIFY(*best > -16 && *best < -6);         // what the AGC aims at
        }
        using Band = std::pair<double, double>;
        QCOMPARE((Tuning{0, 1, -2850, -150, 600}.heard(-2850, -150)), Band(150, 2850));
        QCOMPARE((Tuning{0, 3, -250, 250, 600}.heard(-250, 250)), Band(350, 850));
        QCOMPARE((Tuning{0, 7, -250, 250, 600}.heard(-250, 250)), Band(350, 850));
        QCOMPARE((Tuning{0, 5, -3000, 3000, 600}.heard(-3000, 3000)), Band(0, 3000));    // both sidebands
        QVERIFY(!(Tuning{0, 4, -6000, 6000, 600}.heard(-6000, 6000)));
    }
    void squelch_data()
    {
        QTest::addColumn<int>("mode");
        QTest::addColumn<int>("low");
        QTest::addColumn<int>("high");
        QTest::addColumn<double>("offset");         // of the signal from the VFO
        QTest::newRow("USB") << 2 << 150 << 2850 << 1000.;
        QTest::newRow("CW") << 3 << -250 << 250 << 0.;
        QTest::newRow("FM") << 4 << -6000 << 6000 << 0.;
    }
    void squelch()
    {
        QFETCH(int, mode);
        QFETCH(int, low);
        QFETCH(int, high);
        QFETCH(double, offset);
        // Noise; from 3 to 4 s a signal 10 dB over that of the filter; a strong neighbor all the time.
        constexpr double kNoise = .001;
        const double amp = kNoise * std::sqrt(2. * (high - low) / 192000 * 10);
        const auto run = [&](bool on, float threshold, std::vector<float> *plain, std::vector<AudioLevels> *levels = nullptr) {
            AudioChain c;
            c.setTuning({14090000, mode, low, high, 600});
            c.setSquelch(on, threshold);
            c.setWatched(levels);
            std::mt19937 rng(5);
            std::normal_distribution<float> noise(0, float(kNoise));
            std::vector<float> out;
            for (int n = 0; n < 192000 * 6; n += 4096) {
                IqFrame f;
                f.rate = 192000;
                f.centerHz = 14080000;
                for (int i = 0; i < 4096; ++i) {
                    const double t = double(n + i) / 192000;
                    f.samples.push_back(C(noise(rng), noise(rng)) + C(tone(.05, 10000 + high + 3000, t)) + C(tone(t >= 3 && t < 4 ? amp : 0, 10000 + offset, t) * tone(1, 1, mode == 4 ? 2.5 * std::sin(kTwoPi * 800 * t) / kTwoPi : 0)));
                }
                c.process(f, out, plain);
                if (const auto l = c.takeLevels(); l && levels) levels->push_back(*l);
            }
            return out;
        };
        const auto power = [](const std::vector<float> &x, double from, double to) {
            double sum = 0;
            for (size_t i = size_t(from * 48000); i < size_t(to * 48000); ++i) sum += double(x[i] * x[i]);
            return 10 * std::log10(sum / ((to - from) * 48000) + 1e-12);
        };
        std::vector<float> plain;
        std::vector<AudioLevels> levels;
        const auto x = run(true, 6, &plain, &levels);
        QCOMPARE(x.size(), plain.size());
        QVERIFY2(power(x, .5, 2.9) < -100, qPrintable(QString::number(power(x, .5, 2.9))));
        QVERIFY(power(plain, .5, 2.9) > -40);               // the noise is there for the recording
        QVERIFY(power(x, 3.2, 3.9) > -30);
        QVERIFY(power(x, 5.2, 5.9) < -100);                 // closed again
        // Nothing of its start is lost: from where it begins, all that plain has.
        for (double t = 3.05; t < 3.2; t += .01) QVERIFY(std::abs(power(x, t, t + .01) - power(plain, t, t + .01)) < .1);
        if (mode == 4) QVERIFY(power(x, 4.2, 5) < -100);    // no long burst of noise at the end
        const auto at = [&](double t) { return levels[size_t(t / 6 * double(levels.size()))]; };
        QVERIFY2(std::abs(at(2.5).signalDb) < 2.5, qPrintable(QString::number(at(2.5).signalDb)));
        QVERIFY2(std::abs(at(3.5).signalDb - 10.4) < 2, qPrintable(QString::number(at(3.5).signalDb)));
        QVERIFY(at(3.5).open && !at(2.5).open);
        QVERIFY(power(run(true, 15, nullptr), .5, 5.9) < -100);       // not enough for that
        QVERIFY(power(run(false, 15, nullptr), .5, 2.9) > -40);
    }
    void plainAudioKeepsStep()
    {
        for (const NrMethod m : allNrMethods) {
            if (!NoiseReducer::available(m)) continue;
            AudioChain with, without;
            for (AudioChain *c : {&with, &without}) c->setTuning({14080000, 2, 150, 2850, 600});
            with.setNoiseReduction(m, 1);
            std::vector<float> out, plain, reference;
            std::mt19937 rng(7);
            std::normal_distribution<float> noise(0, .002f);
            IqFrame f;
            f.rate = 48000;
            f.centerHz = 14080000;
            const auto next = [&](int n) {
                f.samples.clear();
                for (int i = 0; i < 1024; ++i) {        // a voice-like tone that comes and goes, in noise
                    const double t = double(n * 1024 + i) / 48000;
                    f.samples.push_back(C(noise(rng), noise(rng)) + C(tone(std::fmod(t, 1.) < .6 ? .02 : 0, 700, t)));
                }
            };
            for (int n = 0; with.activeMethod() != m && n < 500; ++n) { next(0); with.process(f, out, &plain); QTest::qWait(10); }
            QCOMPARE(with.activeMethod(), m);
            out.clear(); plain.clear();
            const int blocks = 47 * 4;
            for (int n = 0; n < blocks; ++n) {
                next(n);
                with.process(f, out, &plain);
                without.process(f, reference);
                QCOMPARE(plain.size(), out.size());
            }
            // plain is what no reduction would have given, later by the reducer's latency.
            const auto match = [&](const std::vector<float> &a, const std::vector<float> &b, int lag) {
                double ab = 0, aa = 0, bb = 0;
                for (size_t i = 72000; i < a.size(); ++i) {
                    const double x = a[i], y = b[i - size_t(lag)];
                    ab += x * y; aa += x * x; bb += y * y;
                }
                return ab / std::sqrt(aa * bb);
            };
            const auto nr = NoiseReducer::create(m);
            const int latency = nr ? nr->latency() : 0;
            QVERIFY2(match(plain, reference, latency) > .98, qPrintable(NoiseReducer::label(m)));
            if (m == NrMethod::Off) QVERIFY(plain == out);
            // And in step with what is heard: no other shift fits better.
            double best = -1; int at = 0;
            for (int lag = 0; lag < 60; ++lag) if (const double k = match(out, plain, lag); k > best) { best = k; at = lag; }
            QVERIFY2(at <= 2 || at >= 58, qPrintable(QString("%1: %2 (%3)").arg(NoiseReducer::label(m)).arg(at).arg(best)));
        }
    }
    void tapHasBothReceiversApart()
    {
        AudioEngine e;
        std::vector<Stereo> heard, plain;
        connect(&e, &AudioEngine::audioReady, this, [&](const AudioBlockPtr &b) {
            QCOMPARE(b->heard.size(), b->plain.size());
            heard.insert(heard.end(), b->heard.begin(), b->heard.end());
            plain.insert(plain.end(), b->plain.begin(), b->plain.end());
        });
        AudioSettings a;
        a.volume = 0;                                       // must not change what is recorded
        a.rx[0] = {true, {14080000, 2, 150, 2850, 600}, NrMethod::Off, .5f};
        a.rx[1] = {true, {14080000, 2, 150, 2850, 600}, NrMethod::Spectral, .25f};
        e.configure(a);
        const auto feed = [&](int blocks) {
            for (int n = 0; n < blocks; ++n)
                for (int ch = 0; ch < 2; ++ch) {
                    auto f = std::make_shared<IqFrame>();
                    f->channel = ch;
                    f->rate = 48000;
                    f->centerHz = 14080000;
                    f->timestampNs = 5000000000ull + quint64(n) * 1024 * 1000000000 / 48000;
                    for (int i = 0; i < 1024; ++i) f->samples.push_back(C(tone(.02, ch ? 1500 : 700, double(n * 1024 + i) / 48000)));
                    e.process(f);
                }
        };
        feed(20);
        QVERIFY(heard.empty());                             // not asked for
        e.setTapped(true);
        feed(150);
        e.stop();
        QVERIFY(heard.size() > 48000 * 2);
        const std::vector<Stereo> both[] = {heard, plain};
        for (const auto &x : both) {
            std::vector<float> left, right;
            for (const Stereo &v : x) { left.push_back(v.left); right.push_back(v.right); }
            QVERIFY(level(left, 700) > -20 && level(left, 1500) < level(left, 700) - 40);
            // Spectral takes a steady tone for noise, which shows which of the two has gone through it.
            QVERIFY(&x == &both[0] ? level(right, 1500) < -18 : level(right, 1500) > -14);
            QVERIFY(level(right, 700) < level(right, 1500) - 40);
        }
    }
    void eachReceiverGetsItsOwnEar()
    {
        // Every sample says when it was taken, so that the two ears can be compared.
        constexpr int block = 480;                          // 10 ms
        const auto samples = [](int k) {
            std::vector<float> x(block);
            for (int i = 0; i < block; ++i) x[size_t(i)] = float(k * block + i);
            return x;
        };
        const auto at = [](int k) { return quint64(5000000000 + k * 10000000ll); };
        EarMixer m;
        std::vector<Stereo> out;
        m.add(1, samples(7), at(7), true, out);             // SUB starts first
        QVERIFY(out.empty());
        for (int k = 8; k < 20; ++k) {
            m.add(0, samples(k), at(k), k == 8, out);
            m.add(1, samples(k), at(k), false, out);
        }
        QCOMPARE(int(out.size()), 12 * block);
        for (const Stereo &s : out) QCOMPARE(s.left, s.right);
        QCOMPARE(out.front().left, 8.f * block);

        // A lost block of MAIN costs both ears that block, and they stay together.
        out.clear();
        m.add(1, samples(20), at(20), false, out);
        for (int k = 21; k < 30; ++k) {
            m.add(0, samples(k), at(k), k == 21, out);
            m.add(1, samples(k), at(k), false, out);
        }
        QCOMPARE(int(out.size()), 9 * block);
        for (const Stereo &s : out) QCOMPARE(s.left, s.right);

        // SUB goes away: MAIN is soon in both ears, with nothing lost. Then it comes back.
        out.clear();
        for (int k = 30; k < 70; ++k) m.add(0, samples(k), at(k), false, out);
        QVERIFY(m.missing(1) && !m.missing(0));
        QCOMPARE(int(out.size()), 40 * block);
        for (const Stereo &s : out) QCOMPARE(s.left, s.right);
        out.clear();
        for (int k = 70; k < 80; ++k) {
            m.add(1, std::vector<float>(block, -1.f), at(k), k == 70, out);
            m.add(0, samples(k), at(k), false, out);
        }
        QVERIFY(!m.missing(1));
        QCOMPARE(int(out.size()), 10 * block);
        QCOMPARE(out.back().right, -1.f);
        QCOMPARE(out.back().left, float(80 * block - 1));

        // Clocks that have nothing to do with each other: paired as they arrive.
        m.reset();
        out.clear();
        for (int k = 0; k < 20; ++k) {
            m.add(0, samples(k), at(k), k == 0, out);
            m.add(1, samples(k), at(k + 100000), k == 0, out);
        }
        QVERIFY(!m.missing(0) && !m.missing(1));
        QCOMPARE(int(out.size()), 20 * block);
    }
    void driftBufferHoldsItsReserve_data()
    {
        QTest::addColumn<double>("ppm");
        QTest::newRow("fast radio") << 300.;
        QTest::newRow("slow radio") << -300.;
    }
    void driftBufferHoldsItsReserve()
    {
        QFETCH(double, ppm);
        DriftBuffer<float> b;
        const int block = 1024, target = 5000;
        std::vector<float> x(block), sink(block * 2);
        double due = 0;
        int starved = 0;
        b.push(std::vector<float>(size_t(target)), target, 0);
        for (int i = 0; i < 47 * 600; ++i) {        // ten minutes
            for (int k = 0; k < block; ++k) x[size_t(k)] = float(std::sin(kTwoPi * (i * block + k) * 1000. / 48000));
            b.push(x, target, 0);
            due += block / (1 + ppm * 1e-6);
            const int n = int(due);
            due -= n;
            if (b.read(sink.data(), n) < n) ++starved;
        }
        QCOMPARE(starved, 0);
        QVERIFY2(b.size() > target / 2 && b.size() < target * 2, qPrintable(QString::number(b.size())));
        QVERIFY(std::abs((b.ratio() - 1) * 1e6 - ppm) < 100);
    }
};
QTEST_GUILESS_MAIN(DspTest)
#include "dsp_test.moc"
