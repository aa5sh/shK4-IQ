#pragma once
#include <memory>
#include <string>
#include <vector>

// Turns one signal's audio, a tone near 700 Hz, into text. Each instance
// follows one signal and is used by one thread at a time.
class CwDecoder {
public:
    static constexpr double kToneHz = 700;
    virtual ~CwDecoder() = default;
    virtual int rate() const = 0;               // audio samples per second it wants
    virtual double hopSeconds() const = 0;      // how much audio is worth a call
    virtual std::string decode(const std::vector<float> &audio) = 0;
    // The signal has stopped: returns what was held back and starts afresh.
    virtual std::string finish() = 0;
};

// Makes decoders of one kind that share whatever is expensive to load.
class CwDecoderFactory {
public:
    virtual ~CwDecoderFactory() = default;
    virtual std::unique_ptr<CwDecoder> create() const = 0;
    // Classic signal processing. Light, needs a good signal.
    static std::shared_ptr<CwDecoderFactory> ggmorse();
    // Neural. Null if this build lacks ONNX Runtime or the model does not load.
    static std::shared_ptr<CwDecoderFactory> deepCw(const std::string &modelPath);
    static bool deepCwAvailable();
};
