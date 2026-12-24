#!/bin/bash
# Builds, tests, bundles, signs and notarizes shK4-IQ, and makes a disk image.
# The deployment steps follow shDigital's script of the same name.
set -euo pipefail

usage() {
  cat <<'HELP'
  SIGN_IDENTITY='Developer ID Application: Name (TEAMID)' \
  NOTARY_PROFILE='profile-name' ./scripts/release-macos.sh [--no-notarize]

NOTARY_PROFILE is a login saved in the Keychain with
"xcrun notarytool store-credentials". Needs Xcode, CMake, Ninja and, from
Homebrew, qt, qtkeychain, onnxruntime and fftw. Run tools/build_deepfilter.sh
once beforehand.

  --no-notarize   Sign only and send nothing to Apple: a trial run.

The result is in dist/. It runs on the macOS version Homebrew's libraries were
built for, or later, on the same kind of processor as this Mac.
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
BREW="$(brew --prefix)"
[[ -f "$ROOT/deps/deepfilter/libdeepfilter.a" ]] || { echo 'Run tools/build_deepfilter.sh first.' >&2; exit 1; }

is_binary() { case "$(file -b "$1")" in *Mach-O*) ;; *) return 1 ;; esac; }
minimum_os() { otool -l "$1" | awk '/LC_BUILD_VERSION/ {f=1} f && /minos/ {print $2; exit}'; }
rpaths() { otool -l "$1" | sed -n 's/^[[:space:]]*path \(.*\) (offset [0-9]*)$/\1/p'; }
dependencies() { otool -L "$1" | sed -n 's/^[[:space:]]*\(.*\) (compatibility version .*$/\1/p'; }

echo '== Build and test'
TARGET="$(for f in "$BREW"/opt/{qtbase/lib/QtCore.framework/QtCore,qtmultimedia/lib/QtMultimedia.framework/QtMultimedia,qtkeychain/lib/libqt6keychain.1.dylib,onnxruntime/lib/libonnxruntime.1.dylib,fftw/lib/libfftw3f.3.dylib}; do
  minimum_os "$f"; done | sort -V | tail -1)"
cmake -S "$ROOT" -B "$BUILD" -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_PREFIX_PATH="$BREW" \
  -DCMAKE_OSX_DEPLOYMENT_TARGET="$TARGET" >/dev/null
for feature in ONNX:onnxruntime_DIR SPECBLEACH:FFTW3F_LIBRARY KEYCHAIN:Qt6Keychain_DIR; do
  if grep -q "^${feature#*:}:.*NOTFOUND" "$BUILD/CMakeCache.txt"; then echo "Missing: ${feature%%:*}" >&2; exit 1; fi
done
cmake --build "$BUILD"
ctest --test-dir "$BUILD" -j5 --output-on-failure

# Outside Documents, where Finder and cloud sync add attributes that break signing.
STAGE="$(mktemp -d /private/tmp/shk4iq-release.XXXXXX)"
trap 'rm -rf "$STAGE"' EXIT
APP="$STAGE/image/shK4-IQ.app"
MAIN="$APP/Contents/MacOS/shK4-IQ"
mkdir -p "$STAGE/image" "$STAGE/lib" "$DIST"
ditto --noextattr --norsrc --noqtn "$BUILD/shK4-IQ.app" "$APP"

echo '== Bundle the libraries'
# macdeployqt looks for frameworks in one directory, which has to be called
# "lib", and Homebrew spreads Qt over several.
for item in "$BREW"/opt/qt[a-z]*/lib/*.framework "$BREW"/opt/qt[a-z]*/lib/*.dylib; do
  [[ -e "$STAGE/lib/$(basename "$item")" ]] || ln -s "$item" "$STAGE/lib/"
done
while IFS= read -r p; do install_name_tool -delete_rpath "$p" "$MAIN"; done < <(rpaths "$MAIN")
install_name_tool -add_rpath "$STAGE/lib" "$MAIN"
while IFS= read -r d; do
  case "$d" in /*/Qt*.framework/*) install_name_tool -change "$d" "@rpath/${d#"${d%/Qt*.framework/*}"/}" "$MAIN" ;; esac
done < <(dependencies "$MAIN")
LOG="$DIST/deploy.log"
macdeployqt "$APP" -always-overwrite -no-codesign "-libpath=$STAGE/lib" -verbose=1 >"$LOG" 2>&1 || { cat "$LOG" >&2; exit 1; }
if grep -q '^ *ERROR:' "$LOG"; then cat "$LOG" >&2; exit 1; fi

# Parts of Qt this app never uses, and then whatever only they needed.
rm -rf "$APP"/Contents/PlugIns/{platforminputcontexts,imageformats/libqpdf.dylib,networkinformation/libqglib.dylib}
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

# The newest macOS that any of them needs.
TARGET="$(for f in "${BINARIES[@]}"; do minimum_os "$f"; done | sort -V | tail -1)"
/usr/libexec/PlistBuddy -c "Set :LSMinimumSystemVersion $TARGET" "$APP/Contents/Info.plist"

NOTICES="$APP/Contents/Resources/Notices"
mkdir -p "$NOTICES"
cp "$ROOT/LICENSE" "$NOTICES/shK4-IQ-LICENSE.txt"
cp "$ROOT/ACKNOWLEDGMENTS.md" "$NOTICES/"
for f in "$ROOT"/third_party/*/LICENSE "$ROOT"/third_party/*/COPYING; do
  if [[ -f "$f" ]]; then cp "$f" "$NOTICES/$(basename "$(dirname "$f")").txt"; fi
done
for f in "$ROOT"/deps/deepfilter/LICENSE*; do cp "$f" "$NOTICES/DeepFilterNet-$(basename "$f" .txt).txt"; done
for formula in $(brew deps --union qtbase qtmultimedia qtkeychain onnxruntime fftw) qtbase qtmultimedia qtkeychain onnxruntime fftw; do
  for f in "$BREW/opt/$formula"/{LICENSE,COPYING,LICENCE,COPYRIGHT}*; do
    if [[ -f "$f" ]]; then cp "$f" "$NOTICES/$formula-$(basename "$f")"; fi
  done
done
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
