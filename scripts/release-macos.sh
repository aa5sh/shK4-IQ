#!/bin/bash
# Builds, tests, bundles, signs and notarizes shK4-IQ, and makes a disk image.
# The deployment steps follow shDigital's script of the same name.
set -euo pipefail
shopt -s extglob

usage() {
  cat <<'HELP'
  SIGN_IDENTITY='Developer ID Application: Name (TEAMID)' \
  NOTARY_PROFILE='profile-name' ./scripts/release-macos.sh [--no-notarize]

NOTARY_PROFILE is a login saved in the Keychain with
"xcrun notarytool store-credentials". Needs Xcode, CMake, Ninja, Python 3 and
Rust. The first run also builds the libraries the app uses, which takes a few
minutes more.

  --no-notarize   Sign only and send nothing to Apple: a trial run.

The result is in dist/. It runs on macOS 13.3 or later on Apple silicon.
HELP
}
NOTARIZE=true
case "${1:-}" in
  '') ;;
  --no-notarize) NOTARIZE=false ;;
  -h|--help) usage; exit 0 ;;
  *) usage >&2; exit 2 ;;
esac
: "${SIGN_IDENTITY:?Set SIGN_IDENTITY to your Developer ID Application identity}"
if $NOTARIZE; then
  : "${NOTARY_PROFILE:?Set NOTARY_PROFILE to your notarytool Keychain profile}"
  xcrun notarytool history --keychain-profile "$NOTARY_PROFILE" >/dev/null     # before the long part
fi
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
BUILD="$ROOT/build/macos-release"
DIST="$ROOT/dist"
DEPS="$ROOT/deps/macos"
TARGET=13.3             # as in tools/build_deps.sh

is_binary() { case "$(file -b "$1")" in *Mach-O*) ;; *) return 1 ;; esac; }
minimum_os() { otool -arch arm64 -l "$1" | awk '/LC_BUILD_VERSION/ {f=1} f && /minos/ {print $2; exit}'; }
rpaths() { otool -l "$1" | sed -n 's/^[[:space:]]*path \(.*\) (offset [0-9]*)$/\1/p'; }
dependencies() { otool -L "$1" | sed -n 's/^[[:space:]]*\(.*\) (compatibility version .*$/\1/p'; }

echo '== Build and test'
"$ROOT/tools/build_deps.sh"
MACOSX_DEPLOYMENT_TARGET="$TARGET" "$ROOT/tools/build_deepfilter.sh"
# The app reads SQLite only. The other drivers need software that is not here, and
# CMake must not look for them once they are gone.
rm -f "$DEPS"/qt/plugins/sqldrivers/libqsql{mimer,odbc,psql}.dylib \
  "$DEPS"/qt/lib/cmake/Qt6Sql/Qt6Q{Mimer,PSQL,ODBC}*DriverPlugin*.cmake
cmake --fresh -S "$ROOT" -B "$BUILD" -G Ninja -DCMAKE_BUILD_TYPE=Release -DRELEASE_LIBS=ON \
  -DCMAKE_OSX_ARCHITECTURES=arm64 -DCMAKE_OSX_DEPLOYMENT_TARGET="$TARGET" >/dev/null
for feature in ONNX:ONNX_LIBRARY SPECBLEACH:FFTW3F_LIBRARY KEYCHAIN:Qt6Keychain_DIR; do
  if ! grep "^${feature#*:}:" "$BUILD/CMakeCache.txt" | grep -qF "=$DEPS/"; then echo "Missing: ${feature%%:*}" >&2; exit 1; fi
done
cmake --build "$BUILD"
ctest --test-dir "$BUILD" -j5 --output-on-failure

# Outside Documents, where Finder and cloud sync add attributes that break signing.
STAGE="$(mktemp -d /private/tmp/shk4iq-release.XXXXXX)"
trap 'rm -rf "$STAGE"' EXIT
APP="$STAGE/image/shK4-IQ.app"
MAIN="$APP/Contents/MacOS/shK4-IQ"
mkdir -p "$STAGE/image" "$DIST"
ditto --noextattr --norsrc --noqtn "$BUILD/shK4-IQ.app" "$APP"

echo '== Bundle the libraries'
LOG="$DIST/deploy.log"
"$DEPS/qt/bin/macdeployqt" "$APP" -always-overwrite -verbose=1 >"$LOG" 2>&1 || { cat "$LOG" >&2; exit 1; }
if grep -q '^ *ERROR:' "$LOG"; then cat "$LOG" >&2; exit 1; fi

# Parts of Qt this app never uses, and then whatever only they needed.
rm -rf "$APP"/Contents/PlugIns/{platforminputcontexts,imageformats/libqpdf.dylib,networkinformation/libqglib.dylib,multimedia/libffmpegmediaplugin.dylib}
while :; do
  USED="$(find "$APP/Contents" -type f \( -name '*.dylib' -o -path '*/MacOS/*' -o -path '*.framework/Versions/A/Qt*' \) -print0 |
    xargs -0 -n 1 otool -L | awk '/^\// {sub(/:$/, "", $1); self=$1; sub(/.*\//, "", self); next} {n=$1; sub(/.*\//, "", n); if (n != self) print n}' | sort -u)"
  UNUSED=()
  for f in "$APP"/Contents/Frameworks/*; do
    name="$(basename "$f" .framework)"
    grep -qxF "$name" <<<"$USED" || UNUSED+=("$f")
  done
  [[ ${#UNUSED[@]} -gt 0 ]] || break
  rm -rf "${UNUSED[@]}"
done

# Qt comes for both kinds of processor.
while IFS= read -r -d '' f; do
  if is_binary "$f" && [[ "$(lipo -archs "$f")" != arm64 ]]; then lipo "$f" -thin arm64 -output "$f"; fi
done < <(find "$APP/Contents" -type f -print0)

# Everything is inside now: drop the ways out, then make sure there are none.
BINARIES=()
while IFS= read -r -d '' f; do is_binary "$f" && BINARIES+=("$f"); done < <(find "$APP/Contents" -type f -print0)
for f in "${BINARIES[@]}"; do
  while IFS= read -r p; do
    if [[ "$p" == /* ]]; then install_name_tool -delete_rpath "$p" "$f"; fi
  done < <(rpaths "$f")
done
rpaths "$MAIN" | grep -qxF '@executable_path/../Frameworks' || install_name_tool -add_rpath '@executable_path/../Frameworks' "$MAIN"
OUTSIDE="$(for f in "${BINARIES[@]}"; do
  own="$(otool -D "$f" | tail -n +2)"
  { dependencies "$f"; rpaths "$f"; } | grep -vxF "${own:-none}" |
    grep -Ev '^(@executable_path|@loader_path|@rpath/|/usr/lib/|/System/Library/)' | sed "s|^|$(basename "$f"): |" || true
done)"
[[ -z "$OUTSIDE" ]] || { echo "Still loaded from outside the app:" >&2; echo "$OUTSIDE" >&2; exit 1; }

# A library built for something newer would stop the app from opening.
for f in "${BINARIES[@]}"; do
  v="$(minimum_os "$f")"
  if [[ "$(printf '%s\n' "$v" "$TARGET" | sort -V | tail -1)" != "$TARGET" ]]; then echo "$(basename "$f") needs macOS $v" >&2; exit 1; fi
done

NOTICES="$APP/Contents/Resources/Notices"
mkdir -p "$NOTICES"
cp "$ROOT/LICENSE" "$NOTICES/shK4-IQ-LICENSE.txt"
cp "$ROOT/ACKNOWLEDGMENTS.md" "$NOTICES/"
for f in "$ROOT"/third_party/*/LICENSE "$ROOT"/third_party/*/COPYING; do
  if [[ -f "$f" ]]; then cp "$f" "$NOTICES/$(basename "$(dirname "$f")").txt"; fi
done
for f in "$ROOT"/deps/deepfilter/LICENSE*; do cp "$f" "$NOTICES/DeepFilterNet-$(basename "$f" .txt).txt"; done
cp "$DEPS"/licenses/* "$NOTICES/"
mkdir -p "$NOTICES/qt-components"
cp "$DEPS"/qt/sbom/qt{base,multimedia,svg}-+([0-9.]).spdx "$NOTICES/qt-components/"
chmod -R u+w "$APP"
xattr -cr "$APP"

echo "== Sign ${#BINARIES[@]} files, for macOS $TARGET or later"
sign() { codesign --force --options runtime --timestamp --sign "$SIGN_IDENTITY" "$@"; }
# From the inside out: libraries, frameworks, then the app.
find "$APP/Contents" -type f -name '*.dylib' -print0 |
  xargs -0 -P 6 -n 8 codesign --force --options runtime --timestamp --sign "$SIGN_IDENTITY" 2>/dev/null
find "$APP/Contents/Frameworks" -maxdepth 1 -name '*.framework' -print0 |
  xargs -0 -P 6 -n 2 codesign --force --options runtime --timestamp --sign "$SIGN_IDENTITY" 2>/dev/null
sign "$APP"
codesign --verify --deep --strict "$APP"

notarize() {
  echo "== Notarize $(basename "$1")"
  local result="$STAGE/notary.plist"
  xcrun notarytool submit "$1" --keychain-profile "$NOTARY_PROFILE" --wait --output-format plist >"$result"
  if [[ "$(plutil -extract status raw -o - "$result")" != Accepted ]]; then
    cat "$result" >&2
    xcrun notarytool log "$(plutil -extract id raw -o - "$result")" --keychain-profile "$NOTARY_PROFILE" >&2 || true
    exit 1
  fi
}
VERSION="$(/usr/libexec/PlistBuddy -c 'Print :CFBundleShortVersionString' "$APP/Contents/Info.plist")"
NAME="shK4-IQ-$VERSION-macos-$(uname -m)"
$NOTARIZE || NAME="$NAME-trial"
DMG="$DIST/$NAME.dmg"
if $NOTARIZE; then
  ditto -c -k --keepParent "$APP" "$STAGE/shK4-IQ.zip"
  notarize "$STAGE/shK4-IQ.zip"
  xcrun stapler staple -q "$APP"
fi
ln -s /Applications "$STAGE/image/Applications"
hdiutil create -quiet -volname shK4-IQ -srcfolder "$STAGE/image" -format UDZO -ov "$DMG"
codesign --timestamp --sign "$SIGN_IDENTITY" "$DMG"
if $NOTARIZE; then
  notarize "$DMG"
  xcrun stapler staple -q "$DMG"
  spctl --assess --type open --context context:primary-signature "$DMG"
  spctl --assess --type execute "$APP"
fi
(cd "$DIST" && shasum -a 256 "$NAME.dmg" >"$NAME.dmg.sha256")
echo "== Ready: $DMG ($(du -h "$DMG" | cut -f1 | tr -d ' '))"
