#!/bin/bash
# Fetches and builds the libraries that releases use into deps/macos, deps/linux
# or deps/windows: official Qt and ONNX Runtime, and FFTW and QtKeychain from
# source. Homebrew's own copies only run on the newest macOS.
# Needs git, curl, Python 3 and CMake, and on Windows Git Bash and Visual Studio.
# On Linux also Ninja, a C++ compiler and the packages in .github/workflows/linux.yml.
#
#   tools/build_deps.sh          about 1 GB; does nothing if already up to date
set -euo pipefail

QT=6.10.3               # the last for macOS 13
ORT=1.22.0              # the last for macOS 13
FFTW=3.3.10
KEYCHAIN=0.14.3
AQT=3.3.0
MACOS=13.3              # what ONNX Runtime needs

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
case "$(uname -s)" in
  Darwin)
    [[ "$(uname -m)" == arm64 ]] || { echo 'Only Apple silicon is supported.' >&2; exit 1; }
    OS=macos QT_HOST=mac QT_ARCH=clang_64 QT_DIR=macos PYTHON=python3
    ORT_FILE=onnxruntime-osx-arm64-$ORT.tgz
    ORT_SHA=cab6dcbd77e7ec775390e7b73a8939d45fec3379b017c7cb74f5b204c1a1cc07
    PLATFORM=(-G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_OSX_ARCHITECTURES=arm64 "-DCMAKE_OSX_DEPLOYMENT_TARGET=$MACOS") ;;
  MINGW*|MSYS*)
    OS=windows QT_HOST=windows QT_ARCH=win64_msvc2022_64 QT_DIR=msvc2022_64 PYTHON=python
    ORT_FILE=onnxruntime-win-x64-$ORT.zip
    ORT_SHA=174c616efc0271194488642a72f1a514e01487da4dfe84c49296d66e40ebe0da
    PLATFORM=(-A x64) ;;
  Linux)
    [[ "$(uname -m)" == x86_64 ]] || { echo 'Only 64-bit Intel and AMD processors are supported.' >&2; exit 1; }
    OS=linux QT_HOST=linux QT_ARCH=linux_gcc_64 QT_DIR=gcc_64 PYTHON=python3
    ORT_FILE=onnxruntime-linux-x64-$ORT.tgz
    ORT_SHA=8344d55f93d5bc5021ce342db50f62079daf39aaafb5d311a451846228be49b3
    PLATFORM=(-G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_POSITION_INDEPENDENT_CODE=ON -DCMAKE_INSTALL_LIBDIR=lib) ;;
  *) echo 'Only macOS, Linux and Windows are supported.' >&2; exit 1 ;;
esac
OUT="$ROOT/deps/$OS"
WORK="$ROOT/build/deps-$OS"
STAMP="qt $QT, onnxruntime $ORT, fftw $FFTW, qtkeychain $KEYCHAIN, macos $MACOS"
if [[ "$(cat "$OUT/VERSIONS" 2>/dev/null)" == "$STAMP" ]]; then echo "Up to date: $OUT"; exit 0; fi
rm -rf "$OUT" "$WORK"
mkdir -p "$OUT/licenses" "$WORK"
cd "$WORK"

fetch() {   # url, file, sha256
  curl -sSfL --retry 3 -o "$2" "$1"
  local sum; sum="$(openssl dgst -sha256 -r "$2" | cut -c1-64)"
  [[ "$sum" == "$3" ]] || { echo "Wrong checksum for $2: $sum" >&2; exit 1; }
}
build() {   # source, options…
  local src="$1"; shift
  cmake -S "$src" -B "$src/out" "${PLATFORM[@]}" -DCMAKE_INSTALL_PREFIX="$OUT" -DBUILD_SHARED_LIBS=OFF \
    -DCMAKE_POLICY_VERSION_MINIMUM=3.5 "$@" >/dev/null
  cmake --build "$src/out" --config Release --parallel
  cmake --install "$src/out" --config Release >/dev/null
}

echo "== Qt $QT"
"$PYTHON" -m venv venv
if [[ -d venv/Scripts ]]; then VPY=venv/Scripts/python; else VPY=venv/bin/python; fi
"$VPY" -m pip -q --disable-pip-version-check install "aqtinstall==$AQT"
ARCHIVES=(qtbase qtmultimedia qtsvg qttools)
if [[ $OS == linux ]]; then ARCHIVES+=(icu); fi
"$VPY" -m aqt install-qt "$QT_HOST" desktop "$QT" "$QT_ARCH" -m qtmultimedia -O qt \
  --archives "${ARCHIVES[@]}"
mv "qt/$QT/$QT_DIR" "$OUT/qt"
rm -rf qt

echo "== ONNX Runtime $ORT"
fetch "https://github.com/microsoft/onnxruntime/releases/download/v$ORT/$ORT_FILE" "$ORT_FILE" "$ORT_SHA"
cmake -E tar xf "$ORT_FILE"
mv "${ORT_FILE%.*}" "$OUT/onnxruntime"
rm -rf "$OUT"/onnxruntime/lib/{*.dSYM,*.pdb}
cp "$OUT/onnxruntime/LICENSE" "$OUT/licenses/onnxruntime.txt"
cp "$OUT/onnxruntime/ThirdPartyNotices.txt" "$OUT/licenses/onnxruntime-third-party.txt"

# Qt's license texts are not in its binaries.
for name in LGPL-3.0-only GPL-3.0-only; do
  curl -sSfL --retry 3 -o "$OUT/licenses/qt-$name.txt" "https://raw.githubusercontent.com/qt/qtbase/v$QT/LICENSES/$name.txt"
done

echo "== FFTW $FFTW"
fetch "https://www.fftw.org/fftw-$FFTW.tar.gz" fftw.tar.gz 56c932549852cddcfafdab3820b0200c7742675be92179e59e6215b340e26467
cmake -E tar xf fftw.tar.gz
if [[ $OS == macos ]]; then
  # Its CMake build does not know NEON.
  (cd "fftw-$FFTW" && CFLAGS="-O3 -arch arm64 -mmacosx-version-min=$MACOS" ./configure -q --prefix="$OUT" \
     --enable-float --enable-neon --disable-shared --disable-fortran --disable-doc >/dev/null &&
     make -s -j6 && make -s install) >fftw.log 2>&1 || { tail -30 fftw.log >&2; exit 1; }
else
  build "fftw-$FFTW" -DENABLE_FLOAT=ON -DENABLE_SSE=ON -DENABLE_SSE2=ON -DENABLE_AVX=ON -DBUILD_TESTS=OFF -DDISABLE_FORTRAN=ON
fi
cp "fftw-$FFTW/COPYING" "$OUT/licenses/fftw.txt"

echo "== QtKeychain $KEYCHAIN"
fetch "https://github.com/frankosterfeld/qtkeychain/archive/refs/tags/$KEYCHAIN.tar.gz" keychain.tar.gz \
  a22c708f351431d8736a0ac5c562414f2b7bb919a6292cbca1ff7ac0849cb0a7
cmake -E tar xf keychain.tar.gz
build "qtkeychain-$KEYCHAIN" -DCMAKE_PREFIX_PATH="$OUT/qt" -DBUILD_WITH_QT6=ON -DBUILD_TRANSLATIONS=OFF \
  -DBUILD_TEST_APPLICATION=OFF
cp "qtkeychain-$KEYCHAIN/COPYING" "$OUT/licenses/qtkeychain.txt"

echo "$STAMP" >"$OUT/VERSIONS"
cd "$ROOT"
rm -rf "$WORK"
echo "Ready: $OUT"
