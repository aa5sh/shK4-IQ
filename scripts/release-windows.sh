#!/bin/bash
# Builds, tests and packs shK4-IQ for 64-bit Windows into dist/, as a folder in a
# zip file that needs no installing. Run it in Git Bash on Windows, with Visual
# Studio 2022 (C++ and "C++ Clang tools"), CMake, Python 3 and Rust. GitHub runs
# it too: .github/workflows/windows.yml. The app is not signed.
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
DEPS="$ROOT/deps/windows"
BUILD="$ROOT/build/windows-release"
DIST="$ROOT/dist"

"$ROOT/tools/build_deps.sh"
"$ROOT/tools/build_deepfilter.sh"

echo '== Build'
# Clang, because the noise reduction libraries are written for it or GCC.
cmake --fresh -S "$ROOT" -B "$BUILD" -A x64 -T ClangCL -DRELEASE_LIBS=ON
cmake --build "$BUILD" --config Release --parallel

echo '== Test'
export PATH="$DEPS/qt/bin:$DEPS/onnxruntime/lib:$PATH"
FAILED=
if ! ctest --test-dir "$BUILD" -C Release -j2 --output-on-failure; then
  # ctest gets no text from some of them on Windows, so have it written to files.
  # Packing goes on, to find any problem there in the same run.
  FAILED="$(cut -d: -f2 "$BUILD/Testing/Temporary/LastTestsFailed.log" | tr -d '\r')"
  for name in $FAILED; do
    test=("$name")
    if [[ ! -f "$BUILD/$name.exe" ]]; then test=(core_test "$name"); fi
    echo "== $name once more"
    (cd "$BUILD" && QT_QPA_PLATFORM=offscreen "./${test[0]}.exe" "${test[@]:1}" -o "$name.txt,txt") || echo "exit code $?"
    cat "$BUILD/$name.txt" || true
  done
fi

echo '== Pack'
VERSION="$(sed -n 's/^project(shK4IQ VERSION \([0-9.]*\).*/\1/p' "$ROOT/CMakeLists.txt")"
NAME="shK4-IQ-$VERSION-windows-x64"
APP="$DIST/$NAME"
rm -rf "$APP" "$APP.zip"
mkdir -p "$APP/Notices/qt-components"
cp "$BUILD/shK4-IQ.exe" "$DEPS/onnxruntime/lib/onnxruntime.dll" "$ROOT/deps/deepfilter/DeepFilterNet3_onnx.tar.gz" "$APP/"
"$DEPS/qt/bin/windeployqt" --release --no-translations --no-opengl-sw --no-system-d3d-compiler --no-compiler-runtime \
  --skip-plugin-types generic,networkinformation --exclude-plugins ffmpegmediaplugin,qsqlibase,qsqlmimer,qsqloci,qsqlodbc,qsqlpsql "$APP/shK4-IQ.exe" >/dev/null
# Part of Windows itself, not for us to pass on.
rm -f "$APP/icuuc.dll"
rm -f "$APP"/{avcodec,avformat,avutil,swresample,swscale}-*.dll
# Microsoft's C++ runtime beside the app, so that nothing has to be installed.
VS="$("/c/Program Files (x86)/Microsoft Visual Studio/Installer/vswhere.exe" -latest -products '*' -property installationPath)"
CRT="$(ls -d "$(cygpath "$VS")"/VC/Redist/MSVC/*/x64/Microsoft.VC*.CRT | sort -V | tail -1)"
cp "$CRT"/*.dll "$APP/"

cp "$ROOT/LICENSE" "$APP/Notices/shK4-IQ-LICENSE.txt"
cp "$ROOT/ACKNOWLEDGMENTS.md" "$DEPS"/licenses/* "$APP/Notices/"
for f in "$ROOT"/third_party/*/{LICENSE,COPYING}; do
  if [[ -f "$f" ]]; then cp "$f" "$APP/Notices/$(basename "$(dirname "$f")").txt"; fi
done
for f in "$ROOT"/deps/deepfilter/LICENSE*; do cp "$f" "$APP/Notices/DeepFilterNet-$(basename "$f" .txt).txt"; done
for part in qtbase qtmultimedia qtsvg; do cp "$DEPS/qt/sbom/$part"-[0-9]*[0-9].spdx "$APP/Notices/qt-components/"; done

echo '== Run it against the simulator, with nothing else on the path'
SIM="$BUILD/sim.txt"
rm -f "$SIM" "$BUILD/window.png"
(sleep 60 | python -u "$ROOT/tools/k4sim.py" --iq-port 20484 --cat-port 20200 --rate 48000 --bits 24 --cw >"$SIM" 2>&1) &
for _ in $(seq 60); do if grep -q ready "$SIM" 2>/dev/null; then break; fi; sleep .5; done
(cd "$APP" && PATH=/c/Windows/System32:/c/Windows K4IQ_PASSWORD=test /usr/bin/timeout 60 ./shK4-IQ.exe \
  --settings "$(cygpath -m "$BUILD/test.ini")" --connect 127.0.0.1 --iq-port 20484 --cat-port 20200 \
  --grab "$(cygpath -m "$BUILD/window.png")" --grab-after 20000)
[[ -s "$BUILD/window.png" ]] || { echo 'The packed app did not start.' >&2; exit 1; }

(cd "$DIST" && cmake -E tar cf "$NAME.zip" --format=zip "$NAME" && sha256sum "$NAME.zip" >"$NAME.zip.sha256")
if [[ -n "$FAILED" ]]; then echo "Failed tests:" $FAILED >&2; exit 1; fi
echo "== Ready: $APP.zip ($(du -h "$APP.zip" | cut -f1))"
