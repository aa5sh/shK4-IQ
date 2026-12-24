/* SPDX-License-Identifier: Apache-2.0 */

#ifndef SHDIGI_DECODER_CORE_H
#define SHDIGI_DECODER_CORE_H

#include <stddef.h>
#include <stdint.h>

#if defined(SHDIGI_DECODER_STATIC)
#  define SHDIGI_DECODER_API
#elif defined(_WIN32)
#  if defined(SHDIGI_DECODER_BUILD)
#    define SHDIGI_DECODER_API __declspec(dllexport)
#  else
#    define SHDIGI_DECODER_API __declspec(dllimport)
#  endif
#else
#  define SHDIGI_DECODER_API __attribute__((visibility("default")))
#endif

#ifdef __cplusplus
extern "C" {
#endif

#define SHDIGI_DECODER_ABI_VERSION 1u

typedef enum ShDigiDecoderMode {
  /* FT2: FT4 at twice the symbol rate (288 samples per symbol). */
  SHDIGI_DECODER_MODE_FT2 = 2,
  SHDIGI_DECODER_MODE_FT4 = 4,
  SHDIGI_DECODER_MODE_FT8 = 8
} ShDigiDecoderMode;

typedef enum ShDigiDecoderStatus {
  SHDIGI_DECODER_OK = 0,
  SHDIGI_DECODER_NO_SIGNAL = 1,
  SHDIGI_DECODER_NO_SYNC = 2,
  SHDIGI_DECODER_LDPC_FAILED = 3,
  SHDIGI_DECODER_CRC_FAILED = 4,
  SHDIGI_DECODER_UNSUPPORTED_MESSAGE = 5,
  SHDIGI_DECODER_INVALID_PAYLOAD = 6,
  SHDIGI_DECODER_INVALID_ARGUMENT = -1,
  SHDIGI_DECODER_UNSUPPORTED_MODE = -2,
  SHDIGI_DECODER_UNSUPPORTED_SAMPLE_RATE = -3,
  SHDIGI_DECODER_BUFFER_TOO_SHORT = -4,
  SHDIGI_DECODER_NONFINITE_SAMPLE = -5,
  SHDIGI_DECODER_OUT_OF_MEMORY = -6
} ShDigiDecoderStatus;

/*
 * ABI structs start with struct_size so future fields can be appended without
 * breaking Xojo or other C callers compiled against version 1.
 */
typedef struct ShDigiDecoderConfig {
  uint32_t struct_size;
  uint32_t abi_version;
  int32_t mode;
  uint32_t sample_rate;
  float minimum_frequency_hz;
  float maximum_frequency_hz;
  uint32_t frame_start_sample;
  float minimum_sync_score;
} ShDigiDecoderConfig;

typedef struct ShDigiSignalAnalysis {
  uint32_t struct_size;
  uint32_t abi_version;
  int32_t mode;
  int32_t status;
  uint32_t sample_rate;
  uint64_t sample_count;
  uint32_t frame_start_sample;
  uint32_t sync_symbols_tested;
  float dc_offset;
  float rms;
  float peak;
  float estimated_base_frequency_hz;
  float estimated_center_frequency_hz;
  float sync_score;
} ShDigiSignalAnalysis;

/*
 * Search is a separate ABI surface so the exact-frame analysis structures
 * above remain unchanged. A zero time/frequency step selects a mode-specific
 * default. maximum_start_sample == 0 searches through the latest complete
 * synchronization pattern present in the supplied buffer.
 */
typedef struct ShDigiSearchConfig {
  uint32_t struct_size;
  uint32_t abi_version;
  int32_t mode;
  uint32_t sample_rate;
  float minimum_frequency_hz;
  float maximum_frequency_hz;
  uint32_t minimum_start_sample;
  uint32_t maximum_start_sample;
  uint32_t time_step_samples;
  float frequency_step_hz;
  float minimum_sync_score;
  uint32_t maximum_candidates;
  uint32_t reserved[4];
} ShDigiSearchConfig;

typedef struct ShDigiSignalCandidate {
  uint32_t struct_size;
  uint32_t abi_version;
  int32_t mode;
  int32_t status;
  uint32_t sample_rate;
  uint32_t frame_start_sample;
  uint32_t sync_symbols_tested;
  uint32_t coarse_start_sample;
  float time_offset_seconds;
  float base_frequency_hz;
  float center_frequency_hz;
  float sync_score;
  float drift_hz_per_second;
  float coarse_sync_score;
  uint32_t reserved[2];
} ShDigiSignalCandidate;

typedef struct ShDigiLDPCResult {
  uint32_t struct_size;
  uint32_t abi_version;
  int32_t status;
  uint32_t iterations;
  uint32_t parity_checks_failed;
  uint32_t corrected_bits;
  uint32_t crc_valid;
  uint32_t decode_method;
  float mean_absolute_llr;
  float minimum_absolute_llr;
  float reliability_distance;
  float reliability_distance_ratio;
} ShDigiLDPCResult;

typedef enum ShDigiLDPCDecodeMethod {
  SHDIGI_LDPC_DECODE_BELIEF_PROPAGATION = 0,
  SHDIGI_LDPC_DECODE_RELIABILITY_SEARCH = 1,
  SHDIGI_LDPC_DECODE_ORDERED_STATISTICS = 2
} ShDigiLDPCDecodeMethod;

typedef enum ShDigiDecodedMessageFlags {
  SHDIGI_MESSAGE_CALL1_HASHED = 1u << 0,
  SHDIGI_MESSAGE_CALL2_HASHED = 1u << 1,
  SHDIGI_MESSAGE_CALL1_SUFFIX = 1u << 2,
  SHDIGI_MESSAGE_CALL2_SUFFIX = 1u << 3,
  SHDIGI_MESSAGE_ACKNOWLEDGED = 1u << 4,
  SHDIGI_MESSAGE_HAS_GRID = 1u << 5,
  SHDIGI_MESSAGE_HAS_REPORT = 1u << 6,
  SHDIGI_MESSAGE_HAS_EXCHANGE = 1u << 7,
  SHDIGI_MESSAGE_FT4_DESCRAMBLED = 1u << 8,
  SHDIGI_MESSAGE_THIRD_CALL_HASHED = 1u << 9,
  SHDIGI_MESSAGE_THANK_YOU = 1u << 10,
  SHDIGI_MESSAGE_DEEP_DECODED = 1u << 11,
  SHDIGI_MESSAGE_REFINED_DECODED = 1u << 12,
  SHDIGI_MESSAGE_INTERFERENCE_CANCELLED = 1u << 13,
  SHDIGI_MESSAGE_OSD_DECODED = 1u << 14,
  SHDIGI_MESSAGE_SYNC8_FALLBACK = 1u << 15,
  SHDIGI_MESSAGE_WSJT_FT8_SUBTRACTION = 1u << 16,
  SHDIGI_MESSAGE_WSJT_FT8_RESIDUAL = 1u << 17,
  SHDIGI_MESSAGE_BP_CANDIDATE_FALLBACK = 1u << 18,
  /* Decoded with a priori (expected) payload bits; see ShDigiApHypothesis. */
  SHDIGI_MESSAGE_AP_DECODED = 1u << 19,
  /* Matched against a station's expected next message (WSJT-X "a7"); see
     ShDigiA7Entry.  Set together with SHDIGI_MESSAGE_AP_DECODED. */
  SHDIGI_MESSAGE_A7_DECODED = 1u << 20
} ShDigiDecodedMessageFlags;

typedef enum ShDigiWindowDecodeOptions {
  /* Adds a bounded WSJT-X sync8 candidate source after normal decoding. */
  SHDIGI_WINDOW_OPTION_SYNC8_FALLBACK = 1u << 0,
  /* Adds the WSJT-X subtractft8 estimator after the legacy FT8 SIC pass. */
  SHDIGI_WINDOW_OPTION_WSJT_FT8_SUBTRACTION = 1u << 1,
  /* Re-runs sync8 with squared metrics on isolated subtractft8 residuals. */
  SHDIGI_WINDOW_OPTION_WSJT_FT8_RESIDUAL_PASSES = 1u << 2,
  /* Tries eight lower-ranked FT8 candidates using belief propagation only. */
  SHDIGI_WINDOW_OPTION_BP_CANDIDATE_FALLBACK = 1u << 3,
  /* FT8 only: WSJT-X style decoding. sync8 candidates over the passband,
     downsampled demodulation of each, and three subtraction passes. The
     other options then apply only to a priori decoding near the expected
     station. */
  SHDIGI_WINDOW_OPTION_WSJT_FT8_PIPELINE = 1u << 4,
  /* FT4 and FT2: WSJT-X style decoding. Spectral-peak candidates over a
     fitted noise baseline, downsampled sync search and bit metrics, and up
     to three subtraction passes. FT2 uses FT4's stages at twice the rate. */
  SHDIGI_WINDOW_OPTION_WSJT_FT4_PIPELINE = 1u << 5
} ShDigiWindowDecodeOptions;

/*
 * Structured result for the 77-bit payload unpacker. message_type is the
 * published three-bit i3 value. Hash-only callsigns remain explicit as
 * "<...>" and their values are returned in hash1/hash2 so a caller can resolve
 * them from recent traffic without this stateless ABI guessing. Types 1 and 2
 * use 22-bit hashes; type 4 uses a 12-bit hash. For type 0.1, hash2 carries
 * the compound message's third-callsign 10-bit hash and the dedicated flag
 * distinguishes it from a hashed call2 field.
 */
typedef struct ShDigiDecodedMessage {
  uint32_t struct_size;
  uint32_t abi_version;
  int32_t mode;
  int32_t status;
  uint32_t message_type;
  uint32_t subtype;
  uint32_t flags;
  uint32_t hash1;
  uint32_t hash2;
  int32_t report_db;
  uint32_t reserved0;
  char text[64];
  char call1[16];
  char call2[16];
  char grid[8];
  char exchange[12];
} ShDigiDecodedMessage;

typedef struct ShDigiWindowDecodeConfig {
  uint32_t struct_size;
  uint32_t abi_version;
  int32_t mode;
  uint32_t sample_rate;
  float minimum_frequency_hz;
  float maximum_frequency_hz;
  uint32_t minimum_start_sample;
  uint32_t maximum_start_sample;
  float minimum_sync_score;
  uint32_t maximum_candidates;
  uint32_t maximum_ldpc_iterations;
  uint32_t options;
  uint32_t reserved[4];
} ShDigiWindowDecodeConfig;

/*
 * Self-contained successful decode from one audio-window candidate. The SNR
 * field is a bounded quality estimate derived from synchronization confidence;
 * it preserves strongest-signal ordering but is not yet a calibrated dB
 * measurement. delta_time_seconds is relative to the nominal 0.5-second FT4/
 * FT8 transmission start within the receive period.
 */
typedef struct ShDigiWindowDecodeResult {
  uint32_t struct_size;
  uint32_t abi_version;
  int32_t mode;
  int32_t status;
  uint32_t frame_start_sample;
  uint32_t ldpc_iterations;
  uint32_t corrected_bits;
  uint32_t subtype;
  float base_frequency_hz;
  float center_frequency_hz;
  float sync_score;
  float drift_hz_per_second;
  float delta_time_seconds;
  float estimated_snr_db;
  float mean_absolute_llr;
  float minimum_absolute_llr;
  uint32_t message_type;
  uint32_t flags;
  char text[64];
  char call1[16];
  char call2[16];
  char grid[8];
  char exchange[12];
  uint32_t hash1;
  uint32_t hash2;
  int32_t report_db;
  uint32_t reserved[14];
} ShDigiWindowDecodeResult;

SHDIGI_DECODER_API uint32_t shdigi_decoder_abi_version(void);

SHDIGI_DECODER_API int32_t shdigi_decoder_default_config(
    int32_t mode,
    ShDigiDecoderConfig *config);

SHDIGI_DECODER_API int32_t shdigi_decoder_analyze_f32(
    const float *samples,
    size_t sample_count,
    const ShDigiDecoderConfig *config,
    ShDigiSignalAnalysis *analysis);

SHDIGI_DECODER_API int32_t shdigi_decoder_default_search_config(
    int32_t mode,
    ShDigiSearchConfig *config);

/*
 * Writes candidates in descending synchronization score order. The explicit
 * stride lets callers keep using an older candidate structure after fields are
 * appended in a future ABI-compatible release.
 */
SHDIGI_DECODER_API int32_t shdigi_decoder_search_f32(
    const float *samples,
    size_t sample_count,
    const ShDigiSearchConfig *config,
    ShDigiSignalCandidate *candidates,
    size_t candidate_capacity,
    size_t candidate_stride_bytes,
    uint32_t *candidates_written);

SHDIGI_DECODER_API uint32_t shdigi_decoder_frame_symbol_count(int32_t mode);

SHDIGI_DECODER_API uint32_t shdigi_decoder_data_symbol_count(int32_t mode);

SHDIGI_DECODER_API int32_t shdigi_decoder_extract_tones_f32(
    const float *samples,
    size_t sample_count,
    const ShDigiDecoderConfig *config,
    float base_frequency_hz,
    uint8_t *tones,
    float *confidence,
    size_t output_capacity,
    uint32_t *tones_written);

/*
 * Emits row-major relative tone likelihoods for data symbols only, in their
 * transmitted order. Each row contains 8 values for FT8 or 4 values for FT4
 * and sums to approximately 1.0. Costas and FT4 ramp symbols are omitted.
 */
SHDIGI_DECODER_API int32_t shdigi_decoder_extract_likelihoods_f32(
    const float *samples,
    size_t sample_count,
    const ShDigiDecoderConfig *config,
    float base_frequency_hz,
    float drift_hz_per_second,
    float *tone_likelihoods,
    size_t output_capacity,
    uint32_t *data_symbols_written,
    uint32_t *tone_count_written);

/*
 * Converts row-major tone likelihoods into the 174 transmitted codeword-bit
 * log-likelihood ratios. Positive values favor bit 1; negative values favor
 * bit 0. Bits are emitted most-significant first within each published Gray
 * label, preserving transmitted codeword order.
 */
SHDIGI_DECODER_API int32_t shdigi_decoder_likelihoods_to_llr_f32(
    int32_t mode,
    const float *tone_likelihoods,
    size_t likelihood_count,
    float *bit_llrs,
    size_t output_capacity,
    uint32_t *bits_written);

SHDIGI_DECODER_API int32_t shdigi_decoder_validate_crc14(
    const uint8_t *message_bits,
    size_t message_bit_count);

/*
 * Decodes the shared FT8/FT4 (174,91) LDPC code with bounded log-domain
 * sum-product belief propagation and the legacy normalized-min-sum/reliability
 * compatibility fallbacks, then validates the 14-bit CRC over the 77-bit
 * payload. The aligned FT8 window decoder instead uses sum-product plus OSD.
 * Input LLR polarity matches the demapper: positive favors bit 1.
 */
SHDIGI_DECODER_API int32_t shdigi_decoder_decode_ldpc_174_91_f32(
    const float *bit_llrs,
    size_t llr_count,
    uint32_t maximum_iterations,
    uint8_t *message_bits,
    size_t message_capacity,
    ShDigiLDPCResult *result);

/*
 * Validates the CRC, reverses the FT4 payload whitening when necessary, and
 * unpacks standard type-1 (/R) and type-2 (/P) messages. Other published
 * message families return SHDIGI_DECODER_UNSUPPORTED_MESSAGE with the wire
 * message_type populated, allowing them to be added without changing ABI 1.
 */
SHDIGI_DECODER_API int32_t shdigi_decoder_unpack_message(
    int32_t mode,
    const uint8_t *message_bits,
    size_t message_bit_count,
    ShDigiDecodedMessage *result);

SHDIGI_DECODER_API int32_t shdigi_decoder_default_window_decode_config(
    int32_t mode,
    ShDigiWindowDecodeConfig *config);

/*
 * Runs acquisition, FT8 complex downsampling and coherent soft demodulation,
 * LDPC/CRC decoding, and standard-message unpacking for one mono 12 kHz float
 * PCM receive window. Only CRC-valid, currently supported messages are
 * written. A successful call with zero results is normal and lets a
 * higher-level fallback decoder fill unsupported message families while the
 * native implementation expands.
 */
SHDIGI_DECODER_API int32_t shdigi_decoder_decode_window_f32(
    const float *samples,
    size_t sample_count,
    const ShDigiWindowDecodeConfig *config,
    ShDigiWindowDecodeResult *results,
    size_t result_capacity,
    size_t result_stride_bytes,
    uint32_t *results_written,
    uint32_t *candidates_examined);

/*
 * A priori (AP) decoding. A hypothesis supplies payload bits the caller
 * already expects, for example "MYCALL DXCALL ..." during a contact. After
 * the normal attempt on a candidate fails, those codeword bits are pinned to
 * a strong log-likelihood and belief propagation is run again. A result is
 * kept only when its CRC is valid, every pinned bit survived, the message
 * unpacks, and its hard-decision disagreements with the received soft bits
 * stay within maximum_hard_errors.
 *
 * payload holds the 77 unscrambled payload bits (0/1) in transmitted order;
 * known marks the bits to pin. The FT4/FT2 whitening is applied internally.
 * A candidate is tried only when its center frequency lies in
 * [minimum_frequency_hz, maximum_frequency_hz]; 0 and 0 accept any.
 */
typedef struct ShDigiApHypothesis {
  uint32_t struct_size;
  uint32_t abi_version;
  uint8_t payload[77];
  uint8_t known[77];
  uint8_t reserved0[2];
  float minimum_frequency_hz;
  float maximum_frequency_hz;
  /* 0 selects the built-in default. */
  uint32_t maximum_hard_errors;
  uint32_t reserved[4];
} ShDigiApHypothesis;

/*
 * shdigi_decoder_decode_window_f32 with AP hypotheses for candidates the
 * normal decoder could not decode. hypothesis_count == 0 behaves exactly
 * like shdigi_decoder_decode_window_f32.
 */
SHDIGI_DECODER_API int32_t shdigi_decoder_decode_window_ap_f32(
    const float *samples,
    size_t sample_count,
    const ShDigiWindowDecodeConfig *config,
    const ShDigiApHypothesis *hypotheses,
    size_t hypothesis_count,
    size_t hypothesis_stride_bytes,
    ShDigiWindowDecodeResult *results,
    size_t result_capacity,
    size_t result_stride_bytes,
    uint32_t *results_written,
    uint32_t *candidates_examined);
/*
 * A station decoded in the previous period of the same parity (30 s earlier
 * for FT8), with the messages it may send next (WSJT-X ft8_a7d): after
 * normal decoding, the residual at that time and frequency is compared with
 * every candidate, and the closest is reported when it is clearly closer
 * than the runner-up.  reportable[i] == 0 marks a decoy (WSJT-X "QU1RK")
 * that only competes.  Entries whose sender was already decoded within
 * 3 Hz this period are skipped.
 */
typedef struct ShDigiA7Entry {
  uint32_t struct_size;
  uint32_t abi_version;
  float base_frequency_hz;
  float delta_time_seconds;
  const uint8_t *payloads;      /* payload_count x 77 payload bits */
  const uint8_t *reportable;    /* payload_count flags */
  uint32_t payload_count;
  uint32_t reserved[3];
} ShDigiA7Entry;

/*
 * shdigi_decoder_decode_window_ap_f32 followed by an a7 pass over
 * entry_count entries (FT8 window pipeline only; ignored otherwise).
 */
SHDIGI_DECODER_API int32_t shdigi_decoder_decode_window_a7_f32(
    const float *samples,
    size_t sample_count,
    const ShDigiWindowDecodeConfig *config,
    const ShDigiApHypothesis *hypotheses,
    size_t hypothesis_count,
    size_t hypothesis_stride_bytes,
    const ShDigiA7Entry *entries,
    size_t entry_count,
    size_t entry_stride_bytes,
    ShDigiWindowDecodeResult *results,
    size_t result_capacity,
    size_t result_stride_bytes,
    uint32_t *results_written,
    uint32_t *candidates_examined);
SHDIGI_DECODER_API const char *shdigi_decoder_status_string(int32_t status);

#ifdef __cplusplus
}
#endif

#endif
