#!/bin/bash
# Builds, tests and packs shK4-IQ for 64-bit Linux into dist/, as an AppImage: one
# file that runs without installing, on systems no older than the one it is built
# on. GitHub does that on Ubuntu 22.04: .github/workflows/linux.yml also lists the
# packages this needs, next to CMake, Python 3 and Rust.
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
DEPS="$ROOT/deps/linux"
BUILD="$ROOT/build/linux-release"
DIST="$ROOT/dist"
TOOLS="$ROOT/build/appimage-tools"
APPDIR="$BUILD/AppDir"

"$ROOT/tools/build_deps.sh"
"$ROOT/tools/build_deepfilter.sh"

echo '== Build'
cmake --fresh -S "$ROOT" -B "$BUILD" -G Ninja -DCMAKE_BUILD_TYPE=Release -DRELEASE_LIBS=ON
cmake --build "$BUILD" --parallel

echo '== Test'
QT_QPA_PLATFORM=offscreen ctest --test-dir "$BUILD" -j2 --output-on-failure

echo '== Pack'
fetch() {   # url, file, sha256
  if [[ ! -f "$TOOLS/$2" ]]; then curl -sSfL --retry 3 -o "$TOOLS/$2" "$1"; fi
  echo "$3  $TOOLS/$2" | sha256sum -c --quiet
  chmod +x "$TOOLS/$2"
}
mkdir -p "$TOOLS" "$DIST"
fetch https://github.com/linuxdeploy/linuxdeploy/releases/download/1-alpha-20251107-1/linuxdeploy-x86_64.AppImage \
  linuxdeploy c20cd71e3a4e3b80c3483cef793cda3f4e990aca14014d23c544ca3ce1270b4d
fetch https://github.com/AppImage/appimagetool/releases/download/1.9.1/appimagetool-x86_64.AppImage \
  appimagetool ed4ce84f0d9caff66f50bcca6ff6f35aae54ce8135408b3fa33abfc3cb384eb0
fetch https://github.com/AppImage/type2-runtime/releases/download/20251108/runtime-x86_64 \
  runtime 2fca8b443c92510f1483a883f60061ad09b46b978b2631c807cd873a47ec260d
export APPIMAGE_EXTRACT_AND_RUN=1      # these tools are AppImages too, and FUSE may be missing

VERSION="$(sed -n 's/^project(shK4IQ VERSION \([0-9.]*\).*/\1/p' "$ROOT/CMakeLists.txt")"
NAME="shK4-IQ-$VERSION-linux-x86_64.AppImage"
rm -rf "${BUILD:?}/AppDir"
rm -f "${DIST:?}/${NAME:?}"
mkdir -p "$APPDIR/usr/bin" "$APPDIR/usr/plugins"
cp "$ROOT/deps/deepfilter/DeepFilterNet3_onnx.tar.gz" "$APPDIR/usr/bin/"
printf '[Paths]\nPrefix=..\nPlugins=plugins\n' >"$APPDIR/usr/bin/qt.conf"

# Only the plugins the app uses. Sound comes from Qt Multimedia itself.
cd "$DEPS/qt/plugins"
PLUGINS=(platforms/libqxcb.so platforms/libqwayland*.so platforms/libqoffscreen.so sqldrivers/libqsqlite.so
  tls/libqopensslbackend.so iconengines/libqsvgicon.so imageformats/libqsvg.so platformthemes/libqxdgdesktopportal.so
  platforminputcontexts/*.so xcbglintegrations/*.so wayland-*/*.so)
deploy=()
for f in "${PLUGINS[@]}"; do
  [[ -f "$f" ]] || { echo "Qt has no plugin $f" >&2; exit 1; }
  mkdir -p "$APPDIR/usr/plugins/$(dirname "$f")"
  cp "$f" "$APPDIR/usr/plugins/$f"
  deploy+=(--deploy-deps-only "$APPDIR/usr/plugins/$f")
done
cd "$ROOT"

mkdir -p "$BUILD/icon"
cp "$ROOT/assets/shK4-IQ.png" "$BUILD/icon/com.aa5sh.shk4iq.png"
LD_LIBRARY_PATH="$DEPS/qt/lib:$DEPS/onnxruntime/lib" "$TOOLS/linuxdeploy" --appdir "$APPDIR" \
  -e "$BUILD/shK4-IQ" -d "$ROOT/assets/com.aa5sh.shk4iq.desktop" -i "$BUILD/icon/com.aa5sh.shk4iq.png" \
  "${deploy[@]}" >"$BUILD/linuxdeploy.log" 2>&1 || { tail -40 "$BUILD/linuxdeploy.log" >&2; exit 1; }

# linuxdeploy adds the notices of the system's libraries beside these.
NOTICES="$APPDIR/usr/share/doc/shK4-IQ"
mkdir -p "$NOTICES/qt-components"
cp "$ROOT/LICENSE" "$NOTICES/shK4-IQ-LICENSE.txt"
cp "$ROOT/ACKNOWLEDGMENTS.md" "$DEPS"/licenses/* "$NOTICES/"
for f in "$ROOT"/third_party/*/{LICENSE,COPYING}; do
  if [[ -f "$f" ]]; then cp "$f" "$NOTICES/$(basename "$(dirname "$f")").txt"; fi
done
for f in "$ROOT"/deps/deepfilter/LICENSE*; do cp "$f" "$NOTICES/DeepFilterNet-$(basename "$f" .txt).txt"; done
for part in qtbase qtmultimedia qtsvg; do cp "$DEPS/qt/sbom/$part"-[0-9]*[0-9].spdx "$NOTICES/qt-components/"; done

# Nothing may be missing, or come from the folder with the libraries.
find "$APPDIR/usr" -type f \( -name '*.so*' -o -name shK4-IQ \) -exec ldd {} + >"$BUILD/ldd.txt" 2>&1 || true
if grep -E "not found|$DEPS" "$BUILD/ldd.txt"; then echo 'The package is not complete.' >&2; exit 1; fi

ARCH=x86_64 "$TOOLS/appimagetool" --runtime-file "$TOOLS/runtime" "$APPDIR" "$DIST/$NAME" >"$BUILD/appimagetool.log" 2>&1 ||
  { tail -20 "$BUILD/appimagetool.log" >&2; exit 1; }

echo '== Run it against the simulator'
SIM="$BUILD/sim.txt"
rm -f "$BUILD/sim.txt" "$BUILD/window.png" "$BUILD/test.ini"
(sleep 60 | python3 -u "$ROOT/tools/k4sim.py" --iq-port 20484 --cat-port 20200 --rate 48000 --bits 24 --cw >"$SIM" 2>&1) &
for _ in $(seq 60); do if grep -q ready "$SIM" 2>/dev/null; then break; fi; sleep .5; done
K4IQ_PASSWORD=test timeout 60 xvfb-run -a "$DIST/$NAME" --settings "$BUILD/test.ini" --connect 127.0.0.1 \
  --iq-port 20484 --cat-port 20200 --grab "$BUILD/window.png" --grab-after 20000
[[ -s "$BUILD/window.png" ]] || { echo 'The packed app did not start.' >&2; exit 1; }

(cd "$DIST" && sha256sum "$NAME" >"$NAME.sha256")
echo "== Ready: $DIST/$NAME ($(du -h "$DIST/$NAME" | cut -f1))"
