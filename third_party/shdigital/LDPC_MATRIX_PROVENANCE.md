# FT8/FT4 LDPC matrix provenance

The `(174,91)` LDPC parity-check adjacency in
`ShDigiLDPC17491Matrix.h` is protocol-defining numerical data. It was
mechanically transcribed from the dedicated matrix-data file in the official
WSJT-X SourceForge repository:

`lib/ft8/ldpc_174_91_c_parity.f90`

Canonical repository: https://sourceforge.net/p/wsjt/wsjtx/ci/master/tree/

SHA-256 of the source matrix file inspected on 2026-08-16:

`5bf5e359b037d97d508dc1abcdc1d917a50a5d26a917f4a488b99213fc5eb834`

The same `83 x 174` sparse parity matrix is specified as `parity.dat` by
reference 14 of “The FT4 and FT8 Communication Protocols,” QEX,
July/August 2020. The matrix has 522 edges: every one of the 174 coded bits
participates in exactly three parity checks, and each of the 83 checks has six
or seven variables.

Only the canonical adjacency data was transcribed. No WSJT-X decoder,
belief-propagation, ordered-statistics, CRC, or message-unpacking source was
copied or translated. ShDigi's implementation of those algorithms is original
and lives in `ShDigiDecoderCore.c` under Apache-2.0.
