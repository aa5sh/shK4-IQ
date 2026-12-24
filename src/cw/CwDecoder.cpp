#include "cw/CwDecoder.h"
#include "ggmorse/ggmorse.h"
#include <algorithm>
#include <cstring>
#ifdef HAVE_ONNX
#include "DeepCwCommitter.hpp"
#endif

namespace {
class GgmorseDecoder final : public CwDecoder {
    static constexpr float kMaxCost = .5f;      // above this it is guessing
public:
    GgmorseDecoder() { start(); }
    int rate() const override { return int(GGMorse::kBaseSampleRate); }
    double hopSeconds() const override { return .5; }
    std::string decode(const std::vector<float> &audio) override
    {
        m_pending.insert(m_pending.end(), audio.begin(), audio.end());
        std::string text;
        size_t at = 0;
        for (bool fed = true; fed;) {
            fed = false;
            m_engine->decode([&](void *data, uint32_t bytes) -> uint32_t {
                const size_t n = bytes / sizeof(float);
                if (fed || !n || m_pending.size() - at < n) return 0;
                std::memcpy(data, m_pending.data() + at, bytes);
                at += n;
                fed = true;
                return bytes;
            });
            GGMorse::TxRx rx;
            if (fed && m_engine->takeRxData(rx) > 0 && m_engine->getStatistics().costFunction < kMaxCost)
                text.append(rx.begin(), rx.end());
        }
        m_pending.erase(m_pending.begin(), m_pending.begin() + std::ptrdiff_t(at));
        std::replace(text.begin(), text.end(), '\n', ' ');
        return text;
    }
    std::string finish() override { start(); return " "; }
private:
    void start()
    {
        GGMorse::Parameters p{};
        p.sampleRateInp = p.sampleRateOut = float(rate());
        p.samplesPerFrame = GGMorse::kDefaultSamplesPerFrame;
        p.sampleFormatInp = p.sampleFormatOut = GGMORSE_SAMPLE_FORMAT_F32;
        m_engine = std::make_unique<GGMorse>(p);
        auto d = GGMorse::getDefaultParametersDecode();
        d.frequencyRangeMin_hz = float(kToneHz) - 60;
        d.frequencyRangeMax_hz = float(kToneHz) + 60;
        m_engine->setParametersDecode(d);
        m_pending.clear();
    }
    std::unique_ptr<GGMorse> m_engine;
    std::vector<float> m_pending;
};

struct GgmorseFactory final : CwDecoderFactory {
    std::unique_ptr<CwDecoder> create() const override { return std::make_unique<GgmorseDecoder>(); }
};

#ifdef HAVE_ONNX
using shdigi::cw::DeepCwCommitter;
using shdigi::cw::DeepCwEngine;

class DeepCwDecoder final : public CwDecoder {
public:
    static constexpr double kHop = 3;
    explicit DeepCwDecoder(std::shared_ptr<const DeepCwEngine> e) : m_engine(std::move(e)) {}
    int rate() const override { return DeepCwEngine::kModelSampleRate; }
    double hopSeconds() const override { return kHop; }
    std::string decode(const std::vector<float> &audio) override
    {
        return m_text.push(audio.data(), audio.size(), *m_engine).text;
    }
    std::string finish() override
    {
        std::string s = m_text.flush(*m_engine).text;
        m_text.reset();
        return s + ' ';
    }
private:
    std::shared_ptr<const DeepCwEngine> m_engine;       // running the model is thread-safe
    DeepCwCommitter m_text{5.0, 3.0, kHop};
};

struct DeepCwFactory final : CwDecoderFactory {
    std::shared_ptr<DeepCwEngine> engine = std::make_shared<DeepCwEngine>();
    std::unique_ptr<CwDecoder> create() const override { return std::make_unique<DeepCwDecoder>(engine); }
};
#endif
}

std::shared_ptr<CwDecoderFactory> CwDecoderFactory::ggmorse() { return std::make_shared<GgmorseFactory>(); }

#ifdef HAVE_ONNX
bool CwDecoderFactory::deepCwAvailable() { return true; }
std::shared_ptr<CwDecoderFactory> CwDecoderFactory::deepCw(const std::string &modelPath)
{
    auto f = std::make_shared<DeepCwFactory>();
    return f->engine->loadModel(modelPath) ? f : nullptr;
}
#else
bool CwDecoderFactory::deepCwAvailable() { return false; }
std::shared_ptr<CwDecoderFactory> CwDecoderFactory::deepCw(const std::string &) { return nullptr; }
#endif
