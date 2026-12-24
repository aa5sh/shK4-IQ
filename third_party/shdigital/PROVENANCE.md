# ShDigiDecoderCore provenance and implementation boundary

ShDigiDecoderCore and its component-specific build and test files are licensed
under the Apache License, Version 2.0. See `LICENSE` in this directory. This
license applies to the new decoder component only; it does not relicense the
rest of the shDigital repository or any third-party material bundled with shDigital.

ShDigiDecoderCore began as a source-independent receiver implementation. From
milestone 25 onward, selected behavior is intentionally being aligned with the
WSJT-X reference decoder. Each such change is identified below. The C source
remains independently written; no Fortran source is embedded or compiled into
this component.

## Protocol facts used by milestone 1

The following facts are taken from “The FT4 and FT8 Communication Protocols,”
Steve Franke, K9AN; Bill Somerville, G4WJS; and Joe Taylor, K1JT, QEX,
July/August 2020:

- FT8 uses 8-GFSK at 12000/1920 = 6.25 baud, with 79 channel symbols and
  7x7 Costas synchronization arrays at symbols 0-6, 36-42, and 72-78.
- The FT8 Costas tone sequence is 3, 1, 4, 0, 6, 5, 2.
- FT4 uses 4-GFSK at 12000/576 = 20.8333 baud, 105 transmitted symbols,
  including leading/trailing ramp symbols, and four Costas arrays.
- The FT4 Costas tone sequences are 0,1,3,2; 1,0,2,3; 2,3,1,0; and 3,2,0,1,
  placed at symbols 1-4, 34-37, 67-70, and 100-103.

Primary publication:
https://wsjt.sourceforge.io/FT4_FT8_QEX.pdf

## DSP, error correction, and unpacking used by milestones 1 through 16

The synchronizer uses the standard Goertzel recurrence to measure energy at a
candidate tone frequency. For each candidate base frequency, it averages the
normalized expected-tone concentration over all published Costas symbols. A
second API applies the same measurement to each possible tone in every channel
symbol and emits the strongest hard decision plus a runner-up confidence ratio.
This implementation and its ABI were written specifically for shDigital.

Milestone 2 builds a Hann-windowed, radix-2 FFT spectrogram and evaluates the
published synchronization tones on a coarse time/frequency grid. It retains
two-dimensional local maxima, suppresses duplicate peaks, then uses direct
Goertzel measurements around each surviving peak to refine frame timing and
carrier frequency. Separate synchronization groups provide frequency samples
for a least-squares linear drift estimate. The overlap/noise fixtures and all
acquisition code were written specifically for shDigital without consulting or
translating a third-party decoder implementation.

Milestone 3 applies the same direct tone-energy measurement to every non-sync
data symbol at the candidate's refined time, carrier, and linear drift. Each
symbol's legal tone powers are normalized into a row of relative likelihoods.
FT8 therefore emits 58 rows of 8 values and FT4 emits 87 rows of 4 values. The
ordering follows transmitted data-symbol order and deliberately excludes Costas
and FT4 ramp symbols. No third-party demodulator or error-correction source was
used.

Milestone 4 uses the bidirectional Gray mapping published in Table 3 of the QEX
paper: FT8 tone labels are 000, 001, 011, 010, 110, 100, 101, 111 and FT4 tone
labels are 00, 01, 11, 10. For each coded bit, the implementation compares the
largest likelihood among tones labeled 1 with the largest likelihood among
tones labeled 0 and emits their log ratio. This preserves the paper's max-metric
soft-demapper structure while making the sign convention explicit.

Milestone 5 used the protocol-defined sparse parity adjacency documented in
`LDPC_MATRIX_PROVENANCE.md` and an original bounded normalized-min-sum decoder.
Milestone 25 demoted that implementation to a temporary compatibility pass.

CRC-14 is implemented directly from the QEX specification. The 77 payload bits
are extended with five zeros to 82 bits, followed by polynomial division using
`0x6757` with an all-zero initial remainder. The resulting 14 bits are compared
with systematic bits 77 through 90. The implementation was checked against an
official `ft8code` codeword for `CQ AA5SH EM40`.

Milestone 6 implements the QEX paper's published standard-message field layout:
two 28-bit callsign fields, their one-bit `/R` or `/P` suffix flags, the
acknowledgment flag, the 15-bit grid/report field, and the three-bit message
type. Standard callsigns are inverted from the paper's mixed-radix alphabet;
CQ modifiers use the published base-27 ranges. The implementation recognizes
the reserved exchange values for RRR, RR73, and 73 and the report range -30
through +99. It also reverses the paper's published 77-bit FT4 whitening mask
after CRC validation. Official `ft8code` was used only as a black-box encoder
to create interoperability vectors; no third-party unpacker source was read or
translated.

Milestone 7 is an original orchestration layer over those component APIs. It
uses the bounded candidate search, soft demodulator, max-log Gray conversion,
normalized min-sum decoder, CRC check, and unpacker in sequence, emitting only
CRC-valid supported messages through a fixed-size C ABI. Its deterministic
end-to-end fixture is generated from an official black-box encoder vector and
mixed with independently generated interference and noise; no third-party
live-window scheduler or decoder orchestration source was consulted.

Milestone 8 implements the QEX Appendix A message-type-4 layout: a 12-bit
callsign hash, a 58-bit nonstandard callsign, the hash-position flag, the
two-bit blank/RRR/RR73/73 exchange, and the CQ flag. The nonstandard callsign is
decoded from the published 38-character alphabet into at most 11 characters.
Official `ft8code` was used only as a black-box encoder to create payload and
waveform interoperability vectors for `W3EWL/QRP`; no third-party unpacker or
hash-resolution source was read or translated.

Milestone 9 implements the QEX Appendix A message-subtype-0.1 layout: two
28-bit standard callsigns, a 10-bit hashed Fox callsign, a five-bit report, the
three-bit subtype value 1, and the three-bit primary type value 0. The report
is decoded with the published `2*n5 - 30` mapping. The stateless C ABI exposes
the hash and marks it as the third callsign; the shared Xojo cache applies the
same published callsign hash function and substitutes a name only after that
callsign has been learned from local or decoded context. Official `ft8code` was
used only as a black-box encoder to produce payload and waveform vectors for
`K1ABC RR73; W9XYZ <KH1/KH7Z> -08`, plus independent positive-report cases.
No third-party decoder or hash-cache source was read or translated.

Milestone 10 implements the QEX Appendix A message-subtype-0.0 free-text
layout. Its first 71 bits are converted to 13 characters by repeated portable
binary long division using the publication's 42-character alphabet; this
avoids compiler-specific wide integers. Official `ft8code` was used only as a
black-box encoder to produce payload and waveform vectors for `HELLO WORLD`,
`TNX BOB 73 GL`, and `TEST+-./? 73`. No third-party free-text decoder source
was read or translated.

Milestone 11 implements the QEX Table 1 and Appendix A Field Day layouts:
two 28-bit callsigns, one acknowledgment bit, a four-bit transmitter-count
field, a three-bit class, a seven-bit ARRL/RAC section, and subtype 3 or 4.
Counts use the publication's offsets of 1 and 17; class values 0 through 5 map
to A through F. The factual section abbreviation ordering is the mapping named
by the protocol publication, with the current `DX` value independently checked
through `ft8code`. Official `ft8code` was used only as a black-box encoder to
create vectors for `K1ABC W9XYZ 6A WI`, `W9XYZ K1ABC R 17B EMA`, and the
16/32-transmitter boundaries. No third-party contest decoder source was read
or translated.

Milestone 12 implements the QEX Table 1 type-5 EU VHF layout: a 12-bit hash,
a 22-bit hash, one acknowledgment bit, a three-bit report, an 11-bit serial,
a 25-bit six-character Maidenhead locator, and type value 5. The locator is
decoded with the published `18,18,10,10,24,24` mixed-radix ranges. Official
`ft8code` was used only as a black-box encoder to create vectors for
`<G4ABC> <PA9XYZ> R 570007 JO22DB` and the report, serial, and locator
boundaries. No third-party EU VHF decoder source was read or translated.

Milestone 13 implements the QEX Table 1 type-3 ARRL RTTY Roundup layout: one
`TU;` bit, two 28-bit callsign fields, one acknowledgment bit, a three-bit
report, a 13-bit serial-or-location exchange, and type value 3. Reports use
the publication's 529-through-599 sequence. The factual ordering of the 65
state, province, territory, and District of Columbia abbreviations was
independently determined through black-box `ft8code` inputs and boundary
vectors; reserved exchange values are rejected. Official `ft8code` was used
only to produce payload and waveform interoperability vectors. No third-party
RTTY Roundup decoder source was read or translated.

Milestone 14 implements the QEX Table 1 and Appendix A telemetry layout: a
71-bit unsigned hexadecimal field, subtype value 5, and primary type value 0.
The implementation renders the field directly in uppercase hexadecimal,
removes non-significant leading zeros, and retains one zero for an all-zero
field. Official `ft8code` was used only as a black-box encoder to create
interoperability vectors for short, alphabetic, published-example, and maximum
71-bit values, plus the published example's waveform. No third-party telemetry
decoder source was read or translated.

Milestone 15 adds an original WAV reader and comparison harness that sends each
locally generated `ft8sim` file independently to ShDigiDecoderCore and the
installed `jt9` executable. Only process input and output are compared; no
WSJT-X decoder source was read or translated. Controlled full-band trials and
noise-only validation selected a 0.15 FT8 synchronization threshold while
leaving FT4's separately validated 0.30 threshold unchanged. The comparison
also records the remaining sensitivity difference so future deeper-decoding
work can be evaluated against identical audio rather than tuned synthetic
fixtures.

Milestone 16 adds an original bounded reliability-search fallback. It selects
an independent low-reliability pivot set from the published parity matrix,
reduces that matrix over GF(2), reconstructs a codeword from the complementary
most-reliable information set, and enumerates at most 697 order-zero through
order-three perturbations. CRC-14 and a channel-distance limit are required for
acceptance. No WSJT-X belief-propagation, ordered-statistics, or other decoder
source was consulted or translated; the installed `jt9` executable remains a
black-box sensitivity comparator only.

Milestone 17 adds original protocol-aware acquisition scoring. FT8's three
published identical Costas arrays are combined by matching pattern position
before each expected-tone fraction is calculated, reducing noise variance
without copying any third-party synchronization implementation. The soft
demodulator now uses the complete orthogonal symbol interval. Candidate-list
diagnostics and the same-file `jt9` comparison remain black-box measurement
tools only; no WSJT-X acquisition or demodulator source was consulted or
translated.

Milestone 18 adds an original bounded hypothesis controller around the existing
demodulator. It retries only one top-ranked, above-threshold FT8 candidate at
fixed neighboring timing and frequency points plus zero- and half-drift
midpoint fits.
No result bypasses the published parity checks, CRC-14, payload validation, or
the original reliability-distance gate. The installed `jt9` executable is used
only for same-WAV black-box sensitivity counts; no third-party hypothesis,
demodulation, or scheduling source was consulted or translated.

Milestone 19 adds an original two-stage acquisition gate. A bounded set of
coarse local maxima is admitted below the public threshold only so the existing
full-pattern direct scorer can evaluate them; every returned candidate must
still meet the caller's unchanged threshold. The installed `jt9` and `ft8sim`
executables remain black-box measurement and fixture tools only. No third-party
candidate-admission or refinement source was consulted or translated.

Milestone 20 adds original per-hypothesis diagnostics and bounded adaptive
refinement for strong lower-ranked FT8 candidates. The diagnostic utility
composes the project's public acquisition, likelihood, LLR, LDPC, CRC, and
unpack APIs and reports failed attempts without changing decoder acceptance.
Real-world same-WAV comparison showed that CRC-valid reliability-search
payloads can remain false even at small channel-distance ratios, so expanded
lower-ranked retries accept only belief-propagation results; existing direct
and top-ranked behavior remains unchanged. The installed `jt9` executable and
operator-supplied WAVs were used only as black-box references. No third-party
refinement, decoding, or interference-cancellation source was consulted or
translated.

Milestone 21 adds an original bounded acquisition-pool policy and FT8
reliability-search consensus gate. Coarse candidates are oversampled by a
small, mode-specific factor, evaluated with the existing direct synchronization
score, and only then sorted and truncated to the caller's limit. A CRC-valid
FT8 reliability-search result is retained provisionally and accepted only when
the same text is recovered from another fixed neighboring timing/frequency
hypothesis; belief-propagation results remain independently acceptable. The
installed `jt9`, generated `ft8sim` WAVs, and operator-supplied captures were
used only as black-box outcome references. No third-party acquisition,
consensus, demodulation, or decoding source was consulted or translated.

Milestone 22 adds original joint timing/frequency hypotheses using only the
project's existing fixed offsets. Its consensus rule compares the actual
hypothesis parameters so equivalent zero-drift reruns cannot confirm each
other. Same-WAV corpus replay selected the minimal distinct-hypothesis rule;
a stricter three-hypothesis/two-dimension experiment was rejected because it
discarded more reference-confirmed messages than questionable native-only
results. The installed `jt9`, generated `ft8sim` files, and operator-supplied
captures remained black-box outcome references only. No third-party
synchronization, hypothesis-selection, or decoding source was consulted or
translated.

Milestone 23 extends the original distinct-hypothesis consensus rule to FT4.
Its neighboring timing and frequency points are derived only by scaling the
existing fractions to the mode definition's symbol length and tone spacing.
Same-WAV corpus replay retained every reference-confirmed result while removing
48 native-only reliability-search payloads. The installed `jt9` and
operator-supplied captures remained black-box outcome references only. No
third-party FT4 synchronization, hypothesis-selection, or decoding source was
consulted or translated.

Milestone 24 adds original bounded successive interference cancellation. It
uses only this project's recovered codewords and mode definition to reconstruct
decoded tones. Per-symbol sine/cosine least-squares fits estimate received
amplitude and phase, with tapered subtraction confined to a private sample
copy. The unmodified first-pass results are always retained, cancellation is
limited to high-sync belief-propagation results near failed candidates, and the
second pass accepts belief-propagation convergence only. Same-WAV corpus replay
and locally generated overlap/noise fixtures selected these gates. The
installed `jt9` and operator-supplied captures remained black-box outcome
references only. No third-party cancellation, waveform-fitting, or multi-pass
decoder source was consulted or translated.

Milestone 25 adds bounded log-domain sum-product belief propagation aligned
with the WSJT-X `bpdecode174_91` behavior. It uses the same finite piecewise
approximation for the check-node transform and the same non-improving
parity-check stopping rule. A parity-valid word is accepted only when its CRC
is valid; otherwise iteration can continue toward another codeword. This pass
runs first. At this stage the prior normalized-min-sum decoder remained as a
compatibility pass until WSJT-X-style `ft8b` soft metrics and OSD were available.
Faithful-port stage 3 removes it from that aligned path while preserving it for
the legacy full-rate FT8/FT4 APIs. The existing reliability-search fallback and
public C ABI remain unchanged.
The implementation was written in C after consulting the WSJT-X Fortran
reference; no Fortran source is embedded or compiled into this component.

Faithful-port stage 2 implements the FT8 candidate downsampling, fine
synchronization, and regular soft metrics after consulting WSJT-X commit
`0288da6bf1044b149350bf542ebdf36da7f4ce02`, specifically
`lib/ft8/ft8_downsample.f90`, `lib/ft8/sync8d.f90`, and `lib/ft8/ft8b.f90`.
The C implementation builds one cached 192,000-point real-input spectrum per
receive pass, extracts and tapers the reference frequency-bin interval for each
candidate, circularly shifts it to baseband, and performs the 3,200-point
inverse transform to obtain 32 complex samples per symbol at 200 Hz. It then
reproduces the bounded timing/frequency refinement and the five non-AP
one-, two-, and three-symbol metric families, including the reference Gray map,
overlapping half-block writes, variance normalization, and scale factor. The
fixed 66-window same-WAV comparison increased shared WSJT-X recovery by 73
messages while adding five net native-only rows. No Fortran source is embedded
or compiled into ShDigiDecoderCore; the mixed-radix FFT and surrounding C
orchestration were written for this component.

Faithful-port stage 3 implements the regular ordered-statistics behavior after
consulting `lib/ft8/decode174_91.f90` and `lib/ft8/osd174_91.f90` at the same
WSJT-X commit. Rather than copying the reference hexadecimal generator table,
the C implementation derives the systematic generator from shDigital's existing
published parity-check matrix and validates every basis row against that
matrix. It saves the first two accumulated sum-product outputs and applies the
reference depth-2 most-reliable-basis column elimination, bounded pivot search,
order-one/order-two enumeration, preprocessing threshold, CRC check, and
hard-error limit. The existing distinct-hypothesis consensus requirement is an
intentional shDigital acceptance safeguard around OSD output. On the fixed
66-window comparison, this stage added 10 WSJT-X-confirmed messages with no net
increase in native-only output. The aligned FT8 path no longer runs normalized
min-sum; that decoder remains only in the legacy full-rate FT8/FT4 path.

Faithful-port stage 4 implements coarse FT8 acquisition after consulting
`lib/ft8/sync8.f90` at the same WSJT-X commit. The C implementation preserves
the quarter-symbol 3,840-point rectangular transforms, 3.125 Hz frequency
grid, full-three and trailing-two Costas power ratios, local and wide lag
maxima, independent 40th-percentile normalizations, frequency-rank ordering,
and four-hertz/one-quarter-symbol near-duplicate suppression. The public native
API has no QSO-frequency input, so the reference's optional QSO-first reorder
has no equivalent. To preserve the measured primary candidate set and runtime,
the new source is disabled by default. An explicit window option appends at
most eight non-duplicate reference candidates only after primary and
cancellation decoding finish. They use the aligned metric and OSD path with the
existing distinct-hypothesis consensus safeguard and never participate in
cancellation bookkeeping. A same-binary paired fixed-corpus replay found zero
added and zero lost output, so the option remains experimental. No Fortran
source is embedded or compiled into ShDigiDecoderCore.

Faithful-port stage 5 implements aligned FT8 subtraction after consulting
`lib/ft8/subtractft8.f90`, `lib/ft8/gen_ft8wave.f90`, and
`lib/ft2/gfsk_pulse.f90` at the same WSJT-X commit. The C implementation
reconstructs the complete continuous-phase BT=2 Gaussian-shaped signal,
estimates its time-varying complex amplitude with the reference normalized
4,001-sample cosine-squared low-pass response and 180,000-point transforms,
applies the reference endpoint correction, and subtracts the real reconstructed
waveform at the decoder's already-refined timing and frequency. A direct
replacement lost three existing corpus results, so the production schedule
retains shDigital's original per-symbol pass and runs the faithful estimator as an
additional fallback only for candidates still undecoded. A same-binary paired
66-window replay added 32 messages, 29 present in the WSJT-X reference log,
with no losses. No Fortran source is embedded or compiled into
ShDigiDecoderCore.

A priori (AP) decoding adds an optional second attempt for candidates that
fail regular decoding, using caller-supplied message hypotheses (for example
this station's callsign and the current QSO partner's). The concept of
decoding with already-known message bits is described in the QEX paper cited
above; the C implementation, its ABI (`ShDigiApHypothesis`,
`shdigi_decoder_decode_window_ap_f32`) and its acceptance rules were written
for shDigital, and no WSJT-X AP source is embedded or compiled. For each
hypothesis whose frequency window contains the candidate, the known payload
bits (whitened for FT4/FT2) are set to a log-likelihood just above the largest
magnitude in that candidate's metric set, and belief propagation alone is run;
ordered-statistics search is never applied to AP input. A result is accepted
only when the CRC is valid, every pinned bit survived, the message unpacks,
and the codeword differs from the received hard decisions in at most 38 of
174 bits. Results carry `SHDIGI_MESSAGE_AP_DECODED`.

The 38-bit limit was chosen with `shdigi_ap_calibration` (tests/decoder):
synthetic FT8 replies at 1 dB SNR steps in Gaussian noise, 20 trials each,
with partner (both calls, ±25 Hz) and own-call hypotheses. Regular decoding
recovered 15/20 at -20 dB, 1/20 at -21 dB and 0/20 at -22 dB; with AP the
counts were 19/20, 18/20 and 4/20, about 1 dB of added sensitivity. True AP
decodes showed 23 to 45 hard errors (one of 43 above 38). With the limit
removed, 300 noise-only windows and the 100 signal windows produced no false
AP decode; the limit remains as a margin against strong signals carrying
different bits. FT4 (±25 Hz partner window, same trials) gained less, about
0.5 dB: regular decoding recovered 12/20 at -14 dB, 6/20 at -15 dB and 0/20 at
-16 dB; with AP, 15/20, 9/20 and 2/20. FT4 AP decodes showed 18 to 30 hard
errors, and again no false AP decode appeared in 300 noise-only windows.

Full-message AP covers hypotheses that know all 77 payload bits, such as the
QSO partner's RRR, RR73 or 73 once this station has sent its R-report. Such a
hypothesis is not decoded: its codeword is built from the payload, CRC-14 and
the systematic generator already derived for ordered statistics, and compared
with each candidate's metric sets; the closest of all full-message hypotheses
is accepted when it differs from the received hard decisions in at most 44 of
174 bits. Because replies this weak rarely pass acquisition, a full-message
hypothesis's frequency window (the partner's, ±50 Hz in shDigital) is also
searched without a sync threshold, and its four best peaks are tried against
full-message hypotheses only, never regular decoding. This search and its
acceptance rule were written for shDigital.

The 44-bit limit was chosen with `shdigi_ap_calibration ... full`. Genuine
matches of a weak RR73 showed 22 to 52 differing bits (FT8) and 8 to 52
(FT4). About 1,800 weak transmissions of the partner's other messages (report,
R-reports, grid, reversed calls, another station's RR73) never came closer
than 50 bits to a closing hypothesis, and 1,500 noise-only windows per mode
never closer than 62 (FT8) or 64 (FT4). The limit sits between, giving up
about a fifth of the weakest genuine matches so that a repeated report cannot
be taken for a closing message. At 44, FT8 RR73 decoded 19/20 at -21 dB,
16/20 at -22 dB and 4/20 at -23 dB, against 2/20, 0/20 and 0/20 for regular
decoding.

## WSJT-X style FT8 window pipeline

`SHDIGI_WINDOW_OPTION_WSJT_FT8_PIPELINE`, now on by default for FT8, follows
the structure of WSJT-X `ft8_decode`: the existing `sync8` port supplies up to
600 candidates over the whole passband, each goes through the existing
ft8b-style downsampled demodulation, belief propagation and ordered
statistics, and every decode is subtracted before the next of three passes
searches the residual. The earlier path tried only its 16 strongest Goertzel
candidates, plus a few fallbacks, so stations overlapping a stronger decoded
signal were rarely reached. A priori decoding is applied to every failed
first-pass candidate within a partner hypothesis's frequency range and to the
32 strongest failed candidates for whole-passband hypotheses; the established
path still adds its narrow-band peak search around the partner.

Subtraction keeps subtractft8's reference waveform and 4001-sample cos^2
low-pass, but builds the reference by complex rotation and applies the filter
to 40-sample block means with linear interpolation back to the full rate,
instead of a 180,000-point FFT round trip per signal. SNR is the energy the
subtraction removes over the frame against a noise floor taken from the 10th
percentile of the window's spectrum, in a 2500 Hz reference bandwidth, plus a
2 dB calibration.

Measured on two recorded K4 windows against WSJT-X 3.2 `jt9 -d 3`: 38 of 49
and 28 of 30 jt9 messages (previously 29 and 22 in the app's configuration),
plus one genuine overlapping station jt9 did not report; SNR within 1.8 dB RMS
of jt9; decode time 0.8 to 1.5 s instead of 3.3 s on an Apple silicon Mac. 40
white-noise windows and 20 time-reversed or shifted busy-band windows produced
no decode from either pipeline.

### Weak-signal follow-up (OSD, early starts, threads)

- Ordered statistics now matches WSJT-X `osd174_91`: each pivot is sought up
  to column K+20 (it was 20 columns past the diagonal, and the whole attempt
  was abandoned when that failed, so most weak-signal OSD calls never ran),
  and a row without a pivot is skipped rather than ending the search.
- In the FT8 window pipeline OSD is tried on the channel LLRs and on the
  accumulated BP beliefs after iterations 1 and 2 (`decode174_91` maxosd=0
  and maxosd=2 inputs together).
- CRC-valid FT8 payloads pass `ft8b`'s plausibility checks: i3 > 5,
  i3 = 0 with n3 = 2 or n3 > 6, and the all-zero codeword are rejected; its
  `/R` and `TU; ` rule applies only to OSD decodes so BP-decoded contest
  traffic is kept. OSD decodes naming two unresolved hashed calls
  (`<...> <...>`) are also dropped; they appeared only as noise.
- Sync8 candidates may start before the slot (negative DT, to about -2 s).
- Late starts: the pipeline required the whole 79-symbol frame inside the
  window, which stopped the search at DT +1.86 s (live, no decode ever
  passed DT +1.9 while WSJT-X logged stations at +2.3 and +2.5). It now
  searches to lag +64 (DT +2.54), keeping the first two Costas arrays and
  half the data in the window; the missing tail reads as silence. Simulated
  DT +2.0/+2.3/+2.5 at -10 and -16 dB decode 10/10 and 20/20, also with the
  app's 13.5 s collection cutoff (jt9: 10/10, 10/10, 4/10 at -10 dB).
- Candidates of a pass are decoded on up to four worker threads; results are
  built, deduplicated and subtracted in candidate order, so output does not
  depend on thread timing.
- An `npre2` pair search is present (`SHDIGI_WSJT_OSD_PAIR_WEIGHT`) but off:
  jt9 does not use it at norder=2 and it tripled decode time.

Measured on 100 `ft8sim` slots per level (no fading, off the QSO frequency;
jt9 run with `-d 3 -f 2700` and calls that match nothing):

| SNR | shDigital before | shDigital now | jt9 -d 3 |
|---|---|---|---|
| -20 dB | 62 | 83 | 86 |
| -21 dB | 17 | 45 | ~60 (18/30) |

Recordings: a 44 decodes (jt9 49, before 38) in 0.64 s; b 31 (jt9 30), all
but one of them also decoded by jt9 or confirmed in the station logs.
No decodes from 360 noise and scrambled-audio slots; jt9 also gave none.

### Previous-period ("a7") decoding

`shdigi_decoder_decode_window_a7_f32` follows WSJT-X `ft8_a7d`: after the
normal passes, each station decoded one same-parity period earlier (passed
as an `ShDigiA7Entry`) is demodulated at its time and frequency on the
residual, every candidate message is scored by reliability-weighted
distance over the five metric sets, and the closest is reported when it is
within 100 and 1.3 times closer than the runner-up. CQ callers get "QU1RK"
decoys. A station whose sender was already decoded within 3 Hz this period
is skipped. The candidate list (bare calls, RRR, RR73, 73, CQ, grid, every
report from -50 to +49 with and without R) and the per-receiver history are
built in `src/decoder/src/PreviousPeriodDecodes.cpp`; it runs when AP
decoding is enabled, as in WSJT-X.

On 17 saved 40 m periods (K4 network audio) it adds 38 decodes (780 -> 818);
37 also appear in K4-WSJTX's live log or in a continuous jt9 replay, and the
other ("NE5RO K0ZIA 73" after that station's "R-17") is a plausible reply.
No a7 decodes came from 136 noise periods each following a real 40 m period
(about 6,000 station checks). `shdigi_ft8_replay` replays saved
`yyMMdd_hhmmss.wav` periods in order through the same path.


### RR73 sent as irpt 3, low reports, and refined subtraction

Replaying 133 saved 40 m periods (K4 network audio) through
`shdigi_ft8_replay` and stock `jt9 -d 3` found three causes of misses:

- WSJT-X's packer sends RR73 as the grid square RR73 (exchange 32373), but
  its unpacker also reads irpt 3 (32403), which other FT8 programs send.
  The unpacker rejected 32403, so strong stations ending a QSO that way
  were dropped. It now reads 32403 as RR73 and 32401 as bare calls, as
  `unpk77` does.
- Reports from -50 to -31 dB are sent as irpt 86..105 (`isnr > 50` wraps
  by 101); they unpacked as +51..+70.
- Subtraction used the decoder's time (5 ms steps) and frequency (0.5 Hz
  steps), close enough to decode but leaving enough of a strong signal to
  bury a weaker one a few hertz away. Following WSJT-X `subtractft8` with
  `lrefinedt`, each decode above -12 dB is now trial-cancelled 30 samples
  early and late and 0.25 Hz low and high, a parabola is fitted to the
  remaining energy each way (`peakup`), and the signal is cancelled at the
  minimum. A trial is scored from the cancellation's block averages
  without changing the samples.

On the 133 periods, decodes went from 7229 to 7692 against jt9's 8096
(89.3% to 95.0%); misses at -8 dB or stronger fell from 267 to 133. Busy
40 m periods take about 0.2 s longer (0.73 to 0.95 s on an 8-core Mac),
mostly from decoding the stations the better subtraction uncovers. No
decodes from 360 noise and scrambled-audio periods.

### Five passes, a lower sync threshold, and skipping unchanged candidates

Measured against the decodes of MTft8 (the JTDX-derived multithreaded FT8
decoder in K4-WSJTX) logged live on the same 40 m periods. Ideas tried,
reimplemented from their published behaviour rather than ported:

- A fourth and fifth subtraction pass (WSJT-X runs three, MTft8 up to
  nine): +2.6% on a 45-period subset; a sixth pass added almost nothing.
- Sync threshold 1.1 instead of WSJT-X's 1.3 (MTft8 uses 1.1 on its last
  pass): +0.6%, but 8 false decodes (junk calls, contest and free-text
  forms) in 360 noise periods where 1.3 gives none; not kept.
- MTft8's extra cycles on half-sample-averaged audio: +0.4% for twice the
  time; not kept.
- WSJT-X a1 ("CQ ??? ???" a priori) on every candidate: +0.25% for 17%
  more time; not kept (available as `shdigi_ft8_replay --ap-cq`).

To pay for the extra passes, a later pass skips a candidate that failed in
the previous pass at the same time and frequency (within 1.6 Hz and 240
samples) unless a signal cancelled since then lies within 56 Hz of it,
since nothing else changed its audio. This lost one decode in 2,400.

On all 133 saved periods (with a7): 7692 -> 7844 decodes, from 90.1% to
91.9% of MTft8's 8536 and from 95.0% to 96.9% of jt9's 8096; 140 of the
155 new decodes are also in MTft8's or jt9's output and the rest are
ordinary exchanges between active stations. A busy period takes about 8%
longer. No decodes from 360 noise periods or from 136 noise periods each
following a real one.

## WSJT-X style FT4 window pipeline

`SHDIGI_WINDOW_OPTION_WSJT_FT4_PIPELINE` (on by default for FT4) replaces
the established FT4 path with a clean reimplementation of the stages of
WSJT-X `ft4_decode`, written from the published algorithm and its
parameters, not ported code:

- Candidates (`getcandidates4`, `ft4_baseline`): Nuttall-windowed
  2304-point spectra every 576 samples over the first 72576 samples
  (6.048 s), averaged and smoothed over 15 bins, divided by a quartic fitted
  to the lowest tenth of each tenth of the band (in dB, +0.65 dB); peaks of
  at least 1.18 between 200 and 4910 Hz, at most 200.
- Downsampling (`ft4_downsample`): one transform per pass, then 32 samples
  per symbol around each candidate with a flat 4-baud passband and
  half-baud raised-cosine edges. The 72576 samples are zero-padded to 73728
  (2^13 * 9) for the mixed-radix transform; the downsampled rate is the
  same, and power and sync use the unpadded 4032 samples.
- Sync (`sync4d`): coherent correlation with the four 4-tone Costas blocks
  over three time segments, coarse (3 Hz, 4 samples) then fine (1 Hz,
  1 sample), with the same "at least 1.2, and not weaker than segment 1"
  rules.
- Bit metrics (`get_ft4_bitmetrics`): 1-, 2- and 4-symbol coherent sets,
  the 8-of-16 hard sync check and the 20-of-32 sync bit check, scaled by
  2.83. Each set gets belief propagation with ordered statistics
  (`SHDIGI_DEEP_WSJT_OSD`, as FT8).
- Subtraction (`subtractft4`): the decoded waveform's complex amplitude is
  estimated with a 1400-sample cos^2 filter (here on 8-sample block
  averages) and the reconstruction subtracted; up to three passes, the
  second only after decodes and the third only after new ones.
- SNR and DT as WSJT-X: 10 log10(peak - 1) - 14.8 dB (at least -21), and
  the frame start in downsampled samples / 666.67 - 0.5 s.

A priori hypotheses (calls to us anywhere, the QSO partner near its
frequency) are tried on every candidate that passes the sync checks, as
WSJT-X does, using the same metric sets; the partner window search of the
established path still runs afterwards.

Previous-period ("a7") decoding works as in FT8 on 7.5 s periods: each
station decoded one same-parity period (15 s) ago is searched for within
4 Hz and 10 downsampled samples of its last frequency and time on the
residual, and its likely next messages (whitened before encoding) are
scored with the FT8 distance and ratio rule. WSJT-X 3.2's FT4 a7 source
was not available; this follows the FT8 design.

Measurements (jt9 3.2.0 `-5 -d 3`, each file decoded on its own unless
noted):

| Test | Old FT4 path | New | jt9 |
|---|---|---|---|
| One signal, 100 files each, -16/-17/-18/-19 dB | 8/1/0/0 | 99/80/36/3 | 99/81/30/3 |
| 30 busy simulated periods, 750 signals | 354 | 575 | 583 (+8 AP a1) |
| 147 real 20 m periods (K4), no a7 | 744 | 1253 | 1275 |
| Same, in order with a7 | - | 1347 | 1337 |

K4-WSJTX logged 1224 decodes live on those periods. jt9's single-signal
figures exclude its a2 and a7 decodes (its default call is the test
message's call1, and repeated test files feed its a7). No decodes from 200
noise periods or 30 time-reversed busy periods, with or without a priori
calls, or from 150 noise periods each following a real one (a7). A busy
period takes about 0.15-0.2 s, single-threaded.

WSJT-X's a1 ("CQ ??? ???": call1 = CQ and i3 = 1 pinned) is also tried on
every FT4 candidate that passes the sync checks (`SHDIGI_FT4_CQ_AP`). On the
147 real periods it adds 5 decodes (1347 -> 1352; 4 also in jt9's output,
the fifth a CQ from a station heard calling CQ elsewhere) for about 3% more
time, and 1 on the busy set. No decodes from 590 noise and scrambled
periods with it on. Live against K4-WSJTX on 20 m, 39 periods before this
change: 304 decodes to its 301.

### FT2

FT2 (this project's FT4 at 288 samples per symbol, 3.75 s periods with a
0.3 s lead) uses the same pipeline with every FT4 length halved: 36288
samples analysed (padded to 36864), 1152-point candidate spectra every 288
samples, downsampling by 9 (still 32 samples per symbol, 1333.3 Hz), a
700-sample subtraction filter, and 2 Hz frequency search steps. The
reported SNR adds 3 dB to FT4's offset for the doubled bin width; DT is
measured from FT2's 0.3 s transmit lead (frame start / 12000 - 0.3 s;
FT8 and FT4 keep 0.5 s), so an on-time station reads 0.0. a7 uses 3.75 s
periods (two back: 7.5 s). There is no reference decoder, so it was
checked against simulated FT2 (the app's own waveform, WSJT-X's SNR
convention) and the established FT2 path:

| Test | Old FT2 path | New |
|---|---|---|
| One signal, 100 files each, -12/-13/-14/-15/-16 dB | 30/5/0/0/0 | 100/100/77/32/4 |
| 30 busy periods, 750 signals | 230 (1 false) | 420 (none) |
| Time for those 30 periods | 10.7 s | 2.5 s |
| a7: -17 dB "RR73" after a -10 dB call, 50 pairs | - | 43 (0 without a7) |

The 50% point moves from about -11.5 to -14.5 dB, 3 dB above FT4's as the
doubled bandwidth predicts. AP for our call at -16 dB: 4 -> 10 of 100. No
decodes from 200 simulated noise periods, 30 time-reversed busy periods or
360 other noise periods (with a priori calls), nor from 50 noise periods
each following a real call (a7).
