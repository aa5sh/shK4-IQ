/* SPDX-License-Identifier: Apache-2.0 */

#include "ShDigiDecoderCore.h"
#include "ShDigiLDPC17491Matrix.h"

#include <float.h>
#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(_MSC_VER) && !defined(isfinite)
#define isfinite _finite
#endif

#if !defined(M_PI)
#define M_PI 3.14159265358979323846
#endif

#define SHDIGI_REQUIRED_SAMPLE_RATE 12000u
/* allow_deep_fallback value for WSJT-X decode174_91 ordered statistics,
   which also searches from the channel LLRs, not only from BP beliefs. */
#define SHDIGI_DEEP_WSJT_OSD 2
#ifndef SHDIGI_WSJT_OSD_PAIR_WEIGHT
#define SHDIGI_WSJT_OSD_PAIR_WEIGHT 0u
#endif
#ifndef SHDIGI_WSJT_OSD_BP_INPUTS
#define SHDIGI_WSJT_OSD_BP_INPUTS 2u
#endif
#define SHDIGI_DEFAULT_MIN_FREQUENCY_HZ 200.0f
#define SHDIGI_DEFAULT_MAX_FREQUENCY_HZ 3000.0f
#define SHDIGI_DEFAULT_FT8_MIN_SYNC_SCORE 0.15f
#define SHDIGI_DEFAULT_FT4_MIN_SYNC_SCORE 0.30f
#define SHDIGI_MINIMUM_RMS 1.0e-7f
#define SHDIGI_MAX_SEARCH_CANDIDATES 64u
#define SHDIGI_MAX_REFINED_CANDIDATES 32u
#define SHDIGI_SYNC8_FALLBACK_CANDIDATES 8u
/* Latest sync8 lag in quarter-symbol steps: 64 puts DT +2.5 s (lag 63)
   inside the search instead of on its edge, where WSJT-X's +62 leaves it
   half a symbol out of step. */
#define SHDIGI_SYNC8_MAXIMUM_LAG 64
#define SHDIGI_SYNC8_MINIMUM_SCORE 1.3f
#define SHDIGI_SYNC8_REFINEMENT_CANDIDATES 32u
#define SHDIGI_BP_FALLBACK_CANDIDATES 8u
#define SHDIGI_ADAPTIVE_REFINEMENT_MIN_SYNC_SCORE 0.50f
#define SHDIGI_REFINEMENT_HYPOTHESIS_COUNT 15u
#define SHDIGI_FT8_DEEP_MIN_SYNC_SCORE 0.35f
#define SHDIGI_FT8_DEEP_MAX_WEAK_DISTANCE_RATIO 0.06f
#define SHDIGI_SIC_MIN_SYNC_SCORE 0.70f
#define SHDIGI_MAX_CANCELLED_SIGNALS 8u
#define SHDIGI_FT8_FRAME_SAMPLES (1920u * 79u)
#define SHDIGI_FT8_SUBTRACTION_FFT_SAMPLES 180000u
#define SHDIGI_FT8_SUBTRACTION_FILTER_SAMPLES 4000u

typedef struct ShDigiModeDefinition {
  int32_t mode;
  uint32_t symbol_samples;
  uint32_t tone_count;
  float tone_spacing_hz;
  const uint8_t *sync_positions;
  const uint8_t *sync_tones;
  uint32_t sync_symbol_count;
  uint32_t last_sync_symbol;
  uint32_t frame_symbol_count;
} ShDigiModeDefinition;

/* FT8: three identical 7x7 Costas arrays. */
static const uint8_t k_ft8_sync_positions[21] = {
    0, 1, 2, 3, 4, 5, 6,
    36, 37, 38, 39, 40, 41, 42,
    72, 73, 74, 75, 76, 77, 78};
static const uint8_t k_ft8_sync_tones[21] = {
    3, 1, 4, 0, 6, 5, 2,
    3, 1, 4, 0, 6, 5, 2,
    3, 1, 4, 0, 6, 5, 2};

/* FT4: four distinct 4x4 Costas arrays after the leading ramp symbol. */
static const uint8_t k_ft4_sync_positions[16] = {
    1, 2, 3, 4,
    34, 35, 36, 37,
    67, 68, 69, 70,
    100, 101, 102, 103};
static const uint8_t k_ft4_sync_tones[16] = {
    0, 1, 3, 2,
    1, 0, 2, 3,
    2, 3, 1, 0,
    3, 2, 0, 1};

/* DT is reported relative to the mode's nominal transmit start: 0.5 s into
   the period for FT8 and FT4 (as WSJT-X), 0.3 s for FT2, so an on-time
   station shows 0.0 in every mode. */
static float shdigi_dt_reference_seconds(int32_t mode) {
  return mode == SHDIGI_DECODER_MODE_FT2 ? 0.3f : 0.5f;
}

static int shdigi_mode_definition(
    int32_t mode,
    ShDigiModeDefinition *definition) {
  if (definition == NULL) {
    return 0;
  }

  memset(definition, 0, sizeof(*definition));
  definition->mode = mode;
  if (mode == SHDIGI_DECODER_MODE_FT8) {
    definition->symbol_samples = 1920u;
    definition->tone_count = 8u;
    definition->tone_spacing_hz = 6.25f;
    definition->sync_positions = k_ft8_sync_positions;
    definition->sync_tones = k_ft8_sync_tones;
    definition->sync_symbol_count = 21u;
    definition->last_sync_symbol = 78u;
    definition->frame_symbol_count = 79u;
    return 1;
  }
  if (mode == SHDIGI_DECODER_MODE_FT4 || mode == SHDIGI_DECODER_MODE_FT2) {
    /* FT2 keeps FT4's frame, sync, LDPC and scrambling; only the symbol
       length (and so the tone spacing) halves. */
    definition->symbol_samples = mode == SHDIGI_DECODER_MODE_FT2 ? 288u : 576u;
    definition->tone_count = 4u;
    definition->tone_spacing_hz = 12000.0f / (float)definition->symbol_samples;
    definition->sync_positions = k_ft4_sync_positions;
    definition->sync_tones = k_ft4_sync_tones;
    definition->sync_symbol_count = 16u;
    definition->last_sync_symbol = 103u;
    definition->frame_symbol_count = 105u;
    return 1;
  }
  return 0;
}

static float shdigi_default_min_sync_score(int32_t mode) {
  return mode == SHDIGI_DECODER_MODE_FT8
      ? SHDIGI_DEFAULT_FT8_MIN_SYNC_SCORE
      : SHDIGI_DEFAULT_FT4_MIN_SYNC_SCORE;
}

static int shdigi_is_sync_symbol(
    const ShDigiModeDefinition *definition,
    uint32_t symbol_index) {
  uint32_t sync_index;
  for (sync_index = 0u;
       sync_index < definition->sync_symbol_count;
       ++sync_index) {
    if (definition->sync_positions[sync_index] == symbol_index) {
      return 1;
    }
  }
  return 0;
}

static int shdigi_is_data_symbol(
    const ShDigiModeDefinition *definition,
    uint32_t symbol_index) {
  if (shdigi_is_sync_symbol(definition, symbol_index)) {
    return 0;
  }
  if (definition->mode != SHDIGI_DECODER_MODE_FT8 &&
      (symbol_index == 0u ||
       symbol_index + 1u == definition->frame_symbol_count)) {
    return 0;
  }
  return 1;
}

static uint32_t shdigi_data_symbol_count(
    const ShDigiModeDefinition *definition) {
  uint32_t count = 0u;
  uint32_t symbol_index;
  for (symbol_index = 0u;
       symbol_index < definition->frame_symbol_count;
       ++symbol_index) {
    if (shdigi_is_data_symbol(definition, symbol_index)) {
      ++count;
    }
  }
  return count;
}

static void shdigi_clear_analysis(
    const ShDigiDecoderConfig *config,
    size_t sample_count,
    ShDigiSignalAnalysis *analysis) {
  memset(analysis, 0, sizeof(*analysis));
  analysis->struct_size = (uint32_t)sizeof(*analysis);
  analysis->abi_version = SHDIGI_DECODER_ABI_VERSION;
  analysis->mode = config == NULL ? 0 : config->mode;
  analysis->sample_rate = config == NULL ? 0u : config->sample_rate;
  analysis->sample_count = (uint64_t)sample_count;
  analysis->frame_start_sample =
      config == NULL ? 0u : config->frame_start_sample;
}

static double shdigi_goertzel_power(
    const float *samples,
    uint32_t sample_count,
    double frequency_hz,
    double sample_rate) {
  const double omega = 2.0 * M_PI * frequency_hz / sample_rate;
  const double coefficient = 2.0 * cos(omega);
  double previous = 0.0;
  double previous_previous = 0.0;
  uint32_t index;

  for (index = 0u; index < sample_count; ++index) {
    const double current =
        (double)samples[index] + coefficient * previous - previous_previous;
    previous_previous = previous;
    previous = current;
  }

  return previous_previous * previous_previous + previous * previous -
         coefficient * previous * previous_previous;
}

static void shdigi_goertzel_tone_powers(
    const float *samples,
    uint32_t sample_count,
    double base_frequency_hz,
    double tone_spacing_hz,
    uint32_t tone_count,
    double sample_rate,
    double powers[8]) {
  double coefficients[8];
  double previous[8] = {0.0};
  double previous_previous[8] = {0.0};
  uint32_t tone;
  uint32_t index;

  for (tone = 0u; tone < tone_count; ++tone) {
    const double frequency_hz =
        base_frequency_hz + tone * tone_spacing_hz;
    coefficients[tone] =
        2.0 * cos(2.0 * M_PI * frequency_hz / sample_rate);
  }
  for (index = 0u; index < sample_count; ++index) {
    for (tone = 0u; tone < tone_count; ++tone) {
      const double current =
          (double)samples[index] + coefficients[tone] * previous[tone] -
          previous_previous[tone];
      previous_previous[tone] = previous[tone];
      previous[tone] = current;
    }
  }
  for (tone = 0u; tone < tone_count; ++tone) {
    powers[tone] =
        previous_previous[tone] * previous_previous[tone] +
        previous[tone] * previous[tone] -
        coefficients[tone] * previous[tone] * previous_previous[tone];
  }
}

static double shdigi_tone_concentration(
    const float *samples,
    uint32_t sample_count,
    double frequency_hz,
    double sample_rate) {
  double energy = 0.0;
  uint32_t index;
  for (index = 0u; index < sample_count; ++index) {
    const double value = (double)samples[index];
    energy += value * value;
  }
  if (energy <= DBL_MIN) {
    return 0.0;
  }

  /* A bin-centred real sinusoid approaches 1.0 with this normalization. */
  {
    const double power = shdigi_goertzel_power(
        samples, sample_count, frequency_hz, sample_rate);
    double concentration = 2.0 * power / ((double)sample_count * energy);
    if (concentration < 0.0) {
      concentration = 0.0;
    } else if (concentration > 1.0) {
      concentration = 1.0;
    }
    return concentration;
  }
}

static double shdigi_sync_score(
    const float *samples,
    const ShDigiDecoderConfig *config,
    const ShDigiModeDefinition *definition,
    double base_frequency_hz) {
  const uint32_t edge = definition->symbol_samples / 8u;
  const uint32_t useful_samples = definition->symbol_samples - (2u * edge);
  double score = 0.0;
  uint32_t sync_index;

  for (sync_index = 0u;
       sync_index < definition->sync_symbol_count;
       ++sync_index) {
    const size_t symbol_start =
        (size_t)config->frame_start_sample +
        ((size_t)definition->sync_positions[sync_index] *
         definition->symbol_samples) + edge;
    const double frequency_hz =
        base_frequency_hz +
        ((double)definition->sync_tones[sync_index] *
         definition->tone_spacing_hz);
    score += shdigi_tone_concentration(
        samples + symbol_start,
        useful_samples,
        frequency_hz,
        (double)config->sample_rate);
  }

  return score / (double)definition->sync_symbol_count;
}

typedef struct ShDigiSpectrogram {
  uint32_t fft_size;
  uint32_t bin_count;
  uint32_t frame_count;
  uint32_t hop_samples;
  uint32_t first_start_sample;
  float *power;
} ShDigiSpectrogram;

typedef struct ShDigiRawCandidate {
  uint32_t start_sample;
  float base_frequency_hz;
  float score;
} ShDigiRawCandidate;

typedef struct ShDigiSync8FrequencyPeak {
  uint32_t frequency_index;
  int32_t local_lag;
  int32_t wide_lag;
  float local_score;
  float wide_score;
} ShDigiSync8FrequencyPeak;

typedef struct ShDigiSync8Candidate {
  uint32_t start_sample;  /* Clamped at zero. */
  int32_t signed_start_sample;  /* Negative before the window begins. */
  float base_frequency_hz;
  float score;
} ShDigiSync8Candidate;

static float shdigi_clamp_unit(double value) {
  if (value <= 0.0) {
    return 0.0f;
  }
  if (value >= 1.0) {
    return 1.0f;
  }
  return (float)value;
}

/* Scores the expected Costas tone against every legal tone at each symbol.
   This remains useful when another, unrelated signal overlaps in time because
   energy elsewhere in the passband is not included in the denominator. */
static double shdigi_direct_pattern_score(
    const float *samples,
    uint32_t sample_rate,
    uint32_t frame_start_sample,
    const ShDigiModeDefinition *definition,
    double base_frequency_hz,
    double drift_hz_per_second,
    uint32_t first_sync_index,
    uint32_t sync_count) {
  /* Retain almost the full symbol here: acquisition timing is identified by
     the tone transitions, while a large discarded edge creates a broad timing
     plateau and lets noise choose an arbitrary point inside it. */
  const uint32_t edge = definition->symbol_samples / 32u;
  const uint32_t useful_samples = definition->symbol_samples - (2u * edge);
  const double random_fraction = 1.0 / (double)definition->tone_count;
  double score = 0.0;
  uint32_t relative_index;

  /* FT8 repeats the same seven-tone Costas pattern three times.  Pooling the
     corresponding tone energies before forming each fraction reduces the
     variance of noise-only peaks without lowering the acquisition threshold. */
  if (definition->mode == SHDIGI_DECODER_MODE_FT8 &&
      first_sync_index == 0u && sync_count == definition->sync_symbol_count) {
    for (relative_index = 0u; relative_index < 7u; ++relative_index) {
      double expected_power = 0.0;
      double total_power = 0.0;
      uint32_t group;
      for (group = 0u; group < 3u; ++group) {
        const uint32_t sync_index = relative_index + group * 7u;
        const uint32_t symbol_index = definition->sync_positions[sync_index];
        const size_t symbol_start =
            (size_t)frame_start_sample +
            (size_t)symbol_index * definition->symbol_samples + edge;
        const double symbol_time =
            ((double)symbol_index + 0.5) * definition->symbol_samples /
            (double)sample_rate;
        double powers[8];
        uint32_t tone;
        shdigi_goertzel_tone_powers(
            samples + symbol_start,
            useful_samples,
            base_frequency_hz + drift_hz_per_second * symbol_time,
            definition->tone_spacing_hz,
            definition->tone_count,
            sample_rate,
            powers);
        for (tone = 0u; tone < definition->tone_count; ++tone) {
          const double power = powers[tone];
          total_power += power;
          if (tone == definition->sync_tones[sync_index]) {
            expected_power += power;
          }
        }
      }
      if (total_power > DBL_MIN) {
        const double fraction = expected_power / total_power;
        score += shdigi_clamp_unit(
            (fraction - random_fraction) / (1.0 - random_fraction));
      }
    }
    return score / 7.0;
  }

  for (relative_index = 0u; relative_index < sync_count; ++relative_index) {
    const uint32_t sync_index = first_sync_index + relative_index;
    const uint32_t symbol_index = definition->sync_positions[sync_index];
    const size_t symbol_start =
        (size_t)frame_start_sample +
        (size_t)symbol_index * definition->symbol_samples + edge;
    const double symbol_time =
        ((double)symbol_index + 0.5) * definition->symbol_samples /
        (double)sample_rate;
    double expected_power = 0.0;
    double total_power = 0.0;
    double powers[8];
    uint32_t tone;

    shdigi_goertzel_tone_powers(
        samples + symbol_start,
        useful_samples,
        base_frequency_hz + drift_hz_per_second * symbol_time,
        definition->tone_spacing_hz,
        definition->tone_count,
        sample_rate,
        powers);
    for (tone = 0u; tone < definition->tone_count; ++tone) {
      const double power = powers[tone];
      total_power += power;
      if (tone == definition->sync_tones[sync_index]) {
        expected_power = power;
      }
    }

    if (total_power > DBL_MIN) {
      const double fraction = expected_power / total_power;
      score += shdigi_clamp_unit(
          (fraction - random_fraction) / (1.0 - random_fraction));
    }
  }

  return sync_count == 0u ? 0.0 : score / (double)sync_count;
}

static void shdigi_fft(float *real, float *imaginary, uint32_t count) {
  uint32_t index;
  uint32_t reverse = 0u;

  for (index = 1u; index < count; ++index) {
    uint32_t bit = count >> 1u;
    while ((reverse & bit) != 0u) {
      reverse ^= bit;
      bit >>= 1u;
    }
    reverse ^= bit;
    if (index < reverse) {
      const float real_value = real[index];
      const float imaginary_value = imaginary[index];
      real[index] = real[reverse];
      imaginary[index] = imaginary[reverse];
      real[reverse] = real_value;
      imaginary[reverse] = imaginary_value;
    }
  }

  {
    uint32_t length;
    for (length = 2u; length <= count; length <<= 1u) {
      const double angle = -2.0 * M_PI / (double)length;
      const float root_real = (float)cos(angle);
      const float root_imaginary = (float)sin(angle);
      uint32_t offset;
      for (offset = 0u; offset < count; offset += length) {
        float rotation_real = 1.0f;
        float rotation_imaginary = 0.0f;
        uint32_t element;
        for (element = 0u; element < length / 2u; ++element) {
          const uint32_t lower = offset + element;
          const uint32_t upper = lower + length / 2u;
          const float upper_real =
              real[upper] * rotation_real -
              imaginary[upper] * rotation_imaginary;
          const float upper_imaginary =
              real[upper] * rotation_imaginary +
              imaginary[upper] * rotation_real;
          const float next_rotation_real =
              rotation_real * root_real - rotation_imaginary * root_imaginary;
          rotation_imaginary =
              rotation_real * root_imaginary + rotation_imaginary * root_real;
          rotation_real = next_rotation_real;
          real[upper] = real[lower] - upper_real;
          imaginary[upper] = imaginary[lower] - upper_imaginary;
          real[lower] += upper_real;
          imaginary[lower] += upper_imaginary;
        }
      }
    }
  }
}

typedef struct ShDigiComplex {
  float real;
  float imaginary;
} ShDigiComplex;

typedef struct ShDigiFT8SubtractionContext {
  ShDigiComplex *forward_roots;
  ShDigiComplex *inverse_roots;
  ShDigiComplex *filter_response;
  ShDigiComplex *work_input;
  ShDigiComplex *work_output;
  ShDigiComplex *reference;
  float pulse[3u * 1920u];
  float end_correction[SHDIGI_FT8_SUBTRACTION_FILTER_SAMPLES / 2u + 1u];
} ShDigiFT8SubtractionContext;

typedef struct ShDigiFT8DownsampleContext {
  ShDigiComplex *spectrum;
  ShDigiComplex *inverse_roots;
  ShDigiComplex *work_input;
  ShDigiComplex *work_output;
} ShDigiFT8DownsampleContext;

static ShDigiComplex shdigi_complex_multiply(
    ShDigiComplex left,
    ShDigiComplex right) {
  ShDigiComplex result;
  result.real = left.real * right.real -
      left.imaginary * right.imaginary;
  result.imaginary = left.real * right.imaginary +
      left.imaginary * right.real;
  return result;
}

static ShDigiComplex shdigi_complex_add(
    ShDigiComplex left,
    ShDigiComplex right) {
  ShDigiComplex result;
  result.real = left.real + right.real;
  result.imaginary = left.imaginary + right.imaginary;
  return result;
}

static float shdigi_complex_magnitude(ShDigiComplex value) {
  return hypotf(value.real, value.imaginary);
}

static uint32_t shdigi_fft_smallest_radix(uint32_t count) {
  if ((count % 2u) == 0u) {
    return 2u;
  }
  if ((count % 3u) == 0u) {
    return 3u;
  }
  if ((count % 5u) == 0u) {
    return 5u;
  }
  return count;
}

/* Mixed-radix decimation-in-time FFT used for the two non-power-of-two
   transform sizes in WSJT-X ft8_downsample (192000 and 3200).  The roots are
   supplied for the top-level transform so every recursive stage reuses them
   without evaluating trigonometric functions in its inner loops. */
static void shdigi_fft_mixed_recursive(
    ShDigiComplex *output,
    const ShDigiComplex *input,
    uint32_t input_stride,
    uint32_t count,
    uint32_t transform_count,
    const ShDigiComplex *roots) {
  const uint32_t radix = shdigi_fft_smallest_radix(count);
  const uint32_t subtransform_count = count / radix;
  uint32_t branch;
  uint32_t bin;

  if (count == 1u) {
    output[0] = input[0];
    return;
  }

  for (branch = 0u; branch < radix; ++branch) {
    shdigi_fft_mixed_recursive(
        output + branch * subtransform_count,
        input + branch * input_stride,
        input_stride * radix,
        subtransform_count,
        transform_count,
        roots);
  }

  for (bin = 0u; bin < subtransform_count; ++bin) {
    ShDigiComplex source[5];
    ShDigiComplex combined[5];
    uint32_t output_branch;
    for (branch = 0u; branch < radix; ++branch) {
      source[branch] = output[branch * subtransform_count + bin];
    }
    for (output_branch = 0u; output_branch < radix; ++output_branch) {
      const uint64_t exponent =
          (uint64_t)(bin + output_branch * subtransform_count) *
          (transform_count / count);
      const ShDigiComplex root = roots[exponent % transform_count];
      ShDigiComplex rotation = root;
      ShDigiComplex sum = source[0];
      for (branch = 1u; branch < radix; ++branch) {
        sum = shdigi_complex_add(
            sum, shdigi_complex_multiply(source[branch], rotation));
        if (branch + 1u < radix) {
          rotation = shdigi_complex_multiply(rotation, root);
        }
      }
      combined[output_branch] = sum;
    }
    for (output_branch = 0u; output_branch < radix; ++output_branch) {
      output[bin + output_branch * subtransform_count] =
          combined[output_branch];
    }
  }
}

static void shdigi_fft_roots(
    ShDigiComplex *roots,
    uint32_t count,
    int inverse) {
  const double direction = inverse ? 1.0 : -1.0;
  uint32_t index;
  for (index = 0u; index < count; ++index) {
    const double angle = direction * 2.0 * M_PI * index / count;
    roots[index].real = (float)cos(angle);
    roots[index].imaginary = (float)sin(angle);
  }
}

static int shdigi_compare_sync8_peak_ascending(
    const void *left,
    const void *right) {
  const ShDigiSync8FrequencyPeak *a =
      (const ShDigiSync8FrequencyPeak *)left;
  const ShDigiSync8FrequencyPeak *b =
      (const ShDigiSync8FrequencyPeak *)right;
  if (a->local_score < b->local_score) {
    return -1;
  }
  if (a->local_score > b->local_score) {
    return 1;
  }
  return 0;
}

static int shdigi_compare_sync8_wide_peak_ascending(
    const void *left,
    const void *right) {
  const ShDigiSync8FrequencyPeak *a =
      (const ShDigiSync8FrequencyPeak *)left;
  const ShDigiSync8FrequencyPeak *b =
      (const ShDigiSync8FrequencyPeak *)right;
  if (a->wide_score < b->wide_score) {
    return -1;
  }
  if (a->wide_score > b->wide_score) {
    return 1;
  }
  return 0;
}

static int shdigi_compare_sync8_candidate_descending(
    const void *left,
    const void *right) {
  const ShDigiSync8Candidate *a = (const ShDigiSync8Candidate *)left;
  const ShDigiSync8Candidate *b = (const ShDigiSync8Candidate *)right;
  if (a->score < b->score) {
    return 1;
  }
  if (a->score > b->score) {
    return -1;
  }
  return 0;
}

/* Port of WSJT-X sync8.f90 coarse acquisition.  Its quarter-symbol spectra,
   three-block and trailing-two-block Costas ratios, per-frequency maxima,
   40th-percentile normalization, and near-duplicate suppression are retained.
   The native API has no QSO frequency, so sync8's final QSO-first reorder is
   intentionally omitted. */
static int32_t shdigi_ft8_sync8_candidates(
    const float *samples,
    size_t sample_count,
    const ShDigiSearchConfig *config,
    ShDigiSync8Candidate *candidates,
    uint32_t candidate_capacity,
    uint32_t *candidates_written,
    int allow_early_start) {
  static const uint8_t costas[7] = {3u, 1u, 4u, 0u, 6u, 5u, 2u};
  const uint32_t fft_count = 3840u;
  const uint32_t spectrum_bins = 1921u;
  const uint32_t symbol_samples = 1920u;
  const uint32_t hop_samples = 480u;
  const uint32_t maximum_frames = 372u;
  const float frequency_step_hz = 3.125f;
  /* WSJT-X's 1.3.  MTft8's 1.1 found 0.6% more stations on busy 40 m
     but let noise through (8 false decodes in 360 noise periods). */
  const float sync_minimum = SHDIGI_SYNC8_MINIMUM_SCORE;
  ShDigiComplex *fft_input = NULL;
  ShDigiComplex *fft_output = NULL;
  ShDigiComplex *roots = NULL;
  float *power = NULL;
  ShDigiSync8FrequencyPeak *peaks = NULL;
  ShDigiSync8FrequencyPeak *local_order = NULL;
  ShDigiSync8FrequencyPeak *wide_order = NULL;
  ShDigiSync8Candidate preliminary[1000];
  uint32_t frame_count;
  uint32_t first_frequency_bin;
  uint32_t last_frequency_bin;
  uint32_t frequency_count;
  uint32_t preliminary_count = 0u;
  uint32_t output_count = 0u;
  uint32_t frame;
  uint32_t frequency_offset;
  uint32_t percentile_rank;
  float local_base;
  float wide_base;
  int32_t status = SHDIGI_DECODER_OK;

  if (candidates_written != NULL) {
    *candidates_written = 0u;
  }
  if (samples == NULL || config == NULL || candidates == NULL ||
      candidates_written == NULL || candidate_capacity == 0u ||
      sample_count < symbol_samples) {
    return SHDIGI_DECODER_INVALID_ARGUMENT;
  }
  frame_count = (uint32_t)(sample_count / hop_samples);
  if (frame_count <= 3u) {
    return SHDIGI_DECODER_BUFFER_TOO_SHORT;
  }
  frame_count -= 3u;
  if (frame_count > maximum_frames) {
    frame_count = maximum_frames;
  }
  first_frequency_bin = (uint32_t)lround(
      config->minimum_frequency_hz / frequency_step_hz);
  if (first_frequency_bin < 1u) {
    first_frequency_bin = 1u;
  }
  last_frequency_bin = (uint32_t)lround(
      config->maximum_frequency_hz / frequency_step_hz);
  if (last_frequency_bin < first_frequency_bin ||
      last_frequency_bin + 12u >= spectrum_bins) {
    return SHDIGI_DECODER_INVALID_ARGUMENT;
  }
  frequency_count = last_frequency_bin - first_frequency_bin + 1u;

  fft_input = (ShDigiComplex *)calloc(fft_count, sizeof(*fft_input));
  fft_output = (ShDigiComplex *)malloc(fft_count * sizeof(*fft_output));
  roots = (ShDigiComplex *)malloc(fft_count * sizeof(*roots));
  power = (float *)malloc(
      (size_t)frame_count * spectrum_bins * sizeof(*power));
  peaks = (ShDigiSync8FrequencyPeak *)calloc(
      frequency_count, sizeof(*peaks));
  local_order = (ShDigiSync8FrequencyPeak *)malloc(
      frequency_count * sizeof(*local_order));
  wide_order = (ShDigiSync8FrequencyPeak *)malloc(
      frequency_count * sizeof(*wide_order));
  if (fft_input == NULL || fft_output == NULL || roots == NULL ||
      power == NULL || peaks == NULL || local_order == NULL ||
      wide_order == NULL) {
    status = SHDIGI_DECODER_OUT_OF_MEMORY;
    goto cleanup;
  }

  shdigi_fft_roots(roots, fft_count, 0);
  for (frame = 0u; frame < frame_count; ++frame) {
    const size_t sample_start = (size_t)frame * hop_samples;
    uint32_t index;
    memset(fft_input, 0, fft_count * sizeof(*fft_input));
    for (index = 0u; index < symbol_samples; ++index) {
      fft_input[index].real = samples[sample_start + index] / 300.0f;
    }
    shdigi_fft_mixed_recursive(
        fft_output,
        fft_input,
        1u,
        fft_count,
        fft_count,
        roots);
    for (index = 0u; index < spectrum_bins; ++index) {
      const ShDigiComplex value = fft_output[index];
      power[(size_t)frame * spectrum_bins + index] =
          value.real * value.real + value.imaginary * value.imaginary;
    }
  }

  for (frequency_offset = 0u;
       frequency_offset < frequency_count;
       ++frequency_offset) {
    ShDigiSync8FrequencyPeak *peak = &peaks[frequency_offset];
    const uint32_t frequency_bin = first_frequency_bin + frequency_offset;
    int32_t lag;
    peak->frequency_index = frequency_offset;
    peak->local_lag = INT32_MIN;
    peak->wide_lag = INT32_MIN;
    for (lag = -62; lag <= SHDIGI_SYNC8_MAXIMUM_LAG; ++lag) {
      const int32_t start_hops = lag + 12;
      const int64_t start_sample = (int64_t)start_hops * hop_samples;
      double expected_a = 0.0;
      double expected_b = 0.0;
      double expected_c = 0.0;
      double total_a = 0.0;
      double total_b = 0.0;
      double total_c = 0.0;
      double score;
      uint32_t costas_index;
      /* WSJT-X searches back to DT -2.5 s: a station that keys up early
         keeps two Costas arrays, and the missing symbols read as zero. */
      if ((start_sample < (int64_t)config->minimum_start_sample &&
           !(allow_early_start && config->minimum_start_sample == 0u)) ||
          start_sample > (int64_t)config->maximum_start_sample) {
        continue;
      }
      for (costas_index = 0u; costas_index < 7u; ++costas_index) {
        const int32_t first_frame = lag + 12 +
            (int32_t)(4u * costas_index) - 1;
        const int32_t middle_frame = first_frame + 144;
        const int32_t final_frame = first_frame + 288;
        uint32_t tone;
        if (first_frame >= 0 && first_frame < (int32_t)frame_count) {
          const float *row = power +
              (size_t)(uint32_t)first_frame * spectrum_bins;
          expected_a += row[frequency_bin + 2u * costas[costas_index]];
          for (tone = 0u; tone < 7u; ++tone) {
            total_a += row[frequency_bin + 2u * tone];
          }
        }
        if (middle_frame >= 0 && middle_frame < (int32_t)frame_count) {
          const float *row = power +
              (size_t)(uint32_t)middle_frame * spectrum_bins;
          expected_b += row[frequency_bin + 2u * costas[costas_index]];
          for (tone = 0u; tone < 7u; ++tone) {
            total_b += row[frequency_bin + 2u * tone];
          }
        }
        if (final_frame >= 0 && final_frame < (int32_t)frame_count) {
          const float *row = power +
              (size_t)(uint32_t)final_frame * spectrum_bins;
          expected_c += row[frequency_bin + 2u * costas[costas_index]];
          for (tone = 0u; tone < 7u; ++tone) {
            total_c += row[frequency_bin + 2u * tone];
          }
        }
      }
      {
        const double expected = expected_a + expected_b + expected_c;
        const double other =
            (total_a + total_b + total_c - expected) / 6.0;
        const double expected_bc = expected_b + expected_c;
        const double other_bc =
            (total_b + total_c - expected_bc) / 6.0;
        const double score_abc = other > DBL_MIN ? expected / other : 0.0;
        const double score_bc = other_bc > DBL_MIN
            ? expected_bc / other_bc
            : 0.0;
        score = score_abc > score_bc ? score_abc : score_bc;
      }
      if (score > peak->wide_score || peak->wide_lag == INT32_MIN) {
        peak->wide_score = (float)score;
        peak->wide_lag = lag;
      }
      if (lag >= -13 && lag <= 13 &&
          (score > peak->local_score || peak->local_lag == INT32_MIN)) {
        peak->local_score = (float)score;
        peak->local_lag = lag;
      }
    }
  }

  memcpy(local_order, peaks, frequency_count * sizeof(*local_order));
  memcpy(wide_order, peaks, frequency_count * sizeof(*wide_order));
  qsort(
      local_order,
      frequency_count,
      sizeof(*local_order),
      shdigi_compare_sync8_peak_ascending);
  qsort(
      wide_order,
      frequency_count,
      sizeof(*wide_order),
      shdigi_compare_sync8_wide_peak_ascending);
  percentile_rank = (uint32_t)lround(0.40 * frequency_count);
  if (percentile_rank < 1u) {
    status = SHDIGI_DECODER_NO_SYNC;
    goto cleanup;
  }
  if (percentile_rank > frequency_count) {
    percentile_rank = frequency_count;
  }
  local_base = local_order[percentile_rank - 1u].local_score;
  wide_base = wide_order[percentile_rank - 1u].wide_score;
  if (!(local_base > FLT_MIN) || !(wide_base > FLT_MIN)) {
    status = SHDIGI_DECODER_NO_SYNC;
    goto cleanup;
  }
  for (frequency_offset = 0u;
       frequency_offset < frequency_count;
       ++frequency_offset) {
    peaks[frequency_offset].local_score /= local_base;
    peaks[frequency_offset].wide_score /= wide_base;
  }
  memcpy(local_order, peaks, frequency_count * sizeof(*local_order));
  qsort(
      local_order,
      frequency_count,
      sizeof(*local_order),
      shdigi_compare_sync8_peak_ascending);

  for (frequency_offset = 0u;
       frequency_offset < frequency_count && frequency_offset < 1000u &&
           preliminary_count < 1000u;
       ++frequency_offset) {
    const ShDigiSync8FrequencyPeak *ordered =
        &local_order[frequency_count - 1u - frequency_offset];
    const ShDigiSync8FrequencyPeak *peak =
        &peaks[ordered->frequency_index];
    const float frequency =
        (first_frequency_bin + peak->frequency_index) * frequency_step_hz;
    if (peak->local_lag != INT32_MIN &&
        isfinite(peak->local_score) &&
        peak->local_score >= sync_minimum) {
      preliminary[preliminary_count].signed_start_sample =
          (peak->local_lag + 12) * (int32_t)hop_samples;
      preliminary[preliminary_count].start_sample =
          peak->local_lag + 12 < 0
              ? 0u
              : (uint32_t)(peak->local_lag + 12) * hop_samples;
      preliminary[preliminary_count].base_frequency_hz = frequency;
      preliminary[preliminary_count].score = peak->local_score;
      ++preliminary_count;
    }
    if (preliminary_count >= 1000u ||
        peak->wide_lag == peak->local_lag) {
      continue;
    }
    if (peak->wide_lag != INT32_MIN &&
        isfinite(peak->wide_score) &&
        peak->wide_score >= sync_minimum) {
      preliminary[preliminary_count].signed_start_sample =
          (peak->wide_lag + 12) * (int32_t)hop_samples;
      preliminary[preliminary_count].start_sample =
          peak->wide_lag + 12 < 0
              ? 0u
              : (uint32_t)(peak->wide_lag + 12) * hop_samples;
      preliminary[preliminary_count].base_frequency_hz = frequency;
      preliminary[preliminary_count].score = peak->wide_score;
      ++preliminary_count;
    }
  }

  for (frequency_offset = 0u;
       frequency_offset < preliminary_count;
       ++frequency_offset) {
    uint32_t earlier;
    if (preliminary[frequency_offset].score == 0.0f) {
      continue;
    }
    for (earlier = 0u; earlier < frequency_offset; ++earlier) {
      const int32_t time_difference =
          preliminary[frequency_offset].signed_start_sample -
          preliminary[earlier].signed_start_sample;
      const uint32_t time_distance = (uint32_t)(
          time_difference < 0 ? -time_difference : time_difference);
      if (preliminary[earlier].score != 0.0f &&
          fabsf(preliminary[frequency_offset].base_frequency_hz -
                preliminary[earlier].base_frequency_hz) < 4.0f &&
          time_distance < hop_samples) {
        if (preliminary[frequency_offset].score >=
            preliminary[earlier].score) {
          preliminary[earlier].score = 0.0f;
        } else {
          preliminary[frequency_offset].score = 0.0f;
          break;
        }
      }
    }
  }
  qsort(
      preliminary,
      preliminary_count,
      sizeof(preliminary[0]),
      shdigi_compare_sync8_candidate_descending);
  for (frequency_offset = 0u;
       frequency_offset < preliminary_count && output_count < candidate_capacity;
       ++frequency_offset) {
    if (preliminary[frequency_offset].score < sync_minimum) {
      break;
    }
    candidates[output_count++] = preliminary[frequency_offset];
  }
  *candidates_written = output_count;
  status = output_count == 0u ? SHDIGI_DECODER_NO_SYNC : SHDIGI_DECODER_OK;

cleanup:
  free(fft_input);
  free(fft_output);
  free(roots);
  free(power);
  free(peaks);
  free(local_order);
  free(wide_order);
  return status;
}

static void shdigi_free_ft8_downsample_context(
    ShDigiFT8DownsampleContext *context) {
  if (context != NULL) {
    free(context->spectrum);
    free(context->inverse_roots);
    free(context->work_input);
    free(context->work_output);
    memset(context, 0, sizeof(*context));
  }
}

static int32_t shdigi_build_ft8_downsample_context(
    const float *samples,
    size_t sample_count,
    ShDigiFT8DownsampleContext *context) {
  const uint32_t long_fft_count = 192000u;
  const uint32_t downsampled_count = 3200u;
  const uint32_t input_sample_count = 180000u;
  ShDigiComplex *input = NULL;
  ShDigiComplex *forward_roots = NULL;
  uint32_t index;

  if (samples == NULL || context == NULL) {
    return SHDIGI_DECODER_INVALID_ARGUMENT;
  }
  memset(context, 0, sizeof(*context));
  input = (ShDigiComplex *)calloc(long_fft_count, sizeof(*input));
  context->spectrum =
      (ShDigiComplex *)malloc(long_fft_count * sizeof(*context->spectrum));
  forward_roots =
      (ShDigiComplex *)malloc(long_fft_count * sizeof(*forward_roots));
  context->inverse_roots = (ShDigiComplex *)malloc(
      downsampled_count * sizeof(*context->inverse_roots));
  context->work_input = (ShDigiComplex *)malloc(
      downsampled_count * sizeof(*context->work_input));
  context->work_output = (ShDigiComplex *)malloc(
      downsampled_count * sizeof(*context->work_output));
  if (input == NULL || context->spectrum == NULL || forward_roots == NULL ||
      context->inverse_roots == NULL || context->work_input == NULL ||
      context->work_output == NULL) {
    free(input);
    free(forward_roots);
    shdigi_free_ft8_downsample_context(context);
    return SHDIGI_DECODER_OUT_OF_MEMORY;
  }
  for (index = 0u;
       index < input_sample_count && index < sample_count;
       ++index) {
    input[index].real = samples[index];
  }
  shdigi_fft_roots(forward_roots, long_fft_count, 0);
  shdigi_fft_mixed_recursive(
      context->spectrum,
      input,
      1u,
      long_fft_count,
      long_fft_count,
      forward_roots);
  shdigi_fft_roots(context->inverse_roots, downsampled_count, 1);
  free(input);
  free(forward_roots);
  return SHDIGI_DECODER_OK;
}

static int32_t shdigi_ft8_downsample(
    ShDigiFT8DownsampleContext *context,
    float base_frequency_hz,
    ShDigiComplex output[3200]) {
  const uint32_t long_fft_count = 192000u;
  const uint32_t downsampled_count = 3200u;
  const double bin_spacing_hz = 12000.0 / long_fft_count;
  const double baud = 6.25;
  const int32_t center_bin = (int32_t)lround(base_frequency_hz / bin_spacing_hz);
  int32_t bottom_bin =
      (int32_t)lround((base_frequency_hz - 1.5 * baud) / bin_spacing_hz);
  int32_t top_bin =
      (int32_t)lround((base_frequency_hz + 8.5 * baud) / bin_spacing_hz);
  uint32_t copied_count = 0u;
  uint32_t index;
  const float scale = 1.0f /
      sqrtf((float)long_fft_count * (float)downsampled_count);

  if (context == NULL || context->spectrum == NULL || output == NULL) {
    return SHDIGI_DECODER_INVALID_ARGUMENT;
  }
  if (bottom_bin < 1) {
    bottom_bin = 1;
  }
  if (top_bin > (int32_t)(long_fft_count / 2u)) {
    top_bin = (int32_t)(long_fft_count / 2u);
  }
  memset(
      context->work_input,
      0,
      downsampled_count * sizeof(*context->work_input));
  for (index = (uint32_t)bottom_bin;
       index <= (uint32_t)top_bin && copied_count < downsampled_count;
       ++index) {
    context->work_input[copied_count++] = context->spectrum[index];
  }
  if (copied_count <= 201u || center_bin < bottom_bin) {
    return SHDIGI_DECODER_NO_SIGNAL;
  }
  for (index = 0u; index <= 100u; ++index) {
    const float taper =
        0.5f * (1.0f + cosf((float)index * (float)M_PI / 100.0f));
    context->work_input[index].real *=
        0.5f * (1.0f - cosf((float)index * (float)M_PI / 100.0f));
    context->work_input[index].imaginary *=
        0.5f * (1.0f - cosf((float)index * (float)M_PI / 100.0f));
    context->work_input[copied_count - 101u + index].real *= taper;
    context->work_input[copied_count - 101u + index].imaginary *= taper;
  }
  {
    const uint32_t shift = (uint32_t)(center_bin - bottom_bin);
    for (index = 0u; index < downsampled_count; ++index) {
      context->work_output[index] =
          context->work_input[(index + shift) % downsampled_count];
    }
  }
  shdigi_fft_mixed_recursive(
      context->work_input,
      context->work_output,
      1u,
      downsampled_count,
      downsampled_count,
      context->inverse_roots);
  for (index = 0u; index < downsampled_count; ++index) {
    output[index].real = context->work_input[index].real * scale;
    output[index].imaginary = context->work_input[index].imaginary * scale;
  }
  return SHDIGI_DECODER_OK;
}

static void shdigi_free_spectrogram(ShDigiSpectrogram *spectrogram) {
  if (spectrogram != NULL) {
    free(spectrogram->power);
    memset(spectrogram, 0, sizeof(*spectrogram));
  }
}

static int32_t shdigi_build_spectrogram(
    const float *samples,
    size_t sample_count,
    const ShDigiModeDefinition *definition,
    uint32_t first_start_sample,
    uint32_t last_start_sample,
    uint32_t hop_samples,
    ShDigiSpectrogram *spectrogram) {
  const uint32_t edge = definition->symbol_samples / 8u;
  const uint32_t useful_samples = definition->symbol_samples - 2u * edge;
  const uint32_t fft_size =
      definition->mode == SHDIGI_DECODER_MODE_FT8 ? 4096u : 2048u;
  const uint32_t start_span = last_start_sample - first_start_sample;
  const uint32_t candidate_frame_count = start_span / hop_samples + 1u;
  const uint32_t symbol_hops = definition->symbol_samples / hop_samples;
  const uint32_t frame_count =
      candidate_frame_count + definition->last_sync_symbol * symbol_hops;
  float *real = NULL;
  float *imaginary = NULL;
  uint32_t frame;

  memset(spectrogram, 0, sizeof(*spectrogram));
  spectrogram->fft_size = fft_size;
  spectrogram->bin_count = fft_size / 2u + 1u;
  spectrogram->frame_count = frame_count;
  spectrogram->hop_samples = hop_samples;
  spectrogram->first_start_sample = first_start_sample;
  if ((size_t)frame_count > SIZE_MAX / spectrogram->bin_count ||
      (size_t)frame_count * spectrogram->bin_count > SIZE_MAX / sizeof(float)) {
    return SHDIGI_DECODER_OUT_OF_MEMORY;
  }
  spectrogram->power = (float *)malloc(
      (size_t)frame_count * spectrogram->bin_count * sizeof(float));
  real = (float *)malloc((size_t)fft_size * sizeof(float));
  imaginary = (float *)malloc((size_t)fft_size * sizeof(float));
  if (spectrogram->power == NULL || real == NULL || imaginary == NULL) {
    free(real);
    free(imaginary);
    shdigi_free_spectrogram(spectrogram);
    return SHDIGI_DECODER_OUT_OF_MEMORY;
  }

  for (frame = 0u; frame < frame_count; ++frame) {
    const size_t window_start =
        (size_t)first_start_sample + (size_t)frame * hop_samples + edge;
    uint32_t index;
    memset(real, 0, (size_t)fft_size * sizeof(float));
    memset(imaginary, 0, (size_t)fft_size * sizeof(float));
    if (window_start + useful_samples > sample_count) {
      free(real);
      free(imaginary);
      shdigi_free_spectrogram(spectrogram);
      return SHDIGI_DECODER_BUFFER_TOO_SHORT;
    }
    for (index = 0u; index < useful_samples; ++index) {
      const double window = useful_samples <= 1u
          ? 1.0
          : 0.5 - 0.5 * cos(
              2.0 * M_PI * index / (double)(useful_samples - 1u));
      real[index] = (float)(samples[window_start + index] * window);
    }
    shdigi_fft(real, imaginary, fft_size);
    for (index = 0u; index < spectrogram->bin_count; ++index) {
      spectrogram->power[(size_t)frame * spectrogram->bin_count + index] =
          real[index] * real[index] + imaginary[index] * imaginary[index];
    }
  }

  free(real);
  free(imaginary);
  return SHDIGI_DECODER_OK;
}

static double shdigi_spectral_power(
    const ShDigiSpectrogram *spectrogram,
    uint32_t frame,
    double frequency_hz,
    uint32_t sample_rate) {
  const double bin = frequency_hz * spectrogram->fft_size / sample_rate;
  const uint32_t lower = (uint32_t)floor(bin);
  const double fraction = bin - lower;
  const float *row;
  if (frame >= spectrogram->frame_count ||
      lower + 1u >= spectrogram->bin_count) {
    return 0.0;
  }
  row = spectrogram->power + (size_t)frame * spectrogram->bin_count;
  return (1.0 - fraction) * row[lower] + fraction * row[lower + 1u];
}

static double shdigi_coarse_pattern_score(
    const ShDigiSpectrogram *spectrogram,
    uint32_t candidate_frame,
    uint32_t sample_rate,
    const ShDigiModeDefinition *definition,
    double base_frequency_hz) {
  const uint32_t symbol_hops =
      definition->symbol_samples / spectrogram->hop_samples;
  const double random_fraction = 1.0 / definition->tone_count;
  double score = 0.0;
  uint32_t sync_index;

  if (definition->mode == SHDIGI_DECODER_MODE_FT8) {
    double group_scores[3];
    double combined_score = 0.0;
    double lowest_score;
    uint32_t group;
    /* FT8 repeats its Costas sequence three times.  Score each copy
       independently, then retain the best two.  This rejects a coincidence
       in one seven-symbol block while avoiding the penalty from a genuinely
       present signal whose remaining block is faded or overlapped. */
    for (group = 0u; group < 3u; ++group) {
      double group_score = 0.0;
      for (sync_index = 0u; sync_index < 7u; ++sync_index) {
        const uint32_t repeated_sync_index = sync_index + group * 7u;
        const uint32_t frame = candidate_frame +
            definition->sync_positions[repeated_sync_index] * symbol_hops;
        double expected_power = 0.0;
        double total_power = 0.0;
        uint32_t tone;
        for (tone = 0u; tone < definition->tone_count; ++tone) {
          const double power = shdigi_spectral_power(
              spectrogram,
              frame,
              base_frequency_hz + tone * definition->tone_spacing_hz,
              sample_rate);
          total_power += power;
          if (tone == definition->sync_tones[repeated_sync_index]) {
            expected_power += power;
          }
        }
        if (total_power > DBL_MIN) {
          group_score += shdigi_clamp_unit(
              (expected_power / total_power - random_fraction) /
              (1.0 - random_fraction));
        }
      }
      group_scores[group] = group_score / 7.0;
      combined_score += group_scores[group];
    }
    lowest_score = group_scores[0];
    for (group = 1u; group < 3u; ++group) {
      if (group_scores[group] < lowest_score) {
        lowest_score = group_scores[group];
      }
    }
    return (combined_score - lowest_score) / 2.0;
  }

  for (sync_index = 0u;
       sync_index < definition->sync_symbol_count;
       ++sync_index) {
    const uint32_t frame = candidate_frame +
        definition->sync_positions[sync_index] * symbol_hops;
    double expected_power = 0.0;
    double total_power = 0.0;
    uint32_t tone;
    for (tone = 0u; tone < definition->tone_count; ++tone) {
      const double power = shdigi_spectral_power(
          spectrogram,
          frame,
          base_frequency_hz + tone * definition->tone_spacing_hz,
          sample_rate);
      total_power += power;
      if (tone == definition->sync_tones[sync_index]) {
        expected_power = power;
      }
    }
    if (total_power > DBL_MIN) {
      score += shdigi_clamp_unit(
          (expected_power / total_power - random_fraction) /
          (1.0 - random_fraction));
    }
  }
  return score / definition->sync_symbol_count;
}

static int shdigi_compare_raw_candidates(const void *left, const void *right) {
  const ShDigiRawCandidate *a = (const ShDigiRawCandidate *)left;
  const ShDigiRawCandidate *b = (const ShDigiRawCandidate *)right;
  if (a->score < b->score) {
    return 1;
  }
  if (a->score > b->score) {
    return -1;
  }
  return 0;
}

static double shdigi_estimate_drift(
    const float *samples,
    uint32_t sample_rate,
    uint32_t frame_start_sample,
    const ShDigiModeDefinition *definition,
    double approximate_base_frequency_hz,
    double *base_at_frame_start_hz) {
  const uint32_t group_count =
      definition->mode == SHDIGI_DECODER_MODE_FT8 ? 3u : 4u;
  const uint32_t symbols_per_group = definition->sync_symbol_count / group_count;
  double times[4];
  double frequencies[4];
  double time_mean = 0.0;
  double frequency_mean = 0.0;
  double numerator = 0.0;
  double denominator = 0.0;
  uint32_t group;

  for (group = 0u; group < group_count; ++group) {
    const uint32_t first_sync = group * symbols_per_group;
    const uint32_t first_symbol = definition->sync_positions[first_sync];
    const uint32_t last_symbol =
        definition->sync_positions[first_sync + symbols_per_group - 1u];
    const double midpoint_symbol = 0.5 * (first_symbol + last_symbol + 1u);
    const double search_step = definition->tone_spacing_hz / 8.0;
    double offset;
    double best_score = -1.0;
    double best_frequency = approximate_base_frequency_hz;
    times[group] = midpoint_symbol * definition->symbol_samples / sample_rate;
    for (offset = -definition->tone_spacing_hz;
         offset <= definition->tone_spacing_hz + 0.0001;
         offset += search_step) {
      const double frequency = approximate_base_frequency_hz + offset;
      const double score = shdigi_direct_pattern_score(
          samples,
          sample_rate,
          frame_start_sample,
          definition,
          frequency,
          0.0,
          first_sync,
          symbols_per_group);
      if (score > best_score) {
        best_score = score;
        best_frequency = frequency;
      }
    }
    frequencies[group] = best_frequency;
    time_mean += times[group];
    frequency_mean += frequencies[group];
  }

  time_mean /= group_count;
  frequency_mean /= group_count;
  for (group = 0u; group < group_count; ++group) {
    numerator += (times[group] - time_mean) *
                 (frequencies[group] - frequency_mean);
    denominator += (times[group] - time_mean) * (times[group] - time_mean);
  }
  {
    const double drift = denominator <= DBL_MIN ? 0.0 : numerator / denominator;
    *base_at_frame_start_hz = frequency_mean - drift * time_mean;
    return drift;
  }
}

static void shdigi_refine_candidate(
    const float *samples,
    const ShDigiSearchConfig *config,
    const ShDigiModeDefinition *definition,
    uint32_t coarse_start_sample,
    double coarse_frequency_hz,
    float coarse_score,
    ShDigiSignalCandidate *candidate) {
  const uint32_t coarse_time_step = config->time_step_samples == 0u
      ? definition->symbol_samples / 8u
      : config->time_step_samples;
  const uint32_t fine_time_step = coarse_time_step < 4u
      ? 1u
      : coarse_time_step / 4u;
  const double coarse_frequency_step = config->frequency_step_hz <= 0.0f
      ? definition->tone_spacing_hz / 4.0
      : config->frequency_step_hz;
  const double fine_frequency_step = coarse_frequency_step / 4.0;
  double best_score = -1.0;
  double best_frequency = coarse_frequency_hz;
  uint32_t best_start = coarse_start_sample;
  int32_t time_offset;

  for (time_offset = -(int32_t)coarse_time_step;
       time_offset <= (int32_t)coarse_time_step;
       time_offset += (int32_t)fine_time_step) {
    const int64_t signed_start = (int64_t)coarse_start_sample + time_offset;
    int32_t frequency_index;
    if (signed_start < 0 ||
        signed_start < (int64_t)config->minimum_start_sample) {
      continue;
    }
    if (config->maximum_start_sample != 0u &&
        signed_start > (int64_t)config->maximum_start_sample) {
      continue;
    }
    for (frequency_index = -4; frequency_index <= 4; ++frequency_index) {
      const double frequency = coarse_frequency_hz +
          frequency_index * fine_frequency_step;
      const double score = shdigi_direct_pattern_score(
          samples,
          config->sample_rate,
          (uint32_t)signed_start,
          definition,
          frequency,
          0.0,
          0u,
          definition->sync_symbol_count);
      if (score > best_score) {
        best_score = score;
        best_frequency = frequency;
        best_start = (uint32_t)signed_start;
      }
    }
  }

  memset(candidate, 0, sizeof(*candidate));
  candidate->struct_size = (uint32_t)sizeof(*candidate);
  candidate->abi_version = SHDIGI_DECODER_ABI_VERSION;
  candidate->mode = config->mode;
  candidate->status = SHDIGI_DECODER_OK;
  candidate->sample_rate = config->sample_rate;
  candidate->frame_start_sample = best_start;
  candidate->sync_symbols_tested = definition->sync_symbol_count;
  candidate->coarse_start_sample = coarse_start_sample;
  candidate->time_offset_seconds = (float)best_start / config->sample_rate;
  candidate->coarse_sync_score = coarse_score;
  candidate->drift_hz_per_second = (float)shdigi_estimate_drift(
      samples,
      config->sample_rate,
      best_start,
      definition,
      best_frequency,
      &best_frequency);
  candidate->base_frequency_hz = (float)best_frequency;
  candidate->center_frequency_hz = (float)(
      best_frequency + 0.5 * (definition->tone_count - 1u) *
      definition->tone_spacing_hz);
  candidate->sync_score = (float)shdigi_direct_pattern_score(
      samples,
      config->sample_rate,
      best_start,
      definition,
      best_frequency,
      candidate->drift_hz_per_second,
      0u,
      definition->sync_symbol_count);
}

uint32_t shdigi_decoder_abi_version(void) {
  return SHDIGI_DECODER_ABI_VERSION;
}

int32_t shdigi_decoder_default_config(
    int32_t mode,
    ShDigiDecoderConfig *config) {
  ShDigiModeDefinition definition;
  if (config == NULL) {
    return SHDIGI_DECODER_INVALID_ARGUMENT;
  }
  if (!shdigi_mode_definition(mode, &definition)) {
    return SHDIGI_DECODER_UNSUPPORTED_MODE;
  }

  memset(config, 0, sizeof(*config));
  config->struct_size = (uint32_t)sizeof(*config);
  config->abi_version = SHDIGI_DECODER_ABI_VERSION;
  config->mode = mode;
  config->sample_rate = SHDIGI_REQUIRED_SAMPLE_RATE;
  config->minimum_frequency_hz = SHDIGI_DEFAULT_MIN_FREQUENCY_HZ;
  config->maximum_frequency_hz = SHDIGI_DEFAULT_MAX_FREQUENCY_HZ;
  config->minimum_sync_score = shdigi_default_min_sync_score(mode);
  return SHDIGI_DECODER_OK;
}

int32_t shdigi_decoder_default_search_config(
    int32_t mode,
    ShDigiSearchConfig *config) {
  ShDigiModeDefinition definition;
  if (config == NULL) {
    return SHDIGI_DECODER_INVALID_ARGUMENT;
  }
  if (!shdigi_mode_definition(mode, &definition)) {
    return SHDIGI_DECODER_UNSUPPORTED_MODE;
  }

  memset(config, 0, sizeof(*config));
  config->struct_size = (uint32_t)sizeof(*config);
  config->abi_version = SHDIGI_DECODER_ABI_VERSION;
  config->mode = mode;
  config->sample_rate = SHDIGI_REQUIRED_SAMPLE_RATE;
  config->minimum_frequency_hz = SHDIGI_DEFAULT_MIN_FREQUENCY_HZ;
  config->maximum_frequency_hz = SHDIGI_DEFAULT_MAX_FREQUENCY_HZ;
  config->time_step_samples = definition.symbol_samples / 8u;
  config->frequency_step_hz = definition.tone_spacing_hz / 4.0f;
  config->minimum_sync_score = shdigi_default_min_sync_score(mode);
  config->maximum_candidates = 16u;
  return SHDIGI_DECODER_OK;
}

static int shdigi_compare_signal_candidates(
    const void *left,
    const void *right) {
  const ShDigiSignalCandidate *a = (const ShDigiSignalCandidate *)left;
  const ShDigiSignalCandidate *b = (const ShDigiSignalCandidate *)right;
  if (a->sync_score < b->sync_score) {
    return 1;
  }
  if (a->sync_score > b->sync_score) {
    return -1;
  }
  return 0;
}

static int32_t shdigi_append_ft8_sync8_fallbacks(
    const float *samples,
    size_t sample_count,
    const ShDigiSearchConfig *config,
    ShDigiSignalCandidate *candidates,
    uint32_t primary_count,
    uint32_t *candidate_count) {
  ShDigiSearchConfig effective = *config;
  ShDigiModeDefinition definition;
  ShDigiSync8Candidate coarse[1000];
  ShDigiSignalCandidate fallback[SHDIGI_SYNC8_REFINEMENT_CANDIDATES];
  uint32_t coarse_count = 0u;
  uint32_t fallback_count = 0u;
  uint32_t coarse_index;
  uint32_t append_count;
  int32_t status;

  if (candidate_count == NULL ||
      !shdigi_mode_definition(SHDIGI_DECODER_MODE_FT8, &definition)) {
    return SHDIGI_DECODER_INVALID_ARGUMENT;
  }
  if (effective.maximum_start_sample == 0u) {
    effective.maximum_start_sample = (uint32_t)(sample_count -
        ((size_t)definition.last_sync_symbol + 1u) *
            definition.symbol_samples);
  }
  status = shdigi_ft8_sync8_candidates(
      samples,
      sample_count,
      &effective,
      coarse,
      (uint32_t)(sizeof(coarse) / sizeof(coarse[0])),
      &coarse_count,
      0);
  if (status == SHDIGI_DECODER_NO_SYNC) {
    return SHDIGI_DECODER_OK;
  }
  if (status != SHDIGI_DECODER_OK) {
    return status;
  }

  for (coarse_index = 0u;
       coarse_index < coarse_count &&
           coarse_index < SHDIGI_SYNC8_REFINEMENT_CANDIDATES;
       ++coarse_index) {
    ShDigiSignalCandidate refined;
    uint32_t existing_index;
    int duplicate = 0;
    shdigi_refine_candidate(
        samples,
        &effective,
        &definition,
        coarse[coarse_index].start_sample,
        coarse[coarse_index].base_frequency_hz,
        coarse[coarse_index].score,
        &refined);
    if (refined.sync_score < effective.minimum_sync_score) {
      continue;
    }
    for (existing_index = 0u;
         existing_index < primary_count;
         ++existing_index) {
      const uint32_t time_distance = refined.frame_start_sample >
              candidates[existing_index].frame_start_sample
          ? refined.frame_start_sample -
                candidates[existing_index].frame_start_sample
          : candidates[existing_index].frame_start_sample -
                refined.frame_start_sample;
      const double frequency_distance = fabs(
          refined.base_frequency_hz - candidates[existing_index].base_frequency_hz);
      if (time_distance <= definition.symbol_samples / 2u &&
          frequency_distance <= definition.tone_spacing_hz) {
        duplicate = 1;
        break;
      }
    }
    for (existing_index = 0u;
         existing_index < fallback_count && !duplicate;
         ++existing_index) {
      const uint32_t time_distance = refined.frame_start_sample >
              fallback[existing_index].frame_start_sample
          ? refined.frame_start_sample - fallback[existing_index].frame_start_sample
          : fallback[existing_index].frame_start_sample - refined.frame_start_sample;
      const double frequency_distance = fabs(
          refined.base_frequency_hz - fallback[existing_index].base_frequency_hz);
      if (time_distance <= definition.symbol_samples / 2u &&
          frequency_distance <= definition.tone_spacing_hz) {
        duplicate = 1;
      }
    }
    if (!duplicate) {
      fallback[fallback_count++] = refined;
    }
  }
  qsort(
      fallback,
      fallback_count,
      sizeof(fallback[0]),
      shdigi_compare_signal_candidates);
  append_count = SHDIGI_MAX_SEARCH_CANDIDATES - primary_count;
  if (append_count > SHDIGI_SYNC8_FALLBACK_CANDIDATES) {
    append_count = SHDIGI_SYNC8_FALLBACK_CANDIDATES;
  }
  if (append_count > fallback_count) {
    append_count = fallback_count;
  }
  if (append_count > 0u) {
    memcpy(
        candidates + primary_count,
        fallback,
        append_count * sizeof(fallback[0]));
  }
  *candidate_count = primary_count + append_count;
  return SHDIGI_DECODER_OK;
}

static int32_t shdigi_decoder_search_f32_internal(
    const float *samples,
    size_t sample_count,
    const ShDigiSearchConfig *config,
    ShDigiSignalCandidate *candidates,
    size_t candidate_capacity,
    size_t candidate_stride_bytes,
    uint32_t *candidates_written,
    uint32_t refinement_candidate_limit) {
  ShDigiModeDefinition definition;
  ShDigiSearchConfig effective;
  ShDigiSpectrogram spectrogram;
  ShDigiRawCandidate *raw_candidates = NULL;
  ShDigiSignalCandidate refined[SHDIGI_MAX_SEARCH_CANDIDATES];
  float *score_grid = NULL;
  size_t grid_count;
  size_t index;
  double sum_squares = 0.0;
  uint32_t latest_start;
  uint32_t time_count;
  uint32_t frequency_count;
  uint32_t raw_count = 0u;
  uint32_t accepted_count = 0u;
  int32_t status;

  if (candidates_written != NULL) {
    *candidates_written = 0u;
  }
  if (samples == NULL || config == NULL || candidates == NULL ||
      candidates_written == NULL || candidate_capacity == 0u ||
      candidate_stride_bytes < sizeof(ShDigiSignalCandidate) ||
      config->struct_size < sizeof(*config) ||
      config->abi_version != SHDIGI_DECODER_ABI_VERSION) {
    return SHDIGI_DECODER_INVALID_ARGUMENT;
  }
  if (!shdigi_mode_definition(config->mode, &definition)) {
    return SHDIGI_DECODER_UNSUPPORTED_MODE;
  }
  if (config->sample_rate != SHDIGI_REQUIRED_SAMPLE_RATE) {
    return SHDIGI_DECODER_UNSUPPORTED_SAMPLE_RATE;
  }

  effective = *config;
  if (effective.time_step_samples == 0u) {
    effective.time_step_samples = definition.symbol_samples / 8u;
  }
  if (effective.frequency_step_hz <= 0.0f) {
    effective.frequency_step_hz = definition.tone_spacing_hz / 4.0f;
  }
  if (!isfinite(effective.minimum_frequency_hz) ||
      !isfinite(effective.maximum_frequency_hz) ||
      !isfinite(effective.frequency_step_hz) ||
      !isfinite(effective.minimum_sync_score) ||
      effective.minimum_frequency_hz < 0.0f ||
      effective.maximum_frequency_hz <= effective.minimum_frequency_hz ||
      effective.frequency_step_hz <= 0.0f ||
      effective.minimum_sync_score < 0.0f ||
      effective.minimum_sync_score > 1.0f ||
      effective.maximum_candidates == 0u ||
      effective.maximum_candidates > SHDIGI_MAX_SEARCH_CANDIDATES ||
      definition.symbol_samples % effective.time_step_samples != 0u ||
      effective.maximum_frequency_hz +
              (definition.tone_count - 1u) * definition.tone_spacing_hz >=
          effective.sample_rate * 0.5f) {
    return SHDIGI_DECODER_INVALID_ARGUMENT;
  }

  if (sample_count <
      ((size_t)definition.last_sync_symbol + 1u) * definition.symbol_samples) {
    return SHDIGI_DECODER_BUFFER_TOO_SHORT;
  }
  latest_start = (uint32_t)(sample_count -
      ((size_t)definition.last_sync_symbol + 1u) * definition.symbol_samples);
  if (effective.maximum_start_sample == 0u) {
    effective.maximum_start_sample = latest_start;
  } else if (effective.maximum_start_sample > latest_start) {
    return SHDIGI_DECODER_BUFFER_TOO_SHORT;
  }
  if (effective.minimum_start_sample > effective.maximum_start_sample) {
    return SHDIGI_DECODER_INVALID_ARGUMENT;
  }

  for (index = 0u; index < sample_count; ++index) {
    const double value = samples[index];
    if (!isfinite(value)) {
      return SHDIGI_DECODER_NONFINITE_SAMPLE;
    }
    sum_squares += value * value;
  }
  if (sqrt(sum_squares / sample_count) < SHDIGI_MINIMUM_RMS) {
    return SHDIGI_DECODER_NO_SIGNAL;
  }

  time_count =
      (effective.maximum_start_sample - effective.minimum_start_sample) /
      effective.time_step_samples + 1u;
  frequency_count = (uint32_t)floor(
      (effective.maximum_frequency_hz - effective.minimum_frequency_hz) /
      effective.frequency_step_hz) + 1u;
  if ((size_t)time_count > SIZE_MAX / frequency_count) {
    return SHDIGI_DECODER_OUT_OF_MEMORY;
  }
  grid_count = (size_t)time_count * frequency_count;
  if (grid_count > SIZE_MAX / sizeof(float) ||
      grid_count > SIZE_MAX / sizeof(ShDigiRawCandidate)) {
    return SHDIGI_DECODER_OUT_OF_MEMORY;
  }
  score_grid = (float *)malloc(grid_count * sizeof(float));
  raw_candidates = (ShDigiRawCandidate *)malloc(
      grid_count * sizeof(ShDigiRawCandidate));
  if (score_grid == NULL || raw_candidates == NULL) {
    free(score_grid);
    free(raw_candidates);
    return SHDIGI_DECODER_OUT_OF_MEMORY;
  }

  status = shdigi_build_spectrogram(
      samples,
      sample_count,
      &definition,
      effective.minimum_start_sample,
      effective.minimum_start_sample +
          (time_count - 1u) * effective.time_step_samples,
      effective.time_step_samples,
      &spectrogram);
  if (status != SHDIGI_DECODER_OK) {
    free(score_grid);
    free(raw_candidates);
    return status;
  }

  {
    uint32_t time_index;
    for (time_index = 0u; time_index < time_count; ++time_index) {
      uint32_t frequency_index;
      for (frequency_index = 0u;
           frequency_index < frequency_count;
           ++frequency_index) {
        const double frequency = effective.minimum_frequency_hz +
            frequency_index * effective.frequency_step_hz;
        score_grid[(size_t)time_index * frequency_count + frequency_index] =
            (float)shdigi_coarse_pattern_score(
                &spectrogram,
                time_index,
                effective.sample_rate,
                &definition,
                frequency);
      }
    }
  }
  /* Keep only local maxima in the two-dimensional acquisition surface. */
  {
    const float coarse_sync_gate = 0.75f * effective.minimum_sync_score;
    uint32_t time_index;
    for (time_index = 0u; time_index < time_count; ++time_index) {
      uint32_t frequency_index;
      for (frequency_index = 0u;
           frequency_index < frequency_count;
           ++frequency_index) {
        const float score =
            score_grid[(size_t)time_index * frequency_count + frequency_index];
        int is_maximum = score >= coarse_sync_gate;
        int32_t time_delta;
        if (!is_maximum) {
          continue;
        }
        for (time_delta = -1; time_delta <= 1 && is_maximum; ++time_delta) {
          int32_t frequency_delta;
          const int32_t neighbor_time = (int32_t)time_index + time_delta;
          if (neighbor_time < 0 || neighbor_time >= (int32_t)time_count) {
            continue;
          }
          for (frequency_delta = -1; frequency_delta <= 1; ++frequency_delta) {
            const int32_t neighbor_frequency =
                (int32_t)frequency_index + frequency_delta;
            if ((time_delta == 0 && frequency_delta == 0) ||
                neighbor_frequency < 0 ||
                neighbor_frequency >= (int32_t)frequency_count) {
              continue;
            }
            if (score_grid[(size_t)neighbor_time * frequency_count +
                           (uint32_t)neighbor_frequency] > score) {
              is_maximum = 0;
              break;
            }
          }
        }
        if (is_maximum) {
          raw_candidates[raw_count].start_sample =
              effective.minimum_start_sample +
              time_index * effective.time_step_samples;
          raw_candidates[raw_count].base_frequency_hz =
              effective.minimum_frequency_hz +
              frequency_index * effective.frequency_step_hz;
          raw_candidates[raw_count].score = score;
          ++raw_count;
        }
      }
    }
  }

  qsort(
      raw_candidates,
      raw_count,
      sizeof(ShDigiRawCandidate),
      shdigi_compare_raw_candidates);

  {
    const uint32_t output_limit = (uint32_t)(
        candidate_capacity < effective.maximum_candidates
            ? candidate_capacity
            : effective.maximum_candidates);
    uint32_t raw_index;
    /* Coarse-score order is not identical to the final direct sync score.
       Refine a bounded oversampled pool before truncating so early mediocre
       peaks cannot hide later candidates that refine well.  FT4 refinement is
       shorter and needs the wider pool to avoid threshold-dependent results. */
    const uint32_t refinement_factor =
        definition.mode != SHDIGI_DECODER_MODE_FT8 ? 4u : 2u;
    const uint32_t bounded_refinement_candidate_limit =
        refinement_candidate_limit > 0u &&
                refinement_candidate_limit < output_limit
            ? refinement_candidate_limit
            : output_limit;
    const uint32_t requested_refinement_limit =
        bounded_refinement_candidate_limit * refinement_factor;
    const uint32_t coarse_limit = raw_count < requested_refinement_limit
        ? raw_count
        : requested_refinement_limit;
    for (raw_index = 0u;
         raw_index < coarse_limit;
         ++raw_index) {
      ShDigiSignalCandidate candidate;
      uint32_t accepted_index;
      int duplicate = 0;
      shdigi_refine_candidate(
          samples,
          &effective,
          &definition,
          raw_candidates[raw_index].start_sample,
          raw_candidates[raw_index].base_frequency_hz,
          raw_candidates[raw_index].score,
          &candidate);
      if (candidate.sync_score < effective.minimum_sync_score) {
        continue;
      }
      for (accepted_index = 0u;
           accepted_index < accepted_count;
           ++accepted_index) {
        const uint32_t time_distance = candidate.frame_start_sample >
                refined[accepted_index].frame_start_sample
            ? candidate.frame_start_sample -
                  refined[accepted_index].frame_start_sample
            : refined[accepted_index].frame_start_sample -
                  candidate.frame_start_sample;
        const double frequency_distance = fabs(
            candidate.base_frequency_hz -
            refined[accepted_index].base_frequency_hz);
        if (time_distance <= definition.symbol_samples / 2u &&
            frequency_distance <= definition.tone_spacing_hz) {
          duplicate = 1;
          break;
        }
      }
      if (!duplicate) {
        if (accepted_count < SHDIGI_MAX_SEARCH_CANDIDATES) {
          refined[accepted_count++] = candidate;
        } else {
          uint32_t weakest_index = 0u;
          for (accepted_index = 1u;
               accepted_index < accepted_count;
               ++accepted_index) {
            if (refined[accepted_index].sync_score <
                refined[weakest_index].sync_score) {
              weakest_index = accepted_index;
            }
          }
          if (candidate.sync_score > refined[weakest_index].sync_score) {
            refined[weakest_index] = candidate;
          }
        }
      }
    }

    qsort(
        refined,
        accepted_count,
        sizeof(ShDigiSignalCandidate),
        shdigi_compare_signal_candidates);
    if (accepted_count > output_limit) {
      accepted_count = output_limit;
    }
  }

  for (index = 0u; index < accepted_count; ++index) {
    ShDigiSignalCandidate *destination = (ShDigiSignalCandidate *)(
        (uint8_t *)candidates + index * candidate_stride_bytes);
    *destination = refined[index];
  }
  *candidates_written = accepted_count;
  shdigi_free_spectrogram(&spectrogram);
  free(score_grid);
  free(raw_candidates);
  return accepted_count == 0u ? SHDIGI_DECODER_NO_SYNC : SHDIGI_DECODER_OK;
}

int32_t shdigi_decoder_search_f32(
    const float *samples,
    size_t sample_count,
    const ShDigiSearchConfig *config,
    ShDigiSignalCandidate *candidates,
    size_t candidate_capacity,
    size_t candidate_stride_bytes,
    uint32_t *candidates_written) {
  return shdigi_decoder_search_f32_internal(
      samples,
      sample_count,
      config,
      candidates,
      candidate_capacity,
      candidate_stride_bytes,
      candidates_written,
      0u);
}

int32_t shdigi_decoder_analyze_f32(
    const float *samples,
    size_t sample_count,
    const ShDigiDecoderConfig *config,
    ShDigiSignalAnalysis *analysis) {
  ShDigiModeDefinition definition;
  size_t required_samples;
  size_t index;
  double sum = 0.0;
  double sum_squares = 0.0;
  double peak = 0.0;
  double best_score = -1.0;
  double best_base_frequency_hz = 0.0;
  double candidate_frequency_hz;
  double frequency_step_hz;
  uint32_t analysis_size;

  if (analysis == NULL) {
    return SHDIGI_DECODER_INVALID_ARGUMENT;
  }
  analysis_size = analysis->struct_size;
  if (analysis_size < sizeof(*analysis)) {
    return SHDIGI_DECODER_INVALID_ARGUMENT;
  }
  shdigi_clear_analysis(config, sample_count, analysis);

  if (samples == NULL || config == NULL ||
      config->struct_size < sizeof(*config) ||
      config->abi_version != SHDIGI_DECODER_ABI_VERSION) {
    analysis->status = SHDIGI_DECODER_INVALID_ARGUMENT;
    return analysis->status;
  }
  if (!shdigi_mode_definition(config->mode, &definition)) {
    analysis->status = SHDIGI_DECODER_UNSUPPORTED_MODE;
    return analysis->status;
  }
  if (config->sample_rate != SHDIGI_REQUIRED_SAMPLE_RATE) {
    analysis->status = SHDIGI_DECODER_UNSUPPORTED_SAMPLE_RATE;
    return analysis->status;
  }
  if (!isfinite(config->minimum_frequency_hz) ||
      !isfinite(config->maximum_frequency_hz) ||
      !isfinite(config->minimum_sync_score) ||
      config->minimum_frequency_hz < 0.0f ||
      config->maximum_frequency_hz <= config->minimum_frequency_hz ||
      config->maximum_frequency_hz +
              ((definition.tone_count - 1u) * definition.tone_spacing_hz) >=
          ((float)config->sample_rate * 0.5f)) {
    analysis->status = SHDIGI_DECODER_INVALID_ARGUMENT;
    return analysis->status;
  }

  required_samples =
      (size_t)config->frame_start_sample +
      ((size_t)definition.last_sync_symbol + 1u) * definition.symbol_samples;
  if (sample_count < required_samples) {
    analysis->status = SHDIGI_DECODER_BUFFER_TOO_SHORT;
    return analysis->status;
  }

  for (index = 0u; index < sample_count; ++index) {
    const double value = (double)samples[index];
    double magnitude;
    if (!isfinite(value)) {
      analysis->status = SHDIGI_DECODER_NONFINITE_SAMPLE;
      return analysis->status;
    }
    sum += value;
    sum_squares += value * value;
    magnitude = fabs(value);
    if (magnitude > peak) {
      peak = magnitude;
    }
  }

  analysis->dc_offset = (float)(sum / (double)sample_count);
  analysis->rms = (float)sqrt(sum_squares / (double)sample_count);
  analysis->peak = (float)peak;
  analysis->sync_symbols_tested = definition.sync_symbol_count;
  if (analysis->rms < SHDIGI_MINIMUM_RMS) {
    analysis->status = SHDIGI_DECODER_NO_SIGNAL;
    return analysis->status;
  }

  /* Quarter-tone spacing avoids assuming the caller's lower bound is aligned
     to the received carrier grid and is still inexpensive for a 3 kHz passband. */
  frequency_step_hz = definition.tone_spacing_hz * 0.25;
  for (candidate_frequency_hz = config->minimum_frequency_hz;
       candidate_frequency_hz <= config->maximum_frequency_hz + 0.001;
       candidate_frequency_hz += frequency_step_hz) {
    const double score = shdigi_sync_score(
        samples, config, &definition, candidate_frequency_hz);
    if (score > best_score) {
      best_score = score;
      best_base_frequency_hz = candidate_frequency_hz;
    }
  }

  analysis->estimated_base_frequency_hz = (float)best_base_frequency_hz;
  analysis->estimated_center_frequency_hz =
      (float)(best_base_frequency_hz +
              0.5 * (definition.tone_count - 1u) *
                  definition.tone_spacing_hz);
  analysis->sync_score = (float)best_score;
  analysis->status = best_score >= (double)config->minimum_sync_score
                         ? SHDIGI_DECODER_OK
                         : SHDIGI_DECODER_NO_SYNC;
  return analysis->status;
}

uint32_t shdigi_decoder_frame_symbol_count(int32_t mode) {
  ShDigiModeDefinition definition;
  if (!shdigi_mode_definition(mode, &definition)) {
    return 0u;
  }
  return definition.frame_symbol_count;
}

uint32_t shdigi_decoder_data_symbol_count(int32_t mode) {
  ShDigiModeDefinition definition;
  if (!shdigi_mode_definition(mode, &definition)) {
    return 0u;
  }
  return shdigi_data_symbol_count(&definition);
}

int32_t shdigi_decoder_extract_tones_f32(
    const float *samples,
    size_t sample_count,
    const ShDigiDecoderConfig *config,
    float base_frequency_hz,
    uint8_t *tones,
    float *confidence,
    size_t output_capacity,
    uint32_t *tones_written) {
  ShDigiModeDefinition definition;
  size_t required_samples;
  uint32_t symbol_index;

  if (tones_written != NULL) {
    *tones_written = 0u;
  }
  if (samples == NULL || config == NULL || tones == NULL ||
      tones_written == NULL || config->struct_size < sizeof(*config) ||
      config->abi_version != SHDIGI_DECODER_ABI_VERSION ||
      !isfinite(base_frequency_hz) || base_frequency_hz < 0.0f) {
    return SHDIGI_DECODER_INVALID_ARGUMENT;
  }
  if (!shdigi_mode_definition(config->mode, &definition)) {
    return SHDIGI_DECODER_UNSUPPORTED_MODE;
  }
  if (config->sample_rate != SHDIGI_REQUIRED_SAMPLE_RATE) {
    return SHDIGI_DECODER_UNSUPPORTED_SAMPLE_RATE;
  }
  if (output_capacity < definition.frame_symbol_count) {
    return SHDIGI_DECODER_INVALID_ARGUMENT;
  }
  if (base_frequency_hz +
          ((definition.tone_count - 1u) * definition.tone_spacing_hz) >=
      ((float)config->sample_rate * 0.5f)) {
    return SHDIGI_DECODER_INVALID_ARGUMENT;
  }

  required_samples =
      (size_t)config->frame_start_sample +
      (size_t)definition.frame_symbol_count * definition.symbol_samples;
  if (sample_count < required_samples) {
    return SHDIGI_DECODER_BUFFER_TOO_SHORT;
  }

  {
    size_t sample_index;
    for (sample_index = config->frame_start_sample;
         sample_index < required_samples;
         ++sample_index) {
      if (!isfinite((double)samples[sample_index])) {
        return SHDIGI_DECODER_NONFINITE_SAMPLE;
      }
    }
  }

  for (symbol_index = 0u;
       symbol_index < definition.frame_symbol_count;
       ++symbol_index) {
    const uint32_t edge = definition.symbol_samples / 8u;
    const uint32_t useful_samples = definition.symbol_samples - (2u * edge);
    const size_t symbol_start =
        (size_t)config->frame_start_sample +
        (size_t)symbol_index * definition.symbol_samples + edge;
    double best = -1.0;
    double second = -1.0;
    uint8_t best_tone = 0u;
    uint32_t tone_index;

    for (tone_index = 0u; tone_index < definition.tone_count; ++tone_index) {
      const double frequency_hz =
          (double)base_frequency_hz +
          (double)tone_index * definition.tone_spacing_hz;
      const double concentration = shdigi_tone_concentration(
          samples + symbol_start,
          useful_samples,
          frequency_hz,
          (double)config->sample_rate);
      if (concentration > best) {
        second = best;
        best = concentration;
        best_tone = (uint8_t)tone_index;
      } else if (concentration > second) {
        second = concentration;
      }
    }

    tones[symbol_index] = best_tone;
    if (confidence != NULL) {
      confidence[symbol_index] =
          best <= DBL_MIN ? 0.0f : (float)((best - second) / best);
    }
  }

  *tones_written = definition.frame_symbol_count;
  return SHDIGI_DECODER_OK;
}

int32_t shdigi_decoder_extract_likelihoods_f32(
    const float *samples,
    size_t sample_count,
    const ShDigiDecoderConfig *config,
    float base_frequency_hz,
    float drift_hz_per_second,
    float *tone_likelihoods,
    size_t output_capacity,
    uint32_t *data_symbols_written,
    uint32_t *tone_count_written) {
  ShDigiModeDefinition definition;
  size_t required_samples;
  uint32_t data_symbol_count;
  uint32_t output_symbol = 0u;
  uint32_t symbol_index;

  if (data_symbols_written != NULL) {
    *data_symbols_written = 0u;
  }
  if (tone_count_written != NULL) {
    *tone_count_written = 0u;
  }
  if (samples == NULL || config == NULL || tone_likelihoods == NULL ||
      data_symbols_written == NULL || tone_count_written == NULL ||
      config->struct_size < sizeof(*config) ||
      config->abi_version != SHDIGI_DECODER_ABI_VERSION ||
      !isfinite(base_frequency_hz) ||
      !isfinite(drift_hz_per_second)) {
    return SHDIGI_DECODER_INVALID_ARGUMENT;
  }
  if (!shdigi_mode_definition(config->mode, &definition)) {
    return SHDIGI_DECODER_UNSUPPORTED_MODE;
  }
  if (config->sample_rate != SHDIGI_REQUIRED_SAMPLE_RATE) {
    return SHDIGI_DECODER_UNSUPPORTED_SAMPLE_RATE;
  }

  data_symbol_count = shdigi_data_symbol_count(&definition);
  if (output_capacity <
      (size_t)data_symbol_count * definition.tone_count) {
    return SHDIGI_DECODER_INVALID_ARGUMENT;
  }
  {
    const double frame_seconds =
        (double)definition.frame_symbol_count * definition.symbol_samples /
        config->sample_rate;
    const double end_base_frequency =
        base_frequency_hz + drift_hz_per_second * frame_seconds;
    const double minimum_base_frequency =
        base_frequency_hz < end_base_frequency
            ? base_frequency_hz
            : end_base_frequency;
    const double maximum_base_frequency =
        base_frequency_hz > end_base_frequency
            ? base_frequency_hz
            : end_base_frequency;
    if (minimum_base_frequency < 0.0 ||
        maximum_base_frequency +
                (definition.tone_count - 1u) * definition.tone_spacing_hz >=
            config->sample_rate * 0.5) {
      return SHDIGI_DECODER_INVALID_ARGUMENT;
    }
  }

  required_samples =
      (size_t)config->frame_start_sample +
      (size_t)definition.frame_symbol_count * definition.symbol_samples;
  if (sample_count < required_samples) {
    return SHDIGI_DECODER_BUFFER_TOO_SHORT;
  }
  {
    size_t sample_index;
    for (sample_index = config->frame_start_sample;
         sample_index < required_samples;
         ++sample_index) {
      if (!isfinite((double)samples[sample_index])) {
        return SHDIGI_DECODER_NONFINITE_SAMPLE;
      }
    }
  }

  for (symbol_index = 0u;
       symbol_index < definition.frame_symbol_count;
       ++symbol_index) {
    /* A synchronized MFSK symbol is orthogonal over its complete interval.
       Using every sample recovers the 1.25 dB discarded by the former
       one-eighth guard at each edge. */
    const uint32_t edge = 0u;
    const uint32_t useful_samples = definition.symbol_samples - 2u * edge;
    const size_t symbol_start =
        (size_t)config->frame_start_sample +
        (size_t)symbol_index * definition.symbol_samples + edge;
    const double symbol_time_seconds =
        ((double)symbol_index + 0.5) * definition.symbol_samples /
        config->sample_rate;
    double total_power = 0.0;
    double powers[8];
    uint32_t tone;
    if (!shdigi_is_data_symbol(&definition, symbol_index)) {
      continue;
    }
    shdigi_goertzel_tone_powers(
        samples + symbol_start,
        useful_samples,
        base_frequency_hz + drift_hz_per_second * symbol_time_seconds,
        definition.tone_spacing_hz,
        definition.tone_count,
        config->sample_rate,
        powers);
    for (tone = 0u; tone < definition.tone_count; ++tone) {
      const double power = powers[tone];
      tone_likelihoods[
          (size_t)output_symbol * definition.tone_count + tone] =
          (float)power;
      total_power += power;
    }
    if (total_power <= DBL_MIN) {
      for (tone = 0u; tone < definition.tone_count; ++tone) {
        tone_likelihoods[
            (size_t)output_symbol * definition.tone_count + tone] =
            1.0f / definition.tone_count;
      }
    } else {
      for (tone = 0u; tone < definition.tone_count; ++tone) {
        tone_likelihoods[
            (size_t)output_symbol * definition.tone_count + tone] =
            (float)(tone_likelihoods[
                (size_t)output_symbol * definition.tone_count + tone] /
                total_power);
      }
    }
    ++output_symbol;
  }

  *data_symbols_written = output_symbol;
  *tone_count_written = definition.tone_count;
  return SHDIGI_DECODER_OK;
}

int32_t shdigi_decoder_likelihoods_to_llr_f32(
    int32_t mode,
    const float *tone_likelihoods,
    size_t likelihood_count,
    float *bit_llrs,
    size_t output_capacity,
    uint32_t *bits_written) {
  static const uint8_t ft8_gray_labels[8] = {0u, 1u, 3u, 2u, 6u, 4u, 5u, 7u};
  static const uint8_t ft4_gray_labels[4] = {0u, 1u, 3u, 2u};
  ShDigiModeDefinition definition;
  const uint8_t *gray_labels;
  uint32_t bits_per_symbol;
  uint32_t data_symbol_count;
  uint32_t symbol;

  if (bits_written != NULL) {
    *bits_written = 0u;
  }
  if (tone_likelihoods == NULL || bit_llrs == NULL || bits_written == NULL) {
    return SHDIGI_DECODER_INVALID_ARGUMENT;
  }
  if (!shdigi_mode_definition(mode, &definition)) {
    return SHDIGI_DECODER_UNSUPPORTED_MODE;
  }
  if (mode == SHDIGI_DECODER_MODE_FT8) {
    gray_labels = ft8_gray_labels;
    bits_per_symbol = 3u;
  } else {
    gray_labels = ft4_gray_labels;
    bits_per_symbol = 2u;
  }
  data_symbol_count = shdigi_data_symbol_count(&definition);
  if (likelihood_count !=
          (size_t)data_symbol_count * definition.tone_count ||
      output_capacity < (size_t)data_symbol_count * bits_per_symbol) {
    return SHDIGI_DECODER_INVALID_ARGUMENT;
  }

  for (symbol = 0u; symbol < data_symbol_count; ++symbol) {
    uint32_t tone;
    int has_positive_likelihood = 0;
    for (tone = 0u; tone < definition.tone_count; ++tone) {
      const float likelihood = tone_likelihoods[
          (size_t)symbol * definition.tone_count + tone];
      if (!isfinite(likelihood) || likelihood < 0.0f) {
        return SHDIGI_DECODER_INVALID_ARGUMENT;
      }
      if (likelihood > 0.0f) {
        has_positive_likelihood = 1;
      }
    }
    if (!has_positive_likelihood) {
      return SHDIGI_DECODER_INVALID_ARGUMENT;
    }

    {
      uint32_t bit_index;
      for (bit_index = 0u; bit_index < bits_per_symbol; ++bit_index) {
        const uint8_t bit_mask =
            (uint8_t)(1u << (bits_per_symbol - bit_index - 1u));
        double maximum_zero = 0.0;
        double maximum_one = 0.0;
        for (tone = 0u; tone < definition.tone_count; ++tone) {
          const double likelihood = tone_likelihoods[
              (size_t)symbol * definition.tone_count + tone];
          if ((gray_labels[tone] & bit_mask) == 0u) {
            if (likelihood > maximum_zero) {
              maximum_zero = likelihood;
            }
          } else if (likelihood > maximum_one) {
            maximum_one = likelihood;
          }
        }
        bit_llrs[(size_t)symbol * bits_per_symbol + bit_index] =
            (float)(log(maximum_one + 1.0e-12) -
                    log(maximum_zero + 1.0e-12));
      }
    }
  }

  *bits_written = data_symbol_count * bits_per_symbol;
  return SHDIGI_DECODER_OK;
}

static uint16_t shdigi_crc14_payload(const uint8_t *message_bits) {
  const uint16_t polynomial_without_top_bit = 0x2757u;
  uint16_t remainder = 0u;
  uint32_t index;

  /* The 77-bit payload is extended with five zero bits to 82 bits before
     the degree-14 polynomial remainder is calculated. */
  for (index = 0u; index < 82u; ++index) {
    const uint16_t top = (uint16_t)((remainder >> 13u) & 1u);
    const uint8_t input_bit = index < 77u ? message_bits[index] : 0u;
    remainder = (uint16_t)(((remainder << 1u) & 0x3fffu) | input_bit);
    if (top != 0u) {
      remainder ^= polynomial_without_top_bit;
    }
  }
  for (index = 0u; index < 14u; ++index) {
    const uint16_t top = (uint16_t)((remainder >> 13u) & 1u);
    remainder = (uint16_t)((remainder << 1u) & 0x3fffu);
    if (top != 0u) {
      remainder ^= polynomial_without_top_bit;
    }
  }
  return remainder;
}

int32_t shdigi_decoder_validate_crc14(
    const uint8_t *message_bits,
    size_t message_bit_count) {
  uint16_t received = 0u;
  uint32_t index;
  if (message_bits == NULL || message_bit_count != 91u) {
    return SHDIGI_DECODER_INVALID_ARGUMENT;
  }
  for (index = 0u; index < 91u; ++index) {
    if (message_bits[index] > 1u) {
      return SHDIGI_DECODER_INVALID_ARGUMENT;
    }
  }
  for (index = 77u; index < 91u; ++index) {
    received = (uint16_t)((received << 1u) | message_bits[index]);
  }
  return received == shdigi_crc14_payload(message_bits)
      ? SHDIGI_DECODER_OK
      : SHDIGI_DECODER_CRC_FAILED;
}

static uint32_t shdigi_ldpc_failed_checks(const uint8_t *hard_bits) {
  uint32_t failed = 0u;
  uint32_t check;
  for (check = 0u; check < 83u; ++check) {
    uint8_t parity = 0u;
    uint32_t position;
    for (position = 0u; position < 7u; ++position) {
      const uint8_t one_based_variable =
          k_shdigi_ldpc_check_variables[check][position];
      if (one_based_variable == 0u) {
        break;
      }
      parity ^= hard_bits[one_based_variable - 1u];
    }
    if (parity != 0u) {
      ++failed;
    }
  }
  return failed;
}

/* Bounded piecewise approximation used by the WSJT-X log-domain decoder.
   Unlike atanhf(), it stays finite when a product rounds to +/-1. */
static float shdigi_ldpc_platanh(float value) {
  const float magnitude = (float)fabs(value);
  float result;
  if (magnitude <= 0.664f) {
    result = magnitude / 0.83f;
  } else if (magnitude <= 0.9217f) {
    result = (magnitude - 0.4064f) / 0.322f;
  } else if (magnitude <= 0.9951f) {
    result = (magnitude - 0.8378f) / 0.0524f;
  } else if (magnitude <= 0.9998f) {
    result = (magnitude - 0.9914f) / 0.0012f;
  } else {
    result = 7.0f;
  }
  return value < 0.0f ? -result : result;
}

/* Compatibility stage for shDigi's legacy full-rate FT8 and FT4 soft metrics.
   The WSJT-X-aligned FT8b path bypasses this stage and uses sum-product plus
   ordered-statistics decoding. */
static uint32_t shdigi_ldpc_run_normalized_min_sum(
    const uint16_t variable_edges[174][3],
    const uint8_t check_degrees[83],
    const float channel[174],
    uint32_t maximum_iterations,
    float variable_total[174],
    uint8_t hard_bits[174],
    uint32_t *iterations) {
  float variable_to_check[83][7];
  float check_to_variable[83][7];
  uint32_t failed_checks;
  uint32_t check;
  uint32_t variable;

  memset(variable_to_check, 0, sizeof(variable_to_check));
  memset(check_to_variable, 0, sizeof(check_to_variable));
  for (variable = 0u; variable < 174u; ++variable) {
    uint32_t edge_index;
    variable_total[variable] = channel[variable];
    hard_bits[variable] = channel[variable] < 0.0f ? 1u : 0u;
    for (edge_index = 0u; edge_index < 3u; ++edge_index) {
      const uint16_t edge = variable_edges[variable][edge_index];
      variable_to_check[edge / 7u][edge % 7u] = channel[variable];
    }
  }

  failed_checks = shdigi_ldpc_failed_checks(hard_bits);
  for (*iterations = 1u;
       failed_checks != 0u && *iterations <= maximum_iterations;
       ++*iterations) {
    for (check = 0u; check < 83u; ++check) {
      const uint32_t degree = check_degrees[check];
      float min1 = FLT_MAX;
      float min2 = FLT_MAX;
      uint32_t min1_index = 0u;
      int overall_sign = 1;
      uint32_t target;
      /* Single O(d) pass: the two smallest magnitudes plus the sign parity
         across all sources let each target's exclude-self min/sign be
         derived in O(1) below, instead of an O(d) rescan per target. */
      for (target = 0u; target < degree; ++target) {
        const float value = variable_to_check[check][target];
        const float magnitude = (float)fabs(value);
        if (value < 0.0f) {
          overall_sign = -overall_sign;
        }
        if (magnitude < min1) {
          min2 = min1;
          min1 = magnitude;
          min1_index = target;
        } else if (magnitude < min2) {
          min2 = magnitude;
        }
      }
      for (target = 0u; target < degree; ++target) {
        const float value = variable_to_check[check][target];
        const float minimum_magnitude = target == min1_index ? min2 : min1;
        const int target_sign = value < 0.0f ? -1 : 1;
        const int sign = overall_sign * target_sign;
        check_to_variable[check][target] =
            0.80f * (sign < 0 ? -minimum_magnitude : minimum_magnitude);
      }
    }
    for (variable = 0u; variable < 174u; ++variable) {
      uint32_t edge_index;
      float total = channel[variable];
      for (edge_index = 0u; edge_index < 3u; ++edge_index) {
        const uint16_t edge = variable_edges[variable][edge_index];
        total += check_to_variable[edge / 7u][edge % 7u];
      }
      variable_total[variable] = total;
      hard_bits[variable] = total < 0.0f ? 1u : 0u;
    }
    failed_checks = shdigi_ldpc_failed_checks(hard_bits);
    if (failed_checks == 0u) {
      break;
    }
    for (variable = 0u; variable < 174u; ++variable) {
      uint32_t edge_index;
      for (edge_index = 0u; edge_index < 3u; ++edge_index) {
        const uint16_t edge = variable_edges[variable][edge_index];
        variable_to_check[edge / 7u][edge % 7u] =
            variable_total[variable] -
            check_to_variable[edge / 7u][edge % 7u];
      }
    }
  }
  if (failed_checks != 0u) {
    *iterations = maximum_iterations;
  }
  return failed_checks;
}

typedef struct ShDigiReliabilityOrder {
  uint16_t variable;
  float reliability;
} ShDigiReliabilityOrder;

static int shdigi_compare_reliability(
    const void *left,
    const void *right) {
  const ShDigiReliabilityOrder *a =
      (const ShDigiReliabilityOrder *)left;
  const ShDigiReliabilityOrder *b =
      (const ShDigiReliabilityOrder *)right;
  if (a->reliability < b->reliability) {
    return -1;
  }
  if (a->reliability > b->reliability) {
    return 1;
  }
  return a->variable < b->variable ? -1 : a->variable > b->variable;
}

static int shdigi_bitset_get(const uint64_t *words, uint32_t bit) {
  return (words[bit / 64u] & (UINT64_C(1) << (bit % 64u))) != 0u;
}

static void shdigi_bitset_set(uint64_t *words, uint32_t bit) {
  words[bit / 64u] |= UINT64_C(1) << (bit % 64u);
}

static uint8_t shdigi_parity64(uint64_t value) {
  value ^= value >> 32u;
  value ^= value >> 16u;
  value ^= value >> 8u;
  value ^= value >> 4u;
  return (uint8_t)((UINT64_C(0x6996) >> (value & 0x0fu)) & 1u);
}

static void shdigi_ldpc_column(uint32_t variable, uint64_t column[2]) {
  const uint8_t one_based = (uint8_t)(variable + 1u);
  uint32_t check;
  column[0] = 0u;
  column[1] = 0u;
  for (check = 0u; check < 83u; ++check) {
    uint32_t position;
    for (position = 0u; position < 7u; ++position) {
      const uint8_t current =
          k_shdigi_ldpc_check_variables[check][position];
      if (current == 0u) {
        break;
      }
      if (current == one_based) {
        shdigi_bitset_set(column, check);
        break;
      }
    }
  }
}

typedef struct ShDigiOSDGenerator {
  int initialized;
  uint8_t rows[91][174];
} ShDigiOSDGenerator;

/* Derive the systematic [I|P] generator from the published parity-check
   matrix.  WSJT-X stores the same generator as hexadecimal rows; deriving it
   here avoids adding a second independently maintained matrix. */
static int shdigi_ldpc_build_osd_generator(ShDigiOSDGenerator *generator) {
  uint64_t augmented[83][3];
  uint32_t check;
  uint32_t pivot;
  uint32_t information;

  if (generator == NULL) {
    return 0;
  }
  if (generator->initialized) {
    return 1;
  }
  memset(augmented, 0, sizeof(augmented));
  for (check = 0u; check < 83u; ++check) {
    uint32_t position;
    for (position = 0u; position < 7u; ++position) {
      const uint8_t one_based =
          k_shdigi_ldpc_check_variables[check][position];
      const uint32_t variable = one_based == 0u ? 0u : one_based - 1u;
      uint32_t column;
      if (one_based == 0u) {
        break;
      }
      column = variable >= 91u
          ? variable - 91u
          : 83u + variable;
      shdigi_bitset_set(augmented[check], column);
    }
  }
  for (pivot = 0u; pivot < 83u; ++pivot) {
    uint32_t pivot_row = pivot;
    uint32_t row;
    while (pivot_row < 83u &&
           !shdigi_bitset_get(augmented[pivot_row], pivot)) {
      ++pivot_row;
    }
    if (pivot_row == 83u) {
      return 0;
    }
    if (pivot_row != pivot) {
      uint32_t word;
      for (word = 0u; word < 3u; ++word) {
        const uint64_t temporary = augmented[pivot][word];
        augmented[pivot][word] = augmented[pivot_row][word];
        augmented[pivot_row][word] = temporary;
      }
    }
    for (row = 0u; row < 83u; ++row) {
      uint32_t word;
      if (row == pivot ||
          !shdigi_bitset_get(augmented[row], pivot)) {
        continue;
      }
      for (word = 0u; word < 3u; ++word) {
        augmented[row][word] ^= augmented[pivot][word];
      }
    }
  }

  memset(generator->rows, 0, sizeof(generator->rows));
  for (information = 0u; information < 91u; ++information) {
    generator->rows[information][information] = 1u;
    for (pivot = 0u; pivot < 83u; ++pivot) {
      if (shdigi_bitset_get(augmented[pivot], 83u + information)) {
        generator->rows[information][91u + pivot] = 1u;
      }
    }
    if (shdigi_ldpc_failed_checks(generator->rows[information]) != 0u) {
      memset(generator->rows, 0, sizeof(generator->rows));
      return 0;
    }
  }
  generator->initialized = 1;
  return 1;
}

static void shdigi_ldpc_osd_encode(
    const uint8_t message[91],
    const uint8_t generator[91][174],
    uint8_t codeword[174]) {
  uint32_t information;
  memset(codeword, 0, 174u);
  for (information = 0u; information < 91u; ++information) {
    uint32_t variable;
    if (message[information] == 0u) {
      continue;
    }
    for (variable = 0u; variable < 174u; ++variable) {
      codeword[variable] ^= generator[information][variable];
    }
  }
}

static float shdigi_ldpc_osd_distance(
    const uint8_t codeword[174],
    const uint8_t hard_bits[174],
    const float reliability[174],
    uint32_t *hard_errors) {
  float distance = 0.0f;
  uint32_t errors = 0u;
  uint32_t variable;
  for (variable = 0u; variable < 174u; ++variable) {
    if (codeword[variable] != hard_bits[variable]) {
      distance += reliability[variable];
      ++errors;
    }
  }
  if (hard_errors != NULL) {
    *hard_errors = errors;
  }
  return distance;
}

/* WSJT-X regular FT8 decoding requests OSD depth 2.  At that setting the
   reference enumerates order-one and order-two changes to the most-reliable
   basis, pruning with the first 40 redundant positions and threshold 10. */
/* WSJT-X osd174_91 second pre-processing rule (npre2).  Every pair of
   most-reliable-basis rows is indexed by its effect on the next ntau
   parity bits.  For each base pattern of base_weight flips, pairs that
   cancel the base pattern's parity mismatch on those bits (allowing one
   mismatch) complete a pattern of base_weight + 2 flips, which plain
   order-2 search cannot reach.  Updates best_* when a closer codeword is
   found. */
static void shdigi_ldpc_osd_pair_search(
    const uint8_t generator[91][174],
    const uint8_t order_zero[174],
    const uint8_t hard_bits[174],
    const float reliability[174],
    uint32_t base_weight,
    uint8_t best_codeword[174],
    float *best_distance,
    uint32_t *best_hard_errors) {
  const uint32_t ntau = base_weight >= 2u ? 17u : 14u;
  const uint32_t buckets = 1u << ntau;
  uint32_t row_key[91];
  uint32_t zero_key = 0u;
  int32_t *heads;
  uint8_t pair_first[4095];
  uint8_t pair_second[4095];
  int16_t pair_next[4095];
  uint8_t base_codeword[174];
  uint8_t candidate[174];
  uint32_t pairs = 0u;
  uint32_t first;
  uint32_t second;
  uint32_t bit;

  heads = (int32_t *)malloc(buckets * sizeof(*heads));
  if (heads == NULL) {
    return;
  }
  memset(heads, 0xff, buckets * sizeof(*heads));
  for (bit = 0u; bit < ntau; ++bit) {
    zero_key |= (uint32_t)(order_zero[91u + bit] ^ hard_bits[91u + bit])
        << bit;
  }
  for (first = 0u; first < 91u; ++first) {
    row_key[first] = 0u;
    for (bit = 0u; bit < ntau; ++bit) {
      row_key[first] |= (uint32_t)generator[first][91u + bit] << bit;
    }
  }
  for (first = 1u; first < 91u; ++first) {
    for (second = 0u; second < first; ++second) {
      const uint32_t key = row_key[first] ^ row_key[second];
      pair_first[pairs] = (uint8_t)first;
      pair_second[pairs] = (uint8_t)second;
      pair_next[pairs] = (int16_t)heads[key];
      heads[key] = (int32_t)pairs;
      ++pairs;
    }
  }
  for (first = 0u; first < 91u; ++first) {
    for (second = base_weight >= 2u ? 0u : first;
         second < (base_weight >= 2u ? first : first + 1u);
         ++second) {
      const uint32_t base_key = zero_key ^ row_key[first] ^
          (base_weight >= 2u ? row_key[second] : 0u);
      uint32_t flip;
      for (bit = 0u; bit < 174u; ++bit) {
        base_codeword[bit] = order_zero[bit] ^ generator[first][bit] ^
            (base_weight >= 2u ? generator[second][bit] : 0u);
      }
      for (flip = 0u; flip <= ntau; ++flip) {
        const uint32_t target =
            base_key ^ (flip == 0u ? 0u : 1u << (flip - 1u));
        int32_t pair;
        for (pair = heads[target]; pair >= 0; pair = pair_next[pair]) {
          const uint32_t a = pair_first[pair];
          const uint32_t b = pair_second[pair];
          uint32_t hard_errors;
          float distance;
          if (a == first || b == first ||
              (base_weight >= 2u && (a == second || b == second))) {
            continue;
          }
          for (bit = 0u; bit < 174u; ++bit) {
            candidate[bit] =
                base_codeword[bit] ^ generator[a][bit] ^ generator[b][bit];
          }
          distance = shdigi_ldpc_osd_distance(
              candidate, hard_bits, reliability, &hard_errors);
          if (distance < *best_distance) {
            *best_distance = distance;
            *best_hard_errors = hard_errors;
            memcpy(best_codeword, candidate, 174u);
          }
        }
      }
    }
  }
  free(heads);
}

static int shdigi_ldpc_osd_order2(
    ShDigiOSDGenerator *systematic_generator,
    const float llr[174],
    uint8_t recovered_codeword[174],
    uint32_t *selected_hard_errors,
    uint32_t pair_search_weight) {
  ShDigiReliabilityOrder order[174];
  uint16_t indices[174];
  uint8_t generator[91][174];
  uint8_t hard_bits[174];
  float reliability[174];
  uint8_t message[91];
  uint8_t order_zero[174];
  uint8_t candidate_one[174];
  uint8_t candidate_two[174];
  uint8_t best_codeword[174];
  float best_distance;
  uint32_t best_hard_errors;
  uint32_t variable;
  uint32_t row;

  if (systematic_generator == NULL || llr == NULL ||
      recovered_codeword == NULL || selected_hard_errors == NULL ||
      !shdigi_ldpc_build_osd_generator(systematic_generator)) {
    return 0;
  }
  for (variable = 0u; variable < 174u; ++variable) {
    order[variable].variable = (uint16_t)variable;
    order[variable].reliability = fabsf(llr[variable]);
  }
  qsort(order, 174u, sizeof(order[0]), shdigi_compare_reliability);
  for (variable = 0u; variable < 174u; ++variable) {
    uint32_t information;
    indices[variable] = order[173u - variable].variable;
    hard_bits[variable] = llr[indices[variable]] >= 0.0f ? 1u : 0u;
    reliability[variable] = fabsf(llr[indices[variable]]);
    for (information = 0u; information < 91u; ++information) {
      generator[information][variable] =
          systematic_generator->rows[information][indices[variable]];
    }
  }

  for (row = 0u; row < 91u; ++row) {
    uint32_t column = row;
    uint32_t other_row;
    /* WSJT-X osd174_91 looks for each pivot as far as column K+20;
       stopping 20 columns past the diagonal made most weak-signal
       attempts give up before the search began. */
    const uint32_t last_column = 91u + 20u;
    while (column <= last_column && generator[row][column] == 0u) {
      ++column;
    }
    if (column > last_column) {
      continue; /* as osd174_91 does: leave this row without a pivot */
    }
    if (column != row) {
      uint16_t temporary_index = indices[row];
      uint8_t temporary_hard = hard_bits[row];
      float temporary_reliability = reliability[row];
      uint32_t information;
      indices[row] = indices[column];
      indices[column] = temporary_index;
      hard_bits[row] = hard_bits[column];
      hard_bits[column] = temporary_hard;
      reliability[row] = reliability[column];
      reliability[column] = temporary_reliability;
      for (information = 0u; information < 91u; ++information) {
        const uint8_t temporary = generator[information][row];
        generator[information][row] = generator[information][column];
        generator[information][column] = temporary;
      }
    }
    for (other_row = 0u; other_row < 91u; ++other_row) {
      uint32_t column_index;
      if (other_row == row || generator[other_row][row] == 0u) {
        continue;
      }
      for (column_index = 0u; column_index < 174u; ++column_index) {
        generator[other_row][column_index] ^=
            generator[row][column_index];
      }
    }
  }

  memcpy(message, hard_bits, sizeof(message));
  shdigi_ldpc_osd_encode(
      message, (const uint8_t (*)[174])generator, order_zero);
  best_distance = shdigi_ldpc_osd_distance(
      order_zero, hard_bits, reliability, &best_hard_errors);
  memcpy(best_codeword, order_zero, sizeof(best_codeword));

  for (row = 0u; row < 91u; ++row) {
    uint32_t redundant_errors = 0u;
    uint32_t second_row;
    for (variable = 0u; variable < 174u; ++variable) {
      candidate_one[variable] =
          order_zero[variable] ^ generator[row][variable];
    }
    for (variable = 91u; variable < 131u; ++variable) {
      if (candidate_one[variable] != hard_bits[variable]) {
        ++redundant_errors;
      }
    }
    if (redundant_errors + 1u <= 10u) {
      uint32_t hard_errors;
      const float distance = shdigi_ldpc_osd_distance(
          candidate_one, hard_bits, reliability, &hard_errors);
      if (distance < best_distance) {
        best_distance = distance;
        best_hard_errors = hard_errors;
        memcpy(best_codeword, candidate_one, sizeof(best_codeword));
      }
    }
    for (second_row = 0u; second_row < row; ++second_row) {
      redundant_errors = 0u;
      for (variable = 0u; variable < 174u; ++variable) {
        candidate_two[variable] =
            candidate_one[variable] ^ generator[second_row][variable];
      }
      for (variable = 91u; variable < 131u; ++variable) {
        if (candidate_two[variable] != hard_bits[variable]) {
          ++redundant_errors;
        }
      }
      if (redundant_errors + 2u <= 10u) {
        uint32_t hard_errors;
        const float distance = shdigi_ldpc_osd_distance(
            candidate_two, hard_bits, reliability, &hard_errors);
        if (distance < best_distance) {
          best_distance = distance;
          best_hard_errors = hard_errors;
          memcpy(best_codeword, candidate_two, sizeof(best_codeword));
        }
      }
    }
  }

  if (pair_search_weight > 0u) {
    shdigi_ldpc_osd_pair_search(
        (const uint8_t (*)[174])generator, order_zero, hard_bits,
        reliability, pair_search_weight, best_codeword, &best_distance,
        &best_hard_errors);
  }

  memset(recovered_codeword, 0, 174u);
  for (variable = 0u; variable < 174u; ++variable) {
    recovered_codeword[indices[variable]] = best_codeword[variable];
  }
  if (best_hard_errors == 0u || best_hard_errors > 36u ||
      shdigi_decoder_validate_crc14(recovered_codeword, 91u) !=
          SHDIGI_DECODER_OK) {
    return 0;
  }
  *selected_hard_errors = best_hard_errors;
  return 1;
}

static void shdigi_ldpc_encode_information(
    const uint8_t information_bits[91],
    const uint16_t pivot_variables[83],
    const uint16_t information_variables[91],
    const uint64_t information_masks[83][2],
    uint8_t codeword[174]) {
  uint64_t packed[2] = {0u, 0u};
  uint32_t index;
  memset(codeword, 0, 174u);
  for (index = 0u; index < 91u; ++index) {
    if (information_bits[index] != 0u) {
      shdigi_bitset_set(packed, index);
      codeword[information_variables[index]] = 1u;
    }
  }
  for (index = 0u; index < 83u; ++index) {
    codeword[pivot_variables[index]] = (uint8_t)(
        shdigi_parity64(information_masks[index][0] & packed[0]) ^
        shdigi_parity64(information_masks[index][1] & packed[1]));
  }
}

static void shdigi_ldpc_consider_reliability_candidate(
    const uint8_t information_bits[91],
    const uint16_t pivot_variables[83],
    const uint16_t information_variables[91],
    const uint64_t information_masks[83][2],
    const float channel[174],
    const uint8_t initial_hard_bits[174],
    float *best_distance,
    uint8_t best_codeword[174],
    int *found) {
  uint8_t codeword[174];
  float distance = 0.0f;
  uint32_t variable;

  shdigi_ldpc_encode_information(
      information_bits,
      pivot_variables,
      information_variables,
      information_masks,
      codeword);
  if (shdigi_decoder_validate_crc14(codeword, 91u) != SHDIGI_DECODER_OK) {
    return;
  }
  for (variable = 0u; variable < 174u; ++variable) {
    if (codeword[variable] != initial_hard_bits[variable]) {
      distance += (float)fabs(channel[variable]);
    }
  }
  if (!*found || distance < *best_distance) {
    *found = 1;
    *best_distance = distance;
    memcpy(best_codeword, codeword, sizeof(codeword));
  }
}

static int shdigi_ldpc_reliability_search(
    const float channel[174],
    const float posterior[174],
    const uint8_t initial_hard_bits[174],
    uint8_t recovered_codeword[174],
    float *selected_distance,
    float *selected_distance_ratio) {
  enum { weak_information_count = 16 };
  ShDigiReliabilityOrder order[174];
  uint64_t basis[83][2];
  uint8_t basis_present[83];
  uint8_t pivot_selected[174];
  uint16_t pivot_variables[83];
  uint16_t information_variables[91];
  int16_t pivot_slot[174];
  int16_t information_slot[174];
  uint64_t augmented[83][3];
  uint64_t information_masks[83][2];
  uint8_t information_bits[91];
  uint8_t best_codeword[174];
  float total_reliability = 0.0f;
  float best_distance = FLT_MAX;
  uint32_t rank = 0u;
  uint32_t information_count = 0u;
  uint32_t variable;
  uint32_t check;
  uint32_t a;
  int found = 0;

  *selected_distance = 0.0f;
  *selected_distance_ratio = 0.0f;

  memset(basis, 0, sizeof(basis));
  memset(basis_present, 0, sizeof(basis_present));
  memset(pivot_selected, 0, sizeof(pivot_selected));
  memset(pivot_slot, 0xff, sizeof(pivot_slot));
  memset(information_slot, 0xff, sizeof(information_slot));
  for (variable = 0u; variable < 174u; ++variable) {
    order[variable].variable = (uint16_t)variable;
    order[variable].reliability = (float)fabs(posterior[variable]);
    total_reliability += (float)fabs(channel[variable]);
  }
  if (total_reliability <= FLT_MIN) {
    return 0;
  }
  qsort(order, 174u, sizeof(order[0]), shdigi_compare_reliability);

  for (variable = 0u; variable < 174u && rank < 83u; ++variable) {
    uint64_t reduced[2];
    uint32_t bit;
    shdigi_ldpc_column(order[variable].variable, reduced);
    for (bit = 0u; bit < 83u; ++bit) {
      if (!shdigi_bitset_get(reduced, bit)) {
        continue;
      }
      if (basis_present[bit] != 0u) {
        reduced[0] ^= basis[bit][0];
        reduced[1] ^= basis[bit][1];
      } else {
        basis_present[bit] = 1u;
        basis[bit][0] = reduced[0];
        basis[bit][1] = reduced[1];
        pivot_variables[rank] = order[variable].variable;
        pivot_selected[order[variable].variable] = 1u;
        ++rank;
        break;
      }
    }
  }
  if (rank != 83u) {
    return 0;
  }
  for (variable = 0u; variable < 174u; ++variable) {
    const uint16_t current = order[variable].variable;
    if (pivot_selected[current] == 0u) {
      if (information_count >= 91u) {
        return 0;
      }
      information_variables[information_count++] = current;
    }
  }
  if (information_count != 91u) {
    return 0;
  }
  for (variable = 0u; variable < 83u; ++variable) {
    pivot_slot[pivot_variables[variable]] = (int16_t)variable;
  }
  for (variable = 0u; variable < 91u; ++variable) {
    information_slot[information_variables[variable]] = (int16_t)variable;
  }

  memset(augmented, 0, sizeof(augmented));
  for (check = 0u; check < 83u; ++check) {
    uint32_t position;
    for (position = 0u; position < 7u; ++position) {
      const uint8_t one_based =
          k_shdigi_ldpc_check_variables[check][position];
      uint32_t column;
      if (one_based == 0u) {
        break;
      }
      variable = one_based - 1u;
      if (pivot_slot[variable] >= 0) {
        column = (uint32_t)pivot_slot[variable];
      } else if (information_slot[variable] >= 0) {
        column = 83u + (uint32_t)information_slot[variable];
      } else {
        return 0;
      }
      shdigi_bitset_set(augmented[check], column);
    }
  }
  for (variable = 0u; variable < 83u; ++variable) {
    uint32_t pivot_row = variable;
    uint32_t row;
    while (pivot_row < 83u &&
           !shdigi_bitset_get(augmented[pivot_row], variable)) {
      ++pivot_row;
    }
    if (pivot_row == 83u) {
      return 0;
    }
    if (pivot_row != variable) {
      uint32_t word;
      for (word = 0u; word < 3u; ++word) {
        const uint64_t temporary = augmented[variable][word];
        augmented[variable][word] = augmented[pivot_row][word];
        augmented[pivot_row][word] = temporary;
      }
    }
    for (row = 0u; row < 83u; ++row) {
      uint32_t word;
      if (row == variable ||
          !shdigi_bitset_get(augmented[row], variable)) {
        continue;
      }
      for (word = 0u; word < 3u; ++word) {
        augmented[row][word] ^= augmented[variable][word];
      }
    }
  }

  memset(information_masks, 0, sizeof(information_masks));
  for (variable = 0u; variable < 83u; ++variable) {
    uint32_t information;
    for (information = 0u; information < 91u; ++information) {
      if (shdigi_bitset_get(augmented[variable], 83u + information)) {
        shdigi_bitset_set(information_masks[variable], information);
      }
    }
  }
  for (variable = 0u; variable < 91u; ++variable) {
    information_bits[variable] =
        posterior[information_variables[variable]] < 0.0f ? 1u : 0u;
  }

  shdigi_ldpc_consider_reliability_candidate(
      information_bits, pivot_variables, information_variables,
      (const uint64_t (*)[2])information_masks,
      channel, initial_hard_bits, &best_distance,
      best_codeword, &found);
  for (a = 0u; a < weak_information_count; ++a) {
    uint32_t b;
    information_bits[a] ^= 1u;
    shdigi_ldpc_consider_reliability_candidate(
        information_bits, pivot_variables, information_variables,
        (const uint64_t (*)[2])information_masks,
        channel, initial_hard_bits, &best_distance,
        best_codeword, &found);
    for (b = a + 1u; b < weak_information_count; ++b) {
      uint32_t c;
      information_bits[b] ^= 1u;
      shdigi_ldpc_consider_reliability_candidate(
          information_bits, pivot_variables, information_variables,
          (const uint64_t (*)[2])information_masks,
          channel, initial_hard_bits, &best_distance,
          best_codeword, &found);
      for (c = b + 1u; c < weak_information_count; ++c) {
        information_bits[c] ^= 1u;
        shdigi_ldpc_consider_reliability_candidate(
            information_bits, pivot_variables, information_variables,
            (const uint64_t (*)[2])information_masks,
            channel, initial_hard_bits, &best_distance,
            best_codeword, &found);
        information_bits[c] ^= 1u;
      }
      information_bits[b] ^= 1u;
    }
    information_bits[a] ^= 1u;
  }

  if (found) {
    *selected_distance = best_distance;
    *selected_distance_ratio = best_distance / total_reliability;
  }
  if (!found || *selected_distance_ratio > 0.34f) {
    return 0;
  }
  memcpy(recovered_codeword, best_codeword, sizeof(best_codeword));
  return 1;
}

static int32_t shdigi_decode_ldpc_174_91_internal(
    const float *bit_llrs,
    size_t llr_count,
    uint32_t maximum_iterations,
    uint8_t *message_bits,
    size_t message_capacity,
    ShDigiLDPCResult *result,
    uint8_t recovered_codeword_output[174],
    ShDigiOSDGenerator *osd_generator,
    int allow_deep_fallback) {
  uint16_t variable_edges[174][3];
  uint8_t variable_degrees[174];
  uint8_t check_degrees[83];
  float channel[174];
  float variable_to_check[83][7];
  float check_to_variable[83][7];
  float variable_total[174];
  float osd_accumulated[174];
  float osd_inputs[3][174];
  uint8_t initial_hard_bits[174];
  uint8_t hard_bits[174];
  uint32_t failed_checks;
  uint32_t iteration = 0u;
  uint32_t non_improving_iterations = 0u;
  uint32_t previous_failed_checks = 0u;
  uint32_t osd_input_count = 0u;
  uint32_t check;
  uint32_t variable;

  if (result == NULL) {
    return SHDIGI_DECODER_INVALID_ARGUMENT;
  }
  if (result->struct_size < sizeof(*result)) {
    return SHDIGI_DECODER_INVALID_ARGUMENT;
  }
  memset(result, 0, sizeof(*result));
  result->struct_size = (uint32_t)sizeof(*result);
  result->abi_version = SHDIGI_DECODER_ABI_VERSION;
  result->status = SHDIGI_DECODER_INVALID_ARGUMENT;
  if (bit_llrs == NULL || llr_count != 174u ||
      message_bits == NULL || message_capacity < 91u ||
      maximum_iterations > 200u) {
    return result->status;
  }
  if (maximum_iterations == 0u) {
    maximum_iterations = 50u;
  }

  memset(variable_degrees, 0, sizeof(variable_degrees));
  memset(check_degrees, 0, sizeof(check_degrees));
  memset(variable_to_check, 0, sizeof(variable_to_check));
  memset(check_to_variable, 0, sizeof(check_to_variable));
  for (check = 0u; check < 83u; ++check) {
    uint32_t position;
    for (position = 0u; position < 7u; ++position) {
      const uint8_t one_based_variable =
          k_shdigi_ldpc_check_variables[check][position];
      uint8_t degree;
      if (one_based_variable == 0u) {
        break;
      }
      variable = one_based_variable - 1u;
      degree = variable_degrees[variable];
      if (degree >= 3u) {
        result->status = SHDIGI_DECODER_LDPC_FAILED;
        return result->status;
      }
      variable_edges[variable][degree] =
          (uint16_t)(check * 7u + position);
      variable_degrees[variable] = (uint8_t)(degree + 1u);
      check_degrees[check] = (uint8_t)(position + 1u);
    }
  }
  for (variable = 0u; variable < 174u; ++variable) {
    double input;
    if (variable_degrees[variable] != 3u ||
        !isfinite(bit_llrs[variable])) {
      result->status = SHDIGI_DECODER_INVALID_ARGUMENT;
      return result->status;
    }
    input = bit_llrs[variable];
    if (input > 20.0) {
      input = 20.0;
    } else if (input < -20.0) {
      input = -20.0;
    }
    /* Keep the existing internal log(P(0)/P(1)) convention so bit one is a
       negative hard decision for the reliability-search fallback. */
    channel[variable] = (float)-input;
    variable_total[variable] = channel[variable];
    osd_accumulated[variable] = channel[variable];
    osd_inputs[0][variable] = -channel[variable];
    initial_hard_bits[variable] = channel[variable] < 0.0f ? 1u : 0u;
    hard_bits[variable] = initial_hard_bits[variable];
  }
  for (variable = 0u; variable < 174u; ++variable) {
    uint32_t edge_index;
    for (edge_index = 0u; edge_index < 3u; ++edge_index) {
      const uint16_t edge = variable_edges[variable][edge_index];
      variable_to_check[edge / 7u][edge % 7u] = channel[variable];
    }
  }

  failed_checks = shdigi_ldpc_failed_checks(hard_bits);
  previous_failed_checks = failed_checks;
  /* Slot 0 already holds the channel LLRs for the WSJT-X rule. */
  osd_input_count = allow_deep_fallback == SHDIGI_DEEP_WSJT_OSD ? 1u : 0u;
  for (iteration = 0u; iteration <= maximum_iterations; ++iteration) {
    if (failed_checks == 0u) {
      uint8_t candidate_message[91];
      memcpy(candidate_message, hard_bits, sizeof(candidate_message));
      /* A parity-valid word with a bad CRC is not terminal.  Another BP
         iteration can settle on a different valid codeword. */
      if (shdigi_decoder_validate_crc14(candidate_message, 91u) ==
          SHDIGI_DECODER_OK) {
        break;
      }
    }

    if (iteration > 0u) {
      if (failed_checks < previous_failed_checks) {
        non_improving_iterations = 0u;
      } else {
        ++non_improving_iterations;
      }
      if (non_improving_iterations >= 5u &&
          iteration >= 10u && failed_checks > 15u) {
        break;
      }
    }
    previous_failed_checks = failed_checks;
    if (iteration == maximum_iterations) {
      break;
    }

    for (check = 0u; check < 83u; ++check) {
      const uint32_t degree = check_degrees[check];
      float tanh_values[7];
      float forward[8];
      float backward[8];
      uint32_t target;
      /* tanhf(0.5*x) does not depend on target, so compute it once per
         source, then derive each target's exclude-self product in O(1)
         from prefix/suffix products instead of rescanning all sources
         (and calling tanhf again) for every target. */
      for (target = 0u; target < degree; ++target) {
        tanh_values[target] = tanhf(0.5f * variable_to_check[check][target]);
      }
      forward[0] = 1.0f;
      for (target = 0u; target < degree; ++target) {
        forward[target + 1u] = forward[target] * tanh_values[target];
      }
      backward[degree] = 1.0f;
      for (target = degree; target > 0u; --target) {
        backward[target - 1u] = backward[target] * tanh_values[target - 1u];
      }
      for (target = 0u; target < degree; ++target) {
        const float product = forward[target] * backward[target + 1u];
        check_to_variable[check][target] =
            2.0f * shdigi_ldpc_platanh(product);
      }
    }

    for (variable = 0u; variable < 174u; ++variable) {
      uint32_t edge_index;
      float total = channel[variable];
      for (edge_index = 0u; edge_index < 3u; ++edge_index) {
        const uint16_t edge = variable_edges[variable][edge_index];
        total += check_to_variable[edge / 7u][edge % 7u];
      }
      variable_total[variable] = total;
      hard_bits[variable] = total < 0.0f ? 1u : 0u;
    }
    failed_checks = shdigi_ldpc_failed_checks(hard_bits);
    if (allow_deep_fallback &&
        osd_generator != NULL &&
        osd_input_count < (allow_deep_fallback == SHDIGI_DEEP_WSJT_OSD
                               ? 1u + SHDIGI_WSJT_OSD_BP_INPUTS
                               : 2u)) {
      for (variable = 0u; variable < 174u; ++variable) {
        osd_accumulated[variable] += variable_total[variable];
        osd_inputs[osd_input_count][variable] =
            -osd_accumulated[variable];
      }
      ++osd_input_count;
    }
    for (variable = 0u; variable < 174u; ++variable) {
      uint32_t edge_index;
      for (edge_index = 0u; edge_index < 3u; ++edge_index) {
        const uint16_t edge = variable_edges[variable][edge_index];
        variable_to_check[edge / 7u][edge % 7u] =
            variable_total[variable] -
            check_to_variable[edge / 7u][edge % 7u];
      }
    }
  }

  if (allow_deep_fallback &&
      (failed_checks != 0u ||
       shdigi_decoder_validate_crc14(hard_bits, 91u) != SHDIGI_DECODER_OK)) {
    if (osd_generator == NULL) {
      failed_checks = shdigi_ldpc_run_normalized_min_sum(
          (const uint16_t (*)[3])variable_edges,
          check_degrees,
          channel,
          maximum_iterations,
          variable_total,
          hard_bits,
          &iteration);
    }
  }

  result->iterations = iteration;
  result->parity_checks_failed = failed_checks;
  result->minimum_absolute_llr = FLT_MAX;
  for (variable = 0u; variable < 174u; ++variable) {
    const float magnitude = (float)fabs(variable_total[variable]);
    if (hard_bits[variable] != initial_hard_bits[variable]) {
      ++result->corrected_bits;
    }
    result->mean_absolute_llr += magnitude;
    if (magnitude < result->minimum_absolute_llr) {
      result->minimum_absolute_llr = magnitude;
    }
  }
  result->mean_absolute_llr /= 174.0f;
  for (variable = 0u; variable < 91u; ++variable) {
    message_bits[variable] = hard_bits[variable];
  }
  result->crc_valid = failed_checks == 0u &&
      shdigi_decoder_validate_crc14(hard_bits, 91u) == SHDIGI_DECODER_OK
          ? 1u
          : 0u;
  if (failed_checks != 0u || result->crc_valid == 0u) {
    uint8_t recovered_codeword[174];
    int recovered = 0;
    if (!allow_deep_fallback) {
      result->status = SHDIGI_DECODER_LDPC_FAILED;
      return result->status;
    }
    if (osd_generator != NULL) {
      uint32_t input_index;
      for (input_index = 0u;
           input_index < osd_input_count;
           ++input_index) {
        uint32_t osd_hard_errors = 0u;
        if (shdigi_ldpc_osd_order2(
                osd_generator,
                osd_inputs[input_index],
                recovered_codeword,
                &osd_hard_errors,
                allow_deep_fallback == SHDIGI_DEEP_WSJT_OSD
                    ? SHDIGI_WSJT_OSD_PAIR_WEIGHT
                    : 0u)) {
          recovered = 1;
          break;
        }
      }
    } else {
      recovered = shdigi_ldpc_reliability_search(
          channel,
          variable_total,
          initial_hard_bits,
          recovered_codeword,
          &result->reliability_distance,
          &result->reliability_distance_ratio);
    }
    if (!recovered) {
      result->status = SHDIGI_DECODER_LDPC_FAILED;
      return result->status;
    }
    if (osd_generator != NULL) {
      float total_reliability = 0.0f;
      result->reliability_distance = 0.0f;
      for (variable = 0u; variable < 174u; ++variable) {
        const float reliability = fabsf(channel[variable]);
        total_reliability += reliability;
        if (recovered_codeword[variable] != initial_hard_bits[variable]) {
          result->reliability_distance += reliability;
        }
      }
      result->reliability_distance_ratio = total_reliability > FLT_MIN
          ? result->reliability_distance / total_reliability
          : 0.0f;
    }
    result->decode_method = osd_generator != NULL
        ? SHDIGI_LDPC_DECODE_ORDERED_STATISTICS
        : SHDIGI_LDPC_DECODE_RELIABILITY_SEARCH;
    result->parity_checks_failed = 0u;
    result->crc_valid = 1u;
    result->corrected_bits = 0u;
    for (variable = 0u; variable < 174u; ++variable) {
      if (recovered_codeword[variable] != initial_hard_bits[variable]) {
        ++result->corrected_bits;
      }
    }
    memcpy(message_bits, recovered_codeword, 91u);
    if (recovered_codeword_output != NULL) {
      memcpy(recovered_codeword_output, recovered_codeword, 174u);
    }
    result->status = SHDIGI_DECODER_OK;
    return result->status;
  }
  result->status = SHDIGI_DECODER_OK;
  if (result->status == SHDIGI_DECODER_OK &&
      recovered_codeword_output != NULL) {
    memcpy(recovered_codeword_output, hard_bits, 174u);
  }
  return result->status;
}

int32_t shdigi_decoder_decode_ldpc_174_91_f32(
    const float *bit_llrs,
    size_t llr_count,
    uint32_t maximum_iterations,
    uint8_t *message_bits,
    size_t message_capacity,
    ShDigiLDPCResult *result) {
  return shdigi_decode_ldpc_174_91_internal(
      bit_llrs,
      llr_count,
      maximum_iterations,
      message_bits,
      message_capacity,
      result,
      NULL,
      NULL,
      1);
}

static uint32_t shdigi_payload_uint(
    const uint8_t *bits,
    uint32_t first,
    uint32_t count) {
  uint32_t value = 0u;
  uint32_t index;
  for (index = 0u; index < count; ++index) {
    value = (value << 1u) | bits[first + index];
  }
  return value;
}

static uint64_t shdigi_payload_uint64(
    const uint8_t *bits,
    uint32_t first,
    uint32_t count) {
  uint64_t value = 0u;
  uint32_t index;
  for (index = 0u; index < count; ++index) {
    value = (value << 1u) | bits[first + index];
  }
  return value;
}

static void shdigi_trim_ascii(char *text) {
  size_t length;
  size_t first = 0u;
  if (text == NULL) {
    return;
  }
  length = strlen(text);
  while (first < length && text[first] == ' ') {
    ++first;
  }
  while (length > first && text[length - 1u] == ' ') {
    --length;
  }
  if (first != 0u && length > first) {
    memmove(text, text + first, length - first);
  }
  text[length - first] = '\0';
}

static int shdigi_unpack_free_text(
    const uint8_t *payload,
    char *text,
    size_t text_capacity) {
  static const char alphabet[] =
      " 0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ+-./?";
  uint8_t quotient[71];
  char decoded[14];
  int32_t character_index;
  uint32_t bit_index;

  if (payload == NULL || text == NULL || text_capacity == 0u) {
    return 0;
  }
  memcpy(quotient, payload, sizeof(quotient));
  for (character_index = 12; character_index >= 0; --character_index) {
    uint32_t remainder = 0u;
    for (bit_index = 0u; bit_index < 71u; ++bit_index) {
      const uint32_t dividend =
          (remainder << 1u) | (uint32_t)quotient[bit_index];
      quotient[bit_index] = (uint8_t)(dividend / 42u);
      remainder = dividend % 42u;
    }
    decoded[character_index] = alphabet[remainder];
  }
  decoded[13] = '\0';
  shdigi_trim_ascii(decoded);
  snprintf(text, text_capacity, "%s", decoded);
  return 1;
}

static int shdigi_unpack_telemetry(
    const uint8_t *payload,
    char *text,
    size_t text_capacity) {
  static const char hexadecimal[] = "0123456789ABCDEF";
  char decoded[19];
  uint32_t digit;
  uint32_t first = 0u;

  if (payload == NULL || text == NULL || text_capacity < 2u) {
    return 0;
  }
  decoded[0] = hexadecimal[shdigi_payload_uint(payload, 0u, 3u)];
  for (digit = 1u; digit < 18u; ++digit) {
    decoded[digit] = hexadecimal[
        shdigi_payload_uint(payload, 3u + (digit - 1u) * 4u, 4u)];
  }
  decoded[18] = '\0';
  while (first < 17u && decoded[first] == '0') {
    ++first;
  }
  snprintf(text, text_capacity, "%s", decoded + first);
  return 1;
}

static int shdigi_unpack_call28(
    uint32_t encoded,
    char *text,
    size_t text_capacity,
    uint32_t *hash_value,
    int *is_hash) {
  static const char alphabet1[] = " 0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ";
  static const char alphabet2[] = "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ";
  static const char alphabet4[] = " ABCDEFGHIJKLMNOPQRSTUVWXYZ";
  const uint32_t hash_offset = 2063592u;
  const uint32_t call_offset = 6257896u;
  const uint32_t call_count = 262177560u;
  uint32_t value;

  if (text == NULL || text_capacity == 0u || hash_value == NULL ||
      is_hash == NULL) {
    return 0;
  }
  text[0] = '\0';
  *hash_value = 0u;
  *is_hash = 0;
  if (encoded == 0u) {
    snprintf(text, text_capacity, "DE");
    return 1;
  }
  if (encoded == 1u) {
    snprintf(text, text_capacity, "QRZ");
    return 1;
  }
  if (encoded == 2u) {
    snprintf(text, text_capacity, "CQ");
    return 1;
  }
  if (encoded >= 3u && encoded <= 1002u) {
    snprintf(text, text_capacity, "CQ %03u", encoded - 3u);
    return 1;
  }
  if (encoded >= 1004u && encoded <= 532443u) {
    char letters[5];
    uint32_t count = 0u;
    value = encoded - 1003u;
    while (value != 0u && count < 4u) {
      const uint32_t digit = value % 27u;
      if (digit == 0u) {
        return 0;
      }
      letters[count++] = (char)('A' + digit - 1u);
      value /= 27u;
    }
    if (value != 0u || count == 0u) {
      return 0;
    }
    {
      char modifier[5];
      uint32_t index;
      for (index = 0u; index < count; ++index) {
        modifier[index] = letters[count - index - 1u];
      }
      modifier[count] = '\0';
      snprintf(text, text_capacity, "CQ %s", modifier);
    }
    return 1;
  }
  if (encoded >= hash_offset && encoded < call_offset) {
    *hash_value = encoded - hash_offset;
    *is_hash = 1;
    snprintf(text, text_capacity, "<...>");
    return 1;
  }
  if (encoded >= call_offset && encoded - call_offset < call_count) {
    char decoded[7];
    uint32_t i1;
    uint32_t i2;
    uint32_t i3;
    uint32_t i4;
    uint32_t i5;
    uint32_t i6;
    value = encoded - call_offset;
    i6 = value % 27u;
    value /= 27u;
    i5 = value % 27u;
    value /= 27u;
    i4 = value % 27u;
    value /= 27u;
    i3 = value % 10u;
    value /= 10u;
    i2 = value % 36u;
    value /= 36u;
    i1 = value;
    if (i1 >= 37u) {
      return 0;
    }
    decoded[0] = alphabet1[i1];
    decoded[1] = alphabet2[i2];
    decoded[2] = (char)('0' + i3);
    decoded[3] = alphabet4[i4];
    decoded[4] = alphabet4[i5];
    decoded[5] = alphabet4[i6];
    decoded[6] = '\0';
    shdigi_trim_ascii(decoded);
    if (decoded[0] == '\0') {
      return 0;
    }
    snprintf(text, text_capacity, "%s", decoded);
    return 1;
  }
  return 0;
}

static int shdigi_append_suffix(
    char *text,
    size_t text_capacity,
    const char *suffix) {
  const size_t length = strlen(text);
  const size_t suffix_length = strlen(suffix);
  if (length + suffix_length >= text_capacity) {
    return 0;
  }
  memcpy(text + length, suffix, suffix_length + 1u);
  return 1;
}

static int shdigi_unpack_call58(
    uint64_t encoded,
    char *text,
    size_t text_capacity) {
  static const char alphabet[] = " 0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ/";
  char decoded[12];
  uint32_t index;

  if (text == NULL || text_capacity == 0u) {
    return 0;
  }
  for (index = 11u; index > 0u; --index) {
    decoded[index - 1u] = alphabet[encoded % 38u];
    encoded /= 38u;
  }
  if (encoded != 0u) {
    return 0;
  }
  decoded[11] = '\0';
  shdigi_trim_ascii(decoded);
  if (decoded[0] == '\0' || strchr(decoded, ' ') != NULL) {
    return 0;
  }
  snprintf(text, text_capacity, "%s", decoded);
  return 1;
}

static int shdigi_unpack_reply2(
    uint32_t encoded,
    ShDigiDecodedMessage *result) {
  if (encoded == 0u) {
    return 1;
  }
  if (encoded == 1u) {
    snprintf(result->exchange, sizeof(result->exchange), "RRR");
  } else if (encoded == 2u) {
    snprintf(result->exchange, sizeof(result->exchange), "RR73");
  } else if (encoded == 3u) {
    snprintf(result->exchange, sizeof(result->exchange), "73");
  } else {
    return 0;
  }
  result->flags |= SHDIGI_MESSAGE_HAS_EXCHANGE;
  return 1;
}

static const char *shdigi_arrl_rac_section(uint32_t encoded) {
  static const char *const sections[85] = {
      "", "AB", "AK", "AL", "AR", "AZ", "BC", "CO", "CT", "DE",
      "EB", "EMA", "ENY", "EPA", "EWA", "GA", "GTA", "IA", "ID",
      "IL", "IN", "KS", "KY", "LA", "LAX", "MAR", "MB", "MDC",
      "ME", "MI", "MN", "MO", "MS", "MT", "NC", "ND", "NE", "NFL",
      "NH", "NL", "NLI", "NM", "NNJ", "NNY", "NT", "NTX", "NV",
      "OH", "OK", "ONE", "ONN", "ONS", "OR", "ORG", "PAC", "PR",
      "QC", "RI", "SB", "SC", "SCV", "SD", "SDG", "SF", "SFL",
      "SJV", "SK", "SNJ", "STX", "SV", "TN", "UT", "VA", "VI",
      "VT", "WCF", "WI", "WMA", "WNY", "WPA", "WTX", "WV", "WWA",
      "WY", "DX"};
  if (encoded == 0u || encoded >= 85u) {
    return NULL;
  }
  return sections[encoded];
}

static int shdigi_unpack_field_day(
    const uint8_t *payload,
    uint32_t subtype,
    ShDigiDecodedMessage *result) {
  const uint32_t encoded_call1 = shdigi_payload_uint(payload, 0u, 28u);
  const uint32_t encoded_call2 = shdigi_payload_uint(payload, 28u, 28u);
  const uint32_t acknowledged = shdigi_payload_uint(payload, 56u, 1u);
  const uint32_t transmitter_field = shdigi_payload_uint(payload, 57u, 4u);
  const uint32_t class_field = shdigi_payload_uint(payload, 61u, 3u);
  const uint32_t section_field = shdigi_payload_uint(payload, 64u, 7u);
  const uint32_t transmitters =
      transmitter_field + (subtype == 3u ? 1u : 17u);
  const char *section = shdigi_arrl_rac_section(section_field);
  char class_text[2];
  int hash_call1 = 0;
  int hash_call2 = 0;

  if (payload == NULL || result == NULL ||
      (subtype != 3u && subtype != 4u) || class_field > 5u ||
      section == NULL) {
    return 0;
  }
  if (!shdigi_unpack_call28(
          encoded_call1, result->call1, sizeof(result->call1),
          &result->hash1, &hash_call1) ||
      !shdigi_unpack_call28(
          encoded_call2, result->call2, sizeof(result->call2),
          &result->hash2, &hash_call2)) {
    return 0;
  }
  if (hash_call1) {
    result->flags |= SHDIGI_MESSAGE_CALL1_HASHED;
  }
  if (hash_call2) {
    result->flags |= SHDIGI_MESSAGE_CALL2_HASHED;
  }
  if (acknowledged != 0u) {
    result->flags |= SHDIGI_MESSAGE_ACKNOWLEDGED;
  }
  result->flags |= SHDIGI_MESSAGE_HAS_EXCHANGE;
  class_text[0] = (char)('A' + class_field);
  class_text[1] = '\0';
  snprintf(
      result->exchange,
      sizeof(result->exchange),
      "%u%s %s",
      transmitters,
      class_text,
      section);
  snprintf(
      result->text,
      sizeof(result->text),
      "%s %s %s%s",
      result->call1,
      result->call2,
      acknowledged != 0u ? "R " : "",
      result->exchange);
  return 1;
}

static int shdigi_unpack_grid25(
    uint32_t encoded,
    char *grid,
    size_t grid_capacity) {
  const uint32_t grid_count = 18u * 18u * 10u * 10u * 24u * 24u;
  uint32_t first;
  uint32_t second;
  uint32_t third;
  uint32_t fourth;
  uint32_t fifth;
  uint32_t sixth;
  uint32_t value = encoded;

  if (grid == NULL || grid_capacity < 7u || encoded >= grid_count) {
    return 0;
  }
  sixth = value % 24u;
  value /= 24u;
  fifth = value % 24u;
  value /= 24u;
  fourth = value % 10u;
  value /= 10u;
  third = value % 10u;
  value /= 10u;
  second = value % 18u;
  value /= 18u;
  first = value;
  if (first >= 18u) {
    return 0;
  }
  grid[0] = (char)('A' + first);
  grid[1] = (char)('A' + second);
  grid[2] = (char)('0' + third);
  grid[3] = (char)('0' + fourth);
  grid[4] = (char)('A' + fifth);
  grid[5] = (char)('A' + sixth);
  grid[6] = '\0';
  return 1;
}

static int shdigi_unpack_eu_vhf_contest(
    const uint8_t *payload,
    ShDigiDecodedMessage *result) {
  const uint32_t hash12 = shdigi_payload_uint(payload, 0u, 12u);
  const uint32_t hash22 = shdigi_payload_uint(payload, 12u, 22u);
  const uint32_t acknowledged = shdigi_payload_uint(payload, 34u, 1u);
  const uint32_t report_field = shdigi_payload_uint(payload, 35u, 3u);
  const uint32_t serial = shdigi_payload_uint(payload, 38u, 11u);
  const uint32_t grid25 = shdigi_payload_uint(payload, 49u, 25u);

  if (payload == NULL || result == NULL ||
      !shdigi_unpack_grid25(grid25, result->grid, sizeof(result->grid))) {
    return 0;
  }
  snprintf(result->call1, sizeof(result->call1), "<...>");
  snprintf(result->call2, sizeof(result->call2), "<...>");
  result->hash1 = hash12;
  result->hash2 = hash22;
  result->flags |= SHDIGI_MESSAGE_CALL1_HASHED |
                   SHDIGI_MESSAGE_CALL2_HASHED |
                   SHDIGI_MESSAGE_HAS_GRID |
                   SHDIGI_MESSAGE_HAS_EXCHANGE;
  if (acknowledged != 0u) {
    result->flags |= SHDIGI_MESSAGE_ACKNOWLEDGED;
  }
  snprintf(
      result->exchange,
      sizeof(result->exchange),
      "%02u%04u",
      52u + report_field,
      serial);
  snprintf(
      result->text,
      sizeof(result->text),
      "<...> <...> %s%s %s",
      acknowledged != 0u ? "R " : "",
      result->exchange,
      result->grid);
  return 1;
}

static const char *shdigi_rtty_state_province(uint32_t encoded) {
  static const char *const values[66] = {
      "", "AL", "AK", "AZ", "AR", "CA", "CO", "CT", "DE", "FL",
      "GA", "HI", "ID", "IL", "IN", "IA", "KS", "KY", "LA", "ME",
      "MD", "MA", "MI", "MN", "MS", "MO", "MT", "NE", "NV", "NH",
      "NJ", "NM", "NY", "NC", "ND", "OH", "OK", "OR", "PA", "RI",
      "SC", "SD", "TN", "TX", "UT", "VT", "VA", "WA", "WV", "WI",
      "WY", "NB", "NS", "QC", "ON", "MB", "SK", "AB", "BC", "NWT",
      "NF", "LB", "NU", "YT", "PEI", "DC"};
  if (encoded < 8001u || encoded > 8065u) {
    return NULL;
  }
  return values[encoded - 8000u];
}

static int shdigi_unpack_rtty_roundup(
    const uint8_t *payload,
    ShDigiDecodedMessage *result) {
  const uint32_t thank_you = shdigi_payload_uint(payload, 0u, 1u);
  const uint32_t encoded_call1 = shdigi_payload_uint(payload, 1u, 28u);
  const uint32_t encoded_call2 = shdigi_payload_uint(payload, 29u, 28u);
  const uint32_t acknowledged = shdigi_payload_uint(payload, 57u, 1u);
  const uint32_t report_field = shdigi_payload_uint(payload, 58u, 3u);
  const uint32_t exchange_field = shdigi_payload_uint(payload, 61u, 13u);
  const char *state_province = NULL;
  char report_text[4];
  char exchange_text[5];
  int hash_call1 = 0;
  int hash_call2 = 0;

  if (payload == NULL || result == NULL || exchange_field == 8000u ||
      exchange_field > 8065u) {
    return 0;
  }
  if (!shdigi_unpack_call28(
          encoded_call1, result->call1, sizeof(result->call1),
          &result->hash1, &hash_call1) ||
      !shdigi_unpack_call28(
          encoded_call2, result->call2, sizeof(result->call2),
          &result->hash2, &hash_call2)) {
    return 0;
  }
  if (hash_call1) {
    result->flags |= SHDIGI_MESSAGE_CALL1_HASHED;
  }
  if (hash_call2) {
    result->flags |= SHDIGI_MESSAGE_CALL2_HASHED;
  }
  if (acknowledged != 0u) {
    result->flags |= SHDIGI_MESSAGE_ACKNOWLEDGED;
  }
  if (thank_you != 0u) {
    result->flags |= SHDIGI_MESSAGE_THANK_YOU;
  }
  result->flags |= SHDIGI_MESSAGE_HAS_EXCHANGE;
  report_text[0] = (char)('0' + (52u + report_field) / 10u);
  report_text[1] = (char)('0' + (52u + report_field) % 10u);
  report_text[2] = '9';
  report_text[3] = '\0';
  if (exchange_field <= 7999u) {
    snprintf(exchange_text, sizeof(exchange_text), "%04u", exchange_field);
  } else {
    state_province = shdigi_rtty_state_province(exchange_field);
    if (state_province == NULL) {
      return 0;
    }
    snprintf(exchange_text, sizeof(exchange_text), "%s", state_province);
  }
  snprintf(
      result->exchange,
      sizeof(result->exchange),
      "%s %s",
      report_text,
      exchange_text);
  snprintf(
      result->text,
      sizeof(result->text),
      "%s%s %s %s%s",
      thank_you != 0u ? "TU; " : "",
      result->call1,
      result->call2,
      acknowledged != 0u ? "R " : "",
      result->exchange);
  return 1;
}

static int shdigi_unpack_exchange15(
    uint32_t encoded,
    int acknowledged,
    ShDigiDecodedMessage *result) {
  char value[8];
  value[0] = '\0';

  if (encoded == 32373u) {
    if (acknowledged) {
      return 0;
    }
    snprintf(result->exchange, sizeof(result->exchange), "RR73");
  } else if (encoded < 32400u) {
    uint32_t remainder = encoded;
    const uint32_t digit2 = remainder % 10u;
    remainder /= 10u;
    const uint32_t digit1 = remainder % 10u;
    remainder /= 10u;
    {
      const uint32_t letter2 = remainder % 18u;
      const uint32_t letter1 = remainder / 18u;
      if (letter1 >= 18u) {
        return 0;
      }
      value[0] = (char)('A' + letter1);
      value[1] = (char)('A' + letter2);
      value[2] = (char)('0' + digit1);
      value[3] = (char)('0' + digit2);
      value[4] = '\0';
    }
    snprintf(result->grid, sizeof(result->grid), "%s", value);
    snprintf(
        result->exchange,
        sizeof(result->exchange),
        acknowledged ? "R %s" : "%s",
        value);
    result->flags |= SHDIGI_MESSAGE_HAS_GRID;
  } else if (encoded == 32400u || encoded == 32401u) {
    /* 32401 is WSJT-X's bare "call1 call2" (irpt 1). */
    if (acknowledged) {
      return 0;
    }
  } else if (encoded == 32403u) {
    /* WSJT-X sends RR73 as the grid square (32373), but its unpacker also
       reads irpt 3, which other FT8 programs send. */
    if (acknowledged) {
      return 0;
    }
    snprintf(result->exchange, sizeof(result->exchange), "RR73");
  } else if (encoded == 32402u) {
    if (acknowledged) {
      return 0;
    }
    snprintf(result->exchange, sizeof(result->exchange), "RRR");
  } else if (encoded == 32404u) {
    if (acknowledged) {
      return 0;
    }
    snprintf(result->exchange, sizeof(result->exchange), "73");
  } else if (encoded >= 32405u && encoded <= 32505u) {
    /* WSJT-X: isnr = irpt - 35, and -50..-31 are sent as +51..+70. */
    int32_t report = (int32_t)(encoded - 32400u) - 35;
    if (report > 50) {
      report -= 101;
    }
    result->report_db = report;
    result->flags |= SHDIGI_MESSAGE_HAS_REPORT;
    if (report >= 0) {
      snprintf(value, sizeof(value), "+%02d", (int)report);
    } else {
      snprintf(value, sizeof(value), "-%02d", (int)-report);
    }
    snprintf(
        result->exchange,
        sizeof(result->exchange),
        acknowledged ? "R%s" : "%s",
        value);
  } else {
    return 0;
  }
  if (result->exchange[0] != '\0') {
    result->flags |= SHDIGI_MESSAGE_HAS_EXCHANGE;
  }
  return 1;
}

/* FT4/FT2 payload whitening (published protocol constant). */
static const uint8_t shdigi_ft4_whitening[77] = {
    0,1,0,0,1,0,1,0,0,1,0,1,1,1,1,0,1,0,0,0,1,0,
    0,1,1,0,1,1,0,1,0,0,1,0,1,1,0,0,0,0,1,0,0,0,
    1,0,1,0,0,1,1,1,1,0,0,1,0,1,0,1,0,1,0,1,1,0,
    1,1,1,1,1,0,0,0,1,0,1};

int32_t shdigi_decoder_unpack_message(
    int32_t mode,
    const uint8_t *message_bits,
    size_t message_bit_count,
    ShDigiDecodedMessage *result) {
  const uint8_t *const ft4_whitening = shdigi_ft4_whitening;
  uint8_t payload[77];
  uint32_t c28a;
  uint32_t c28b;
  uint32_t suffix_a;
  uint32_t suffix_b;
  uint32_t acknowledged;
  uint32_t exchange15;
  uint32_t message_type;
  int hash_a = 0;
  int hash_b = 0;
  uint32_t index;
  uint32_t supplied_size;
  int32_t crc_status;

  if (result == NULL) {
    return SHDIGI_DECODER_INVALID_ARGUMENT;
  }
  supplied_size = result->struct_size;
  if (supplied_size < sizeof(*result)) {
    return SHDIGI_DECODER_INVALID_ARGUMENT;
  }
  memset(result, 0, sizeof(*result));
  result->struct_size = (uint32_t)sizeof(*result);
  result->abi_version = SHDIGI_DECODER_ABI_VERSION;
  result->mode = mode;
  result->status = SHDIGI_DECODER_INVALID_ARGUMENT;
  result->report_db = INT32_MIN;
  if (message_bits == NULL || message_bit_count != 91u) {
    return result->status;
  }
  if (mode != SHDIGI_DECODER_MODE_FT8 && mode != SHDIGI_DECODER_MODE_FT4 &&
      mode != SHDIGI_DECODER_MODE_FT2) {
    result->status = SHDIGI_DECODER_UNSUPPORTED_MODE;
    return result->status;
  }
  crc_status = shdigi_decoder_validate_crc14(message_bits, message_bit_count);
  if (crc_status != SHDIGI_DECODER_OK) {
    result->status = crc_status;
    return result->status;
  }
  for (index = 0u; index < 77u; ++index) {
    payload[index] = message_bits[index];
    if (mode != SHDIGI_DECODER_MODE_FT8) {
      payload[index] ^= ft4_whitening[index];
    }
  }
  if (mode != SHDIGI_DECODER_MODE_FT8) {
    result->flags |= SHDIGI_MESSAGE_FT4_DESCRAMBLED;
  }
  c28a = shdigi_payload_uint(payload, 0u, 28u);
  suffix_a = shdigi_payload_uint(payload, 28u, 1u);
  c28b = shdigi_payload_uint(payload, 29u, 28u);
  suffix_b = shdigi_payload_uint(payload, 57u, 1u);
  acknowledged = shdigi_payload_uint(payload, 58u, 1u);
  exchange15 = shdigi_payload_uint(payload, 59u, 15u);
  message_type = shdigi_payload_uint(payload, 74u, 3u);
  result->message_type = message_type;
  if (message_type == 0u) {
    const uint32_t subtype = shdigi_payload_uint(payload, 71u, 3u);
    result->subtype = subtype;
    if (subtype == 0u) {
      if (!shdigi_unpack_free_text(
              payload, result->text, sizeof(result->text))) {
        result->status = SHDIGI_DECODER_INVALID_PAYLOAD;
        return result->status;
      }
      result->status = SHDIGI_DECODER_OK;
      return result->status;
    }
    if (subtype == 1u) {
      const uint32_t compound_call1 = shdigi_payload_uint(payload, 0u, 28u);
      const uint32_t compound_call2 = shdigi_payload_uint(payload, 28u, 28u);
      const uint32_t third_hash10 = shdigi_payload_uint(payload, 56u, 10u);
      const uint32_t report5 = shdigi_payload_uint(payload, 66u, 5u);
      const int32_t report = (int32_t)(2u * report5) - 30;
      char report_text[8];

      if (!shdigi_unpack_call28(
              compound_call1, result->call1, sizeof(result->call1),
              &result->hash1, &hash_a) ||
          !shdigi_unpack_call28(
              compound_call2, result->call2, sizeof(result->call2),
              &result->hash2, &hash_b) ||
          hash_a || hash_b) {
        result->status = SHDIGI_DECODER_INVALID_PAYLOAD;
        return result->status;
      }
      if (report >= 0) {
        snprintf(report_text, sizeof(report_text), "+%02d", (int)report);
      } else {
        snprintf(report_text, sizeof(report_text), "-%02d", (int)-report);
      }
      result->hash1 = 0u;
      result->hash2 = third_hash10;
      result->report_db = report;
      result->flags |= SHDIGI_MESSAGE_THIRD_CALL_HASHED |
                       SHDIGI_MESSAGE_HAS_REPORT |
                       SHDIGI_MESSAGE_HAS_EXCHANGE;
      snprintf(result->exchange, sizeof(result->exchange), "%s", report_text);
      snprintf(
          result->text,
          sizeof(result->text),
          "%s RR73; %s <...> %s",
          result->call1,
          result->call2,
          report_text);
      result->status = SHDIGI_DECODER_OK;
      return result->status;
    }
    if (subtype == 5u) {
      if (!shdigi_unpack_telemetry(
              payload, result->text, sizeof(result->text))) {
        result->status = SHDIGI_DECODER_INVALID_PAYLOAD;
        return result->status;
      }
      result->status = SHDIGI_DECODER_OK;
      return result->status;
    }
    if (subtype == 3u || subtype == 4u) {
      if (!shdigi_unpack_field_day(payload, subtype, result)) {
        result->status = SHDIGI_DECODER_INVALID_PAYLOAD;
        return result->status;
      }
      result->status = SHDIGI_DECODER_OK;
      return result->status;
    }
    result->status = SHDIGI_DECODER_UNSUPPORTED_MESSAGE;
    return result->status;
  }
  if (message_type == 4u) {
    const uint32_t hash12 = shdigi_payload_uint(payload, 0u, 12u);
    const uint64_t call58 = shdigi_payload_uint64(payload, 12u, 58u);
    const uint32_t hashed_second = shdigi_payload_uint(payload, 70u, 1u);
    const uint32_t reply2 = shdigi_payload_uint(payload, 71u, 2u);
    const uint32_t cq = shdigi_payload_uint(payload, 73u, 1u);
    char nonstandard_call[16];

    if (!shdigi_unpack_call58(
            call58, nonstandard_call, sizeof(nonstandard_call)) ||
        !shdigi_unpack_reply2(reply2, result)) {
      result->status = SHDIGI_DECODER_INVALID_PAYLOAD;
      return result->status;
    }
    if (cq != 0u) {
      if (reply2 != 0u) {
        result->status = SHDIGI_DECODER_INVALID_PAYLOAD;
        return result->status;
      }
      snprintf(result->call1, sizeof(result->call1), "CQ");
      snprintf(result->call2, sizeof(result->call2), "%s", nonstandard_call);
    } else if (hashed_second != 0u) {
      snprintf(result->call1, sizeof(result->call1), "%s", nonstandard_call);
      snprintf(result->call2, sizeof(result->call2), "<...>");
      result->hash2 = hash12;
      result->flags |= SHDIGI_MESSAGE_CALL2_HASHED;
    } else {
      snprintf(result->call1, sizeof(result->call1), "<...>");
      snprintf(result->call2, sizeof(result->call2), "%s", nonstandard_call);
      result->hash1 = hash12;
      result->flags |= SHDIGI_MESSAGE_CALL1_HASHED;
    }
    if (result->exchange[0] != '\0') {
      snprintf(
          result->text,
          sizeof(result->text),
          "%s %s %s",
          result->call1,
          result->call2,
          result->exchange);
    } else {
      snprintf(
          result->text,
          sizeof(result->text),
          "%s %s",
          result->call1,
          result->call2);
    }
    result->status = SHDIGI_DECODER_OK;
    return result->status;
  }
  if (message_type == 5u) {
    if (!shdigi_unpack_eu_vhf_contest(payload, result)) {
      result->status = SHDIGI_DECODER_INVALID_PAYLOAD;
      return result->status;
    }
    result->status = SHDIGI_DECODER_OK;
    return result->status;
  }
  if (message_type == 3u) {
    if (!shdigi_unpack_rtty_roundup(payload, result)) {
      result->status = SHDIGI_DECODER_INVALID_PAYLOAD;
      return result->status;
    }
    result->status = SHDIGI_DECODER_OK;
    return result->status;
  }
  if (message_type != 1u && message_type != 2u) {
    result->status = SHDIGI_DECODER_UNSUPPORTED_MESSAGE;
    return result->status;
  }
  if (!shdigi_unpack_call28(
          c28a, result->call1, sizeof(result->call1),
          &result->hash1, &hash_a) ||
      !shdigi_unpack_call28(
          c28b, result->call2, sizeof(result->call2),
          &result->hash2, &hash_b)) {
    result->status = SHDIGI_DECODER_INVALID_PAYLOAD;
    return result->status;
  }
  if (hash_a) {
    result->flags |= SHDIGI_MESSAGE_CALL1_HASHED;
  }
  if (hash_b) {
    result->flags |= SHDIGI_MESSAGE_CALL2_HASHED;
  }
  if (suffix_a != 0u) {
    if (c28a < 2063592u || !shdigi_append_suffix(
            result->call1, sizeof(result->call1),
            message_type == 1u ? "/R" : "/P")) {
      result->status = SHDIGI_DECODER_INVALID_PAYLOAD;
      return result->status;
    }
    result->flags |= SHDIGI_MESSAGE_CALL1_SUFFIX;
  }
  if (suffix_b != 0u) {
    if (c28b < 2063592u || !shdigi_append_suffix(
            result->call2, sizeof(result->call2),
            message_type == 1u ? "/R" : "/P")) {
      result->status = SHDIGI_DECODER_INVALID_PAYLOAD;
      return result->status;
    }
    result->flags |= SHDIGI_MESSAGE_CALL2_SUFFIX;
  }
  if (acknowledged != 0u) {
    result->flags |= SHDIGI_MESSAGE_ACKNOWLEDGED;
  }
  if (!shdigi_unpack_exchange15(exchange15, acknowledged != 0u, result)) {
    result->status = SHDIGI_DECODER_INVALID_PAYLOAD;
    return result->status;
  }
  if (result->exchange[0] != '\0') {
    snprintf(
        result->text,
        sizeof(result->text),
        "%s %s %s",
        result->call1,
        result->call2,
        result->exchange);
  } else {
    snprintf(
        result->text,
        sizeof(result->text),
        "%s %s",
        result->call1,
        result->call2);
  }
  result->status = SHDIGI_DECODER_OK;
  return result->status;
}

int32_t shdigi_decoder_default_window_decode_config(
    int32_t mode,
    ShDigiWindowDecodeConfig *config) {
  ShDigiSearchConfig search;
  int32_t status;
  if (config == NULL) {
    return SHDIGI_DECODER_INVALID_ARGUMENT;
  }
  status = shdigi_decoder_default_search_config(mode, &search);
  if (status != SHDIGI_DECODER_OK) {
    return status;
  }
  memset(config, 0, sizeof(*config));
  config->struct_size = (uint32_t)sizeof(*config);
  config->abi_version = SHDIGI_DECODER_ABI_VERSION;
  config->mode = mode;
  config->sample_rate = SHDIGI_REQUIRED_SAMPLE_RATE;
  config->minimum_frequency_hz = search.minimum_frequency_hz;
  config->maximum_frequency_hz = search.maximum_frequency_hz;
  config->minimum_sync_score = search.minimum_sync_score;
  config->maximum_candidates = search.maximum_candidates;
  config->maximum_ldpc_iterations = 50u;
  if (mode == SHDIGI_DECODER_MODE_FT8) {
    config->options =
        SHDIGI_WINDOW_OPTION_WSJT_FT8_PIPELINE |
        SHDIGI_WINDOW_OPTION_WSJT_FT8_SUBTRACTION |
        SHDIGI_WINDOW_OPTION_WSJT_FT8_RESIDUAL_PASSES |
        SHDIGI_WINDOW_OPTION_BP_CANDIDATE_FALLBACK;
  } else if (mode == SHDIGI_DECODER_MODE_FT4 ||
             mode == SHDIGI_DECODER_MODE_FT2) {
    config->options = SHDIGI_WINDOW_OPTION_WSJT_FT4_PIPELINE;
  }
  return SHDIGI_DECODER_OK;
}

static float shdigi_sync_score_to_snr(float sync_score) {
  double estimated;
  if (sync_score < 1.0e-6f) {
    sync_score = 1.0e-6f;
  }
  estimated = 40.0 * log10(sync_score);
  if (estimated < -30.0) {
    estimated = -30.0;
  } else if (estimated > 30.0) {
    estimated = 30.0;
  }
  return (float)estimated;
}

/* Index of an earlier result with the same message, or -1.  As in WSJT-X,
   a message decodes once per window: one station cannot send the same text
   on two frequencies, so a repeat elsewhere in the passband is an image or a
   neighbouring hypothesis of the same signal (strong signals can leave weak
   copies hundreds of hertz away). */
static int32_t shdigi_window_result_duplicate_index(
    const ShDigiWindowDecodeResult *results,
    uint32_t result_count,
    size_t result_stride_bytes,
    const ShDigiWindowDecodeResult *candidate) {
  uint32_t index;
  for (index = 0u; index < result_count; ++index) {
    const ShDigiWindowDecodeResult *existing =
        (const ShDigiWindowDecodeResult *)(
            (const uint8_t *)results + (size_t)index * result_stride_bytes);
    if (strcmp(existing->text, candidate->text) == 0 &&
        existing->hash1 == candidate->hash1 &&
        existing->hash2 == candidate->hash2) {
      return (int32_t)index;
    }
  }
  return -1;
}

/* Costas reference tones at 200 samples/s, optionally shifted by a small
   frequency offset.  Built once per candidate instead of evaluating
   cos/sin for every sample of every trial alignment. */
static void shdigi_ft8_costas_references(
    float frequency_offset_hz,
    ShDigiComplex references[7][32]) {
  static const uint8_t costas[7] = {3u, 1u, 4u, 0u, 6u, 5u, 2u};
  uint32_t costas_index;
  for (costas_index = 0u; costas_index < 7u; ++costas_index) {
    uint32_t sample;
    for (sample = 0u; sample < 32u; ++sample) {
      const double phase = -2.0 * M_PI * sample *
          ((double)costas[costas_index] / 32.0 +
           (double)frequency_offset_hz / 200.0);
      references[costas_index][sample].real = (float)cos(phase);
      references[costas_index][sample].imaginary = (float)sin(phase);
    }
  }
}

static float shdigi_ft8_downsampled_sync(
    const ShDigiComplex samples[3200],
    int32_t start_sample,
    const ShDigiComplex references[7][32]) {
  const int32_t usable_sample_count = 2812;
  float sync = 0.0f;
  uint32_t costas_index;

  for (costas_index = 0u; costas_index < 7u; ++costas_index) {
    uint32_t block;
    for (block = 0u; block < 3u; ++block) {
      const int32_t symbol_start = start_sample +
          (int32_t)(costas_index + block * 36u) * 32;
      ShDigiComplex correlation = {0.0f, 0.0f};
      uint32_t sample;
      if (symbol_start < 0 || symbol_start + 31 >= usable_sample_count) {
        continue;
      }
      for (sample = 0u; sample < 32u; ++sample) {
        correlation = shdigi_complex_add(
            correlation,
            shdigi_complex_multiply(
                samples[symbol_start + (int32_t)sample],
                references[costas_index][sample]));
      }
      sync += correlation.real * correlation.real +
          correlation.imaginary * correlation.imaginary;
    }
  }
  return sync;
}

static void shdigi_normalize_ft8_metric(float metric[174]) {
  double mean = 0.0;
  double mean_square = 0.0;
  double variance;
  double sigma;
  uint32_t bit;
  for (bit = 0u; bit < 174u; ++bit) {
    mean += metric[bit];
    mean_square += (double)metric[bit] * metric[bit];
  }
  mean /= 174.0;
  mean_square /= 174.0;
  variance = mean_square - mean * mean;
  sigma = sqrt(variance > 0.0 ? variance : mean_square);
  if (sigma <= DBL_MIN) {
    return;
  }
  for (bit = 0u; bit < 174u; ++bit) {
    metric[bit] = (float)(2.83 * metric[bit] / sigma);
  }
}

static int32_t shdigi_ft8_downsampled_metrics_signed(
    ShDigiFT8DownsampleContext *context,
    int32_t initial_frame_start_sample,
    float initial_base_frequency_hz,
    int squared_metrics,
    float metrics[5][174],
    int32_t *refined_frame_start_sample,
    float *refined_base_frequency_hz) {
  static const uint8_t graymap[8] = {0u, 1u, 3u, 2u, 5u, 6u, 4u, 7u};
  ShDigiComplex downsampled[3200];
  ShDigiComplex symbols[79][8];
  ShDigiComplex references[7][32];
  int32_t best_start = (int32_t)lround(initial_frame_start_sample / 60.0);
  float best_frequency_offset = 0.0f;
  float best_sync = -1.0f;
  int32_t offset;
  uint32_t symbol;
  uint32_t bit;
  int32_t status = shdigi_ft8_downsample(
      context, initial_base_frequency_hz, downsampled);
  if (status != SHDIGI_DECODER_OK) {
    return status;
  }

  shdigi_ft8_costas_references(0.0f, references);
  {
    const int32_t initial_start = best_start;
    for (offset = -10; offset <= 10; ++offset) {
      const float sync = shdigi_ft8_downsampled_sync(
          downsampled, initial_start + offset, references);
      if (sync > best_sync) {
        best_sync = sync;
        best_start = initial_start + offset;
      }
    }
  }
  best_sync = -1.0f;
  for (offset = -5; offset <= 5; ++offset) {
    const float frequency_offset = 0.5f * offset;
    float sync;
    shdigi_ft8_costas_references(frequency_offset, references);
    sync = shdigi_ft8_downsampled_sync(downsampled, best_start, references);
    if (sync > best_sync) {
      best_sync = sync;
      best_frequency_offset = frequency_offset;
    }
  }
  status = shdigi_ft8_downsample(
      context,
      initial_base_frequency_hz + best_frequency_offset,
      downsampled);
  if (status != SHDIGI_DECODER_OK) {
    return status;
  }
  shdigi_ft8_costas_references(0.0f, references);
  {
    const int32_t initial_best_start = best_start;
    best_sync = -1.0f;
    for (offset = -4; offset <= 4; ++offset) {
      const float sync = shdigi_ft8_downsampled_sync(
          downsampled, initial_best_start + offset, references);
      if (sync > best_sync) {
        best_sync = sync;
        best_start = initial_best_start + offset;
      }
    }
  }

  memset(symbols, 0, sizeof(symbols));
  for (symbol = 0u; symbol < 79u; ++symbol) {
    float real[32] = {0.0f};
    float imaginary[32] = {0.0f};
    const int32_t symbol_start = best_start + (int32_t)symbol * 32;
    uint32_t sample;
    if (symbol_start >= 0 && symbol_start + 31 < 2812) {
      for (sample = 0u; sample < 32u; ++sample) {
        real[sample] = downsampled[symbol_start + (int32_t)sample].real;
        imaginary[sample] =
            downsampled[symbol_start + (int32_t)sample].imaginary;
      }
    }
    shdigi_fft(real, imaginary, 32u);
    for (sample = 0u; sample < 8u; ++sample) {
      symbols[symbol][sample].real = real[sample];
      symbols[symbol][sample].imaginary = imaginary[sample];
    }
  }

  {
    uint32_t hard_sync = 0u;
    uint32_t costas_index;
    for (costas_index = 0u; costas_index < 7u; ++costas_index) {
      uint32_t block;
      for (block = 0u; block < 3u; ++block) {
        const uint32_t sync_symbol = costas_index + block * 36u;
        uint32_t tone;
        uint32_t strongest_tone = 0u;
        float strongest = -1.0f;
        for (tone = 0u; tone < 8u; ++tone) {
          const float magnitude =
              shdigi_complex_magnitude(symbols[sync_symbol][tone]);
          if (magnitude > strongest) {
            strongest = magnitude;
            strongest_tone = tone;
          }
        }
        if (strongest_tone == k_ft8_sync_tones[costas_index]) {
          ++hard_sync;
        }
      }
    }
    if (hard_sync <= 6u) {
      return SHDIGI_DECODER_NO_SYNC;
    }
  }

  memset(metrics, 0, 5u * 174u * sizeof(float));
  for (symbol = 1u; symbol <= 3u; ++symbol) {
    const uint32_t hypothesis_count = 1u << (3u * symbol);
    uint32_t half;
    for (half = 0u; half < 2u; ++half) {
      uint32_t data_symbol;
      for (data_symbol = 0u;
           data_symbol < 29u;
           data_symbol += symbol) {
        float hypothesis_metric[512];
        const uint32_t first_symbol =
            data_symbol + (half == 0u ? 7u : 43u);
        const uint32_t first_bit = data_symbol * 3u + half * 87u;
        uint32_t hypothesis;
        for (hypothesis = 0u;
             hypothesis < hypothesis_count;
             ++hypothesis) {
          const uint32_t label1 = hypothesis / 64u;
          const uint32_t label2 = (hypothesis & 63u) / 8u;
          const uint32_t label3 = hypothesis & 7u;
          ShDigiComplex sum = {0.0f, 0.0f};
          if (symbol == 3u) {
            sum = shdigi_complex_add(
                sum, symbols[first_symbol][graymap[label1]]);
          }
          if (symbol >= 2u) {
            sum = shdigi_complex_add(
                sum,
                symbols[first_symbol + symbol - 2u][graymap[label2]]);
          }
          sum = shdigi_complex_add(
              sum,
              symbols[first_symbol + symbol - 1u][graymap[label3]]);
          hypothesis_metric[hypothesis] = shdigi_complex_magnitude(sum);
          if (squared_metrics) {
            hypothesis_metric[hypothesis] *= hypothesis_metric[hypothesis];
          }
        }
        for (bit = 0u; bit < 3u * symbol; ++bit) {
          const uint32_t destination = first_bit + bit;
          const uint32_t mask = 1u << (3u * symbol - 1u - bit);
          float maximum_zero = -FLT_MAX;
          float maximum_one = -FLT_MAX;
          if (destination >= 174u) {
            continue;
          }
          for (hypothesis = 0u;
               hypothesis < hypothesis_count;
               ++hypothesis) {
            if ((hypothesis & mask) != 0u) {
              if (hypothesis_metric[hypothesis] > maximum_one) {
                maximum_one = hypothesis_metric[hypothesis];
              }
            } else if (hypothesis_metric[hypothesis] > maximum_zero) {
              maximum_zero = hypothesis_metric[hypothesis];
            }
          }
          metrics[symbol - 1u][destination] = maximum_one - maximum_zero;
          if (symbol == 1u) {
            const float denominator = fmaxf(maximum_one, maximum_zero);
            metrics[3][destination] = denominator > 0.0f
                ? (maximum_one - maximum_zero) / denominator
                : 0.0f;
          }
        }
      }
    }
  }
  for (bit = 0u; bit < 174u; ++bit) {
    uint32_t metric_index;
    uint32_t strongest_metric = 0u;
    for (metric_index = 1u; metric_index < 3u; ++metric_index) {
      if (fabsf(metrics[metric_index][bit]) >
          fabsf(metrics[strongest_metric][bit])) {
        strongest_metric = metric_index;
      }
    }
    metrics[4][bit] = metrics[strongest_metric][bit];
  }
  for (symbol = 0u; symbol < 5u; ++symbol) {
    shdigi_normalize_ft8_metric(metrics[symbol]);
  }
  *refined_frame_start_sample = best_start * 60;
  *refined_base_frequency_hz =
      initial_base_frequency_hz + best_frequency_offset;
  return SHDIGI_DECODER_OK;
}

static int32_t shdigi_ft8_downsampled_metrics(
    ShDigiFT8DownsampleContext *context,
    uint32_t initial_frame_start_sample,
    float initial_base_frequency_hz,
    int squared_metrics,
    float metrics[5][174],
    uint32_t *refined_frame_start_sample,
    float *refined_base_frequency_hz) {
  int32_t refined = 0;
  const int32_t status = shdigi_ft8_downsampled_metrics_signed(
      context, (int32_t)initial_frame_start_sample,
      initial_base_frequency_hz, squared_metrics, metrics, &refined,
      refined_base_frequency_hz);
  if (status == SHDIGI_DECODER_OK) {
    *refined_frame_start_sample = refined < 0 ? 0u : (uint32_t)refined;
  }
  return status;
}

/* WSJT-X ft8b's checks on a CRC-valid FT8 payload: drop i3/n3 values no
   transmitter sends and the all-zero codeword.  Its '/R' and 'TU; '
   rule (contest-only forms seen outside a contest) is applied here only
   to ordered-statistics decodes, which are where noise slips through, so
   real contest traffic decoded by BP is never dropped; so is rejecting an
   OSD decode whose two callsigns are both unresolved hashes. */
static int shdigi_ft8_payload_plausible(
    const uint8_t message_bits[91],
    const ShDigiDecodedMessage *message,
    const ShDigiLDPCResult *ldpc) {
  const uint32_t n3 = shdigi_payload_uint(message_bits, 71u, 3u);
  const uint32_t i3 = shdigi_payload_uint(message_bits, 74u, 3u);
  uint32_t index;
  int any_set = 0;
  for (index = 0u; index < 91u; ++index) {
    any_set |= message_bits[index] != 0u;
  }
  if (!any_set || i3 > 5u || (i3 == 0u && (n3 > 6u || n3 == 2u))) {
    return 0;
  }
  if (ldpc != NULL &&
      ldpc->decode_method == SHDIGI_LDPC_DECODE_ORDERED_STATISTICS &&
      i3 >= 1u && i3 <= 3u &&
      (strstr(message->text, "/R") != NULL ||
       strncmp(message->text, "TU; ", 4u) == 0)) {
    return 0;
  }
  /* An ordered-statistics decode naming no callsign we can resolve is
     almost always noise that happened to pass the CRC. */
  if (ldpc != NULL &&
      ldpc->decode_method == SHDIGI_LDPC_DECODE_ORDERED_STATISTICS &&
      strncmp(message->text, "<...> <...>", 11u) == 0) {
    return 0;
  }
  return 1;
}

static int32_t shdigi_decode_ft8_downsampled_signed(
    ShDigiFT8DownsampleContext *context,
    const ShDigiWindowDecodeConfig *config,
    int32_t initial_frame_start_sample,
    float initial_base_frequency_hz,
    ShDigiLDPCResult *ldpc,
    ShDigiDecodedMessage *message,
    uint8_t recovered_codeword[174],
    int squared_metrics,
    int allow_deep_fallback,
    int32_t *refined_frame_start_sample,
    float *refined_base_frequency_hz) {
  ShDigiOSDGenerator osd_generator;
  float metrics[5][174];
  uint8_t message_bits[91];
  uint32_t pass;
  const uint32_t maximum_iterations =
      config->maximum_ldpc_iterations == 0u ||
          config->maximum_ldpc_iterations > 30u
      ? 30u
      : config->maximum_ldpc_iterations;
  int32_t status = shdigi_ft8_downsampled_metrics_signed(
      context,
      initial_frame_start_sample,
      initial_base_frequency_hz,
      squared_metrics,
      metrics,
      refined_frame_start_sample,
      refined_base_frequency_hz);
  memset(&osd_generator, 0, sizeof(osd_generator));
  if (status != SHDIGI_DECODER_OK) {
    return status;
  }
  for (pass = 0u; pass < 5u; ++pass) {
    memset(ldpc, 0, sizeof(*ldpc));
    ldpc->struct_size = (uint32_t)sizeof(*ldpc);
    status = shdigi_decode_ldpc_174_91_internal(
        metrics[pass],
        174u,
        maximum_iterations,
        message_bits,
        sizeof(message_bits),
        ldpc,
        recovered_codeword,
        &osd_generator,
        allow_deep_fallback);
    if (status != SHDIGI_DECODER_OK) {
      continue;
    }
    memset(message, 0, sizeof(*message));
    message->struct_size = (uint32_t)sizeof(*message);
    status = shdigi_decoder_unpack_message(
        SHDIGI_DECODER_MODE_FT8,
        message_bits,
        sizeof(message_bits),
        message);
    if (status == SHDIGI_DECODER_OK && message->text[0] != '\0' &&
        shdigi_ft8_payload_plausible(message_bits, message, ldpc)) {
      return status;
    }
  }
  return SHDIGI_DECODER_LDPC_FAILED;
}

static int32_t shdigi_decode_ft8_downsampled(
    ShDigiFT8DownsampleContext *context,
    const ShDigiWindowDecodeConfig *config,
    uint32_t initial_frame_start_sample,
    float initial_base_frequency_hz,
    ShDigiLDPCResult *ldpc,
    ShDigiDecodedMessage *message,
    uint8_t recovered_codeword[174],
    int squared_metrics,
    int allow_deep_fallback,
    uint32_t *refined_frame_start_sample,
    float *refined_base_frequency_hz) {
  int32_t refined = (int32_t)initial_frame_start_sample;
  const int32_t status = shdigi_decode_ft8_downsampled_signed(
      context, config, (int32_t)initial_frame_start_sample,
      initial_base_frequency_hz, ldpc, message, recovered_codeword,
      squared_metrics, allow_deep_fallback, &refined,
      refined_base_frequency_hz);
  *refined_frame_start_sample = refined < 0 ? 0u : (uint32_t)refined;
  return status;
}

static int32_t shdigi_decode_candidate_hypothesis(
    const float *samples,
    size_t sample_count,
    const ShDigiWindowDecodeConfig *config,
    uint32_t frame_start_sample,
    float base_frequency_hz,
    float drift_hz_per_second,
    ShDigiLDPCResult *ldpc,
    ShDigiDecodedMessage *message,
    uint8_t recovered_codeword[174],
    ShDigiFT8DownsampleContext *ft8_context,
    int try_downsampled_metrics,
    int squared_ft8_metrics,
    int allow_deep_fallback,
    uint32_t *refined_frame_start_sample,
    float *refined_base_frequency_hz,
    int *used_downsampled_metrics) {
  ShDigiDecoderConfig demodulator;
  float likelihoods[58u * 8u];
  float bit_llrs[174u];
  uint8_t message_bits[91u];
  uint32_t data_symbols = 0u;
  uint32_t tone_count = 0u;
  uint32_t bit_count = 0u;
  int32_t status = shdigi_decoder_default_config(config->mode, &demodulator);
  if (status != SHDIGI_DECODER_OK) {
    return status;
  }
  if (used_downsampled_metrics != NULL) {
    *used_downsampled_metrics = 0;
  }
  if (try_downsampled_metrics && config->mode == SHDIGI_DECODER_MODE_FT8 &&
      ft8_context != NULL) {
    status = shdigi_decode_ft8_downsampled(
        ft8_context,
        config,
        frame_start_sample,
        base_frequency_hz,
        ldpc,
        message,
        recovered_codeword,
        squared_ft8_metrics,
        allow_deep_fallback,
        refined_frame_start_sample,
        refined_base_frequency_hz);
    if (status == SHDIGI_DECODER_OK) {
      if (used_downsampled_metrics != NULL) {
        *used_downsampled_metrics = 1;
      }
      return status;
    }
  }
  if (refined_frame_start_sample != NULL) {
    *refined_frame_start_sample = frame_start_sample;
  }
  if (refined_base_frequency_hz != NULL) {
    *refined_base_frequency_hz = base_frequency_hz;
  }
  demodulator.frame_start_sample = frame_start_sample;
  status = shdigi_decoder_extract_likelihoods_f32(
      samples,
      sample_count,
      &demodulator,
      base_frequency_hz,
      drift_hz_per_second,
      likelihoods,
      sizeof(likelihoods) / sizeof(likelihoods[0]),
      &data_symbols,
      &tone_count);
  if (status != SHDIGI_DECODER_OK) {
    return status;
  }
  status = shdigi_decoder_likelihoods_to_llr_f32(
      config->mode,
      likelihoods,
      (size_t)data_symbols * tone_count,
      bit_llrs,
      sizeof(bit_llrs) / sizeof(bit_llrs[0]),
      &bit_count);
  if (status != SHDIGI_DECODER_OK) {
    return status;
  }
  memset(ldpc, 0, sizeof(*ldpc));
  ldpc->struct_size = (uint32_t)sizeof(*ldpc);
  status = shdigi_decode_ldpc_174_91_internal(
      bit_llrs,
      bit_count,
      config->maximum_ldpc_iterations,
      message_bits,
      sizeof(message_bits),
      ldpc,
      recovered_codeword,
      NULL,
      allow_deep_fallback);
  if (status != SHDIGI_DECODER_OK) {
    return status;
  }
  memset(message, 0, sizeof(*message));
  message->struct_size = (uint32_t)sizeof(*message);
  status = shdigi_decoder_unpack_message(
      config->mode, message_bits, sizeof(message_bits), message);
  if (status == SHDIGI_DECODER_OK &&
      (message->text[0] == '\0' ||
       (config->mode == SHDIGI_DECODER_MODE_FT8 &&
        !shdigi_ft8_payload_plausible(message_bits, message, ldpc)))) {
    return SHDIGI_DECODER_INVALID_PAYLOAD;
  }
  return status;
}

static void shdigi_apply_refinement_hypothesis(
    const ShDigiModeDefinition *definition,
    uint32_t sample_rate,
    uint32_t hypothesis,
    uint32_t *frame_start_sample,
    float *base_frequency_hz,
    float *drift_hz_per_second) {
  const uint32_t small_time_offset = definition->symbol_samples / 32u;
  const uint32_t large_time_offset = definition->symbol_samples / 16u;
  const float small_frequency_offset = definition->tone_spacing_hz / 16.0f;
  const float large_frequency_offset = definition->tone_spacing_hz / 8.0f;
  const float frame_midpoint_seconds =
      0.5f * definition->frame_symbol_count * definition->symbol_samples /
      sample_rate;

  if (hypothesis == 1u) {
    *base_frequency_hz += *drift_hz_per_second * frame_midpoint_seconds;
    *drift_hz_per_second = 0.0f;
  } else if (hypothesis == 2u &&
             *frame_start_sample >= small_time_offset) {
    *frame_start_sample -= small_time_offset;
  } else if (hypothesis == 3u) {
    *frame_start_sample += small_time_offset;
  } else if (hypothesis == 4u) {
    *base_frequency_hz -= small_frequency_offset;
  } else if (hypothesis == 5u) {
    *base_frequency_hz += small_frequency_offset;
  } else if (hypothesis == 6u &&
             *frame_start_sample >= large_time_offset) {
    *frame_start_sample -= large_time_offset;
  } else if (hypothesis == 7u) {
    *frame_start_sample += large_time_offset;
  } else if (hypothesis == 8u) {
    *base_frequency_hz -= large_frequency_offset;
  } else if (hypothesis == 9u) {
    *base_frequency_hz += large_frequency_offset;
  } else if (hypothesis == 10u) {
    *base_frequency_hz +=
        0.5f * *drift_hz_per_second * frame_midpoint_seconds;
    *drift_hz_per_second *= 0.5f;
  } else if (hypothesis >= 11u && hypothesis <= 14u) {
    if (hypothesis <= 12u &&
        *frame_start_sample >= small_time_offset) {
      *frame_start_sample -= small_time_offset;
    } else if (hypothesis >= 13u) {
      *frame_start_sample += small_time_offset;
    }
    *base_frequency_hz += (hypothesis == 11u || hypothesis == 13u)
        ? -small_frequency_offset
        : small_frequency_offset;
  }
}

static uint8_t shdigi_ft8_codeword_tone(
    const uint8_t codeword[174],
    uint32_t data_symbol) {
  static const uint8_t gray_labels[8] = {
      0u, 1u, 3u, 2u, 6u, 4u, 5u, 7u};
  const uint32_t bit = data_symbol * 3u;
  const uint8_t label = (uint8_t)(
      (codeword[bit] << 2u) |
      (codeword[bit + 1u] << 1u) |
      codeword[bit + 2u]);
  uint8_t tone;
  for (tone = 0u; tone < 8u; ++tone) {
    if (gray_labels[tone] == label) {
      return tone;
    }
  }
  return 0u;
}

static uint8_t shdigi_ft8_symbol_tone(
    const uint8_t codeword[174],
    uint32_t symbol,
    uint32_t *data_symbol) {
  uint32_t sync;
  for (sync = 0u; sync < 21u; ++sync) {
    if (k_ft8_sync_positions[sync] == symbol) {
      return k_ft8_sync_tones[sync];
    }
  }
  {
    const uint8_t tone = shdigi_ft8_codeword_tone(codeword, *data_symbol);
    ++(*data_symbol);
    return tone;
  }
}

static void shdigi_free_ft8_subtraction_context(
    ShDigiFT8SubtractionContext *context) {
  if (context != NULL) {
    free(context->forward_roots);
    free(context->inverse_roots);
    free(context->filter_response);
    free(context->work_input);
    free(context->work_output);
    free(context->reference);
    memset(context, 0, sizeof(*context));
  }
}

/* Port of the one-time filter construction in WSJT-X subtractft8.f90. */
static int32_t shdigi_build_ft8_subtraction_context(
    ShDigiFT8SubtractionContext *context) {
  const uint32_t fft_count = SHDIGI_FT8_SUBTRACTION_FFT_SAMPLES;
  const uint32_t filter_count = SHDIGI_FT8_SUBTRACTION_FILTER_SAMPLES;
  const uint32_t half_filter = filter_count / 2u;
  const uint32_t shift = half_filter + 1u;
  const double gfsk_scale = M_PI * sqrt(2.0 / log(2.0));
  double window_sum = 0.0;
  double tail_sum = 0.0;
  uint32_t index;

  if (context == NULL) {
    return SHDIGI_DECODER_INVALID_ARGUMENT;
  }
  memset(context, 0, sizeof(*context));
  context->forward_roots = (ShDigiComplex *)malloc(
      fft_count * sizeof(*context->forward_roots));
  context->inverse_roots = (ShDigiComplex *)malloc(
      fft_count * sizeof(*context->inverse_roots));
  context->filter_response = (ShDigiComplex *)malloc(
      fft_count * sizeof(*context->filter_response));
  context->work_input = (ShDigiComplex *)calloc(
      fft_count, sizeof(*context->work_input));
  context->work_output = (ShDigiComplex *)malloc(
      fft_count * sizeof(*context->work_output));
  context->reference = (ShDigiComplex *)malloc(
      SHDIGI_FT8_FRAME_SAMPLES * sizeof(*context->reference));
  if (context->forward_roots == NULL || context->inverse_roots == NULL ||
      context->filter_response == NULL || context->work_input == NULL ||
      context->work_output == NULL || context->reference == NULL) {
    shdigi_free_ft8_subtraction_context(context);
    return SHDIGI_DECODER_OUT_OF_MEMORY;
  }

  for (index = 0u; index <= filter_count; ++index) {
    const int32_t offset = (int32_t)index - (int32_t)half_filter;
    const double cosine = cos(M_PI * offset / filter_count);
    window_sum += cosine * cosine;
  }
  for (index = 0u; index <= filter_count; ++index) {
    const int32_t offset = (int32_t)index - (int32_t)half_filter;
    const double cosine = cos(M_PI * offset / filter_count);
    const uint32_t destination =
        (index + fft_count - shift) % fft_count;
    context->work_input[destination].real =
        (float)(cosine * cosine / window_sum);
  }
  for (index = half_filter + 1u; index-- > 0u;) {
    const double cosine = cos(M_PI * index / filter_count);
    tail_sum += cosine * cosine;
    context->end_correction[index] =
        (float)(1.0 / (1.0 - tail_sum / window_sum));
  }
  for (index = 0u; index < 3u * 1920u; ++index) {
    const double time =
        ((double)index + 1.0 - 1.5 * 1920.0) / 1920.0;
    context->pulse[index] = (float)(0.5 * (
        erf(gfsk_scale * 2.0 * (time + 0.5)) -
        erf(gfsk_scale * 2.0 * (time - 0.5))));
  }

  shdigi_fft_roots(context->forward_roots, fft_count, 0);
  shdigi_fft_roots(context->inverse_roots, fft_count, 1);
  shdigi_fft_mixed_recursive(
      context->filter_response,
      context->work_input,
      1u,
      fft_count,
      fft_count,
      context->forward_roots);
  for (index = 0u; index < fft_count; ++index) {
    context->filter_response[index].real /= fft_count;
    context->filter_response[index].imaginary /= fft_count;
  }
  return SHDIGI_DECODER_OK;
}

/* Port of gen_ft8wave.f90's continuous BT=2 Gaussian frequency shaping. */
static void shdigi_generate_ft8_reference(
    ShDigiFT8SubtractionContext *context,
    const uint8_t codeword[174],
    float base_frequency_hz) {
  const uint32_t symbol_samples = 1920u;
  const uint32_t symbol_count = 79u;
  const uint32_t phase_sample_count = (symbol_count + 2u) * symbol_samples;
  const uint32_t taper_samples = symbol_samples / 8u;
  const double tone_phase_peak = 2.0 * M_PI / symbol_samples;
  const double carrier_phase_step =
      2.0 * M_PI * base_frequency_hz / SHDIGI_REQUIRED_SAMPLE_RATE;
  uint8_t tones[79];
  uint32_t data_symbol = 0u;
  uint32_t symbol;
  uint32_t index;
  double phase = 0.0;

  memset(
      context->work_input,
      0,
      phase_sample_count * sizeof(*context->work_input));
  for (symbol = 0u; symbol < symbol_count; ++symbol) {
    tones[symbol] = shdigi_ft8_symbol_tone(
        codeword, symbol, &data_symbol);
  }
  for (symbol = 0u; symbol < symbol_count; ++symbol) {
    const uint32_t start = symbol * symbol_samples;
    for (index = 0u; index < 3u * symbol_samples; ++index) {
      context->work_input[start + index].real += (float)(
          tone_phase_peak * context->pulse[index] * tones[symbol]);
    }
  }
  for (index = 0u; index < 2u * symbol_samples; ++index) {
    context->work_input[index].real += (float)(
        tone_phase_peak * tones[0] * context->pulse[symbol_samples + index]);
    context->work_input[symbol_count * symbol_samples + index].real +=
        (float)(tone_phase_peak * tones[symbol_count - 1u] *
                context->pulse[index]);
  }
  for (index = 0u; index < SHDIGI_FT8_FRAME_SAMPLES; ++index) {
    context->reference[index].real = (float)cos(phase);
    context->reference[index].imaginary = (float)sin(phase);
    phase += context->work_input[symbol_samples + index].real +
        carrier_phase_step;
    phase = fmod(phase, 2.0 * M_PI);
  }
  for (index = 0u; index < taper_samples; ++index) {
    const float leading = (float)(
        0.5 * (1.0 - cos(M_PI * index / taper_samples)));
    const float trailing = (float)(
        0.5 * (1.0 + cos(M_PI * index / taper_samples)));
    const uint32_t trailing_index =
        SHDIGI_FT8_FRAME_SAMPLES - taper_samples + index;
    context->reference[index].real *= leading;
    context->reference[index].imaginary *= leading;
    context->reference[trailing_index].real *= trailing;
    context->reference[trailing_index].imaginary *= trailing;
  }
}

/* Port of WSJT-X subtractft8.f90 with its already-refined timing path. */
static void shdigi_cancel_decoded_ft8_signal_wsjt(
    ShDigiFT8SubtractionContext *context,
    float *samples,
    size_t sample_count,
    uint32_t frame_start_sample,
    float base_frequency_hz,
    const uint8_t codeword[174]) {
  const uint32_t fft_count = SHDIGI_FT8_SUBTRACTION_FFT_SAMPLES;
  const uint32_t half_filter =
      SHDIGI_FT8_SUBTRACTION_FILTER_SAMPLES / 2u;
  uint32_t index;

  shdigi_generate_ft8_reference(context, codeword, base_frequency_hz);
  memset(context->work_input, 0, fft_count * sizeof(*context->work_input));
  for (index = 0u; index < SHDIGI_FT8_FRAME_SAMPLES; ++index) {
    const size_t sample_index = (size_t)frame_start_sample + index;
    if (sample_index < sample_count) {
      const float value = samples[sample_index];
      context->work_input[index].real =
          value * context->reference[index].real;
      context->work_input[index].imaginary =
          -value * context->reference[index].imaginary;
    }
  }
  shdigi_fft_mixed_recursive(
      context->work_output,
      context->work_input,
      1u,
      fft_count,
      fft_count,
      context->forward_roots);
  for (index = 0u; index < fft_count; ++index) {
    context->work_input[index] = shdigi_complex_multiply(
        context->work_output[index], context->filter_response[index]);
  }
  shdigi_fft_mixed_recursive(
      context->work_output,
      context->work_input,
      1u,
      fft_count,
      fft_count,
      context->inverse_roots);
  for (index = 0u; index <= half_filter; ++index) {
    const uint32_t trailing_index =
        SHDIGI_FT8_FRAME_SAMPLES - 1u - index;
    context->work_output[index].real *= context->end_correction[index];
    context->work_output[index].imaginary *= context->end_correction[index];
    context->work_output[trailing_index].real *=
        context->end_correction[index];
    context->work_output[trailing_index].imaginary *=
        context->end_correction[index];
  }
  for (index = 0u; index < SHDIGI_FT8_FRAME_SAMPLES; ++index) {
    const size_t sample_index = (size_t)frame_start_sample + index;
    if (sample_index < sample_count) {
      const ShDigiComplex reconstructed = shdigi_complex_multiply(
          context->work_output[index], context->reference[index]);
      samples[sample_index] -= 2.0f * reconstructed.real;
    }
  }
}

static void shdigi_cancel_decoded_ft8_signal(
    float *samples,
    size_t sample_count,
    uint32_t sample_rate,
    uint32_t frame_start_sample,
    float base_frequency_hz,
    float drift_hz_per_second,
    const uint8_t codeword[174]) {
  const uint32_t symbol_samples = 1920u;
  const uint32_t taper_samples = symbol_samples / 8u;
  uint32_t data_symbol = 0u;
  uint32_t symbol;

  for (symbol = 0u; symbol < 79u; ++symbol) {
    const size_t symbol_start =
        (size_t)frame_start_sample + (size_t)symbol * symbol_samples;
    const uint8_t tone =
        shdigi_ft8_symbol_tone(codeword, symbol, &data_symbol);
    double cosine_cosine = 0.0;
    double sine_sine = 0.0;
    double cosine_sine = 0.0;
    double sample_cosine = 0.0;
    double sample_sine = 0.0;
    double phase = 0.0;
    double cosine_coefficient;
    double sine_coefficient;
    double determinant;
    uint32_t sample;

    if (symbol_start + symbol_samples > sample_count) {
      break;
    }
    for (sample = 0u; sample < symbol_samples; ++sample) {
      const double cosine = cos(phase);
      const double sine = sin(phase);
      if (sample >= taper_samples &&
          sample + taper_samples < symbol_samples) {
        const double value = samples[symbol_start + sample];
        cosine_cosine += cosine * cosine;
        sine_sine += sine * sine;
        cosine_sine += cosine * sine;
        sample_cosine += value * cosine;
        sample_sine += value * sine;
      }
      {
        const double elapsed_seconds =
            ((double)symbol * symbol_samples + sample) / sample_rate;
        const double frequency_hz =
            base_frequency_hz + tone * 6.25 +
            drift_hz_per_second * elapsed_seconds;
        phase += 2.0 * M_PI * frequency_hz / sample_rate;
      }
    }
    determinant = cosine_cosine * sine_sine - cosine_sine * cosine_sine;
    if (determinant <= DBL_MIN) {
      continue;
    }
    cosine_coefficient =
        (sample_cosine * sine_sine - sample_sine * cosine_sine) /
        determinant;
    sine_coefficient =
        (sample_sine * cosine_cosine - sample_cosine * cosine_sine) /
        determinant;

    phase = 0.0;
    for (sample = 0u; sample < symbol_samples; ++sample) {
      double weight = 1.0;
      if (sample < taper_samples) {
        weight = 0.5 - 0.5 * cos(M_PI * sample / taper_samples);
      } else if (sample + taper_samples >= symbol_samples) {
        weight = 0.5 - 0.5 * cos(
            M_PI * (symbol_samples - 1u - sample) / taper_samples);
      }
      samples[symbol_start + sample] -= (float)(weight *
          (cosine_coefficient * cos(phase) +
           sine_coefficient * sin(phase)));
      {
        const double elapsed_seconds =
            ((double)symbol * symbol_samples + sample) / sample_rate;
        const double frequency_hz =
            base_frequency_hz + tone * 6.25 +
            drift_hz_per_second * elapsed_seconds;
        phase += 2.0 * M_PI * frequency_hz / sample_rate;
      }
    }
  }
}

/* Default bound on hard-decision disagreements between an AP decode and the
   received soft bits, counted over all 174 codeword bits. Pure noise gives
   about half (87); see PROVENANCE.md for how this was chosen. */
#define SHDIGI_AP_DEFAULT_MAX_HARD_ERRORS 38u
#define SHDIGI_AP_MAX_METRIC_SETS 5u
/* A hypothesis that knows all 77 payload bits is not decoded at all: its
   codeword is compared with the received bits, and this limit decides. */
#define SHDIGI_AP_FULL_DEFAULT_MAX_HARD_ERRORS 44u
/* Peaks taken from each full-message hypothesis's frequency window. */
#define SHDIGI_AP_WINDOW_CANDIDATES 4u

/* Tries each applicable AP hypothesis on one candidate the normal decoder
   failed. Belief propagation only: the deep searches are what produce
   CRC-valid noise, and pinned bits make them far more willing to. */
/* given_metrics, when not NULL, are bit metric sets the caller already
   computed for this candidate (the FT4 pipeline's). */
static int32_t shdigi_decode_candidate_ap_metrics(
    const float *samples,
    size_t sample_count,
    const ShDigiWindowDecodeConfig *config,
    const ShDigiSignalCandidate *candidate,
    ShDigiFT8DownsampleContext *ft8_context,
    const float (*given_metrics)[174],
    uint32_t given_metric_count,
    const ShDigiApHypothesis *hypotheses,
    size_t hypothesis_count,
    size_t hypothesis_stride_bytes,
    int full_message_only,
    ShDigiLDPCResult *ldpc,
    ShDigiDecodedMessage *message,
    uint8_t recovered_codeword[174],
    uint32_t *refined_frame_start_sample,
    float *refined_base_frequency_hz) {
  float metrics[SHDIGI_AP_MAX_METRIC_SETS][174];
  float pinned[174];
  ShDigiOSDGenerator generator;
  uint8_t full_best_bits[91];
  uint32_t full_best_errors = 175u;
  uint32_t full_best_limit = 0u;
  uint32_t full_best_set = 0u;
  uint32_t phase;
  uint8_t message_bits[91];
  uint32_t set_count = 0u;
  uint32_t set;
  size_t index;
  int any_applicable = 0;
  const uint32_t maximum_iterations =
      config->maximum_ldpc_iterations == 0u ||
          config->maximum_ldpc_iterations > 30u
      ? 30u
      : config->maximum_ldpc_iterations;

  for (index = 0u; index < hypothesis_count; ++index) {
    const ShDigiApHypothesis *hypothesis = (const ShDigiApHypothesis *)(
        (const uint8_t *)hypotheses + index * hypothesis_stride_bytes);
    if ((hypothesis->minimum_frequency_hz == 0.0f &&
         hypothesis->maximum_frequency_hz == 0.0f) ||
        (candidate->center_frequency_hz >= hypothesis->minimum_frequency_hz &&
         candidate->center_frequency_hz <= hypothesis->maximum_frequency_hz)) {
      any_applicable = 1;
      break;
    }
  }
  if (!any_applicable) {
    return SHDIGI_DECODER_LDPC_FAILED;
  }

  *refined_frame_start_sample = candidate->frame_start_sample;
  *refined_base_frequency_hz = candidate->base_frequency_hz;
  if (given_metrics != NULL && given_metric_count > 0u) {
    set_count = given_metric_count < SHDIGI_AP_MAX_METRIC_SETS
        ? given_metric_count : SHDIGI_AP_MAX_METRIC_SETS;
    memcpy(metrics, given_metrics, (size_t)set_count * sizeof(metrics[0]));
  } else if (config->mode == SHDIGI_DECODER_MODE_FT8 && ft8_context != NULL) {
    if (shdigi_ft8_downsampled_metrics(
            ft8_context,
            candidate->frame_start_sample,
            candidate->base_frequency_hz,
            0,
            metrics,
            refined_frame_start_sample,
            refined_base_frequency_hz) == SHDIGI_DECODER_OK) {
      set_count = 5u;
    }
  }
  if (set_count == 0u) {
    ShDigiDecoderConfig demodulator;
    float likelihoods[87u * 8u];
    uint32_t data_symbols = 0u;
    uint32_t tone_count = 0u;
    uint32_t bit_count = 0u;
    if (shdigi_decoder_default_config(config->mode, &demodulator) !=
        SHDIGI_DECODER_OK) {
      return SHDIGI_DECODER_LDPC_FAILED;
    }
    demodulator.frame_start_sample = candidate->frame_start_sample;
    if (shdigi_decoder_extract_likelihoods_f32(
            samples, sample_count, &demodulator,
            candidate->base_frequency_hz, candidate->drift_hz_per_second,
            likelihoods, sizeof(likelihoods) / sizeof(likelihoods[0]),
            &data_symbols, &tone_count) != SHDIGI_DECODER_OK ||
        shdigi_decoder_likelihoods_to_llr_f32(
            config->mode, likelihoods, (size_t)data_symbols * tone_count,
            metrics[0], 174u, &bit_count) != SHDIGI_DECODER_OK ||
        bit_count != 174u) {
      return SHDIGI_DECODER_LDPC_FAILED;
    }
    set_count = 1u;
  }

  generator.initialized = 0;
  for (phase = 0u; phase < 2u; ++phase) {
  if (phase == 1u && full_best_errors <= full_best_limit) {
    memcpy(message_bits, full_best_bits, sizeof(full_best_bits));
    memset(message, 0, sizeof(*message));
    message->struct_size = (uint32_t)sizeof(*message);
    if (shdigi_decoder_unpack_message(
            config->mode, message_bits, sizeof(message_bits), message) ==
            SHDIGI_DECODER_OK &&
        message->text[0] != '\0') {
      float total = 0.0f;
      float smallest = fabsf(metrics[full_best_set][0]);
      uint32_t bit;
      memset(ldpc, 0, sizeof(*ldpc));
      ldpc->struct_size = (uint32_t)sizeof(*ldpc);
      ldpc->decode_method = SHDIGI_LDPC_DECODE_BELIEF_PROPAGATION;
      ldpc->corrected_bits = full_best_errors;
      for (bit = 0u; bit < 174u; ++bit) {
        const float magnitude = fabsf(metrics[full_best_set][bit]);
        total += magnitude;
        if (magnitude < smallest) {
          smallest = magnitude;
        }
      }
      ldpc->mean_absolute_llr = total / 174.0f;
      ldpc->minimum_absolute_llr = smallest;
      return SHDIGI_DECODER_OK;
    }
  }
  for (index = 0u; index < hypothesis_count; ++index) {
    const ShDigiApHypothesis *hypothesis = (const ShDigiApHypothesis *)(
        (const uint8_t *)hypotheses + index * hypothesis_stride_bytes);
    uint8_t expected[77];
    uint32_t known_count = 0u;
    uint32_t maximum_hard_errors;
    uint32_t bit;
    for (bit = 0u; bit < 77u; ++bit) {
      known_count += hypothesis->known[bit] ? 1u : 0u;
    }
    maximum_hard_errors = hypothesis->maximum_hard_errors != 0u
        ? hypothesis->maximum_hard_errors
        : known_count == 77u ? SHDIGI_AP_FULL_DEFAULT_MAX_HARD_ERRORS
                             : SHDIGI_AP_DEFAULT_MAX_HARD_ERRORS;
    if (!((hypothesis->minimum_frequency_hz == 0.0f &&
           hypothesis->maximum_frequency_hz == 0.0f) ||
          (candidate->center_frequency_hz >= hypothesis->minimum_frequency_hz &&
           candidate->center_frequency_hz <= hypothesis->maximum_frequency_hz))) {
      continue;
    }
    for (bit = 0u; bit < 77u; ++bit) {
      expected[bit] = (uint8_t)(hypothesis->payload[bit] & 1u);
      if (config->mode != SHDIGI_DECODER_MODE_FT8) {
        expected[bit] ^= shdigi_ft4_whitening[bit];
      }
    }
    if (known_count == 77u) {
      /* Full message: score every one; the closest is judged afterwards. */
      uint8_t bits[91];
      uint8_t codeword[174];
      uint16_t crc;
      if (phase != 0u || !shdigi_ldpc_build_osd_generator(&generator)) {
        continue;
      }
      memcpy(bits, expected, 77u);
      memset(bits + 77u, 0, 14u);
      crc = shdigi_crc14_payload(bits);
      for (bit = 0u; bit < 14u; ++bit) {
        bits[77u + bit] = (uint8_t)((crc >> (13u - bit)) & 1u);
      }
      shdigi_ldpc_osd_encode(
          bits, (const uint8_t (*)[174])generator.rows, codeword);
      for (set = 0u; set < set_count; ++set) {
        uint32_t errors = 0u;
        for (bit = 0u; bit < 174u; ++bit) {
          if ((metrics[set][bit] > 0.0f ? 1u : 0u) != codeword[bit]) {
            ++errors;
          }
        }
        if (errors < full_best_errors) {
          full_best_errors = errors;
          full_best_limit = maximum_hard_errors;
          full_best_set = set;
          memcpy(full_best_bits, bits, sizeof(full_best_bits));
          memcpy(recovered_codeword, codeword, 174u);
        }
      }
      continue;
    }
    if (phase == 0u || full_message_only) {
      continue;
    }
    for (set = 0u; set < set_count; ++set) {
      float strongest = 0.0f;
      uint32_t hard_errors = 0u;
      int pinned_bits_kept = 1;
      for (bit = 0u; bit < 174u; ++bit) {
        const float magnitude = fabsf(metrics[set][bit]);
        if (magnitude > strongest) {
          strongest = magnitude;
        }
      }
      if (!(strongest > 0.0f) || !isfinite(strongest)) {
        continue;
      }
      memcpy(pinned, metrics[set], sizeof(pinned));
      for (bit = 0u; bit < 77u; ++bit) {
        if (hypothesis->known[bit]) {
          /* Slightly stronger than any received bit, as a near-certain prior. */
          pinned[bit] = expected[bit] ? 1.01f * strongest : -1.01f * strongest;
        }
      }
      memset(ldpc, 0, sizeof(*ldpc));
      ldpc->struct_size = (uint32_t)sizeof(*ldpc);
      if (shdigi_decode_ldpc_174_91_internal(
              pinned, 174u, maximum_iterations, message_bits,
              sizeof(message_bits), ldpc, recovered_codeword, NULL, 0) !=
              SHDIGI_DECODER_OK ||
          ldpc->decode_method != SHDIGI_LDPC_DECODE_BELIEF_PROPAGATION) {
        continue;
      }
      for (bit = 0u; bit < 77u; ++bit) {
        if (hypothesis->known[bit] && message_bits[bit] != expected[bit]) {
          pinned_bits_kept = 0;
          break;
        }
      }
      if (!pinned_bits_kept) {
        continue;
      }
      for (bit = 0u; bit < 174u; ++bit) {
        const uint8_t received = metrics[set][bit] > 0.0f ? 1u : 0u;
        if (received != recovered_codeword[bit]) {
          ++hard_errors;
        }
      }
      if (hard_errors > maximum_hard_errors) {
        continue;
      }
      memset(message, 0, sizeof(*message));
      message->struct_size = (uint32_t)sizeof(*message);
      if (shdigi_decoder_unpack_message(
              config->mode, message_bits, sizeof(message_bits), message) ==
              SHDIGI_DECODER_OK &&
          message->text[0] != '\0') {
        ldpc->corrected_bits = hard_errors;
        return SHDIGI_DECODER_OK;
      }
    }
  }
  }

  return SHDIGI_DECODER_LDPC_FAILED;
}

static int32_t shdigi_decode_candidate_ap(
    const float *samples,
    size_t sample_count,
    const ShDigiWindowDecodeConfig *config,
    const ShDigiSignalCandidate *candidate,
    ShDigiFT8DownsampleContext *ft8_context,
    const ShDigiApHypothesis *hypotheses,
    size_t hypothesis_count,
    size_t hypothesis_stride_bytes,
    int full_message_only,
    ShDigiLDPCResult *ldpc,
    ShDigiDecodedMessage *message,
    uint8_t recovered_codeword[174],
    uint32_t *refined_frame_start_sample,
    float *refined_base_frequency_hz) {
  return shdigi_decode_candidate_ap_metrics(
      samples, sample_count, config, candidate, ft8_context, NULL, 0u,
      hypotheses, hypothesis_count, hypothesis_stride_bytes,
      full_message_only, ldpc, message, recovered_codeword,
      refined_frame_start_sample, refined_base_frequency_hz);
}

static int shdigi_ap_full_message(const ShDigiApHypothesis *hypothesis) {
  uint32_t bit;
  for (bit = 0u; bit < 77u; ++bit) {
    if (!hypothesis->known[bit]) {
      return 0;
    }
  }
  return 1;
}

/* A full-message hypothesis names a frequency window (the QSO partner's).
   Search that window without a sync threshold and append its best peaks:
   a reply too weak to pass acquisition can still match a known message.
   These candidates are only ever tried against full-message hypotheses. */
static uint32_t shdigi_append_ap_window_candidates(
    const float *samples,
    size_t sample_count,
    const ShDigiSearchConfig *base_search,
    const ShDigiModeDefinition *definition,
    const ShDigiApHypothesis *hypotheses,
    size_t hypothesis_count,
    size_t hypothesis_stride_bytes,
    ShDigiSignalCandidate *candidates,
    uint32_t candidate_count) {
  const float center_offset =
      0.5f * (float)(definition->tone_count - 1u) * definition->tone_spacing_hz;
  float searched_minimum[16];
  float searched_maximum[16];
  uint32_t searched = 0u;
  size_t index;
  for (index = 0u; index < hypothesis_count && searched < 16u; ++index) {
    const ShDigiApHypothesis *hypothesis = (const ShDigiApHypothesis *)(
        (const uint8_t *)hypotheses + index * hypothesis_stride_bytes);
    ShDigiSearchConfig search = *base_search;
    ShDigiSignalCandidate found[SHDIGI_AP_WINDOW_CANDIDATES];
    uint32_t written = 0u;
    uint32_t found_index;
    uint32_t previous;
    int repeated = 0;
    if (!shdigi_ap_full_message(hypothesis) ||
        (hypothesis->minimum_frequency_hz == 0.0f &&
         hypothesis->maximum_frequency_hz == 0.0f)) {
      continue;
    }
    for (previous = 0u; previous < searched; ++previous) {
      if (searched_minimum[previous] == hypothesis->minimum_frequency_hz &&
          searched_maximum[previous] == hypothesis->maximum_frequency_hz) {
        repeated = 1;
      }
    }
    if (repeated) {
      continue;
    }
    searched_minimum[searched] = hypothesis->minimum_frequency_hz;
    searched_maximum[searched] = hypothesis->maximum_frequency_hz;
    ++searched;
    if (hypothesis->minimum_frequency_hz - center_offset >
        search.minimum_frequency_hz) {
      search.minimum_frequency_hz =
          hypothesis->minimum_frequency_hz - center_offset;
    }
    if (hypothesis->maximum_frequency_hz - center_offset <
        search.maximum_frequency_hz) {
      search.maximum_frequency_hz =
          hypothesis->maximum_frequency_hz - center_offset;
    }
    if (!(search.maximum_frequency_hz > search.minimum_frequency_hz)) {
      continue;
    }
    search.minimum_sync_score = 0.0f;
    search.maximum_candidates = SHDIGI_AP_WINDOW_CANDIDATES;
    if (shdigi_decoder_search_f32_internal(
            samples, sample_count, &search, found,
            SHDIGI_AP_WINDOW_CANDIDATES, sizeof(found[0]), &written,
            SHDIGI_AP_WINDOW_CANDIDATES) != SHDIGI_DECODER_OK) {
      continue;
    }
    for (found_index = 0u;
         found_index < written && candidate_count < SHDIGI_MAX_SEARCH_CANDIDATES;
         ++found_index) {
      uint32_t existing;
      int duplicate = 0;
      for (existing = 0u; existing < candidate_count; ++existing) {
        const uint32_t a = found[found_index].frame_start_sample;
        const uint32_t b = candidates[existing].frame_start_sample;
        if ((a > b ? a - b : b - a) <= definition->symbol_samples / 2u &&
            fabs(found[found_index].base_frequency_hz -
                 candidates[existing].base_frequency_hz) <=
                definition->tone_spacing_hz) {
          duplicate = 1;
          break;
        }
      }
      if (!duplicate) {
        candidates[candidate_count++] = found[found_index];
      }
    }
  }
  return candidate_count;
}

static int32_t shdigi_decode_window_internal(
    const float *samples,
    size_t sample_count,
    const ShDigiWindowDecodeConfig *config,
    const ShDigiApHypothesis *ap_hypotheses,
    size_t ap_hypothesis_count,
    size_t ap_hypothesis_stride_bytes,
    ShDigiWindowDecodeResult *results,
    size_t result_capacity,
    size_t result_stride_bytes,
    uint32_t *results_written,
    uint32_t *candidates_examined) {
  ShDigiSearchConfig search;
  ShDigiSignalCandidate candidates[SHDIGI_MAX_SEARCH_CANDIDATES];
  ShDigiModeDefinition definition;
  ShDigiFT8SubtractionContext subtraction_context;
  float *working_samples = NULL;
  float *wsjt_working_samples = NULL;
  float *residual_working_samples = NULL;
  uint8_t candidate_decoded[SHDIGI_MAX_SEARCH_CANDIDATES];
  uint8_t cancellation_codewords[SHDIGI_MAX_CANCELLED_SIGNALS][174];
  uint32_t cancellation_starts[SHDIGI_MAX_CANCELLED_SIGNALS];
  float cancellation_bases[SHDIGI_MAX_CANCELLED_SIGNALS];
  float cancellation_drifts[SHDIGI_MAX_CANCELLED_SIGNALS];
  uint8_t residual_codewords[SHDIGI_MAX_SEARCH_CANDIDATES][174];
  uint32_t residual_starts[SHDIGI_MAX_SEARCH_CANDIDATES];
  float residual_bases[SHDIGI_MAX_SEARCH_CANDIDATES];
  uint32_t candidate_count = 0u;
  uint32_t primary_candidate_count = 0u;
  uint32_t search_candidate_count = 0u;
  uint32_t ap_candidate_end = 0u;
  uint32_t candidate_index;
  uint32_t applied_cancellations = 0u;
  uint32_t wsjt_applied_cancellations = 0u;
  uint32_t residual_applied_cancellations = 0u;
  uint32_t residual_pass_cancellations = 0u;
  uint32_t cancelled_signals = 0u;
  uint32_t residual_signals = 0u;
  uint32_t pass;
  int sync8_enabled;
  int bp_candidate_fallback_enabled;
  int wsjt_subtraction_enabled;
  int wsjt_residual_passes_enabled;
  int32_t status;

  memset(&subtraction_context, 0, sizeof(subtraction_context));

  if (results_written != NULL) {
    *results_written = 0u;
  }
  if (candidates_examined != NULL) {
    *candidates_examined = 0u;
  }
  if (samples == NULL || config == NULL || results == NULL ||
      results_written == NULL || candidates_examined == NULL ||
      result_capacity == 0u ||
      result_stride_bytes < sizeof(ShDigiWindowDecodeResult) ||
      config->struct_size < sizeof(*config) ||
      config->abi_version != SHDIGI_DECODER_ABI_VERSION ||
      config->sample_rate != SHDIGI_REQUIRED_SAMPLE_RATE ||
      config->maximum_candidates == 0u ||
      config->maximum_candidates > SHDIGI_MAX_SEARCH_CANDIDATES ||
      config->maximum_ldpc_iterations > 200u ||
      (config->options & ~(
          SHDIGI_WINDOW_OPTION_SYNC8_FALLBACK |
          SHDIGI_WINDOW_OPTION_WSJT_FT8_SUBTRACTION |
          SHDIGI_WINDOW_OPTION_WSJT_FT8_RESIDUAL_PASSES |
          SHDIGI_WINDOW_OPTION_BP_CANDIDATE_FALLBACK)) != 0u) {
    return SHDIGI_DECODER_INVALID_ARGUMENT;
  }
  if (!shdigi_mode_definition(config->mode, &definition)) {
    return SHDIGI_DECODER_UNSUPPORTED_MODE;
  }
  sync8_enabled = config->mode == SHDIGI_DECODER_MODE_FT8 &&
      (config->options & SHDIGI_WINDOW_OPTION_SYNC8_FALLBACK) != 0u;
  bp_candidate_fallback_enabled =
      config->mode == SHDIGI_DECODER_MODE_FT8 &&
      (config->options & SHDIGI_WINDOW_OPTION_BP_CANDIDATE_FALLBACK) != 0u;
  wsjt_subtraction_enabled = config->mode == SHDIGI_DECODER_MODE_FT8 &&
      (config->options & SHDIGI_WINDOW_OPTION_WSJT_FT8_SUBTRACTION) != 0u;
  wsjt_residual_passes_enabled = wsjt_subtraction_enabled &&
      (config->options & SHDIGI_WINDOW_OPTION_WSJT_FT8_RESIDUAL_PASSES) != 0u;
  status = shdigi_decoder_default_search_config(config->mode, &search);
  if (status != SHDIGI_DECODER_OK) {
    return status;
  }
  search.sample_rate = config->sample_rate;
  search.minimum_frequency_hz = config->minimum_frequency_hz;
  search.maximum_frequency_hz = config->maximum_frequency_hz;
  search.minimum_start_sample = config->minimum_start_sample;
  search.maximum_start_sample = config->maximum_start_sample;
  search.minimum_sync_score = config->minimum_sync_score;
  search.maximum_candidates = config->maximum_candidates;
  if (bp_candidate_fallback_enabled) {
    const uint32_t available =
        SHDIGI_MAX_SEARCH_CANDIDATES - search.maximum_candidates;
    search.maximum_candidates += available < SHDIGI_BP_FALLBACK_CANDIDATES
        ? available
        : SHDIGI_BP_FALLBACK_CANDIDATES;
  }
  status = shdigi_decoder_search_f32_internal(
      samples,
      sample_count,
      &search,
      candidates,
      search.maximum_candidates,
      sizeof(candidates[0]),
      &candidate_count,
      config->maximum_candidates);
  if (status == SHDIGI_DECODER_NO_SIGNAL) {
    return SHDIGI_DECODER_OK;
  }
  if (status != SHDIGI_DECODER_OK &&
      !(status == SHDIGI_DECODER_NO_SYNC &&
        config->mode == SHDIGI_DECODER_MODE_FT8)) {
    return status;
  }
  search_candidate_count = candidate_count;
  primary_candidate_count = candidate_count < config->maximum_candidates
      ? candidate_count
      : config->maximum_candidates;
  ap_candidate_end = ap_hypothesis_count == 0u
      ? search_candidate_count
      : shdigi_append_ap_window_candidates(
            samples, sample_count, &search, &definition, ap_hypotheses,
            ap_hypothesis_count, ap_hypothesis_stride_bytes, candidates,
            search_candidate_count);
  if (ap_candidate_end == 0u && !sync8_enabled) {
    return SHDIGI_DECODER_OK;
  }
  *candidates_examined = candidate_count;
  memset(candidate_decoded, 0, sizeof(candidate_decoded));
  if (config->mode == SHDIGI_DECODER_MODE_FT8) {
    if (sample_count > SIZE_MAX / sizeof(*working_samples)) {
      return SHDIGI_DECODER_OUT_OF_MEMORY;
    }
    working_samples = (float *)malloc(sample_count * sizeof(*working_samples));
    if (working_samples == NULL) {
      return SHDIGI_DECODER_OUT_OF_MEMORY;
    }
    memcpy(working_samples, samples, sample_count * sizeof(*working_samples));
  }

  for (pass = 0u;
       pass < (working_samples == NULL
                   ? 1u
                   : 2u + (uint32_t)wsjt_subtraction_enabled +
                         2u * (uint32_t)wsjt_residual_passes_enabled +
                         (uint32_t)sync8_enabled) &&
           *results_written < result_capacity;
       ++pass) {
    ShDigiFT8DownsampleContext ft8_context;
    const int wsjt_subtraction_pass =
        wsjt_subtraction_enabled && pass == 2u;
    const int wsjt_residual_pass =
        wsjt_residual_passes_enabled && pass >= 3u && pass <= 4u;
    const int sync8_pass =
        sync8_enabled && pass ==
            2u + (uint32_t)wsjt_subtraction_enabled +
                2u * (uint32_t)wsjt_residual_passes_enabled;
    const int cancellation_pass =
        pass == 1u || wsjt_subtraction_pass || wsjt_residual_pass;
    const float *pass_samples = pass == 1u
        ? working_samples
        : wsjt_subtraction_pass
            ? wsjt_working_samples
            : wsjt_residual_pass
                ? residual_working_samples
            : samples;
    uint32_t candidate_begin;
    uint32_t candidate_end;
    /* Lower-ranked BP candidates are a first-pass-only extension. Drop them
       before cancellation so they cannot consume the fixed residual budget or
       perturb the established primary/residual schedule. */
    if (pass == 1u && bp_candidate_fallback_enabled) {
      candidate_count = primary_candidate_count;
      memset(
          candidate_decoded + primary_candidate_count,
          0,
          sizeof(candidate_decoded) - primary_candidate_count);
    }
    if (wsjt_residual_pass) {
      ShDigiSignalCandidate residual_candidates[
          SHDIGI_SYNC8_FALLBACK_CANDIDATES];
      uint32_t residual_candidate_count = 0u;
      uint32_t residual_index;
      if (residual_applied_cancellations == 0u ||
          (pass == 4u && residual_pass_cancellations == 0u)) {
        continue;
      }
      candidate_begin = candidate_count;
      status = shdigi_append_ft8_sync8_fallbacks(
          residual_working_samples,
          sample_count,
          &search,
          residual_candidates,
          0u,
          &residual_candidate_count);
      if (status != SHDIGI_DECODER_OK) {
        shdigi_free_ft8_subtraction_context(&subtraction_context);
        free(residual_working_samples);
        free(wsjt_working_samples);
        free(working_samples);
        return status;
      }
      for (residual_index = 0u;
           residual_index < residual_candidate_count &&
               candidate_count < SHDIGI_MAX_SEARCH_CANDIDATES;
           ++residual_index) {
        uint32_t existing_index;
        int duplicate = 0;
        for (existing_index = primary_candidate_count;
             existing_index < candidate_count;
             ++existing_index) {
          const uint32_t time_distance =
              residual_candidates[residual_index].frame_start_sample >
                      candidates[existing_index].frame_start_sample
                  ? residual_candidates[residual_index].frame_start_sample -
                        candidates[existing_index].frame_start_sample
                  : candidates[existing_index].frame_start_sample -
                        residual_candidates[residual_index].frame_start_sample;
          const double frequency_distance = fabs(
              residual_candidates[residual_index].base_frequency_hz -
              candidates[existing_index].base_frequency_hz);
          if (time_distance <= definition.symbol_samples / 2u &&
              frequency_distance <= definition.tone_spacing_hz) {
            duplicate = 1;
            break;
          }
        }
        if (!duplicate) {
          candidates[candidate_count++] = residual_candidates[residual_index];
        }
      }
      candidate_end = candidate_count;
      *candidates_examined = candidate_count;
    } else if (sync8_pass) {
      candidate_begin = candidate_count;
      status = shdigi_append_ft8_sync8_fallbacks(
          samples,
          sample_count,
          &search,
          candidates,
          candidate_begin,
          &candidate_count);
      if (status != SHDIGI_DECODER_OK) {
        shdigi_free_ft8_subtraction_context(&subtraction_context);
        free(residual_working_samples);
        free(wsjt_working_samples);
        free(working_samples);
        return status;
      }
      *candidates_examined = candidate_count;
      candidate_end = candidate_count;
    } else {
      candidate_begin = 0u;
      candidate_end = pass == 0u
          ? ap_candidate_end
          : primary_candidate_count;
    }
    memset(&ft8_context, 0, sizeof(ft8_context));
    if ((pass == 1u && applied_cancellations == 0u) ||
        (wsjt_subtraction_pass && wsjt_applied_cancellations == 0u) ||
        candidate_begin >= candidate_end) {
      continue;
    }
    if (config->mode == SHDIGI_DECODER_MODE_FT8) {
      status = shdigi_build_ft8_downsample_context(
          pass_samples,
          sample_count,
          &ft8_context);
      if (status != SHDIGI_DECODER_OK) {
        shdigi_free_ft8_subtraction_context(&subtraction_context);
        free(residual_working_samples);
        free(wsjt_working_samples);
        free(working_samples);
        return status;
      }
    }
    for (candidate_index = candidate_begin;
         candidate_index < candidate_end &&
             *results_written < result_capacity;
         ++candidate_index) {
    ShDigiLDPCResult ldpc = {0};
    ShDigiDecodedMessage message = {0};
    ShDigiWindowDecodeResult decoded;
    uint32_t selected_start = candidates[candidate_index].frame_start_sample;
    float selected_base = candidates[candidate_index].base_frequency_hz;
    float selected_drift = candidates[candidate_index].drift_hz_per_second;
    uint32_t selected_hypothesis = 0u;
    uint8_t selected_codeword[174] = {0};
    ShDigiLDPCResult provisional_ldpc = {0};
    ShDigiDecodedMessage provisional_message = {0};
    uint8_t provisional_codeword[174] = {0};
    uint32_t provisional_start = selected_start;
    float provisional_base = selected_base;
    float provisional_drift = selected_drift;
    uint32_t provisional_hypothesis = 0u;
    int has_deep_provisional = 0;
    uint32_t matching_deep_hypotheses = 0u;
    const int sync8_fallback = sync8_pass;
    const int bp_candidate_fallback =
        bp_candidate_fallback_enabled && pass == 0u &&
        candidate_index >= primary_candidate_count &&
        candidate_index < search_candidate_count;
    /* Strong lower-ranked FT8 candidates receive the same bounded hypotheses
       only after their direct attempt fails.  A BP result is accepted directly,
       while FT8/FT4 reliability-search output remains provisional until a
       neighboring timing/frequency hypothesis independently produces the payload.
       This consensus gate is needed because the real-world corpus contains
       CRC-valid false payloads even at very small channel-distance ratios. */
    const int adaptive_refinement =
        !sync8_fallback && config->mode == SHDIGI_DECODER_MODE_FT8 &&
        candidate_index > 0u &&
        candidate_index < SHDIGI_MAX_REFINED_CANDIDATES &&
        candidates[candidate_index].sync_score >=
            SHDIGI_ADAPTIVE_REFINEMENT_MIN_SYNC_SCORE;
    uint32_t hypothesis_count =
        (!sync8_fallback && config->mode == SHDIGI_DECODER_MODE_FT8 &&
         candidate_index == 0u &&
         candidates[candidate_index].sync_score >= 0.20f) ||
                adaptive_refinement
            ? SHDIGI_REFINEMENT_HYPOTHESIS_COUNT
            : 1u;
    uint32_t hypothesis;
    int decoded_hypothesis = 0;
    int ap_decoded = 0;

    if (candidate_decoded[candidate_index] != 0u) {
      continue;
    }
    if (pass == 0u && candidate_index >= search_candidate_count) {
      hypothesis_count = 0u;  /* A window peak: full-message AP only. */
    }

    for (hypothesis = 0u; hypothesis < hypothesis_count; ++hypothesis) {
      ShDigiLDPCResult attempt_ldpc;
      ShDigiDecodedMessage attempt_message;
      uint8_t attempt_codeword[174];
      uint32_t frame_start = candidates[candidate_index].frame_start_sample;
      float base_frequency = candidates[candidate_index].base_frequency_hz;
      float drift = candidates[candidate_index].drift_hz_per_second;
      uint32_t refined_frame_start = frame_start;
      float refined_base_frequency = base_frequency;
      int used_downsampled_metrics = 0;
      shdigi_apply_refinement_hypothesis(
          &definition,
          config->sample_rate,
          hypothesis,
          &frame_start,
          &base_frequency,
          &drift);
      status = shdigi_decode_candidate_hypothesis(
          pass_samples,
          sample_count,
          config,
          frame_start,
          base_frequency,
          drift,
          &attempt_ldpc,
          &attempt_message,
          attempt_codeword,
          config->mode == SHDIGI_DECODER_MODE_FT8 ? &ft8_context : NULL,
          hypothesis == 0u ||
              (has_deep_provisional &&
               provisional_ldpc.decode_method ==
                   SHDIGI_LDPC_DECODE_ORDERED_STATISTICS),
          wsjt_residual_pass,
          !bp_candidate_fallback,
          &refined_frame_start,
          &refined_base_frequency,
          &used_downsampled_metrics);
      if (status == SHDIGI_DECODER_OK) {
        frame_start = refined_frame_start;
        base_frequency = refined_base_frequency;
        if (attempt_ldpc.decode_method !=
                SHDIGI_LDPC_DECODE_BELIEF_PROPAGATION) {
          if (has_deep_provisional &&
              attempt_ldpc.decode_method == provisional_ldpc.decode_method &&
              strcmp(attempt_message.text, provisional_message.text) == 0) {
            const int time_distinct = frame_start != provisional_start;
            const int frequency_distinct =
                fabs(base_frequency - provisional_base) > 0.05f ||
                fabs(drift - provisional_drift) > 0.01f;
            if (time_distinct || frequency_distinct) {
              ++matching_deep_hypotheses;
            }
            /* A repeated run with numerically identical parameters is not an
               independent confirmation (for example, zero drift on an already
               zero-drift candidate).  At least one materially distinct timing,
               frequency, or drift hypothesis must reproduce the payload. */
            if (matching_deep_hypotheses >= 2u) {
              ldpc = provisional_ldpc;
              message = provisional_message;
              selected_start = provisional_start;
              selected_base = provisional_base;
              selected_drift = provisional_drift;
              selected_hypothesis = provisional_hypothesis;
              memcpy(selected_codeword, provisional_codeword, 174u);
              decoded_hypothesis = 1;
              break;
            }
            continue;
          }
          if (!has_deep_provisional) {
            provisional_ldpc = attempt_ldpc;
            provisional_message = attempt_message;
            provisional_start = frame_start;
            provisional_base = base_frequency;
            provisional_drift = drift;
            provisional_hypothesis = used_downsampled_metrics
                ? SHDIGI_REFINEMENT_HYPOTHESIS_COUNT
                : hypothesis;
            memcpy(provisional_codeword, attempt_codeword, 174u);
            has_deep_provisional = 1;
            matching_deep_hypotheses = 1u;
            /* A direct deep result on an otherwise unrefined candidate is only
               provisional.  Probe the bounded neighboring hypotheses and
               require the same CRC-valid payload twice before accepting it. */
            if (hypothesis_count == 1u) {
              hypothesis_count = SHDIGI_REFINEMENT_HYPOTHESIS_COUNT;
            }
          }
          continue;
        }
        ldpc = attempt_ldpc;
        message = attempt_message;
        selected_start = frame_start;
        selected_base = base_frequency;
        selected_drift = drift;
        selected_hypothesis = used_downsampled_metrics
            ? SHDIGI_REFINEMENT_HYPOTHESIS_COUNT
            : hypothesis;
        memcpy(selected_codeword, attempt_codeword, 174u);
        decoded_hypothesis = 1;
        break;
      }
    }
    if (!decoded_hypothesis && ap_hypothesis_count > 0u && pass == 0u &&
        !sync8_fallback &&
        shdigi_decode_candidate_ap(
            pass_samples,
            sample_count,
            config,
            &candidates[candidate_index],
            config->mode == SHDIGI_DECODER_MODE_FT8 ? &ft8_context : NULL,
            ap_hypotheses,
            ap_hypothesis_count,
            ap_hypothesis_stride_bytes,
            candidate_index >= search_candidate_count,
            &ldpc,
            &message,
            selected_codeword,
            &selected_start,
            &selected_base) == SHDIGI_DECODER_OK) {
      ap_decoded = 1;
      decoded_hypothesis = 1;
    }
    if (!decoded_hypothesis) {
      continue;
    }
    /* Reliability and ordered-statistics searches can produce a CRC-valid
       consensus from a weak noise peak. Require both weak acquisition and a
       large correction distance before rejecting a deep FT8 result. */
    if (config->mode == SHDIGI_DECODER_MODE_FT8 &&
        ldpc.decode_method != SHDIGI_LDPC_DECODE_BELIEF_PROPAGATION &&
        candidates[candidate_index].sync_score <
            SHDIGI_FT8_DEEP_MIN_SYNC_SCORE &&
        ldpc.reliability_distance_ratio >
            SHDIGI_FT8_DEEP_MAX_WEAK_DISTANCE_RATIO) {
      continue;
    }
    if (cancellation_pass &&
        ldpc.decode_method != SHDIGI_LDPC_DECODE_BELIEF_PROPAGATION) {
      continue;
    }
    candidate_decoded[candidate_index] = 1u;

    memset(&decoded, 0, sizeof(decoded));
    decoded.struct_size = (uint32_t)sizeof(decoded);
    decoded.abi_version = SHDIGI_DECODER_ABI_VERSION;
    decoded.mode = config->mode;
    decoded.status = SHDIGI_DECODER_OK;
    decoded.frame_start_sample = selected_start;
    decoded.ldpc_iterations = ldpc.iterations;
    decoded.corrected_bits = ldpc.corrected_bits;
    decoded.subtype = message.subtype;
    decoded.base_frequency_hz = selected_base;
    decoded.center_frequency_hz = selected_base +
        candidates[candidate_index].center_frequency_hz -
        candidates[candidate_index].base_frequency_hz;
    decoded.sync_score = candidates[candidate_index].sync_score;
    decoded.drift_hz_per_second = selected_drift;
    decoded.delta_time_seconds =
        (float)selected_start / config->sample_rate -
        shdigi_dt_reference_seconds(config->mode);
    decoded.estimated_snr_db = shdigi_sync_score_to_snr(
        candidates[candidate_index].sync_score);
    decoded.mean_absolute_llr = ldpc.mean_absolute_llr;
    decoded.minimum_absolute_llr = ldpc.minimum_absolute_llr;
    decoded.message_type = message.message_type;
    decoded.flags = message.flags;
    if (ldpc.decode_method != SHDIGI_LDPC_DECODE_BELIEF_PROPAGATION) {
      decoded.flags |= SHDIGI_MESSAGE_DEEP_DECODED;
    }
    if (ldpc.decode_method == SHDIGI_LDPC_DECODE_ORDERED_STATISTICS) {
      decoded.flags |= SHDIGI_MESSAGE_OSD_DECODED;
    }
    if (selected_hypothesis != 0u) {
      decoded.flags |= SHDIGI_MESSAGE_REFINED_DECODED;
    }
    if (cancellation_pass) {
      decoded.flags |= SHDIGI_MESSAGE_INTERFERENCE_CANCELLED;
      if (wsjt_subtraction_pass || wsjt_residual_pass) {
        decoded.flags |= SHDIGI_MESSAGE_WSJT_FT8_SUBTRACTION;
      }
      if (wsjt_residual_pass) {
        decoded.flags |= SHDIGI_MESSAGE_WSJT_FT8_RESIDUAL;
      }
    }
    if (sync8_fallback) {
      decoded.flags |= SHDIGI_MESSAGE_SYNC8_FALLBACK;
    }
    if (bp_candidate_fallback) {
      decoded.flags |= SHDIGI_MESSAGE_BP_CANDIDATE_FALLBACK;
    }
    if (ap_decoded) {
      decoded.flags |= SHDIGI_MESSAGE_AP_DECODED;
    }
    memcpy(decoded.text, message.text, sizeof(decoded.text));
    memcpy(decoded.call1, message.call1, sizeof(decoded.call1));
    memcpy(decoded.call2, message.call2, sizeof(decoded.call2));
    memcpy(decoded.grid, message.grid, sizeof(decoded.grid));
    memcpy(decoded.exchange, message.exchange, sizeof(decoded.exchange));
    decoded.hash1 = message.hash1;
    decoded.hash2 = message.hash2;
    decoded.report_db = message.report_db;
    {
      const int32_t duplicate = shdigi_window_result_duplicate_index(
          results, *results_written, result_stride_bytes, &decoded);
      if (duplicate < 0) {
        ShDigiWindowDecodeResult *destination =
            (ShDigiWindowDecodeResult *)(
                (uint8_t *)results +
                (size_t)(*results_written) * result_stride_bytes);
        memcpy(destination, &decoded, sizeof(decoded));
        ++(*results_written);
      } else {
        /* Keep the strongest copy, in the first copy's place. */
        ShDigiWindowDecodeResult *existing =
            (ShDigiWindowDecodeResult *)(
                (uint8_t *)results +
                (size_t)duplicate * result_stride_bytes);
        if (decoded.sync_score > existing->sync_score) {
          memcpy(existing, &decoded, sizeof(decoded));
        }
      }
    }
    if (pass == 0u && candidate_index < primary_candidate_count &&
        working_samples != NULL &&
        ldpc.decode_method == SHDIGI_LDPC_DECODE_BELIEF_PROPAGATION &&
        candidates[candidate_index].sync_score >= SHDIGI_SIC_MIN_SYNC_SCORE &&
        (cancelled_signals < SHDIGI_MAX_CANCELLED_SIGNALS ||
         (wsjt_residual_passes_enabled &&
          residual_signals < SHDIGI_MAX_SEARCH_CANDIDATES))) {
      int has_neighbor = 0;
      uint32_t neighbor;
      for (neighbor = 0u; neighbor < primary_candidate_count; ++neighbor) {
        if (neighbor != candidate_index &&
            fabs(candidates[neighbor].base_frequency_hz - selected_base) <=
                9.0f * 6.25f) {
          has_neighbor = 1;
          break;
        }
      }
      if (has_neighbor && cancelled_signals < SHDIGI_MAX_CANCELLED_SIGNALS) {
        cancellation_starts[cancelled_signals] = selected_start;
        cancellation_bases[cancelled_signals] = selected_base;
        cancellation_drifts[cancelled_signals] = selected_drift;
        memcpy(
            cancellation_codewords[cancelled_signals],
            selected_codeword,
            174u);
        ++cancelled_signals;
      }
      if (wsjt_residual_passes_enabled &&
          residual_signals < SHDIGI_MAX_SEARCH_CANDIDATES) {
        residual_starts[residual_signals] = selected_start;
        residual_bases[residual_signals] = selected_base;
        memcpy(residual_codewords[residual_signals], selected_codeword, 174u);
        ++residual_signals;
      }
    }
    if (wsjt_residual_pass &&
        ldpc.decode_method == SHDIGI_LDPC_DECODE_BELIEF_PROPAGATION) {
      shdigi_cancel_decoded_ft8_signal_wsjt(
          &subtraction_context,
          residual_working_samples,
          sample_count,
          selected_start,
          selected_base,
          selected_codeword);
      ++residual_pass_cancellations;
    }
    }
    shdigi_free_ft8_downsample_context(&ft8_context);
    if (pass == 0u && working_samples != NULL) {
      uint32_t cancellation;
      for (cancellation = 0u;
           cancellation < cancelled_signals;
           ++cancellation) {
        int has_failed_neighbor = 0;
        uint32_t neighbor;
        for (neighbor = 0u; neighbor < primary_candidate_count; ++neighbor) {
          if (candidate_decoded[neighbor] == 0u &&
              fabs(candidates[neighbor].base_frequency_hz -
                   cancellation_bases[cancellation]) <= 9.0f * 6.25f) {
            has_failed_neighbor = 1;
            break;
          }
        }
        if (has_failed_neighbor) {
          shdigi_cancel_decoded_ft8_signal(
              working_samples,
              sample_count,
              config->sample_rate,
              cancellation_starts[cancellation],
              cancellation_bases[cancellation],
              cancellation_drifts[cancellation],
              cancellation_codewords[cancellation]);
          ++applied_cancellations;
        }
        if (wsjt_subtraction_enabled && has_failed_neighbor) {
          if (wsjt_working_samples == NULL) {
            wsjt_working_samples =
                (float *)malloc(sample_count * sizeof(*wsjt_working_samples));
            if (wsjt_working_samples == NULL) {
              free(residual_working_samples);
              free(working_samples);
              return SHDIGI_DECODER_OUT_OF_MEMORY;
            }
            memcpy(
                wsjt_working_samples,
                samples,
                sample_count * sizeof(*wsjt_working_samples));
          }
          if (subtraction_context.forward_roots == NULL) {
            status = shdigi_build_ft8_subtraction_context(
                &subtraction_context);
            if (status != SHDIGI_DECODER_OK) {
              free(residual_working_samples);
              free(wsjt_working_samples);
              free(working_samples);
              return status;
            }
          }
          shdigi_cancel_decoded_ft8_signal_wsjt(
              &subtraction_context,
              wsjt_working_samples,
              sample_count,
              cancellation_starts[cancellation],
              cancellation_bases[cancellation],
              cancellation_codewords[cancellation]);
          ++wsjt_applied_cancellations;
        }
      }
      if (wsjt_residual_passes_enabled && residual_signals > 0u) {
        residual_working_samples = (float *)malloc(
            sample_count * sizeof(*residual_working_samples));
        if (residual_working_samples == NULL) {
          free(wsjt_working_samples);
          free(working_samples);
          return SHDIGI_DECODER_OUT_OF_MEMORY;
        }
        memcpy(
            residual_working_samples,
            samples,
            sample_count * sizeof(*residual_working_samples));
        if (subtraction_context.forward_roots == NULL) {
          status = shdigi_build_ft8_subtraction_context(
              &subtraction_context);
          if (status != SHDIGI_DECODER_OK) {
            free(residual_working_samples);
            free(wsjt_working_samples);
            free(working_samples);
            return status;
          }
        }
        for (cancellation = 0u;
             cancellation < residual_signals;
             ++cancellation) {
          shdigi_cancel_decoded_ft8_signal_wsjt(
              &subtraction_context,
              residual_working_samples,
              sample_count,
              residual_starts[cancellation],
              residual_bases[cancellation],
              residual_codewords[cancellation]);
          ++residual_applied_cancellations;
        }
      }
    }
  }
  shdigi_free_ft8_subtraction_context(&subtraction_context);
  free(residual_working_samples);
  free(wsjt_working_samples);
  free(working_samples);
  return SHDIGI_DECODER_OK;
}

/* WSJT-X runs three passes; MTft8 nine.  On busy 40 m periods a fourth
   and fifth pass decode stations uncovered by the third pass's
   cancellations (+2.6%); a sixth adds almost nothing. */
#define SHDIGI_WSJT_FT8_PASSES 5u
#define SHDIGI_RETRY_SAME_CANDIDATE_HZ 1.6f
#define SHDIGI_RETRY_SAME_CANDIDATE_SAMPLES 240
#define SHDIGI_RETRY_OVERLAP_HZ 56.0f
#define SHDIGI_MAX_CANCELLED_PER_PASS 256u
/* Whole-passband AP is tried on failed candidates among this many of the
   strongest by sync. */
#define SHDIGI_WSJT_FT8_AP_CANDIDATES 48u
#define SHDIGI_MAX_DECODE_THREADS 4u
#if !defined(_WIN32) && !defined(SHDIGI_DECODER_NO_THREADS)
#define SHDIGI_DECODER_THREADS 1
#include <pthread.h>
#include <unistd.h>
#else
#define SHDIGI_DECODER_THREADS 0
#endif
#define SHDIGI_WSJT_FT8_MAX_CANDIDATES 600u

#define SHDIGI_FAST_SUBTRACTION_DECIMATION 40u
#define SHDIGI_FAST_SUBTRACTION_BLOCKS \
  (SHDIGI_FT8_FRAME_SAMPLES / SHDIGI_FAST_SUBTRACTION_DECIMATION)
#define SHDIGI_FAST_SUBTRACTION_HALF_TAPS \
  (SHDIGI_FT8_SUBTRACTION_FILTER_SAMPLES / 2u / \
   SHDIGI_FAST_SUBTRACTION_DECIMATION)

/* The same reference as shdigi_generate_ft8_reference, built by complex
   rotation.  The carrier step is constant; the GFSK phase step is below
   0.03 rad, where a third-order series for exp(i x) is exact to float
   precision.  This avoids two transcendental calls per sample. */
static void shdigi_generate_ft8_reference_fast(
    ShDigiFT8SubtractionContext *context,
    const uint8_t codeword[174],
    float base_frequency_hz) {
  const uint32_t symbol_samples = 1920u;
  const uint32_t symbol_count = 79u;
  const uint32_t taper_samples = symbol_samples / 8u;
  const double tone_phase_peak = 2.0 * M_PI / symbol_samples;
  const double carrier_phase_step =
      2.0 * M_PI * base_frequency_hz / SHDIGI_REQUIRED_SAMPLE_RATE;
  const double carrier_real = cos(carrier_phase_step);
  const double carrier_imaginary = sin(carrier_phase_step);
  float *phase_steps = (float *)context->work_input;
  uint8_t tones[79];
  uint32_t data_symbol = 0u;
  uint32_t symbol;
  uint32_t index;
  double real = 1.0;
  double imaginary = 0.0;

  memset(phase_steps, 0,
         (symbol_count + 2u) * symbol_samples * sizeof(*phase_steps));
  for (symbol = 0u; symbol < symbol_count; ++symbol) {
    tones[symbol] = shdigi_ft8_symbol_tone(codeword, symbol, &data_symbol);
  }
  for (symbol = 0u; symbol < symbol_count; ++symbol) {
    const uint32_t start = symbol * symbol_samples;
    const double amplitude = tone_phase_peak * tones[symbol];
    if (tones[symbol] == 0u) {
      continue;
    }
    for (index = 0u; index < 3u * symbol_samples; ++index) {
      phase_steps[start + index] +=
          (float)(amplitude * context->pulse[index]);
    }
  }
  for (index = 0u; index < 2u * symbol_samples; ++index) {
    phase_steps[index] += (float)(
        tone_phase_peak * tones[0] * context->pulse[symbol_samples + index]);
    phase_steps[symbol_count * symbol_samples + index] +=
        (float)(tone_phase_peak * tones[symbol_count - 1u] *
                context->pulse[index]);
  }
  for (index = 0u; index < SHDIGI_FT8_FRAME_SAMPLES; ++index) {
    const double step = phase_steps[symbol_samples + index];
    const double step_squared = step * step;
    const double step_real = 1.0 - 0.5 * step_squared;
    const double step_imaginary = step - step * step_squared / 6.0;
    const double rotate_real =
        carrier_real * step_real - carrier_imaginary * step_imaginary;
    const double rotate_imaginary =
        carrier_real * step_imaginary + carrier_imaginary * step_real;
    double next_real;
    context->reference[index].real = (float)real;
    context->reference[index].imaginary = (float)imaginary;
    next_real = real * rotate_real - imaginary * rotate_imaginary;
    imaginary = real * rotate_imaginary + imaginary * rotate_real;
    real = next_real;
    if ((index & 1023u) == 1023u) {
      const double magnitude = sqrt(real * real + imaginary * imaginary);
      real /= magnitude;
      imaginary /= magnitude;
    }
  }
  for (index = 0u; index < taper_samples; ++index) {
    const float leading = (float)(
        0.5 * (1.0 - cos(M_PI * index / taper_samples)));
    const float trailing = (float)(
        0.5 * (1.0 + cos(M_PI * index / taper_samples)));
    const uint32_t trailing_index =
        SHDIGI_FT8_FRAME_SAMPLES - taper_samples + index;
    context->reference[index].real *= leading;
    context->reference[index].imaginary *= leading;
    context->reference[trailing_index].real *= trailing;
    context->reference[trailing_index].imaginary *= trailing;
  }
}

/* WSJT-X subtractft8 with its 4001-sample cos^2 low-pass applied at a
   decimated rate.  The demodulated amplitude has almost no energy above a
   few hertz, so block means 40 samples wide (300 Hz rate) and a 101-tap
   decimated filter, linearly interpolated back, match the full-rate FFT
   convolution closely at a small fraction of its cost. */
/* Cancels the signal whose reference waveform is in context->reference,
   shifted by frequency_offset_hz.  With apply == 0 the samples are left
   alone and an estimate of the change in their energy the cancellation
   would make is returned, so a time or frequency offset can be tried
   cheaply. */
static double shdigi_ft8_fast_subtraction_core(
    ShDigiFT8SubtractionContext *context,
    float *samples,
    size_t sample_count,
    int32_t frame_start_sample,
    float frequency_offset_hz,
    int apply) {
  const uint32_t decimation = SHDIGI_FAST_SUBTRACTION_DECIMATION;
  const uint32_t blocks = SHDIGI_FAST_SUBTRACTION_BLOCKS;
  const int32_t half_taps = (int32_t)SHDIGI_FAST_SUBTRACTION_HALF_TAPS;
  const uint32_t half_filter = SHDIGI_FT8_SUBTRACTION_FILTER_SAMPLES / 2u;
  ShDigiComplex block_mean[SHDIGI_FAST_SUBTRACTION_BLOCKS];
  ShDigiComplex filtered[SHDIGI_FAST_SUBTRACTION_BLOCKS];
  float taps[2u * SHDIGI_FAST_SUBTRACTION_HALF_TAPS + 1u];
  double tap_sum = 0.0;
  uint32_t block;
  uint32_t index;
  int32_t tap;
  double energy_change = 0.0;
  const double rotation_step =
      2.0 * M_PI * frequency_offset_hz / SHDIGI_REQUIRED_SAMPLE_RATE;
  const int rotate = frequency_offset_hz != 0.0f;
  const float step_real = (float)cos(rotation_step);
  const float step_imaginary = (float)sin(rotation_step);
  ShDigiComplex rotation = {1.0f, 0.0f};

  for (tap = -half_taps; tap <= half_taps; ++tap) {
    const double cosine = cos(M_PI * tap * (double)decimation /
                              SHDIGI_FT8_SUBTRACTION_FILTER_SAMPLES);
    taps[tap + half_taps] = (float)(cosine * cosine);
    tap_sum += cosine * cosine;
  }
  for (tap = 0; tap <= 2 * half_taps; ++tap) {
    taps[tap] = (float)(taps[tap] / tap_sum);
  }
  for (block = 0u; block < blocks; ++block) {
    double real = 0.0;
    double imaginary = 0.0;
    if (rotate) {
      rotation.real = (float)cos(rotation_step * block * decimation);
      rotation.imaginary = (float)sin(rotation_step * block * decimation);
    }
    for (index = block * decimation; index < (block + 1u) * decimation;
         ++index) {
      const int64_t sample_index = (int64_t)frame_start_sample + index;
      const ShDigiComplex reference = rotate
          ? shdigi_complex_multiply(context->reference[index], rotation)
          : context->reference[index];
      if (sample_index >= 0 && sample_index < (int64_t)sample_count) {
        const float value = samples[sample_index];
        real += value * reference.real;
        imaginary -= value * reference.imaginary;
      }
      if (rotate) {
        const float next_real = rotation.real * step_real -
            rotation.imaginary * step_imaginary;
        rotation.imaginary = rotation.real * step_imaginary +
            rotation.imaginary * step_real;
        rotation.real = next_real;
      }
    }
    block_mean[block].real = (float)(real / decimation);
    block_mean[block].imaginary = (float)(imaginary / decimation);
  }
  for (block = 0u; block < blocks; ++block) {
    float real = 0.0f;
    float imaginary = 0.0f;
    for (tap = -half_taps; tap <= half_taps; ++tap) {
      const int32_t source = (int32_t)block + tap;
      if (source >= 0 && source < (int32_t)blocks) {
        real += taps[tap + half_taps] * block_mean[source].real;
        imaginary += taps[tap + half_taps] * block_mean[source].imaginary;
      }
    }
    filtered[block].real = real;
    filtered[block].imaginary = imaginary;
  }
  if (!apply) {
    /* Within a block the amplitude a is nearly constant and |reference| is
       1, so cancelling changes the energy by about
       D (2|a|^2 - 4 Re(a conj(mean))), mean being the block's average of
       x conj(reference). */
    for (block = 0u; block < blocks; ++block) {
      const double a_real = filtered[block].real;
      const double a_imaginary = filtered[block].imaginary;
      energy_change += (double)decimation *
          (2.0 * (a_real * a_real + a_imaginary * a_imaginary) -
           4.0 * (a_real * block_mean[block].real +
                  a_imaginary * block_mean[block].imaginary));
    }
    return energy_change;
  }
  for (index = 0u; index < SHDIGI_FT8_FRAME_SAMPLES; ++index) {
    const int64_t sample_index = (int64_t)frame_start_sample + index;
    if (rotate) {
      if (index % decimation == 0u) {
        rotation.real = (float)cos(rotation_step * index);
        rotation.imaginary = (float)sin(rotation_step * index);
      } else {
        const float next_real = rotation.real * step_real -
            rotation.imaginary * step_imaginary;
        rotation.imaginary = rotation.real * step_imaginary +
            rotation.imaginary * step_real;
        rotation.real = next_real;
      }
    }
    const float position =
        ((float)index - 0.5f * (float)(decimation - 1u)) / decimation;
    int32_t left = (int32_t)floorf(position);
    float fraction = position - (float)left;
    ShDigiComplex amplitude;
    ShDigiComplex reconstructed;
    if (left < 0) {
      left = 0;
      fraction = 0.0f;
    } else if (left >= (int32_t)blocks - 1) {
      left = (int32_t)blocks - 2;
      fraction = 1.0f;
    }
    amplitude.real = filtered[left].real +
        fraction * (filtered[left + 1].real - filtered[left].real);
    amplitude.imaginary = filtered[left].imaginary +
        fraction * (filtered[left + 1].imaginary -
                    filtered[left].imaginary);
    if (index <= half_filter) {
      amplitude.real *= context->end_correction[index];
      amplitude.imaginary *= context->end_correction[index];
    } else if (SHDIGI_FT8_FRAME_SAMPLES - 1u - index <= half_filter) {
      const uint32_t edge = SHDIGI_FT8_FRAME_SAMPLES - 1u - index;
      amplitude.real *= context->end_correction[edge];
      amplitude.imaginary *= context->end_correction[edge];
    }
    if (sample_index >= 0 && sample_index < (int64_t)sample_count) {
      ShDigiComplex reference = context->reference[index];
      if (rotate) {
        reference = shdigi_complex_multiply(reference, rotation);
      }
      reconstructed = shdigi_complex_multiply(amplitude, reference);
      samples[sample_index] -= 2.0f * reconstructed.real;
    }
  }
  return energy_change;
}

static void shdigi_cancel_decoded_ft8_signal_fast(
    ShDigiFT8SubtractionContext *context,
    float *samples,
    size_t sample_count,
    int32_t frame_start_sample,
    float base_frequency_hz,
    const uint8_t codeword[174]) {
  shdigi_generate_ft8_reference_fast(context, codeword, base_frequency_hz);
  (void)shdigi_ft8_fast_subtraction_core(
      context, samples, sample_count, frame_start_sample, 0.0f, 1);
}

static int shdigi_compare_float_ascending(const void *left, const void *right) {
  const float a = *(const float *)left;
  const float b = *(const float *)right;
  return a < b ? -1 : a > b ? 1 : 0;
}

/* Per-sample noise variance of the window, from the quiet part of its
   spectrum.  Busy FT8 bands still leave gaps, so the 10th-percentile bin
   power over the passband, scaled by the exponential distribution's
   percentile (0.1054 of the mean), estimates the noise floor much as
   WSJT-X's spectrum baseline does. */
static double shdigi_ft8_noise_variance(
    const ShDigiFT8DownsampleContext *context,
    size_t sample_count,
    float minimum_frequency_hz,
    float maximum_frequency_hz) {
  const double bin_hz = 12000.0 / 192000.0;
  const uint32_t stride = 4u;
  uint32_t first = (uint32_t)(minimum_frequency_hz / bin_hz);
  uint32_t last = (uint32_t)(maximum_frequency_hz / bin_hz);
  uint32_t count = 0u;
  uint32_t bin;
  float *power;
  double floor_power;
  const double real_samples =
      (double)(sample_count < 180000u ? sample_count : 180000u);
  if (first < 1u) first = 1u;
  if (last > 96000u) last = 96000u;
  if (last <= first) return 0.0;
  power = (float *)malloc(((last - first) / stride + 1u) * sizeof(*power));
  if (power == NULL) return 0.0;
  for (bin = first; bin < last; bin += stride) {
    const ShDigiComplex value = context->spectrum[bin];
    power[count++] =
        value.real * value.real + value.imaginary * value.imaginary;
  }
  qsort(power, count, sizeof(*power), shdigi_compare_float_ascending);
  floor_power = power[count / 10u] / 0.1054;
  free(power);
  return floor_power / real_samples;
}

/* SNR in WSJT-X's 2500 Hz reference bandwidth: the power the subtraction
   removed over the frame against the window's noise in 2500 Hz. */
static float shdigi_ft8_snr_from_subtraction(
    double removed_energy,
    uint32_t frame_samples,
    double noise_variance) {
  double ratio;
  if (!(noise_variance > 0.0) || !(removed_energy > 0.0) ||
      frame_samples == 0u) {
    return -24.0f;
  }
  ratio = (removed_energy / (double)frame_samples) /
      (noise_variance * 2500.0 / 6000.0);
  /* +2 dB matches jt9's reports on recorded K4 windows. */
  ratio = 10.0 * log10(ratio) + 2.0;
  return (float)(ratio < -24.0 ? -24.0 : ratio > 40.0 ? 40.0 : ratio);
}

static double shdigi_frame_energy(
    const float *samples,
    size_t sample_count,
    int32_t frame_start_sample) {
  double energy = 0.0;
  int64_t index = frame_start_sample < 0 ? 0 : frame_start_sample;
  const int64_t end = (int64_t)frame_start_sample + SHDIGI_FT8_FRAME_SAMPLES;
  for (; index < (int64_t)sample_count && index < end; ++index) {
    energy += (double)samples[index] * samples[index];
  }
  return energy;
}

/* Samples of the frame inside the window, for a frame that starts early or
   runs past the end. */
static uint32_t shdigi_frame_samples_present(
    size_t sample_count,
    int32_t frame_start_sample) {
  const int64_t begin = frame_start_sample < 0 ? 0 : frame_start_sample;
  int64_t end = (int64_t)frame_start_sample + SHDIGI_FT8_FRAME_SAMPLES;
  if (end > (int64_t)sample_count) end = (int64_t)sample_count;
  return end > begin ? (uint32_t)(end - begin) : 0u;
}

/* WSJT-X ft8_decode structure: sync8 candidates from the whole passband,
   ft8b-style downsampled demodulation and belief propagation on every one,
   and subtraction of each decoded signal before the next pass searches the
   residual.  Overlapping stations hidden under a stronger one appear only
   after it is subtracted, which is why several passes matter. */
static int shdigi_ap_hypothesis_ranged(const ShDigiApHypothesis *hypothesis) {
  return !(hypothesis->minimum_frequency_hz == 0.0f &&
           hypothesis->maximum_frequency_hz == 0.0f);
}

/* One candidate's decode, made independently of every other candidate in
   the pass so the candidates can be shared among threads. */
typedef struct ShDigiFT8Attempt {
  int decoded;
  int ap_decoded;
  int32_t start;
  float base;
  ShDigiLDPCResult ldpc;
  ShDigiDecodedMessage message;
  uint8_t codeword[174];
} ShDigiFT8Attempt;

typedef struct ShDigiFT8Attempts {
  ShDigiFT8DownsampleContext *context;  /* Shared spectrum, read only. */
  const ShDigiWindowDecodeConfig *config;
  const float *samples;
  size_t sample_count;
  const ShDigiSync8Candidate *coarse;
  uint32_t coarse_count;
  ShDigiFT8Attempt *outcomes;
  const ShDigiApHypothesis *ap_hypotheses;
  size_t ap_hypothesis_count;
  size_t ap_hypothesis_stride_bytes;
  int whole_band_ap;
  float tone_spacing_hz;
  uint32_t thread_count;
} ShDigiFT8Attempts;

typedef struct ShDigiFT8AttemptWorker {
  ShDigiFT8Attempts *attempts;
  uint32_t first;
  int32_t status;
} ShDigiFT8AttemptWorker;

static void shdigi_ft8_attempt(
    const ShDigiFT8Attempts *attempts,
    ShDigiFT8DownsampleContext *context,
    uint32_t index) {
  ShDigiFT8Attempt *attempt = &attempts->outcomes[index];
  const ShDigiSync8Candidate *coarse = &attempts->coarse[index];
  /* sync8 lag zero is 0.5 s into the window and its quarter-symbol frames
     are centred half a step late. */
  const int32_t coarse_start = coarse->signed_start_sample - 240;
  const float center =
      coarse->base_frequency_hz + 3.5f * attempts->tone_spacing_hz;
  ShDigiSignalCandidate candidate;
  uint32_t ap_start = 0u;
  int in_range = 0;
  size_t hypothesis_index;

  memset(attempt, 0, sizeof(*attempt));
  if (shdigi_decode_ft8_downsampled_signed(
          context, attempts->config, coarse_start, coarse->base_frequency_hz,
          &attempt->ldpc, &attempt->message, attempt->codeword, 0,
          SHDIGI_DEEP_WSJT_OSD, &attempt->start, &attempt->base) ==
      SHDIGI_DECODER_OK) {
    attempt->decoded = 1;
    return;
  }
  /* A priori decoding, as in WSJT-X: every failed candidate near the QSO
     partner, and the strongest-ranked failed candidates for calls to us
     from anywhere in the passband. */
  if (attempts->ap_hypothesis_count == 0u) {
    return;
  }
  for (hypothesis_index = 0u;
       hypothesis_index < attempts->ap_hypothesis_count;
       ++hypothesis_index) {
    const ShDigiApHypothesis *hypothesis = (const ShDigiApHypothesis *)(
        (const uint8_t *)attempts->ap_hypotheses +
        hypothesis_index * attempts->ap_hypothesis_stride_bytes);
    if (shdigi_ap_hypothesis_ranged(hypothesis) &&
        center >= hypothesis->minimum_frequency_hz &&
        center <= hypothesis->maximum_frequency_hz) {
      in_range = 1;
    }
  }
  if (!in_range &&
      !(attempts->whole_band_ap && index < SHDIGI_WSJT_FT8_AP_CANDIDATES)) {
    return;
  }
  memset(&candidate, 0, sizeof(candidate));
  candidate.frame_start_sample =
      coarse_start < 0 ? 0u : (uint32_t)coarse_start;
  candidate.base_frequency_hz = coarse->base_frequency_hz;
  candidate.center_frequency_hz = center;
  candidate.sync_score = coarse->score;
  if (shdigi_decode_candidate_ap(
          attempts->samples, attempts->sample_count, attempts->config,
          &candidate, context, attempts->ap_hypotheses,
          attempts->ap_hypothesis_count, attempts->ap_hypothesis_stride_bytes,
          0, &attempt->ldpc, &attempt->message, attempt->codeword, &ap_start,
          &attempt->base) == SHDIGI_DECODER_OK) {
    attempt->start = (int32_t)ap_start;
    attempt->decoded = 1;
    attempt->ap_decoded = 1;
  }
}

/* Candidates first, first + threads, ...: sync order spreads the expensive
   weak candidates evenly. Each worker has its own downsampling scratch. */
static int32_t shdigi_ft8_attempt_range(ShDigiFT8AttemptWorker *worker) {
  const ShDigiFT8Attempts *attempts = worker->attempts;
  ShDigiFT8DownsampleContext context = *attempts->context;
  uint32_t index;
  context.work_input = (ShDigiComplex *)malloc(3200u * sizeof(ShDigiComplex));
  context.work_output =
      (ShDigiComplex *)malloc(3200u * sizeof(ShDigiComplex));
  if (context.work_input == NULL || context.work_output == NULL) {
    free(context.work_input);
    free(context.work_output);
    return SHDIGI_DECODER_OUT_OF_MEMORY;
  }
  for (index = worker->first; index < attempts->coarse_count;
       index += attempts->thread_count) {
    shdigi_ft8_attempt(attempts, &context, index);
  }
  free(context.work_input);
  free(context.work_output);
  return SHDIGI_DECODER_OK;
}

#if SHDIGI_DECODER_THREADS
static void *shdigi_ft8_attempt_thread(void *argument) {
  ShDigiFT8AttemptWorker *worker = (ShDigiFT8AttemptWorker *)argument;
  worker->status = shdigi_ft8_attempt_range(worker);
  return NULL;
}
#endif

static uint32_t shdigi_ft8_decode_threads(void) {
#if SHDIGI_DECODER_THREADS
  const long processors = sysconf(_SC_NPROCESSORS_ONLN);
  if (processors <= 1) {
    return 1u;
  }
  return processors > (long)SHDIGI_MAX_DECODE_THREADS
      ? SHDIGI_MAX_DECODE_THREADS
      : (uint32_t)processors;
#else
  return 1u;
#endif
}

static int32_t shdigi_run_ft8_attempts(ShDigiFT8Attempts *attempts) {
  ShDigiFT8AttemptWorker workers[SHDIGI_MAX_DECODE_THREADS];
  uint32_t threads = shdigi_ft8_decode_threads();
  uint32_t worker;
  int32_t status = SHDIGI_DECODER_OK;
  if (threads > attempts->coarse_count / 16u + 1u) {
    threads = attempts->coarse_count / 16u + 1u;
  }
  attempts->thread_count = threads;
  for (worker = 0u; worker < threads; ++worker) {
    workers[worker].attempts = attempts;
    workers[worker].first = worker;
    workers[worker].status = SHDIGI_DECODER_OK;
  }
#if SHDIGI_DECODER_THREADS
  {
    pthread_t handles[SHDIGI_MAX_DECODE_THREADS];
    int started[SHDIGI_MAX_DECODE_THREADS] = {0};
    for (worker = 1u; worker < threads; ++worker) {
      started[worker] = pthread_create(
          &handles[worker], NULL, shdigi_ft8_attempt_thread,
          &workers[worker]) == 0;
      if (!started[worker]) {
        /* Run that share here instead. */
        workers[worker].status = shdigi_ft8_attempt_range(&workers[worker]);
      }
    }
    workers[0].status = shdigi_ft8_attempt_range(&workers[0]);
    for (worker = 1u; worker < threads; ++worker) {
      if (started[worker]) {
        pthread_join(handles[worker], NULL);
      }
    }
  }
#else
  for (worker = 0u; worker < threads; ++worker) {
    workers[worker].status = shdigi_ft8_attempt_range(&workers[worker]);
  }
#endif
  for (worker = 0u; worker < threads; ++worker) {
    if (workers[worker].status != SHDIGI_DECODER_OK) {
      status = workers[worker].status;
    }
  }
  return status;
}

/* WSJT-X ft8_a7d acceptance: the closest candidate must be within this
   reliability-weighted distance and this much closer than the runner-up. */
/* WSJT-X subtractft8 with lrefinedt: the decoder's time (5 ms steps) and
   frequency (0.5 Hz steps) are close enough to decode but not to cancel a
   strong signal, whose leftover buries weaker stations beside it.  Try the
   cancellation 30 samples early and late, then 0.25 Hz low and high, fit a
   parabola to the remaining energy each way (WSJT-X peakup), and cancel at
   the minimum.  Weak stations, whose leftover is below the noise, are
   cancelled as decoded. */
#ifndef SHDIGI_SUBTRACTION_REFINE_MINIMUM_SNR_DB
#define SHDIGI_SUBTRACTION_REFINE_MINIMUM_SNR_DB (-12.0f)
#endif

static float shdigi_parabolic_minimum(double low, double centre, double high) {
  const double curvature = low - 2.0 * centre + high;
  double offset;
  if (curvature <= 0.0) {
    return low < centre && low <= high ? -1.0f : (high < centre ? 1.0f : 0.0f);
  }
  offset = 0.5 * (low - high) / curvature;
  if (offset < -1.0) {
    offset = -1.0;
  } else if (offset > 1.0) {
    offset = 1.0;
  }
  return (float)offset;
}

static void shdigi_cancel_decoded_ft8_signal_refined(
    ShDigiFT8SubtractionContext *context,
    float *samples,
    size_t sample_count,
    int32_t frame_start_sample,
    float base_frequency_hz,
    const uint8_t codeword[174],
    double noise_variance) {
  const int32_t time_step = 30;
  const float frequency_step = 0.25f;
  double low, centre, high;
  int32_t start = frame_start_sample;
  float offset = 0.0f;

  shdigi_generate_ft8_reference_fast(context, codeword, base_frequency_hz);
  centre = shdigi_ft8_fast_subtraction_core(
      context, samples, sample_count, start, 0.0f, 0);
  if (shdigi_ft8_snr_from_subtraction(
          -centre, shdigi_frame_samples_present(sample_count, start),
          noise_variance) >= SHDIGI_SUBTRACTION_REFINE_MINIMUM_SNR_DB) {
    low = shdigi_ft8_fast_subtraction_core(
        context, samples, sample_count, start - time_step, 0.0f, 0);
    high = shdigi_ft8_fast_subtraction_core(
        context, samples, sample_count, start + time_step, 0.0f, 0);
    start += (int32_t)lroundf(
        (float)time_step * shdigi_parabolic_minimum(low, centre, high));
    if (start != frame_start_sample) {
      centre = shdigi_ft8_fast_subtraction_core(
          context, samples, sample_count, start, 0.0f, 0);
    }
    low = shdigi_ft8_fast_subtraction_core(
        context, samples, sample_count, start, -frequency_step, 0);
    high = shdigi_ft8_fast_subtraction_core(
        context, samples, sample_count, start, frequency_step, 0);
    offset = frequency_step * shdigi_parabolic_minimum(low, centre, high);
  }
  (void)shdigi_ft8_fast_subtraction_core(
      context, samples, sample_count, start, offset, 1);
}

#define SHDIGI_A7_MAXIMUM_DISTANCE 100.0f
#define SHDIGI_A7_MINIMUM_RATIO 1.3f

static void shdigi_a7_payload_bits(const uint8_t *payload, uint8_t bits[91]) {
  uint16_t crc;
  uint32_t bit;
  for (bit = 0u; bit < 77u; ++bit) {
    bits[bit] = (uint8_t)(payload[bit] & 1u);
  }
  memset(bits + 77u, 0, 14u);
  crc = shdigi_crc14_payload(bits);
  for (bit = 0u; bit < 14u; ++bit) {
    bits[77u + bit] = (uint8_t)((crc >> (13u - bit)) & 1u);
  }
}

/* WSJT-X "a7": stations decoded one same-parity period ago are checked for
   their likely next message on the residual left by normal decoding. */
static void shdigi_ft8_a7_pass(
    float *working,
    size_t sample_count,
    const ShDigiWindowDecodeConfig *config,
    const ShDigiModeDefinition *definition,
    ShDigiFT8SubtractionContext *subtraction_context,
    double noise_variance,
    const ShDigiA7Entry *entries,
    size_t entry_count,
    size_t entry_stride_bytes,
    ShDigiWindowDecodeResult *results,
    size_t result_capacity,
    size_t result_stride_bytes,
    uint32_t *results_written) {
  ShDigiFT8DownsampleContext context;
  ShDigiOSDGenerator generator;
  size_t entry_index;

  if (entries == NULL || entry_count == 0u ||
      entry_stride_bytes < sizeof(ShDigiA7Entry) ||
      *results_written >= result_capacity) {
    return;
  }
  memset(&generator, 0, sizeof(generator));
  if (!shdigi_ldpc_build_osd_generator(&generator)) {
    return;
  }
  memset(&context, 0, sizeof(context));
  if (shdigi_build_ft8_downsample_context(working, sample_count, &context) !=
      SHDIGI_DECODER_OK) {
    return;
  }
  for (entry_index = 0u;
       entry_index < entry_count && *results_written < result_capacity;
       ++entry_index) {
    const ShDigiA7Entry *entry = (const ShDigiA7Entry *)(
        (const uint8_t *)entries + entry_index * entry_stride_bytes);
    float metrics[5][174];
    uint8_t bits[91];
    uint8_t codeword[174];
    uint8_t best_bits[91];
    uint8_t best_codeword[174];
    float best = FLT_MAX;
    float second = FLT_MAX;
    uint32_t best_set = 0u;
    int64_t best_index = -1;
    int32_t refined_start = 0;
    float refined_base = 0.0f;
    ShDigiDecodedMessage message;
    ShDigiWindowDecodeResult decoded;
    uint32_t payload_index;
    uint32_t index;
    uint32_t hard_errors = 0u;
    int skip = 0;

    if (entry->struct_size < sizeof(*entry) ||
        entry->abi_version != SHDIGI_DECODER_ABI_VERSION ||
        entry->payloads == NULL || entry->reportable == NULL ||
        entry->payload_count < 2u || !isfinite(entry->base_frequency_hz) ||
        !isfinite(entry->delta_time_seconds)) {
      continue;
    }
    /* Already decoded this period: same sender within 3 Hz.  The sender
       comes from the first candidate that unpacks (the bare "call1 call2"
       form does not). */
    memset(&message, 0, sizeof(message));
    for (payload_index = 0u;
         payload_index < entry->payload_count && payload_index < 4u &&
             message.call2[0] == '\0';
         ++payload_index) {
      shdigi_a7_payload_bits(
          entry->payloads + (size_t)payload_index * 77u, bits);
      memset(&message, 0, sizeof(message));
      message.struct_size = (uint32_t)sizeof(message);
      if (shdigi_decoder_unpack_message(
              SHDIGI_DECODER_MODE_FT8, bits, 91u, &message) !=
          SHDIGI_DECODER_OK) {
        message.call2[0] = '\0';
      }
    }
    if (message.call2[0] != '\0') {
      for (index = 0u; index < *results_written && !skip; ++index) {
        const ShDigiWindowDecodeResult *existing =
            (const ShDigiWindowDecodeResult *)((const uint8_t *)results +
                (size_t)index * result_stride_bytes);
        skip = fabsf(existing->base_frequency_hz - entry->base_frequency_hz) <=
                3.0f &&
            strcmp(existing->call2, message.call2) == 0;
      }
    }
    if (skip) {
      continue;
    }
    if (shdigi_ft8_downsampled_metrics_signed(
            &context,
            (int32_t)lroundf((entry->delta_time_seconds + 0.5f) *
                             (float)config->sample_rate),
            entry->base_frequency_hz, 0, metrics, &refined_start,
            &refined_base) != SHDIGI_DECODER_OK) {
      continue;
    }
    for (payload_index = 0u; payload_index < entry->payload_count;
         ++payload_index) {
      float distance = FLT_MAX;
      uint32_t distance_set = 0u;
      uint32_t set;
      shdigi_a7_payload_bits(entry->payloads + (size_t)payload_index * 77u,
                             bits);
      shdigi_ldpc_osd_encode(
          bits, (const uint8_t (*)[174])generator.rows, codeword);
      for (set = 0u; set < 5u; ++set) {
        float total = 0.0f;
        for (index = 0u; index < 174u; ++index) {
          if ((metrics[set][index] > 0.0f ? 1u : 0u) != codeword[index]) {
            total += fabsf(metrics[set][index]);
          }
        }
        if (total < distance) {
          distance = total;
          distance_set = set;
        }
      }
      if (distance < best) {
        second = best;
        best = distance;
        best_set = distance_set;
        best_index = (int64_t)payload_index;
        memcpy(best_bits, bits, sizeof(best_bits));
        memcpy(best_codeword, codeword, sizeof(best_codeword));
      } else if (distance < second) {
        second = distance;
      }
    }
    if (best_index < 0 || best > SHDIGI_A7_MAXIMUM_DISTANCE ||
        second < SHDIGI_A7_MINIMUM_RATIO * (best + 1.0e-6f) ||
        entry->reportable[best_index] == 0u) {
      continue;
    }
    memset(&message, 0, sizeof(message));
    message.struct_size = (uint32_t)sizeof(message);
    if (shdigi_decoder_unpack_message(
            SHDIGI_DECODER_MODE_FT8, best_bits, 91u, &message) !=
            SHDIGI_DECODER_OK ||
        message.text[0] == '\0' ||
        !shdigi_ft8_payload_plausible(best_bits, &message, NULL)) {
      continue;
    }
    for (index = 0u; index < 174u; ++index) {
      hard_errors +=
          (metrics[best_set][index] > 0.0f ? 1u : 0u) != best_codeword[index];
    }
    memset(&decoded, 0, sizeof(decoded));
    decoded.struct_size = (uint32_t)sizeof(decoded);
    decoded.abi_version = SHDIGI_DECODER_ABI_VERSION;
    decoded.mode = SHDIGI_DECODER_MODE_FT8;
    decoded.status = SHDIGI_DECODER_OK;
    decoded.frame_start_sample = refined_start < 0 ? 0u : (uint32_t)refined_start;
    decoded.corrected_bits = hard_errors;
    decoded.subtype = message.subtype;
    decoded.base_frequency_hz = refined_base;
    decoded.center_frequency_hz =
        refined_base + 3.5f * definition->tone_spacing_hz;
    decoded.delta_time_seconds =
        (float)refined_start / config->sample_rate - 0.5f;
    decoded.message_type = message.message_type;
    decoded.flags = message.flags | SHDIGI_MESSAGE_REFINED_DECODED |
        SHDIGI_MESSAGE_AP_DECODED | SHDIGI_MESSAGE_A7_DECODED;
    memcpy(decoded.text, message.text, sizeof(decoded.text));
    memcpy(decoded.call1, message.call1, sizeof(decoded.call1));
    memcpy(decoded.call2, message.call2, sizeof(decoded.call2));
    memcpy(decoded.grid, message.grid, sizeof(decoded.grid));
    memcpy(decoded.exchange, message.exchange, sizeof(decoded.exchange));
    decoded.hash1 = message.hash1;
    decoded.hash2 = message.hash2;
    decoded.report_db = message.report_db;
    if (shdigi_window_result_duplicate_index(
            results, *results_written, result_stride_bytes, &decoded) >= 0) {
      continue;
    }
    {
      const double before =
          shdigi_frame_energy(working, sample_count, refined_start);
      shdigi_cancel_decoded_ft8_signal_fast(
          subtraction_context, working, sample_count, refined_start,
          refined_base, best_codeword);
      decoded.estimated_snr_db = shdigi_ft8_snr_from_subtraction(
          before - shdigi_frame_energy(working, sample_count, refined_start),
          shdigi_frame_samples_present(sample_count, refined_start),
          noise_variance);
    }
    memcpy((uint8_t *)results +
               (size_t)(*results_written) * result_stride_bytes,
           &decoded, sizeof(decoded));
    ++(*results_written);
  }
  shdigi_free_ft8_downsample_context(&context);
}

static int32_t shdigi_decode_window_ft8_wsjt(
    const float *samples,
    size_t sample_count,
    const ShDigiWindowDecodeConfig *config,
    const ShDigiApHypothesis *ap_hypotheses,
    size_t ap_hypothesis_count,
    size_t ap_hypothesis_stride_bytes,
    const ShDigiA7Entry *a7_entries,
    size_t a7_entry_count,
    size_t a7_entry_stride_bytes,
    ShDigiWindowDecodeResult *results,
    size_t result_capacity,
    size_t result_stride_bytes,
    uint32_t *results_written,
    uint32_t *candidates_examined) {
  ShDigiSearchConfig search;
  ShDigiModeDefinition definition;
  ShDigiFT8SubtractionContext subtraction_context;
  ShDigiSync8Candidate *coarse = NULL;
  ShDigiFT8Attempt *outcomes = NULL;
  float *working = NULL;
  double noise_variance = 0.0;
  int whole_band_ap = 0;
  uint32_t pass;
  int32_t status;
  ShDigiSync8Candidate *failed = NULL;
  ShDigiSync8Candidate *skipped = NULL;
  uint32_t failed_count = 0u;
  uint32_t skipped_count = 0u;
  float cancelled[SHDIGI_MAX_CANCELLED_PER_PASS];
  uint32_t cancelled_count = 0u;

  memset(&subtraction_context, 0, sizeof(subtraction_context));
  if (!shdigi_mode_definition(SHDIGI_DECODER_MODE_FT8, &definition)) {
    return SHDIGI_DECODER_UNSUPPORTED_MODE;
  }
  if (sample_count <
      (size_t)(definition.last_sync_symbol + 1u) * definition.symbol_samples) {
    return SHDIGI_DECODER_BUFFER_TOO_SHORT;
  }
  status = shdigi_decoder_default_search_config(
      SHDIGI_DECODER_MODE_FT8, &search);
  if (status != SHDIGI_DECODER_OK) {
    return status;
  }
  search.minimum_frequency_hz = config->minimum_frequency_hz;
  search.maximum_frequency_hz = config->maximum_frequency_hz;
  search.minimum_start_sample = config->minimum_start_sample;
  /* WSJT-X sync8 searches to DT +2.5 s whether or not the whole frame
     fits in the window: a late station's missing tail reads as silence and
     its first two Costas arrays still sync.  Requiring all 79 symbols
     stopped the search at DT +1.86 s.  Keep the first two arrays and half
     the data inside the window. */
  if (config->maximum_start_sample != 0u) {
    search.maximum_start_sample = config->maximum_start_sample;
  } else {
    const size_t keep = (size_t)43u * definition.symbol_samples;
    const uint32_t wsjt_latest =
        (uint32_t)(SHDIGI_SYNC8_MAXIMUM_LAG + 12) * 480u;
    search.maximum_start_sample = sample_count > keep &&
            sample_count - keep < wsjt_latest
        ? (uint32_t)(sample_count - keep)
        : wsjt_latest;
  }

  coarse = (ShDigiSync8Candidate *)malloc(
      SHDIGI_WSJT_FT8_MAX_CANDIDATES * sizeof(*coarse));
  outcomes = (ShDigiFT8Attempt *)malloc(
      SHDIGI_WSJT_FT8_MAX_CANDIDATES * sizeof(*outcomes));
  working = (float *)malloc(sample_count * sizeof(*working));
  if (coarse == NULL || outcomes == NULL || working == NULL) {
    free(coarse);
    free(outcomes);
    free(working);
    return SHDIGI_DECODER_OUT_OF_MEMORY;
  }
  memcpy(working, samples, sample_count * sizeof(*working));
  {
    size_t hypothesis_index;
    for (hypothesis_index = 0u; hypothesis_index < ap_hypothesis_count;
         ++hypothesis_index) {
      if (!shdigi_ap_hypothesis_ranged((const ShDigiApHypothesis *)(
              (const uint8_t *)ap_hypotheses +
              hypothesis_index * ap_hypothesis_stride_bytes))) {
        whole_band_ap = 1;
      }
    }
  }
  status = shdigi_build_ft8_subtraction_context(&subtraction_context);
  if (status != SHDIGI_DECODER_OK) {
    free(coarse);
    free(outcomes);
    free(working);
    return status;
  }

  /* Candidates that failed in the previous pass, and the frequencies of
     the signals cancelled since: a candidate is tried again only when a
     cancelled signal overlapped it, since nothing else changed its audio. */
  failed = (ShDigiSync8Candidate *)malloc(
      2u * SHDIGI_WSJT_FT8_MAX_CANDIDATES * sizeof(*failed));
  if (failed == NULL) {
    shdigi_free_ft8_subtraction_context(&subtraction_context);
    free(coarse);
    free(outcomes);
    free(working);
    return SHDIGI_DECODER_OUT_OF_MEMORY;
  }
  skipped = failed + SHDIGI_WSJT_FT8_MAX_CANDIDATES;
  for (pass = 0u;
       pass < SHDIGI_WSJT_FT8_PASSES && *results_written < result_capacity;
       ++pass) {
    ShDigiFT8DownsampleContext ft8_context;
    uint32_t coarse_count = 0u;
    uint32_t index;
    uint32_t pass_decodes = 0u;
    status = shdigi_ft8_sync8_candidates(
        working, sample_count, &search, coarse,
        SHDIGI_WSJT_FT8_MAX_CANDIDATES, &coarse_count, 1);
    if (status == SHDIGI_DECODER_NO_SYNC || coarse_count == 0u) {
      break;
    }
    if (status != SHDIGI_DECODER_OK) {
      break;
    }
    if (pass > 0u) {
      uint32_t kept = 0u;
      uint32_t i;
      uint32_t j;
      for (i = 0u; i < coarse_count; ++i) {
        int retry = 1;
        for (j = 0u; j < failed_count && retry; ++j) {
          if (fabsf(failed[j].base_frequency_hz -
                    coarse[i].base_frequency_hz) <=
                  SHDIGI_RETRY_SAME_CANDIDATE_HZ &&
              abs(failed[j].signed_start_sample -
                  coarse[i].signed_start_sample) <=
                  SHDIGI_RETRY_SAME_CANDIDATE_SAMPLES) {
            retry = 0;
          }
        }
        for (j = 0u; j < cancelled_count && !retry; ++j) {
          if (fabsf(cancelled[j] - coarse[i].base_frequency_hz) <
              SHDIGI_RETRY_OVERLAP_HZ) {
            retry = 1;
          }
        }
        if (retry) {
          coarse[kept++] = coarse[i];
        } else {
          skipped[skipped_count++] = coarse[i];
        }
      }
      coarse_count = kept;
      cancelled_count = 0u;
      if (coarse_count == 0u) {
        break;
      }
    }
    *candidates_examined += coarse_count;
    memset(&ft8_context, 0, sizeof(ft8_context));
    status = shdigi_build_ft8_downsample_context(
        working, sample_count, &ft8_context);
    if (status != SHDIGI_DECODER_OK) {
      break;
    }
    if (pass == 0u) {
      noise_variance = shdigi_ft8_noise_variance(
          &ft8_context, sample_count, config->minimum_frequency_hz,
          config->maximum_frequency_hz);
    }
    {
      ShDigiFT8Attempts attempts;
      memset(&attempts, 0, sizeof(attempts));
      attempts.context = &ft8_context;
      attempts.config = config;
      attempts.samples = working;
      attempts.sample_count = sample_count;
      attempts.coarse = coarse;
      attempts.coarse_count = coarse_count;
      attempts.outcomes = outcomes;
      attempts.ap_hypotheses = pass == 0u ? ap_hypotheses : NULL;
      attempts.ap_hypothesis_count = pass == 0u ? ap_hypothesis_count : 0u;
      attempts.ap_hypothesis_stride_bytes = ap_hypothesis_stride_bytes;
      attempts.whole_band_ap = whole_band_ap;
      attempts.tone_spacing_hz = definition.tone_spacing_hz;
      status = shdigi_run_ft8_attempts(&attempts);
      if (status != SHDIGI_DECODER_OK) {
        shdigi_free_ft8_downsample_context(&ft8_context);
        break;
      }
    }
    /* Results and subtractions in candidate (sync) order, so the output
       does not depend on thread scheduling. */
    for (index = 0u;
         index < coarse_count && *results_written < result_capacity;
         ++index) {
      const ShDigiFT8Attempt *attempt = &outcomes[index];
      ShDigiWindowDecodeResult decoded;
      int32_t duplicate;
      if (!attempt->decoded) {
        continue;
      }
      memset(&decoded, 0, sizeof(decoded));
      decoded.struct_size = (uint32_t)sizeof(decoded);
      decoded.abi_version = SHDIGI_DECODER_ABI_VERSION;
      decoded.mode = SHDIGI_DECODER_MODE_FT8;
      decoded.status = SHDIGI_DECODER_OK;
      decoded.frame_start_sample = attempt->start < 0
          ? 0u : (uint32_t)attempt->start;
      decoded.ldpc_iterations = attempt->ldpc.iterations;
      decoded.corrected_bits = attempt->ldpc.corrected_bits;
      decoded.subtype = attempt->message.subtype;
      decoded.base_frequency_hz = attempt->base;
      decoded.center_frequency_hz =
          attempt->base + 3.5f * definition.tone_spacing_hz;
      decoded.sync_score = coarse[index].score;
      decoded.delta_time_seconds =
          (float)attempt->start / config->sample_rate - 0.5f;
      decoded.mean_absolute_llr = attempt->ldpc.mean_absolute_llr;
      decoded.minimum_absolute_llr = attempt->ldpc.minimum_absolute_llr;
      decoded.message_type = attempt->message.message_type;
      /* Every result here comes from the refined downsampled metrics. */
      decoded.flags = attempt->message.flags | SHDIGI_MESSAGE_SYNC8_FALLBACK |
          SHDIGI_MESSAGE_REFINED_DECODED;
      if (attempt->ldpc.decode_method !=
          SHDIGI_LDPC_DECODE_BELIEF_PROPAGATION) {
        decoded.flags |= SHDIGI_MESSAGE_DEEP_DECODED;
      }
      if (attempt->ldpc.decode_method ==
          SHDIGI_LDPC_DECODE_ORDERED_STATISTICS) {
        decoded.flags |= SHDIGI_MESSAGE_OSD_DECODED;
      }
      if (attempt->ap_decoded) {
        decoded.flags |= SHDIGI_MESSAGE_AP_DECODED;
      }
      if (pass > 0u) {
        decoded.flags |= SHDIGI_MESSAGE_INTERFERENCE_CANCELLED |
            SHDIGI_MESSAGE_WSJT_FT8_SUBTRACTION |
            SHDIGI_MESSAGE_WSJT_FT8_RESIDUAL;
      }
      memcpy(decoded.text, attempt->message.text, sizeof(decoded.text));
      memcpy(decoded.call1, attempt->message.call1, sizeof(decoded.call1));
      memcpy(decoded.call2, attempt->message.call2, sizeof(decoded.call2));
      memcpy(decoded.grid, attempt->message.grid, sizeof(decoded.grid));
      memcpy(decoded.exchange, attempt->message.exchange,
             sizeof(decoded.exchange));
      decoded.hash1 = attempt->message.hash1;
      decoded.hash2 = attempt->message.hash2;
      decoded.report_db = attempt->message.report_db;
      duplicate = shdigi_window_result_duplicate_index(
          results, *results_written, result_stride_bytes, &decoded);
      if (duplicate >= 0) {
        continue;  /* Already decoded, and subtracted when it was. */
      }
      {
        const double before =
            shdigi_frame_energy(working, sample_count, attempt->start);
        shdigi_cancel_decoded_ft8_signal_refined(
            &subtraction_context, working, sample_count,
            attempt->start, attempt->base, attempt->codeword,
            noise_variance);
        if (cancelled_count < SHDIGI_MAX_CANCELLED_PER_PASS) {
          cancelled[cancelled_count++] = attempt->base;
        }
        decoded.estimated_snr_db = shdigi_ft8_snr_from_subtraction(
            before -
                shdigi_frame_energy(working, sample_count, attempt->start),
            shdigi_frame_samples_present(sample_count, attempt->start),
            noise_variance);
      }
      memcpy((uint8_t *)results +
                 (size_t)(*results_written) * result_stride_bytes,
             &decoded, sizeof(decoded));
      ++(*results_written);
      ++pass_decodes;
    }
    {
      uint32_t i;
      failed_count = 0u;
      for (i = 0u; i < coarse_count; ++i) {
        if (!outcomes[i].decoded) {
          failed[failed_count++] = coarse[i];
        }
      }
      for (i = 0u; i < skipped_count &&
                   failed_count < SHDIGI_WSJT_FT8_MAX_CANDIDATES; ++i) {
        failed[failed_count++] = skipped[i];
      }
      skipped_count = 0u;
    }
    shdigi_free_ft8_downsample_context(&ft8_context);
    if (pass_decodes == 0u) {
      break;
    }
  }
  free(failed);
  shdigi_ft8_a7_pass(
      working, sample_count, config, &definition, &subtraction_context,
      noise_variance, a7_entries, a7_entry_count, a7_entry_stride_bytes,
      results, result_capacity, result_stride_bytes, results_written);
  shdigi_free_ft8_subtraction_context(&subtraction_context);
  free(coarse);
  free(outcomes);
  free(working);
  return SHDIGI_DECODER_OK;
}

static int32_t shdigi_decode_window_internal(
    const float *samples,
    size_t sample_count,
    const ShDigiWindowDecodeConfig *config,
    const ShDigiApHypothesis *ap_hypotheses,
    size_t ap_hypothesis_count,
    size_t ap_hypothesis_stride_bytes,
    ShDigiWindowDecodeResult *results,
    size_t result_capacity,
    size_t result_stride_bytes,
    uint32_t *results_written,
    uint32_t *candidates_examined);

/* FT4 decoding after WSJT-X ft4_decode: getcandidates4 (averaged spectrum
   over a fitted noise baseline), ft4_downsample to 32 samples per symbol,
   sync4d time and frequency search over three time segments,
   get_ft4_bitmetrics (1-, 2- and 4-symbol coherent metric sets),
   decode174_91 with ordered statistics, and subtractft4, over up to three
   passes.  WSJT-X decodes the first 72576 samples (6.048 s); they are
   zero-padded to 73728 (2^13 * 9) for the transforms here, which keeps the
   666.67 Hz downsampled rate. */
#define SHDIGI_FT4_NMAX 72576u
#define SHDIGI_FT4_NFFT 73728u
#define SHDIGI_FT4_NDOWN 18u
#define SHDIGI_FT4_NP (SHDIGI_FT4_NFFT / SHDIGI_FT4_NDOWN)
#define SHDIGI_FT4_NSPS 576u
#define SHDIGI_FT4_NSS 32u
#define SHDIGI_FT4_NN 103u
#define SHDIGI_FT4_NFFT1 2304u
#define SHDIGI_FT4_NH1 1152u
#define SHDIGI_FT4_NHSYM 122u
#define SHDIGI_FT4_MAX_CANDIDATES 200u
#define SHDIGI_FT4_PASSES 3u
#define SHDIGI_FT4_FRAME ((SHDIGI_FT4_NN + 2u) * SHDIGI_FT4_NSPS)
#define SHDIGI_FT4_SUBTRACT_BLOCK 8u
#define SHDIGI_FT4_SUBTRACT_FILTER 1400u
/* WSJT-X a1: "CQ ??? ???" a priori decoding on every FT4 candidate. */
#ifndef SHDIGI_FT4_CQ_AP
#define SHDIGI_FT4_CQ_AP 1
#endif

static const uint8_t shdigi_ft4_costas[4][4] = {
    {0u, 1u, 3u, 2u}, {1u, 0u, 2u, 3u}, {2u, 3u, 1u, 0u}, {3u, 2u, 0u, 1u}};
static const uint8_t shdigi_ft4_graymap[4] = {0u, 1u, 3u, 2u};

typedef struct ShDigiFT4Candidate {
  float frequency_hz;
  float power;
} ShDigiFT4Candidate;

/* FT4 sizes; FT2 (twice the symbol rate) halves every one of them except
   the downsampled ones, which stay at 32 samples per symbol. */
typedef struct ShDigiFT4Context {
  uint32_t nsps;     /* samples per symbol: 576 FT4, 288 FT2 */
  uint32_t ndown;    /* downsampling factor: 18, 9 */
  uint32_t nmax;     /* samples analysed: 72576, 36288 */
  uint32_t nfft;     /* nmax zero-padded for the transform: 73728, 36864 */
  uint32_t nfft1;    /* candidate spectrum length: 2304, 1152 */
  uint32_t nh1;      /* nfft1 / 2 */
  uint32_t frame;    /* (103 + 2) * nsps */
  uint32_t filter;   /* subtraction filter length: 1400, 700 */
  float fs_down;     /* downsampled rate: 666.67, 1333.33 Hz */
  float df_step_hz;  /* frequency search step: 1, 2 Hz */
  float dt_reference; /* nominal transmit start: 0.5, 0.3 s */
  ShDigiComplex *spectrum;
  ShDigiComplex *big_roots;
  ShDigiComplex *big_input;
  ShDigiComplex *down_roots;
  ShDigiComplex *down_input;
  ShDigiComplex *reference;
  ShDigiComplex *amplitude;
  float *down_window;
  float *phase_step;
  ShDigiComplex symbol_roots[SHDIGI_FT4_NSS];
  ShDigiComplex spectrum_roots[SHDIGI_FT4_NFFT1];
  ShDigiComplex twk[33][2u * SHDIGI_FT4_NSS];
  ShDigiComplex sync[4][2u * SHDIGI_FT4_NSS];
  float pulse[3u * SHDIGI_FT4_NSPS];
  float filter_taps[2u * (SHDIGI_FT4_SUBTRACT_FILTER / 2u /
                          SHDIGI_FT4_SUBTRACT_BLOCK) + 1u];
} ShDigiFT4Context;

static float shdigi_gfsk_pulse(float bandwidth_time, float t) {
  const double c = M_PI * sqrt(2.0 / log(2.0));
  return (float)(0.5 * (erf(c * bandwidth_time * (t + 0.5)) -
                        erf(c * bandwidth_time * (t - 0.5))));
}

static void shdigi_free_ft4_context(ShDigiFT4Context *context) {
  if (context == NULL) {
    return;
  }
  free(context->spectrum);
  free(context->big_roots);
  free(context->big_input);
  free(context->down_roots);
  free(context->down_input);
  free(context->reference);
  free(context->amplitude);
  free(context->down_window);
  free(context->phase_step);
  free(context);
}

static ShDigiFT4Context *shdigi_build_ft4_context(int32_t mode) {
  ShDigiFT4Context *context =
      (ShDigiFT4Context *)calloc(1u, sizeof(ShDigiFT4Context));
  const uint32_t factor = mode == SHDIGI_DECODER_MODE_FT2 ? 2u : 1u;
  double df, baud, fs;
  uint32_t transition, flat, shift, index, set, tone, k;
  float *window;
  double tap_sum = 0.0;
  int32_t tap, half_taps;
  if (context == NULL) {
    return NULL;
  }
  context->nsps = SHDIGI_FT4_NSPS / factor;
  context->ndown = SHDIGI_FT4_NDOWN / factor;
  context->nmax = SHDIGI_FT4_NMAX / factor;
  context->nfft = SHDIGI_FT4_NFFT / factor;
  context->nfft1 = SHDIGI_FT4_NFFT1 / factor;
  context->nh1 = SHDIGI_FT4_NH1 / factor;
  context->frame = SHDIGI_FT4_FRAME / factor;
  context->filter = SHDIGI_FT4_SUBTRACT_FILTER / factor;
  context->fs_down = 12000.0f / (float)context->ndown;
  context->dt_reference = shdigi_dt_reference_seconds(mode);
  /* Frequency search steps scale with the tone spacing: 1 Hz in FT4. */
  context->df_step_hz = (float)factor;
  df = 12000.0 / context->nfft;
  baud = 12000.0 / context->nsps;
  fs = 12000.0 / context->ndown;
  half_taps = (int32_t)(context->filter / 2u / SHDIGI_FT4_SUBTRACT_BLOCK);
  context->spectrum = (ShDigiComplex *)malloc(
      context->nfft * sizeof(ShDigiComplex));
  context->big_roots = (ShDigiComplex *)malloc(
      context->nfft * sizeof(ShDigiComplex));
  context->big_input = (ShDigiComplex *)malloc(
      context->nfft * sizeof(ShDigiComplex));
  context->down_roots = (ShDigiComplex *)malloc(
      SHDIGI_FT4_NP * sizeof(ShDigiComplex));
  context->down_input = (ShDigiComplex *)malloc(
      SHDIGI_FT4_NP * sizeof(ShDigiComplex));
  context->reference = (ShDigiComplex *)malloc(
      context->frame * sizeof(ShDigiComplex));
  context->amplitude = (ShDigiComplex *)malloc(
      (context->frame / SHDIGI_FT4_SUBTRACT_BLOCK + 1u) *
      sizeof(ShDigiComplex));
  context->down_window = (float *)calloc(SHDIGI_FT4_NP, sizeof(float));
  context->phase_step = (float *)malloc(context->frame * sizeof(float));
  window = (float *)calloc(SHDIGI_FT4_NP, sizeof(float));
  if (context->spectrum == NULL || context->big_roots == NULL ||
      context->big_input == NULL || context->down_roots == NULL ||
      context->down_input == NULL || context->reference == NULL ||
      context->amplitude == NULL || context->down_window == NULL ||
      context->phase_step == NULL || window == NULL) {
    free(window);
    shdigi_free_ft4_context(context);
    return NULL;
  }
  shdigi_fft_roots(context->big_roots, context->nfft, 0);
  shdigi_fft_roots(context->down_roots, SHDIGI_FT4_NP, 1);
  shdigi_fft_roots(context->symbol_roots, SHDIGI_FT4_NSS, 0);
  shdigi_fft_roots(context->spectrum_roots, context->nfft1, 0);
  /* ft4_downsample: raised-cosine edges half a baud wide around a flat
     4-baud passband, starting one baud below the base frequency. */
  transition = (uint32_t)(0.5 * baud / df + 1.0e-6);
  flat = (uint32_t)(4.0 * baud / df + 1.0e-6);
  shift = (uint32_t)(baud / df + 1.0e-6);
  for (index = 0u; index < transition; ++index) {
    window[index] = (float)(0.5 * (1.0 + cos(M_PI * (double)(transition - 1u - index) / transition)));
    window[transition + flat + index] =
        (float)(0.5 * (1.0 + cos(M_PI * (double)index / transition)));
  }
  for (index = 0u; index < flat; ++index) {
    window[transition + index] = 1.0f;
  }
  for (index = 0u; index < SHDIGI_FT4_NP; ++index) {
    context->down_window[index] = window[(index + shift) % SHDIGI_FT4_NP];
  }
  free(window);
  /* sync4d works on every second downsampled sample. */
  for (k = 0u; k < 33u; ++k) {
    const double offset_hz = ((double)k - 16.0) * context->df_step_hz;
    for (index = 0u; index < 2u * SHDIGI_FT4_NSS; ++index) {
      const double phase = 2.0 * M_PI * offset_hz * (index + 1u) / (fs / 2.0);
      context->twk[k][index].real = (float)cos(phase);
      context->twk[k][index].imaginary = (float)sin(phase);
    }
  }
  for (set = 0u; set < 4u; ++set) {
    double phase = 0.0;
    k = 0u;
    for (tone = 0u; tone < 4u; ++tone) {
      const double step = 2.0 * 2.0 * M_PI * shdigi_ft4_costas[set][tone] / SHDIGI_FT4_NSS;
      for (index = 0u; index < SHDIGI_FT4_NSS / 2u; ++index) {
        context->sync[set][k].real = (float)cos(phase);
        context->sync[set][k].imaginary = (float)sin(phase);
        phase = fmod(phase + step, 2.0 * M_PI);
        ++k;
      }
    }
  }
  for (index = 0u; index < 3u * context->nsps; ++index) {
    context->pulse[index] = shdigi_gfsk_pulse(
        1.0f, ((float)(index + 1u) - 1.5f * context->nsps) / context->nsps);
  }
  for (tap = -half_taps; tap <= half_taps; ++tap) {
    const double c = cos(M_PI * tap * (double)SHDIGI_FT4_SUBTRACT_BLOCK /
                         context->filter);
    context->filter_taps[tap + half_taps] = (float)(c * c);
    tap_sum += c * c;
  }
  for (tap = 0; tap <= 2 * half_taps; ++tap) {
    context->filter_taps[tap] = (float)(context->filter_taps[tap] / tap_sum);
  }
  return context;
}

/* The complex spectrum of the (residual) window, shared by every
   candidate in a pass. */
static void shdigi_ft4_transform(ShDigiFT4Context *context, const float *samples) {
  uint32_t index;
  for (index = 0u; index < context->nfft; ++index) {
    context->big_input[index].real = index < context->nmax ? samples[index] : 0.0f;
    context->big_input[index].imaginary = 0.0f;
  }
  shdigi_fft_mixed_recursive(context->spectrum, context->big_input, 1u,
                             context->nfft, context->nfft, context->big_roots);
}

static void shdigi_ft4_downsample(ShDigiFT4Context *context, float base_frequency_hz,
                                  ShDigiComplex *output) {
  const double df = 12000.0 / context->nfft;
  const int32_t center = (int32_t)lround(base_frequency_hz / df);
  const int32_t half = (int32_t)(context->nfft / 2u);
  uint32_t index;
  memset(context->down_input, 0, SHDIGI_FT4_NP * sizeof(ShDigiComplex));
  if (center >= 0 && center <= half) {
    context->down_input[0] = context->spectrum[center];
  }
  for (index = 1u; index <= SHDIGI_FT4_NP / 2u; ++index) {
    if (center + (int32_t)index >= 0 && center + (int32_t)index <= half) {
      context->down_input[index] = context->spectrum[center + (int32_t)index];
    }
    if (center - (int32_t)index >= 0 && center - (int32_t)index <= half) {
      context->down_input[SHDIGI_FT4_NP - index] =
          context->spectrum[center - (int32_t)index];
    }
  }
  for (index = 0u; index < SHDIGI_FT4_NP; ++index) {
    const float scale = context->down_window[index] / SHDIGI_FT4_NP;
    context->down_input[index].real *= scale;
    context->down_input[index].imaginary *= scale;
  }
  shdigi_fft_mixed_recursive(output, context->down_input, 1u, SHDIGI_FT4_NP,
                             SHDIGI_FT4_NP, context->down_roots);
}

/* Power over the first count samples (WSJT-X's 4032), scale applied to
   the whole transform, padding tail included. */
static void shdigi_ft4_normalize(ShDigiComplex *values, uint32_t count, double divisor) {
  double power = 0.0;
  uint32_t index;
  for (index = 0u; index < count; ++index) {
    power += (double)values[index].real * values[index].real +
             (double)values[index].imaginary * values[index].imaginary;
  }
  power /= divisor;
  if (power > 0.0) {
    const float scale = (float)(1.0 / sqrt(power));
    for (index = 0u; index < SHDIGI_FT4_NP; ++index) {
      values[index].real *= scale;
      values[index].imaginary *= scale;
    }
  }
}

static float shdigi_ft4_sync(const ShDigiFT4Context *context, const ShDigiComplex *cd,
                             int32_t start, int32_t frequency_offset) {
  const int32_t nss = (int32_t)SHDIGI_FT4_NSS;
  /* The unpadded downsampled length, as in WSJT-X. */
  const int32_t np = (int32_t)(context->nmax / context->ndown);
  const ShDigiComplex *twk = context->twk[frequency_offset + 16];
  const float fac = 1.0f / (2.0f * SHDIGI_FT4_NSS);
  float sync = 0.0f;
  uint32_t set;
  for (set = 0u; set < 4u; ++set) {
    const int32_t i0 = start + (int32_t)set * 33 * nss;
    int32_t first_sample = 0;    /* index into cd of the first term */
    int32_t first_template = 0;  /* index into the template of that term */
    int32_t terms = 2 * nss;
    double re = 0.0, im = 0.0;
    int32_t m;
    if (i0 >= 0 && i0 + 4 * nss - 1 <= np - 1) {
      first_sample = i0;
    } else if (set == 0u && i0 < 0) {
      const int32_t npts = (i0 + 4 * nss - 1) / 2;
      if (npts <= 16) continue;
      first_sample = 0;
      terms = npts + 1;
      first_template = 2 * nss - npts - 1;
    } else if (set == 3u && i0 + 4 * nss - 1 > np - 1) {
      const int32_t npts = (np - i0) / 2;
      if (npts <= 16) continue;
      first_sample = i0;
      terms = npts;
      first_template = 0;
    } else {
      continue;
    }
    for (m = 0; m < terms; ++m) {
      const ShDigiComplex s = cd[first_sample + 2 * m];
      const ShDigiComplex t = shdigi_complex_multiply(
          twk[first_template + m], context->sync[set][first_template + m]);
      re += (double)s.real * t.real + (double)s.imaginary * t.imaginary;
      im += (double)s.imaginary * t.real - (double)s.real * t.imaginary;
    }
    sync += (float)(sqrt(re * re + im * im) * fac);
  }
  return sync;
}

static void shdigi_ft4_normalize_metric(float *metric, uint32_t count) {
  double mean = 0.0, square = 0.0, sigma;
  uint32_t index;
  for (index = 0u; index < count; ++index) {
    mean += metric[index];
    square += (double)metric[index] * metric[index];
  }
  mean /= count;
  square /= count;
  sigma = square - mean * mean > 0.0 ? sqrt(square - mean * mean) : sqrt(square);
  if (sigma > 0.0) {
    for (index = 0u; index < count; ++index) {
      metric[index] = (float)(metric[index] / sigma);
    }
  }
}

/* get_ft4_bitmetrics: returns 0 when fewer than 8 of the 16 sync symbols
   are the strongest tone. */
static int shdigi_ft4_bitmetrics(const ShDigiFT4Context *context, const ShDigiComplex *cd,
                                 int require_sync, float metrics[3][2u * SHDIGI_FT4_NN]) {
  ShDigiComplex symbols[SHDIGI_FT4_NN][4];
  float magnitude[SHDIGI_FT4_NN][4];
  ShDigiComplex transformed[SHDIGI_FT4_NSS];
  uint32_t symbol, set, k, sync_hits = 0u;
  for (symbol = 0u; symbol < SHDIGI_FT4_NN; ++symbol) {
    shdigi_fft_mixed_recursive(transformed, cd + symbol * SHDIGI_FT4_NSS, 1u,
                               SHDIGI_FT4_NSS, SHDIGI_FT4_NSS, context->symbol_roots);
    for (k = 0u; k < 4u; ++k) {
      symbols[symbol][k] = transformed[k];
      magnitude[symbol][k] = hypotf(transformed[k].real, transformed[k].imaginary);
    }
  }
  for (set = 0u; set < 4u; ++set) {
    for (k = 0u; k < 4u; ++k) {
      const uint32_t s = set * 33u + k;
      uint32_t best = 0u, tone;
      for (tone = 1u; tone < 4u; ++tone) {
        if (magnitude[s][tone] > magnitude[s][best]) best = tone;
      }
      if (best == shdigi_ft4_costas[set][k]) ++sync_hits;
    }
  }
  if (require_sync && sync_hits < 8u) {
    return 0;
  }
  memset(metrics, 0, 3u * 2u * SHDIGI_FT4_NN * sizeof(float));
  for (set = 0u; set < 3u; ++set) {
    const uint32_t group = set == 0u ? 1u : set == 1u ? 2u : 4u;
    const uint32_t combinations = 1u << (2u * group);
    const uint32_t bits = 2u * group;
    uint32_t start;
    for (start = 0u; start + group <= SHDIGI_FT4_NN; start += group) {
      float value[256];
      uint32_t i, b;
      for (i = 0u; i < combinations; ++i) {
        ShDigiComplex sum = {0.0f, 0.0f};
        uint32_t g;
        for (g = 0u; g < group; ++g) {
          const uint32_t pair = (i >> (2u * (group - 1u - g))) & 3u;
          sum = shdigi_complex_add(sum, symbols[start + g][shdigi_ft4_graymap[pair]]);
        }
        value[i] = hypotf(sum.real, sum.imaginary);
      }
      for (b = 0u; b < bits; ++b) {
        const uint32_t mask = 1u << (bits - 1u - b);
        float one = -1.0f, zero = -1.0f;
        const uint32_t position = 2u * start + b;
        for (i = 0u; i < combinations; ++i) {
          if ((i & mask) != 0u) {
            if (value[i] > one) one = value[i];
          } else if (value[i] > zero) {
            zero = value[i];
          }
        }
        if (position < 2u * SHDIGI_FT4_NN) {
          metrics[set][position] = one - zero;
        }
      }
    }
  }
  metrics[1][204] = metrics[0][204];
  metrics[1][205] = metrics[0][205];
  for (k = 200u; k < 204u; ++k) metrics[2][k] = metrics[1][k];
  metrics[2][204] = metrics[0][204];
  metrics[2][205] = metrics[0][205];
  for (set = 0u; set < 3u; ++set) {
    shdigi_ft4_normalize_metric(metrics[set], 2u * SHDIGI_FT4_NN);
  }
  return 1;
}

/* WSJT-X polyfit, unweighted: y = a0 + a1 x + ... + a4 x^4. */
static void shdigi_polyfit4(const double *x, const double *y, uint32_t count,
                            double scale, double coefficients[5]) {
  double matrix[5][6];
  uint32_t row, column, index;
  memset(matrix, 0, sizeof(matrix));
  for (index = 0u; index < count; ++index) {
    double powers[9];
    const double u = x[index] / scale;
    powers[0] = 1.0;
    for (row = 1u; row < 9u; ++row) powers[row] = powers[row - 1u] * u;
    for (row = 0u; row < 5u; ++row) {
      for (column = 0u; column < 5u; ++column) matrix[row][column] += powers[row + column];
      matrix[row][5] += powers[row] * y[index];
    }
  }
  for (column = 0u; column < 5u; ++column) {
    uint32_t pivot = column;
    for (row = column + 1u; row < 5u; ++row) {
      if (fabs(matrix[row][column]) > fabs(matrix[pivot][column])) pivot = row;
    }
    if (fabs(matrix[pivot][column]) < 1.0e-300) {
      memset(coefficients, 0, 5u * sizeof(double));
      return;
    }
    if (pivot != column) {
      for (index = 0u; index < 6u; ++index) {
        const double t = matrix[column][index];
        matrix[column][index] = matrix[pivot][index];
        matrix[pivot][index] = t;
      }
    }
    for (row = 0u; row < 5u; ++row) {
      if (row != column) {
        const double factor = matrix[row][column] / matrix[column][column];
        for (index = column; index < 6u; ++index) matrix[row][index] -= factor * matrix[column][index];
      }
    }
  }
  for (row = 0u; row < 5u; ++row) coefficients[row] = matrix[row][5] / matrix[row][row];
}

static int shdigi_compare_float_ascending_ft4(const void *left, const void *right) {
  const float a = *(const float *)left, b = *(const float *)right;
  return a < b ? -1 : a > b ? 1 : 0;
}

/* getcandidates4 and ft4_baseline. */
static uint32_t shdigi_ft4_candidates(const ShDigiFT4Context *context, const float *samples,
                                      float minimum_frequency_hz, float maximum_frequency_hz,
                                      float sync_minimum, ShDigiFT4Candidate *candidates) {
  const double df = 12000.0 / context->nfft1;
  static const double nuttall[4] = {0.3635819, -0.4891775, 0.1365995, -0.0106411};
  float average[SHDIGI_FT4_NH1 + 1u];
  float smoothed[SHDIGI_FT4_NH1 + 1u];
  float baseline[SHDIGI_FT4_NH1 + 1u];
  ShDigiComplex input[SHDIGI_FT4_NFFT1];
  ShDigiComplex output[SHDIGI_FT4_NFFT1];
  float window[SHDIGI_FT4_NFFT1];
  double x[1000], y[1000], coefficients[5];
  uint32_t index, block, count = 0u, points = 0u;
  int32_t first, last, lowest, highest, middle, length, segment, i;
  for (index = 0u; index < context->nfft1; ++index) {
    const double a = 2.0 * M_PI * index / context->nfft1;
    window[index] = (float)(nuttall[0] + nuttall[1] * cos(a) + nuttall[2] * cos(2.0 * a) +
                            nuttall[3] * cos(3.0 * a));
  }
  memset(average, 0, sizeof(average));
  memset(smoothed, 0, sizeof(smoothed));
  memset(baseline, 0, sizeof(baseline));
  for (block = 0u; block < SHDIGI_FT4_NHSYM; ++block) {
    const uint32_t offset = block * context->nsps;
    if (offset + context->nfft1 > context->nmax) break;
    for (index = 0u; index < context->nfft1; ++index) {
      input[index].real = samples[offset + index] / 300.0f * window[index];
      input[index].imaginary = 0.0f;
    }
    shdigi_fft_mixed_recursive(output, input, 1u, context->nfft1, context->nfft1,
                               context->spectrum_roots);
    for (index = 1u; index <= context->nh1; ++index) {
      average[index] += output[index].real * output[index].real +
                        output[index].imaginary * output[index].imaginary;
    }
  }
  for (index = 1u; index <= context->nh1; ++index) average[index] /= SHDIGI_FT4_NHSYM;
  for (index = 8u; index <= context->nh1 - 7u; ++index) {
    double sum = 0.0;
    for (i = -7; i <= 7; ++i) sum += average[(int32_t)index + i];
    smoothed[index] = (float)(sum / 15.0);
  }
  first = (int32_t)(minimum_frequency_hz / df);
  if (first < (int32_t)lround(200.0 / df)) first = (int32_t)lround(200.0 / df);
  last = (int32_t)(maximum_frequency_hz / df);
  if (last > (int32_t)lround(4910.0 / df)) last = (int32_t)lround(4910.0 / df);
  if (last > (int32_t)context->nh1 - 8) last = (int32_t)context->nh1 - 8;
  if (last - first < 20) return 0u;
  /* ft4_baseline: a quartic through the lowest tenth of each tenth of the
     band, in dB, raised 0.65 dB. */
  lowest = first;
  highest = last;
  for (i = lowest; i <= highest; ++i) {
    average[i] = average[i] > 0.0f ? 10.0f * log10f(average[i]) : -100.0f;
  }
  length = (highest - lowest + 1) / 10;
  middle = (highest - lowest + 1) / 2;
  for (segment = 0; segment < 10; ++segment) {
    float sorted[256];
    const int32_t start = lowest + segment * length;
    int32_t rank;
    float base;
    if (length <= 0 || length > 256) break;
    memcpy(sorted, average + start, (size_t)length * sizeof(float));
    qsort(sorted, (size_t)length, sizeof(float), shdigi_compare_float_ascending_ft4);
    rank = (int32_t)lround(length * 0.10);
    if (rank < 1) rank = 1;
    if (rank > length) rank = length;
    base = sorted[rank - 1];
    for (i = start; i < start + length; ++i) {
      if (average[i] <= base && points < 1000u) {
        x[points] = (double)(i - middle);
        y[points] = average[i];
        ++points;
      }
    }
  }
  if (points < 5u) return 0u;
  shdigi_polyfit4(x, y, points, 500.0, coefficients);
  for (i = lowest; i <= highest; ++i) {
    const double u = (double)(i - middle) / 500.0;
    const double db = coefficients[0] + u * (coefficients[1] + u * (coefficients[2] +
                      u * (coefficients[3] + u * coefficients[4]))) + 0.65;
    baseline[i] = (float)pow(10.0, db / 10.0);
    if (baseline[i] <= 0.0f) return 0u;
    smoothed[i] /= baseline[i];
  }
  for (i = first + 1; i <= last - 1 && count < SHDIGI_FT4_MAX_CANDIDATES; ++i) {
    if (smoothed[i] >= smoothed[i - 1] && smoothed[i] >= smoothed[i + 1] &&
        smoothed[i] >= sync_minimum) {
      const float denominator = smoothed[i - 1] - 2.0f * smoothed[i] + smoothed[i + 1];
      const float delta = denominator != 0.0f
          ? 0.5f * (smoothed[i - 1] - smoothed[i + 1]) / denominator : 0.0f;
      const float peak_hz = (float)((i + delta) * df - 1.5 * 12000.0 / context->nsps);
      if (peak_hz < 200.0f || peak_hz > 4910.0f) continue;
      candidates[count].frequency_hz = peak_hz;
      candidates[count].power =
          smoothed[i] - 0.25f * (smoothed[i - 1] - smoothed[i + 1]) * delta;
      ++count;
    }
  }
  return count;
}

/* gen_ft4wave (complex) and subtractft4: the decoded waveform's slowly
   varying complex amplitude is estimated with a 1400-sample cos^2 filter
   and the reconstruction subtracted.  The filter runs on 8-sample block
   averages. */
static void shdigi_ft4_subtract(ShDigiFT4Context *context, float *samples, size_t sample_count,
                                const uint8_t tones[SHDIGI_FT4_NN], float base_frequency_hz,
                                int32_t frame_start) {
  const uint32_t nsps = context->nsps;
  const uint32_t blocks = context->frame / SHDIGI_FT4_SUBTRACT_BLOCK;
  const int32_t half_taps =
      (int32_t)(context->filter / 2u / SHDIGI_FT4_SUBTRACT_BLOCK);
  const double peak = 2.0 * M_PI / nsps;
  const double carrier = 2.0 * M_PI * base_frequency_hz / 12000.0;
  ShDigiComplex *filtered;
  double phase = 0.0;
  uint32_t symbol, index, block;
  for (index = 0u; index < context->frame; ++index) context->phase_step[index] = 0.0f;
  for (symbol = 0u; symbol < SHDIGI_FT4_NN; ++symbol) {
    const uint32_t start = symbol * nsps;
    for (index = 0u; index < 3u * nsps && start + index < context->frame; ++index) {
      context->phase_step[start + index] += (float)(peak * context->pulse[index] * tones[symbol]);
    }
  }
  for (index = 0u; index < context->frame; ++index) {
    float envelope = 1.0f;
    if (index < nsps) {
      envelope = (float)((1.0 - cos(2.0 * M_PI * index / (2.0 * nsps))) / 2.0);
    } else if (index >= (SHDIGI_FT4_NN + 1u) * nsps) {
      envelope = (float)((1.0 + cos(2.0 * M_PI * (index - (SHDIGI_FT4_NN + 1u) * nsps) /
                                    (2.0 * nsps))) / 2.0);
    }
    context->reference[index].real = (float)(envelope * cos(phase));
    context->reference[index].imaginary = (float)(envelope * sin(phase));
    phase = fmod(phase + context->phase_step[index] + carrier, 2.0 * M_PI);
  }
  for (block = 0u; block < blocks; ++block) {
    double re = 0.0, im = 0.0;
    for (index = block * SHDIGI_FT4_SUBTRACT_BLOCK;
         index < (block + 1u) * SHDIGI_FT4_SUBTRACT_BLOCK; ++index) {
      const int64_t at = (int64_t)frame_start + index;
      if (at >= 0 && at < (int64_t)sample_count) {
        re += samples[at] * context->reference[index].real;
        im -= samples[at] * context->reference[index].imaginary;
      }
    }
    context->amplitude[block].real = (float)(re / SHDIGI_FT4_SUBTRACT_BLOCK);
    context->amplitude[block].imaginary = (float)(im / SHDIGI_FT4_SUBTRACT_BLOCK);
  }
  filtered = (ShDigiComplex *)malloc((blocks + 1u) * sizeof(ShDigiComplex));
  if (filtered == NULL) return;
  for (block = 0u; block < blocks; ++block) {
    float re = 0.0f, im = 0.0f;
    int32_t tap;
    for (tap = -half_taps; tap <= half_taps; ++tap) {
      const int32_t source = (int32_t)block + tap;
      if (source >= 0 && source < (int32_t)blocks) {
        re += context->filter_taps[tap + half_taps] * context->amplitude[source].real;
        im += context->filter_taps[tap + half_taps] * context->amplitude[source].imaginary;
      }
    }
    filtered[block].real = re;
    filtered[block].imaginary = im;
  }
  for (index = 0u; index < context->frame; ++index) {
    const int64_t at = (int64_t)frame_start + index;
    const float position = ((float)index - 0.5f * (SHDIGI_FT4_SUBTRACT_BLOCK - 1u)) /
                           SHDIGI_FT4_SUBTRACT_BLOCK;
    int32_t left = (int32_t)floorf(position);
    float fraction = position - (float)left;
    ShDigiComplex amplitude;
    if (left < 0) {
      left = 0;
      fraction = 0.0f;
    } else if (left >= (int32_t)blocks - 1) {
      left = (int32_t)blocks - 2;
      fraction = 1.0f;
    }
    amplitude.real = filtered[left].real + fraction * (filtered[left + 1].real - filtered[left].real);
    amplitude.imaginary = filtered[left].imaginary +
        fraction * (filtered[left + 1].imaginary - filtered[left].imaginary);
    if (at >= 0 && at < (int64_t)sample_count) {
      const ShDigiComplex value = shdigi_complex_multiply(amplitude, context->reference[index]);
      samples[at] -= 2.0f * value.real;
    }
  }
  free(filtered);
}

static void shdigi_ft4_tones(const uint8_t codeword[174], uint8_t tones[SHDIGI_FT4_NN]) {
  uint32_t symbol, data = 0u;
  for (symbol = 0u; symbol < SHDIGI_FT4_NN; ++symbol) {
    const uint32_t set = symbol / 33u;
    const uint32_t within = symbol % 33u;
    if (within < 4u) {
      tones[symbol] = shdigi_ft4_costas[set][within];
    } else {
      const uint32_t value = 2u * codeword[2u * data] + codeword[2u * data + 1u];
      tones[symbol] = shdigi_ft4_graymap[value];
      ++data;
    }
  }
}

/* Previous-period ("a7") decoding for FT4, on the same lines as the FT8
   pass: each station decoded one same-parity period ago is looked for near
   its last frequency and time on the residual, and its likely next messages
   are scored against the bit metrics.  The closest must be close enough and
   clearly closer than the runner-up. */
static void shdigi_ft4_a7_pass(
    ShDigiFT4Context *context, float *working, const ShDigiWindowDecodeConfig *config,
    ShDigiComplex *coarse, ShDigiComplex *fine, ShDigiComplex *frame,
    const ShDigiA7Entry *entries, size_t entry_count, size_t entry_stride_bytes,
    ShDigiWindowDecodeResult *results, size_t result_capacity, size_t result_stride_bytes,
    uint32_t *results_written) {
  ShDigiOSDGenerator *generator;
  double noise = 0.0;
  size_t entry_index;
  uint32_t index;
  if (entries == NULL || entry_count == 0u || entry_stride_bytes < sizeof(ShDigiA7Entry) ||
      *results_written >= result_capacity) {
    return;
  }
  generator = (ShDigiOSDGenerator *)calloc(1u, sizeof(*generator));
  if (generator == NULL || !shdigi_ldpc_build_osd_generator(generator)) {
    free(generator);
    return;
  }
  for (index = 0u; index < context->nmax; ++index) {
    noise += (double)working[index] * working[index];
  }
  noise /= context->nmax;  /* the residual is mostly noise */
  shdigi_ft4_transform(context, working);
  for (entry_index = 0u; entry_index < entry_count && *results_written < result_capacity;
       ++entry_index) {
    const ShDigiA7Entry *entry = (const ShDigiA7Entry *)(
        (const uint8_t *)entries + entry_index * entry_stride_bytes);
    const int32_t expected_start =
        (int32_t)lroundf((entry->delta_time_seconds + context->dt_reference) *
                         context->fs_down);
    float metrics[3][2u * SHDIGI_FT4_NN];
    float llrs[3][174];
    uint8_t bits[91], codeword[174], best_bits[91], best_codeword[174];
    float best = FLT_MAX, second = FLT_MAX, smax = -1.0f, base;
    int64_t best_index = -1;
    int32_t best_start = expected_start, best_df = 0, df, start;
    uint32_t payload_index, set, bit, hard_errors = 0u;
    ShDigiDecodedMessage message;
    ShDigiWindowDecodeResult decoded;
    int skip = 0;
    if (entry->struct_size < sizeof(*entry) || entry->abi_version != SHDIGI_DECODER_ABI_VERSION ||
        entry->payloads == NULL || entry->reportable == NULL || entry->payload_count < 2u ||
        !isfinite(entry->base_frequency_hz) || !isfinite(entry->delta_time_seconds)) {
      continue;
    }
    /* Already decoded this period: same sender within 3 Hz. */
    memset(&message, 0, sizeof(message));
    for (payload_index = 0u; payload_index < entry->payload_count && payload_index < 4u &&
                             message.call2[0] == '\0';
         ++payload_index) {
      shdigi_a7_payload_bits(entry->payloads + (size_t)payload_index * 77u, bits);
      memset(&message, 0, sizeof(message));
      message.struct_size = (uint32_t)sizeof(message);
      if (shdigi_decoder_unpack_message(SHDIGI_DECODER_MODE_FT8, bits, 91u, &message) !=
          SHDIGI_DECODER_OK) {
        message.call2[0] = '\0';
      }
    }
    if (message.call2[0] != '\0') {
      for (index = 0u; index < *results_written && !skip; ++index) {
        const ShDigiWindowDecodeResult *existing = (const ShDigiWindowDecodeResult *)(
            (const uint8_t *)results + (size_t)index * result_stride_bytes);
        skip = fabsf(existing->base_frequency_hz - entry->base_frequency_hz) <=
                   3.0f * context->df_step_hz &&
               strcmp(existing->call2, message.call2) == 0;
      }
    }
    if (skip) continue;
    shdigi_ft4_downsample(context, entry->base_frequency_hz, coarse);
    shdigi_ft4_normalize(coarse, context->nmax / context->ndown,
                         (double)(context->nmax / context->ndown));
    /* Within 4 Hz and 15 ms (10 downsampled samples) of last time. */
    for (df = -4; df <= 4; ++df) {
      for (start = expected_start - 10; start <= expected_start + 10; ++start) {
        const float sync = shdigi_ft4_sync(context, coarse, start, df);
        if (sync > smax) { smax = sync; best_start = start; best_df = df; }
      }
    }
    base = entry->base_frequency_hz + (float)best_df * context->df_step_hz;
    shdigi_ft4_downsample(context, base, fine);
    shdigi_ft4_normalize(fine, context->nmax / context->ndown,
                         (double)(SHDIGI_FT4_NSS * SHDIGI_FT4_NN));
    for (index = 0u; index < SHDIGI_FT4_NN * SHDIGI_FT4_NSS; ++index) {
      const int32_t at = best_start + (int32_t)index;
      frame[index] = at >= 0 && at < (int32_t)(context->nmax / context->ndown)
          ? fine[at] : (ShDigiComplex){0.0f, 0.0f};
    }
    shdigi_ft4_bitmetrics(context, frame, 0, metrics);
    for (set = 0u; set < 3u; ++set) {
      for (bit = 0u; bit < 58u; ++bit) {
        llrs[set][bit] = 2.83f * metrics[set][8u + bit];
        llrs[set][58u + bit] = 2.83f * metrics[set][74u + bit];
        llrs[set][116u + bit] = 2.83f * metrics[set][140u + bit];
      }
    }
    for (payload_index = 0u; payload_index < entry->payload_count; ++payload_index) {
      float distance = FLT_MAX;
      const uint8_t *payload = entry->payloads + (size_t)payload_index * 77u;
      uint8_t whitened[77];
      for (bit = 0u; bit < 77u; ++bit) {
        whitened[bit] = (uint8_t)((payload[bit] & 1u) ^ shdigi_ft4_whitening[bit]);
      }
      shdigi_a7_payload_bits(whitened, bits);
      shdigi_ldpc_osd_encode(bits, (const uint8_t (*)[174])generator->rows, codeword);
      for (set = 0u; set < 3u; ++set) {
        float total = 0.0f;
        for (bit = 0u; bit < 174u; ++bit) {
          if ((llrs[set][bit] > 0.0f ? 1u : 0u) != codeword[bit]) total += fabsf(llrs[set][bit]);
        }
        if (total < distance) distance = total;
      }
      if (distance < best) {
        second = best;
        best = distance;
        best_index = (int64_t)payload_index;
        memcpy(best_bits, bits, sizeof(best_bits));
        memcpy(best_codeword, codeword, sizeof(best_codeword));
      } else if (distance < second) {
        second = distance;
      }
    }
    if (best_index < 0 || best > SHDIGI_A7_MAXIMUM_DISTANCE ||
        second < SHDIGI_A7_MINIMUM_RATIO * (best + 1.0e-6f) ||
        entry->reportable[best_index] == 0u) {
      continue;
    }
    memset(&message, 0, sizeof(message));
    message.struct_size = (uint32_t)sizeof(message);
    if (shdigi_decoder_unpack_message(SHDIGI_DECODER_MODE_FT4, best_bits, 91u, &message) !=
            SHDIGI_DECODER_OK ||
        message.text[0] == '\0') {
      continue;
    }
    for (bit = 0u; bit < 174u; ++bit) {
      hard_errors += (llrs[0][bit] > 0.0f ? 1u : 0u) != best_codeword[bit];
    }
    memset(&decoded, 0, sizeof(decoded));
    decoded.struct_size = (uint32_t)sizeof(decoded);
    decoded.abi_version = SHDIGI_DECODER_ABI_VERSION;
    decoded.mode = config->mode;
    decoded.status = SHDIGI_DECODER_OK;
    decoded.frame_start_sample =
        best_start < 0 ? 0u : (uint32_t)(best_start * (int32_t)context->ndown);
    decoded.corrected_bits = hard_errors;
    decoded.subtype = message.subtype;
    decoded.base_frequency_hz = base;
    decoded.center_frequency_hz = base + 1.5f * (12000.0f / context->nsps);
    decoded.sync_score = smax;
    decoded.delta_time_seconds = (float)best_start / context->fs_down - context->dt_reference;
    decoded.message_type = message.message_type;
    decoded.flags = message.flags | SHDIGI_MESSAGE_REFINED_DECODED |
        SHDIGI_MESSAGE_AP_DECODED | SHDIGI_MESSAGE_A7_DECODED;
    memcpy(decoded.text, message.text, sizeof(decoded.text));
    memcpy(decoded.call1, message.call1, sizeof(decoded.call1));
    memcpy(decoded.call2, message.call2, sizeof(decoded.call2));
    memcpy(decoded.grid, message.grid, sizeof(decoded.grid));
    memcpy(decoded.exchange, message.exchange, sizeof(decoded.exchange));
    decoded.hash1 = message.hash1;
    decoded.hash2 = message.hash2;
    decoded.report_db = message.report_db;
    if (shdigi_window_result_duplicate_index(results, *results_written, result_stride_bytes,
                                             &decoded) >= 0) {
      continue;
    }
    {
      /* SNR in 2500 Hz from the energy the subtraction removes. */
      const int32_t frame_start = best_start * (int32_t)context->ndown -
                                  (int32_t)context->nsps;
      double before = 0.0, after = 0.0, snr_db = -21.0;
      uint32_t counted = 0u;
      uint8_t tones[SHDIGI_FT4_NN];
      for (index = 0u; index < context->frame; ++index) {
        const int64_t at = (int64_t)frame_start + index;
        if (at >= 0 && at < (int64_t)context->nmax) before += (double)working[at] * working[at];
      }
      shdigi_ft4_tones(best_codeword, tones);
      shdigi_ft4_subtract(context, working, context->nmax, tones, base, frame_start);
      for (index = 0u; index < context->frame; ++index) {
        const int64_t at = (int64_t)frame_start + index;
        if (at >= 0 && at < (int64_t)context->nmax) {
          after += (double)working[at] * working[at];
          ++counted;
        }
      }
      if (counted > 0u && noise > 0.0 && before > after) {
        snr_db = 10.0 * log10(((before - after) / counted) / (noise * 2500.0 / 6000.0));
      }
      decoded.estimated_snr_db = (float)lround(snr_db < -21.0 ? -21.0 : snr_db);
    }
    memcpy((uint8_t *)results + (size_t)(*results_written) * result_stride_bytes, &decoded,
           sizeof(decoded));
    ++(*results_written);
  }
  free(generator);
}

static int32_t shdigi_decode_window_ft4_wsjt(
    const float *samples, size_t sample_count, const ShDigiWindowDecodeConfig *config,
    const ShDigiApHypothesis *ap_hypotheses, size_t ap_hypothesis_count,
    size_t ap_hypothesis_stride_bytes,
    const ShDigiA7Entry *a7_entries, size_t a7_entry_count, size_t a7_entry_stride_bytes,
    ShDigiWindowDecodeResult *results, size_t result_capacity, size_t result_stride_bytes,
    uint32_t *results_written, uint32_t *candidates_examined) {
  ShDigiFT4Context *context;
  ShDigiFT4Candidate candidates[SHDIGI_FT4_MAX_CANDIDATES];
  ShDigiComplex *coarse, *fine, *frame;
  ShDigiOSDGenerator *osd_generator;
  ShDigiApHypothesis ft4_ap[17];
  size_t ft4_ap_count = 0u;
  float *working;
  uint32_t pass, first_pass_decodes = 0u;
  const uint32_t iterations = config->maximum_ldpc_iterations == 0u ||
      config->maximum_ldpc_iterations > 40u ? 40u : config->maximum_ldpc_iterations;
  ShDigiModeDefinition definition;
  size_t sample;
  if (!shdigi_mode_definition(config->mode, &definition)) {
    return SHDIGI_DECODER_UNSUPPORTED_MODE;
  }
  if (sample_count <
      (size_t)(definition.last_sync_symbol + 1u) * definition.symbol_samples) {
    return SHDIGI_DECODER_BUFFER_TOO_SHORT;
  }
  for (sample = 0u; sample < sample_count; ++sample) {
    if (!isfinite(samples[sample])) {
      return SHDIGI_DECODER_NONFINITE_SAMPLE;
    }
  }
  context = shdigi_build_ft4_context(config->mode);
  working = (float *)calloc(SHDIGI_FT4_NMAX, sizeof(float));
  coarse = (ShDigiComplex *)malloc(SHDIGI_FT4_NP * sizeof(ShDigiComplex));
  fine = (ShDigiComplex *)malloc(SHDIGI_FT4_NP * sizeof(ShDigiComplex));
  frame = (ShDigiComplex *)malloc(SHDIGI_FT4_NN * SHDIGI_FT4_NSS * sizeof(ShDigiComplex));
  osd_generator = (ShDigiOSDGenerator *)calloc(1u, sizeof(ShDigiOSDGenerator));
  if (context == NULL || working == NULL || coarse == NULL || fine == NULL || frame == NULL ||
      osd_generator == NULL) {
    free(osd_generator);
    shdigi_free_ft4_context(context);
    free(working);
    free(coarse);
    free(fine);
    free(frame);
    return SHDIGI_DECODER_OUT_OF_MEMORY;
  }
  memcpy(working, samples,
         (sample_count < context->nmax ? sample_count : context->nmax) * sizeof(float));
  /* The caller's hypotheses, plus CQ: call1 = "CQ" (n28 = 2), i3 = 1. */
  {
    size_t h;
    ft4_ap_count = 0u;
    for (h = 0u; h < ap_hypothesis_count && h < 16u; ++h) {
      ft4_ap[ft4_ap_count++] = *(const ShDigiApHypothesis *)(
          (const uint8_t *)ap_hypotheses + h * ap_hypothesis_stride_bytes);
    }
    if (SHDIGI_FT4_CQ_AP) {
      ShDigiApHypothesis *cq = &ft4_ap[ft4_ap_count++];
      uint32_t b;
      memset(cq, 0, sizeof(*cq));
      cq->struct_size = (uint32_t)sizeof(*cq);
      cq->abi_version = SHDIGI_DECODER_ABI_VERSION;
      for (b = 0u; b < 28u; ++b) cq->payload[b] = (uint8_t)((2u >> (27u - b)) & 1u);
      cq->payload[76] = 1u;
      for (b = 0u; b < 29u; ++b) cq->known[b] = 1u;
      for (b = 74u; b < 77u; ++b) cq->known[b] = 1u;
    }
  }
  for (pass = 0u; pass < SHDIGI_FT4_PASSES && *results_written < result_capacity; ++pass) {
    const uint32_t before_pass = *results_written;
    uint32_t count, candidate;
    if (pass == 1u && *results_written == 0u) break;
    if (pass == 2u && *results_written == first_pass_decodes) break;
    if (pass == 1u) first_pass_decodes = *results_written;
    count = shdigi_ft4_candidates(context, working, config->minimum_frequency_hz,
                                  config->maximum_frequency_hz, 1.18f, candidates);
    *candidates_examined += count;
    if (count == 0u) break;
    shdigi_ft4_transform(context, working);
    for (candidate = 0u; candidate < count && *results_written < result_capacity; ++candidate) {
      static const uint8_t sync_bits[4][8] = {
          {0u, 0u, 0u, 1u, 1u, 0u, 1u, 1u}, {0u, 1u, 0u, 0u, 1u, 1u, 1u, 0u},
          {1u, 1u, 1u, 0u, 0u, 1u, 0u, 0u}, {1u, 0u, 1u, 1u, 0u, 0u, 0u, 1u}};
      static const uint32_t sync_bit_start[4] = {0u, 66u, 132u, 198u};
      const float f0 = candidates[candidate].frequency_hz;
      float metrics[3][2u * SHDIGI_FT4_NN];
      float llrs[3][174];
      float smax1 = 0.0f;
      uint32_t segment;
      int decoded_here = 0;
      shdigi_ft4_downsample(context, f0, coarse);
      shdigi_ft4_normalize(coarse, context->nmax / context->ndown,
                           (double)(context->nmax / context->ndown));
      for (segment = 1u; segment <= 3u && !decoded_here; ++segment) {
        int32_t best_start = -1, best_df = 0, step, df, start;
        float smax = -99.0f, f1;
        uint32_t bit, set, sync_quality = 0u, attempt;
        for (step = 0; step < 2; ++step) {
          int32_t df_min, df_max, df_step, start_min, start_max, start_step;
          if (step == 0) {
            df_min = -12; df_max = 12; df_step = 3; start_step = 4;
            if (segment == 1u) { start_min = 108; start_max = 560; }
            else if (segment == 2u) { start_min = 560; start_max = 1012; }
            else { start_min = -344; start_max = 108; }
          } else {
            df_min = best_df - 4; df_max = best_df + 4; df_step = 1;
            start_min = best_start - 5; start_max = best_start + 5; start_step = 1;
          }
          best_start = -1; best_df = 0; smax = -99.0f;
          for (df = df_min; df <= df_max; df += df_step) {
            if (df < -16 || df > 16) continue;
            for (start = start_min; start <= start_max; start += start_step) {
              const float sync = shdigi_ft4_sync(context, coarse, start, df);
              if (sync > smax) { smax = sync; best_start = start; best_df = df; }
            }
          }
        }
        if (segment == 1u) smax1 = smax;
        if (smax < 1.2f) continue;
        if (segment > 1u && smax < smax1) continue;
        f1 = f0 + (float)best_df * context->df_step_hz;
        if (f1 <= 10.0f || f1 >= 4990.0f) continue;
        shdigi_ft4_downsample(context, f1, fine);
        shdigi_ft4_normalize(fine, context->nmax / context->ndown,
                             (double)(SHDIGI_FT4_NSS * SHDIGI_FT4_NN));
        memset(frame, 0, SHDIGI_FT4_NN * SHDIGI_FT4_NSS * sizeof(ShDigiComplex));
        {
          uint32_t i;
          for (i = 0u; i < SHDIGI_FT4_NN * SHDIGI_FT4_NSS; ++i) {
            const int32_t at = best_start + (int32_t)i;
            if (at >= 0 && at < (int32_t)(context->nmax / context->ndown)) frame[i] = fine[at];
          }
        }
        if (!shdigi_ft4_bitmetrics(context, frame, 1, metrics)) continue;
        for (set = 0u; set < 4u; ++set) {
          for (bit = 0u; bit < 8u; ++bit) {
            if ((metrics[0][sync_bit_start[set] + bit] >= 0.0f ? 1u : 0u) == sync_bits[set][bit]) {
              ++sync_quality;
            }
          }
        }
        if (sync_quality < 20u) continue;
        {
          uint32_t q;
          for (q = 0u; q < 3u; ++q) {
            for (bit = 0u; bit < 58u; ++bit) {
              llrs[q][bit] = 2.83f * metrics[q][8u + bit];
              llrs[q][58u + bit] = 2.83f * metrics[q][74u + bit];
              llrs[q][116u + bit] = 2.83f * metrics[q][140u + bit];
            }
          }
        }
        for (attempt = 0u; attempt < 4u && !decoded_here; ++attempt) {
          ShDigiOSDGenerator *osd = NULL;
          const float *llr = llrs[attempt < 3u ? attempt : 0u];
          uint8_t message_bits[91], codeword[174];
          ShDigiLDPCResult ldpc;
          ShDigiDecodedMessage message;
          int ap_decoded = 0;
          memset(&ldpc, 0, sizeof(ldpc));
          ldpc.struct_size = (uint32_t)sizeof(ldpc);
          if (osd_generator != NULL) osd = osd_generator;
          memset(&message, 0, sizeof(message));
          message.struct_size = (uint32_t)sizeof(message);
          if (attempt == 3u) {
            /* A priori decoding of the expected messages, as WSJT-X does
               for every FT4 candidate that passes the sync checks. */
            ShDigiSignalCandidate signal;
            uint32_t ap_start = 0u;
            float ap_base = f1;
            if (ft4_ap_count == 0u) break;
            memset(&signal, 0, sizeof(signal));
            signal.base_frequency_hz = f1;
            signal.center_frequency_hz = f1 + 1.5f * (12000.0f / context->nsps);
            signal.sync_score = smax;
            if (shdigi_decode_candidate_ap_metrics(
                    samples, sample_count, config, &signal, NULL,
                    (const float (*)[174])llrs, 3u, ft4_ap,
                    ft4_ap_count, sizeof(ft4_ap[0]), 0, &ldpc,
                    &message, codeword, &ap_start, &ap_base) != SHDIGI_DECODER_OK) {
              break;
            }
            ap_decoded = 1;
          } else {
            if (shdigi_decode_ldpc_174_91_internal(llr, 174u, iterations, message_bits,
                                                   sizeof(message_bits), &ldpc, codeword, osd,
                                                   SHDIGI_DEEP_WSJT_OSD) != SHDIGI_DECODER_OK) {
              continue;
            }
            if (shdigi_decoder_unpack_message(config->mode, message_bits, sizeof(message_bits),
                                              &message) != SHDIGI_DECODER_OK ||
                message.text[0] == '\0') {
              break;  /* WSJT-X stops trying this candidate when unpacking fails. */
            }
          }
          decoded_here = 1;
          {
            ShDigiWindowDecodeResult decoded;
            uint8_t tones[SHDIGI_FT4_NN];
            const float snr = candidates[candidate].power - 1.0f;
            /* WSJT-X's FT4 offset; FT2's spectrum bins are twice as wide. */
            float snr_db = snr > 0.0f
                ? 10.0f * log10f(snr) - 14.8f + 10.0f * log10f(context->df_step_hz)
                : -21.0f;
            if (snr_db < -21.0f) snr_db = -21.0f;
            memset(&decoded, 0, sizeof(decoded));
            decoded.struct_size = (uint32_t)sizeof(decoded);
            decoded.abi_version = SHDIGI_DECODER_ABI_VERSION;
            decoded.mode = config->mode;
            decoded.status = SHDIGI_DECODER_OK;
            {
              const int32_t frame_start = best_start * (int32_t)context->ndown;
              decoded.frame_start_sample = frame_start < 0 ? 0u : (uint32_t)frame_start;
            }
            decoded.ldpc_iterations = ldpc.iterations;
            decoded.corrected_bits = ldpc.corrected_bits;
            decoded.subtype = message.subtype;
            decoded.base_frequency_hz = f1;
            decoded.center_frequency_hz = f1 + 1.5f * (12000.0f / context->nsps);
            decoded.sync_score = smax;
            decoded.delta_time_seconds =
                (float)best_start / context->fs_down - context->dt_reference;
            decoded.estimated_snr_db = roundf(snr_db);
            decoded.mean_absolute_llr = ldpc.mean_absolute_llr;
            decoded.minimum_absolute_llr = ldpc.minimum_absolute_llr;
            decoded.message_type = message.message_type;
            decoded.flags = message.flags | SHDIGI_MESSAGE_REFINED_DECODED;
            if (ldpc.decode_method != SHDIGI_LDPC_DECODE_BELIEF_PROPAGATION) {
              decoded.flags |= SHDIGI_MESSAGE_DEEP_DECODED;
            }
            if (ldpc.decode_method == SHDIGI_LDPC_DECODE_ORDERED_STATISTICS) {
              decoded.flags |= SHDIGI_MESSAGE_OSD_DECODED;
            }
            if (pass > 0u) decoded.flags |= SHDIGI_MESSAGE_INTERFERENCE_CANCELLED;
            if (ap_decoded) decoded.flags |= SHDIGI_MESSAGE_AP_DECODED;
            memcpy(decoded.text, message.text, sizeof(decoded.text));
            memcpy(decoded.call1, message.call1, sizeof(decoded.call1));
            memcpy(decoded.call2, message.call2, sizeof(decoded.call2));
            memcpy(decoded.grid, message.grid, sizeof(decoded.grid));
            memcpy(decoded.exchange, message.exchange, sizeof(decoded.exchange));
            decoded.hash1 = message.hash1;
            decoded.hash2 = message.hash2;
            decoded.report_db = message.report_db;
            if (shdigi_window_result_duplicate_index(results, *results_written,
                                                     result_stride_bytes, &decoded) >= 0) {
              break;
            }
            shdigi_ft4_tones(codeword, tones);
            shdigi_ft4_subtract(context, working, context->nmax, tones, f1,
                                best_start * (int32_t)context->ndown - (int32_t)context->nsps);
            memcpy((uint8_t *)results + (size_t)(*results_written) * result_stride_bytes,
                   &decoded, sizeof(decoded));
            ++(*results_written);
          }
        }
      }
    }
    (void)before_pass;
  }
  shdigi_ft4_a7_pass(context, working, config, coarse, fine, frame, a7_entries, a7_entry_count,
                     a7_entry_stride_bytes, results, result_capacity, result_stride_bytes,
                     results_written);
  shdigi_free_ft4_context(context);
  free(osd_generator);
  free(working);
  free(coarse);
  free(fine);
  free(frame);
  return SHDIGI_DECODER_OK;
}

static int32_t shdigi_decode_window_dispatch(
    const float *samples,
    size_t sample_count,
    const ShDigiWindowDecodeConfig *config,
    const ShDigiApHypothesis *ap_hypotheses,
    size_t ap_hypothesis_count,
    size_t ap_hypothesis_stride_bytes,
    const ShDigiA7Entry *a7_entries,
    size_t a7_entry_count,
    size_t a7_entry_stride_bytes,
    ShDigiWindowDecodeResult *results,
    size_t result_capacity,
    size_t result_stride_bytes,
    uint32_t *results_written,
    uint32_t *candidates_examined) {
  ShDigiWindowDecodeConfig ap_config;
  ShDigiWindowDecodeResult *ap_results;
  ShDigiApHypothesis *ranged = NULL;
  size_t ranged_count = 0u;
  uint32_t ap_written = 0u;
  uint32_t ap_examined = 0u;
  float ap_minimum = FLT_MAX;
  float ap_maximum = -FLT_MAX;
  size_t index;
  int32_t status;
  if (config == NULL || samples == NULL || results == NULL ||
      results_written == NULL || candidates_examined == NULL ||
      result_capacity == 0u ||
      result_stride_bytes < sizeof(ShDigiWindowDecodeResult) ||
      config->struct_size < sizeof(*config) ||
      config->abi_version != SHDIGI_DECODER_ABI_VERSION ||
      config->sample_rate != SHDIGI_REQUIRED_SAMPLE_RATE ||
      !((config->mode == SHDIGI_DECODER_MODE_FT8 &&
         (config->options & SHDIGI_WINDOW_OPTION_WSJT_FT8_PIPELINE) != 0u) ||
        ((config->mode == SHDIGI_DECODER_MODE_FT4 ||
          config->mode == SHDIGI_DECODER_MODE_FT2) &&
         (config->options & SHDIGI_WINDOW_OPTION_WSJT_FT4_PIPELINE) != 0u))) {
    ShDigiWindowDecodeConfig legacy;
    if (config == NULL) {
      return SHDIGI_DECODER_INVALID_ARGUMENT;
    }
    legacy = *config;
    legacy.options &= ~(SHDIGI_WINDOW_OPTION_WSJT_FT8_PIPELINE |
                        SHDIGI_WINDOW_OPTION_WSJT_FT4_PIPELINE);
    return shdigi_decode_window_internal(
        samples, sample_count, &legacy, ap_hypotheses, ap_hypothesis_count,
        ap_hypothesis_stride_bytes, results, result_capacity,
        result_stride_bytes, results_written, candidates_examined);
  }
  *results_written = 0u;
  *candidates_examined = 0u;
  if (config->mode == SHDIGI_DECODER_MODE_FT4 ||
      config->mode == SHDIGI_DECODER_MODE_FT2) {
    status = shdigi_decode_window_ft4_wsjt(
        samples, sample_count, config, ap_hypotheses, ap_hypothesis_count,
        ap_hypothesis_stride_bytes, a7_entries, a7_entry_count, a7_entry_stride_bytes,
        results, result_capacity,
        result_stride_bytes, results_written, candidates_examined);
  } else {
    status = shdigi_decode_window_ft8_wsjt(
        samples, sample_count, config, ap_hypotheses, ap_hypothesis_count,
        ap_hypothesis_stride_bytes, a7_entries, a7_entry_count,
        a7_entry_stride_bytes, results, result_capacity,
        result_stride_bytes, results_written, candidates_examined);
  }
  if (status != SHDIGI_DECODER_OK || ap_hypothesis_count == 0u ||
      *results_written >= result_capacity) {
    return status;
  }

  /* The established path adds a peak search around the QSO partner, which
     finds signals too weak for sync8.  Only partner (frequency-limited)
     hypotheses go there, over that narrow band, so it adds little time. */
  ranged = (ShDigiApHypothesis *)malloc(
      ap_hypothesis_count * sizeof(*ranged));
  if (ranged == NULL) {
    return SHDIGI_DECODER_OK;
  }
  for (index = 0u; index < ap_hypothesis_count; ++index) {
    const ShDigiApHypothesis *hypothesis = (const ShDigiApHypothesis *)(
        (const uint8_t *)ap_hypotheses + index * ap_hypothesis_stride_bytes);
    if (!shdigi_ap_hypothesis_ranged(hypothesis)) {
      continue;
    }
    ranged[ranged_count++] = *hypothesis;
    if (hypothesis->minimum_frequency_hz < ap_minimum) {
      ap_minimum = hypothesis->minimum_frequency_hz;
    }
    if (hypothesis->maximum_frequency_hz > ap_maximum) {
      ap_maximum = hypothesis->maximum_frequency_hz;
    }
  }
  ap_config = *config;
  ap_config.options = 0u;
  ap_config.minimum_frequency_hz = ap_minimum - 50.0f;
  ap_config.maximum_frequency_hz = ap_maximum + 50.0f;
  if (ap_config.minimum_frequency_hz < config->minimum_frequency_hz) {
    ap_config.minimum_frequency_hz = config->minimum_frequency_hz;
  }
  if (ap_config.maximum_frequency_hz > config->maximum_frequency_hz) {
    ap_config.maximum_frequency_hz = config->maximum_frequency_hz;
  }
  if (ranged_count == 0u ||
      !(ap_config.maximum_frequency_hz - ap_config.minimum_frequency_hz >
        (config->mode == SHDIGI_DECODER_MODE_FT4   ? 4.0f * 20.833f
         : config->mode == SHDIGI_DECODER_MODE_FT2 ? 4.0f * 41.667f
                                                   : 8.0f * 6.25f))) {
    free(ranged);
    return SHDIGI_DECODER_OK;
  }
  ap_results = (ShDigiWindowDecodeResult *)calloc(
      result_capacity, sizeof(*ap_results));
  if (ap_results == NULL) {
    free(ranged);
    return SHDIGI_DECODER_OK;
  }
  if (shdigi_decode_window_internal(
          samples, sample_count, &ap_config, ranged,
          ranged_count, sizeof(*ranged), ap_results,
          result_capacity, sizeof(*ap_results), &ap_written,
          &ap_examined) >= 0) {
    uint32_t ap_index;
    *candidates_examined += ap_examined;
    for (ap_index = 0u;
         ap_index < ap_written && *results_written < result_capacity;
         ++ap_index) {
      if (shdigi_window_result_duplicate_index(
              results, *results_written, result_stride_bytes,
              &ap_results[ap_index]) >= 0) {
        continue;
      }
      memcpy((uint8_t *)results +
                 (size_t)(*results_written) * result_stride_bytes,
             &ap_results[ap_index], sizeof(ap_results[ap_index]));
      ++(*results_written);
    }
  }
  free(ap_results);
  free(ranged);
  return SHDIGI_DECODER_OK;
}

int32_t shdigi_decoder_decode_window_f32(
    const float *samples,
    size_t sample_count,
    const ShDigiWindowDecodeConfig *config,
    ShDigiWindowDecodeResult *results,
    size_t result_capacity,
    size_t result_stride_bytes,
    uint32_t *results_written,
    uint32_t *candidates_examined) {
  return shdigi_decode_window_dispatch(
      samples, sample_count, config, NULL, 0u, 0u, NULL, 0u, 0u, results,
      result_capacity,
      result_stride_bytes, results_written, candidates_examined);
}

int32_t shdigi_decoder_decode_window_ap_f32(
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
    uint32_t *candidates_examined) {
  size_t index;
  if (hypothesis_count > 0u) {
    if (hypotheses == NULL ||
        hypothesis_stride_bytes < sizeof(ShDigiApHypothesis) ||
        hypothesis_count > 16u) {
      if (results_written != NULL) *results_written = 0u;
      if (candidates_examined != NULL) *candidates_examined = 0u;
      return SHDIGI_DECODER_INVALID_ARGUMENT;
    }
    for (index = 0u; index < hypothesis_count; ++index) {
      const ShDigiApHypothesis *hypothesis = (const ShDigiApHypothesis *)(
          (const uint8_t *)hypotheses + index * hypothesis_stride_bytes);
      if (hypothesis->struct_size < sizeof(*hypothesis) ||
          hypothesis->abi_version != SHDIGI_DECODER_ABI_VERSION ||
          !isfinite(hypothesis->minimum_frequency_hz) ||
          !isfinite(hypothesis->maximum_frequency_hz) ||
          hypothesis->minimum_frequency_hz > hypothesis->maximum_frequency_hz) {
        if (results_written != NULL) *results_written = 0u;
        if (candidates_examined != NULL) *candidates_examined = 0u;
        return SHDIGI_DECODER_INVALID_ARGUMENT;
      }
    }
  }
  return shdigi_decode_window_dispatch(
      samples, sample_count, config, hypothesis_count > 0u ? hypotheses : NULL,
      hypothesis_count, hypothesis_stride_bytes, NULL, 0u, 0u, results,
      result_capacity, result_stride_bytes, results_written,
      candidates_examined);
}

int32_t shdigi_decoder_decode_window_a7_f32(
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
    uint32_t *candidates_examined) {
  size_t index;
  if (entry_count > 0u &&
      (entries == NULL || entry_stride_bytes < sizeof(ShDigiA7Entry))) {
    if (results_written != NULL) *results_written = 0u;
    if (candidates_examined != NULL) *candidates_examined = 0u;
    return SHDIGI_DECODER_INVALID_ARGUMENT;
  }
  if (hypothesis_count > 0u) {
    if (hypotheses == NULL ||
        hypothesis_stride_bytes < sizeof(ShDigiApHypothesis) ||
        hypothesis_count > 16u) {
      if (results_written != NULL) *results_written = 0u;
      if (candidates_examined != NULL) *candidates_examined = 0u;
      return SHDIGI_DECODER_INVALID_ARGUMENT;
    }
    for (index = 0u; index < hypothesis_count; ++index) {
      const ShDigiApHypothesis *hypothesis = (const ShDigiApHypothesis *)(
          (const uint8_t *)hypotheses + index * hypothesis_stride_bytes);
      if (hypothesis->struct_size < sizeof(*hypothesis) ||
          hypothesis->abi_version != SHDIGI_DECODER_ABI_VERSION ||
          !isfinite(hypothesis->minimum_frequency_hz) ||
          !isfinite(hypothesis->maximum_frequency_hz) ||
          hypothesis->minimum_frequency_hz > hypothesis->maximum_frequency_hz) {
        if (results_written != NULL) *results_written = 0u;
        if (candidates_examined != NULL) *candidates_examined = 0u;
        return SHDIGI_DECODER_INVALID_ARGUMENT;
      }
    }
  }
  return shdigi_decode_window_dispatch(
      samples, sample_count, config, hypothesis_count > 0u ? hypotheses : NULL,
      hypothesis_count, hypothesis_stride_bytes,
      entry_count > 0u ? entries : NULL, entry_count, entry_stride_bytes,
      results, result_capacity, result_stride_bytes, results_written,
      candidates_examined);
}

const char *shdigi_decoder_status_string(int32_t status) {
  switch (status) {
    case SHDIGI_DECODER_OK:
      return "ok";
    case SHDIGI_DECODER_NO_SIGNAL:
      return "no signal";
    case SHDIGI_DECODER_NO_SYNC:
      return "no synchronization pattern";
    case SHDIGI_DECODER_LDPC_FAILED:
      return "LDPC error correction failed";
    case SHDIGI_DECODER_CRC_FAILED:
      return "decoded payload failed CRC-14";
    case SHDIGI_DECODER_UNSUPPORTED_MESSAGE:
      return "decoded message family is not implemented";
    case SHDIGI_DECODER_INVALID_PAYLOAD:
      return "decoded payload contains an invalid field value";
    case SHDIGI_DECODER_INVALID_ARGUMENT:
      return "invalid argument";
    case SHDIGI_DECODER_UNSUPPORTED_MODE:
      return "unsupported mode";
    case SHDIGI_DECODER_UNSUPPORTED_SAMPLE_RATE:
      return "unsupported sample rate";
    case SHDIGI_DECODER_BUFFER_TOO_SHORT:
      return "sample buffer is too short";
    case SHDIGI_DECODER_NONFINITE_SAMPLE:
      return "sample buffer contains a non-finite value";
    case SHDIGI_DECODER_OUT_OF_MEMORY:
      return "decoder allocation failed";
    default:
      return "unknown decoder status";
  }
}
