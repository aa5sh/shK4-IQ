#include "audio/AudioEngine.h"
#include <QTest>
#include <numbers>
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

template <class F> static std::vector<float> demodulate(int rate, const Tuning &t, F signal)
{
    Demodulator d;
    d.setTuning(t);
    std::vector<float> audio;
    const int block = 4096;
    for (int n = 0; n < rate; n += block) {
        IqFrame f;
        f.rate = rate;
        f.centerHz = 14080000;
        for (int i = 0; i < block; ++i) f.samples.push_back(C(signal(double(n + i) / rate)));
        d.process(f, audio);
    }
    return audio;
}
static std::complex<double> tone(double amp, double hz, double t) { return std::polar(amp, kTwoPi * hz * t); }

class DspTest : public QObject {
    Q_OBJECT
private slots:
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
    void driftBufferHoldsItsReserve_data()
    {
        QTest::addColumn<double>("ppm");
        QTest::newRow("fast radio") << 300.;
        QTest::newRow("slow radio") << -300.;
    }
    void driftBufferHoldsItsReserve()
    {
        QFETCH(double, ppm);
        DriftBuffer b;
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
