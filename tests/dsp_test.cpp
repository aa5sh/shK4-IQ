#include "audio/AudioEngine.h"
#include "dsp/WidebandBlanker.h"
#include <QElapsedTimer>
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
        for (NrMethod m : {NrMethod::RnNoise, NrMethod::DeepFilter}) {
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
