#include "voice/Transcriber.h"
#include "voice/VoiceFilter.h"
#include <QFile>
#include <QThread>
#include <algorithm>
#include <cmath>
#include <whisper.h>
#if defined(_MSC_VER) && defined(_M_X64)
#include <intrin.h>
#endif

void Transcriber::Free::operator()(whisper_context *c) const { whisper_free(c); }

Transcriber::Transcriber(QObject *parent) : QObject(parent)
{
    whisper_log_set([](ggml_log_level, const char *, void *) {}, nullptr);
}

Transcriber::~Transcriber() = default;

bool Transcriber::supported()
{
#if defined(_MSC_VER) && defined(_M_X64)
    int r[4];
    __cpuidex(r, 7, 0);
    return r[1] & (1 << 5);                                     // AVX2
#elif defined(__x86_64__)
    return __builtin_cpu_supports("avx2") && __builtin_cpu_supports("fma");
#else
    return true;
#endif
}

void Transcriber::load(const QString &model)
{
    whisper_context_params p = whisper_context_default_params();
    p.flash_attn = true;
    m_context.reset(whisper_init_from_file_with_params(QFile::encodeName(model).constData(), p));
    emit loaded(m_context ? QString() : tr("The speech model could not be opened"), model);
}

void Transcriber::unload() { m_context.reset(); }

void Transcriber::offer(const VoicePhrasePtr &phrase)
{
    if (m_waiting >= kMostWaiting) {
        emit skipped();
        return;
    }
    ++m_waiting;
    QMetaObject::invokeMethod(this, [this, phrase] { work(phrase); --m_waiting; }, Qt::QueuedConnection);
}

void Transcriber::work(const VoicePhrasePtr &phrase)
{
    if (!m_context || m_quit) return;
    // At least a second; less is not taken.
    std::vector<float> audio = phrase->audio;
    audio.resize(std::max(audio.size(), size_t(VoicePhrase::kRate * 5 / 4)));
    whisper_full_params p = whisper_full_default_params(WHISPER_SAMPLING_GREEDY);
    p.language = "en";
    p.no_context = true;                // one bad phrase must not lead to another
    p.no_timestamps = true;
    p.single_segment = true;
    p.print_progress = p.print_realtime = p.print_timestamps = p.print_special = false;
    p.suppress_blank = p.suppress_nst = true;
    p.temperature_inc = 0;              // no guessing again: what is unsure stays so
    p.max_tokens = int(phrase->seconds() * 8) + 16;             // it can get stuck repeating
    p.n_threads = std::clamp(QThread::idealThreadCount() / 2, 1, 8);        // leaves the other half alone
    p.abort_callback = [](void *me) { return static_cast<Transcriber *>(me)->m_quit.load(); };
    p.abort_callback_user_data = this;
    p.strategy = WHISPER_SAMPLING_BEAM_SEARCH;
    p.beam_search.beam_size = 5;
    // It works through half a minute however short the phrase is, unless told not to. The small model reads as well with a
    // third of that. The large one loses a little, so only where there is no graphics chip to help.
    const bool small = whisper_model_n_audio_state(m_context.get()) <= 768;
#ifdef Q_OS_MACOS
    const int least = small ? 512 : whisper_model_n_audio_ctx(m_context.get());
#else
    const int least = small ? 512 : 768;
#endif
    p.audio_ctx = std::min(std::max(least, int(audio.size() * 50 / VoicePhrase::kRate) + 64), whisper_model_n_audio_ctx(m_context.get()));
    // What to expect. No callsign, or it turns up in the text.
    p.initial_prompt = "Ham radio contact. CQ CQ CQ, calling CQ and standing by. QRZ? QSL, QTH, 5 and 9, 73, DX, watts, Yagi, dipole. Alpha, Bravo, Charlie, "
                       "Delta, Echo, Foxtrot, Golf, Hotel, India, Juliet, Kilo, Lima, Mike, November, Oscar, Papa, Quebec, Romeo, Sierra, Tango, Uniform, "
                       "Victor, Whiskey, X-ray, Yankee, Zulu.";
    if (whisper_full(m_context.get(), p, audio.data(), int(audio.size()))) return;
    VoiceText t;
    t.hz = phrase->hz, t.startMs = phrase->startMs, t.vfo = phrase->vfo, t.snrDb = phrase->snrDb, t.seconds = phrase->seconds();
    QByteArray text;
    std::vector<float> logs;
    for (int s = 0; s < whisper_full_n_segments(m_context.get()); ++s) {
        text += whisper_full_get_segment_text(m_context.get(), s);
        t.silence = std::max(t.silence, whisper_full_get_segment_no_speech_prob(m_context.get(), s));
        for (int k = 0; k < whisper_full_n_tokens(m_context.get(), s); ++k)
            if (whisper_full_get_token_id(m_context.get(), s, k) < whisper_token_eot(m_context.get()))
                logs.push_back(std::log(std::max(1e-6f, whisper_full_get_token_p(m_context.get(), s, k))));
    }
    t.text = QString::fromUtf8(text).simplified();
    if (!logs.empty()) {
        float sum = 0;
        for (float l : logs) sum += l;
        t.sure = std::exp(sum / float(logs.size()));
        std::sort(logs.begin(), logs.end());
        const size_t few = std::max<size_t>(1, logs.size() / 4);
        sum = 0;
        for (size_t i = 0; i < few; ++i) sum += logs[i];
        t.worst = std::exp(sum / float(few));
    }
    voice::judge(t);
    emit heard(t);
}
