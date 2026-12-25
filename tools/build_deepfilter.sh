#!/bin/bash
# Builds the DeepFilterNet 3 noise reduction library from source into
# deps/deepfilter, where CMake finds it. Needs git and Rust (on a Mac, brew
# install rust). On Windows, run it in Git Bash.
#
#   tools/build_deepfilter.sh          then rerun cmake
set -euo pipefail

COMMIT=d375b2d8309e0935d165700c91da9de862a99c31
REPO=https://github.com/Rikorose/DeepFilterNet.git
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
OUT="$ROOT/deps/deepfilter"
SRC="$ROOT/build/deepfilter-src"

export MACOSX_DEPLOYMENT_TARGET="${MACOSX_DEPLOYMENT_TARGET:-13.3}"
STAMP="$COMMIT macos $MACOSX_DEPLOYMENT_TARGET"
if [ "$(cat "$OUT/COMMIT" 2>/dev/null)" = "$STAMP" ]; then echo "Up to date: $OUT"; exit 0; fi

command -v cargo >/dev/null || { echo "Rust is missing: brew install rust, or see https://rustup.rs" >&2; exit 1; }

if [ "$(git -C "$SRC" rev-parse HEAD 2>/dev/null)" != "$COMMIT" ]; then
    rm -rf "$SRC"
    git init -q "$SRC"
    git -C "$SRC" fetch -q --depth 1 "$REPO" "$COMMIT"
    git -C "$SRC" checkout -q FETCH_HEAD
fi

cd "$SRC"
# The locked "time" crate predates Rust 1.80 and no longer compiles.
git checkout -q Cargo.lock
cargo update -q -p time --precise 0.3.41
# Only the C interface, without the unused audio file decoders.
# The project's thin LTO leaves duplicate standard library symbols in a static
# library, which the linker then rejects.
export CARGO_PROFILE_RELEASE_LTO=off
# Cargo does not notice when the macOS version changes.
if [ "$(cat target/macos-version 2>/dev/null)" != "$MACOSX_DEPLOYMENT_TARGET" ]; then rm -rf target; fi
mkdir -p target
echo "$MACOSX_DEPLOYMENT_TARGET" > target/macos-version
cargo rustc --release -p deep_filter --lib --no-default-features --features capi --crate-type staticlib
# The licenses of the Rust libraries inside it, for apps that are passed on.
REGISTRY="${CARGO_HOME:-$HOME/.cargo}/registry/src"
cargo tree -q -p deep_filter --no-default-features --features capi -e normal --prefix none --format '{p}|{l}' |
    sed 's/ (\*)//; s/ (proc-macro)//' | sort -u | while IFS='|' read -r crate license; do
        name="${crate%% v*}"; version="${crate#* v}"; version="${version%% *}"
        echo "==== $name $version: ${license:-see below}"
        for f in "$REGISTRY"/*/"$name-$version"/{LICENSE,LICENCE,COPYING,license,NOTICE}*; do
            if [ -f "$f" ]; then echo "-- $(basename "$f")"; cat "$f"; echo; fi
        done
    done > "$SRC/target/LICENSES-rust.txt"

mkdir -p "$OUT"
if [ -f target/release/df.lib ]; then cp target/release/df.lib "$OUT/deepfilter.lib"
else cp target/release/libdf.a "$OUT/libdeepfilter.a"; fi
cp models/DeepFilterNet3_onnx.tar.gz LICENSE LICENSE-APACHE LICENSE-MIT target/LICENSES-rust.txt "$OUT/"
[ "$(uname)" = Darwin ] && strip -S "$OUT/libdeepfilter.a" 2>/dev/null
echo "$STAMP" > "$OUT/COMMIT"
du -h "$OUT"/*
