#!/usr/bin/env bash
# Builds a macOS installer (.pkg) with the AU and VST3 of a SPECTRA plugin.
#
#   packaging/build_installer.sh             build a universal Release, then package it
#   packaging/build_installer.sh --no-build  package what's already in build-release
#   packaging/build_installer.sh --from DIR  package DIR/AU and DIR/VST3
#
# This folder and .github/workflows/installer.yml are identical in every SPECTRA
# repository: the name, IDs, version and description all come from CMakeLists.txt.
# See packaging/README.md.
#
# Optional signing and notarization, through environment variables:
#   SH_SIGN_APP="Developer ID Application: Your Name (TEAMID)"     signs the plug-ins
#   SH_SIGN_INSTALLER="Developer ID Installer: Your Name (TEAMID)" signs the .pkg
#   SH_NOTARY_PROFILE=<keychain profile>   notarizes and staples the .pkg
#     (create the profile once with: xcrun notarytool store-credentials <name>)
#   SH_NOTARY_KEYCHAIN=<path>              keychain holding that profile, if not the login one
# Without them you get an unsigned installer, for testing on your own Macs only.
set -euo pipefail

cd "$(dirname "$0")/.."
ROOT="$(pwd)"
BUILD_DIR="$ROOT/build-release"
OUT_DIR="$ROOT/dist"

die() { echo "error: $*" >&2; exit 1; }

# --- What to package, read from CMakeLists.txt ------------------------------
quoted() { sed -nE "s/^[[:space:]]*$1 \"([^\"]+)\".*/\1/p" CMakeLists.txt | head -n 1; }
bare()   { sed -nE "s/^[[:space:]]*$1 ([A-Za-z0-9]+).*/\1/p" CMakeLists.txt | head -n 1; }

TARGET="$(sed -nE 's/^[[:space:]]*juce_add_plugin\(([A-Za-z0-9_]+).*/\1/p' CMakeLists.txt | head -n 1)"
VERSION="$(sed -nE 's/^project\([A-Z_]+ VERSION ([0-9.]+).*/\1/p' CMakeLists.txt)"
MIN_OS="$(sed -nE 's/^set\(CMAKE_OSX_DEPLOYMENT_TARGET "([0-9.]+)".*/\1/p' CMakeLists.txt)"
NAME="$(quoted PRODUCT_NAME)"
ID_BASE="$(quoted BUNDLE_ID)"
TAGLINE="$(quoted DESCRIPTION)"
CODE="$(bare PLUGIN_CODE)"
MAKER="$(bare PLUGIN_MANUFACTURER_CODE)"
for v in TARGET VERSION MIN_OS NAME ID_BASE TAGLINE CODE MAKER; do
    [[ -n "${!v}" ]] || die "could not read $v from CMakeLists.txt"
done
PKG="$OUT_DIR/${NAME// /-}-$VERSION-macOS.pkg"

if [[ -n "${SH_NOTARY_PROFILE:-}" ]]; then
    [[ -n "${SH_SIGN_APP:-}" && -n "${SH_SIGN_INSTALLER:-}" ]] \
        || die "notarizing needs both SH_SIGN_APP and SH_SIGN_INSTALLER"
fi

# --- Build ------------------------------------------------------------------
ART="$BUILD_DIR/${TARGET}_artefacts/Release"
case "${1:-}" in
    "")
        CMAKE="$(command -v cmake || true)"
        [[ -z "$CMAKE" && -x /Applications/CMake.app/Contents/bin/cmake ]] && CMAKE=/Applications/CMake.app/Contents/bin/cmake
        [[ -n "$CMAKE" ]] || die "cmake not found (install it or CMake.app)"
        GEN=(-G Xcode)
        command -v ninja >/dev/null && GEN=(-G Ninja -DCMAKE_BUILD_TYPE=Release)
        # Universal (Apple silicon + Intel), no tests, no copying into your own plug-in folders.
        "$CMAKE" -S . -B "$BUILD_DIR" "${GEN[@]}" \
            -DCMAKE_OSX_ARCHITECTURES="arm64;x86_64" \
            -DSH_BUILD_TESTS=OFF -DSH_COPY_PLUGIN=OFF
        "$CMAKE" --build "$BUILD_DIR" --config Release --target "${TARGET}_AU" "${TARGET}_VST3"
        ;;
    --no-build) ;;
    --from) [[ -d "${2:-}" ]] || die "--from needs a folder"; ART="$2" ;;
    *) die "unknown option $1" ;;
esac

AU="$ART/AU/$NAME.component"
VST3="$ART/VST3/$NAME.vst3"
for b in "$AU" "$VST3"; do
    [[ -d "$b" ]] || die "missing $b"
    archs="$(lipo -archs "$b/Contents/MacOS/$NAME")"
    [[ "$archs" == *arm64* && "$archs" == *x86_64* ]] || die "$b is not universal ($archs)"
    built="$(plutil -extract CFBundleShortVersionString raw "$b/Contents/Info.plist")"
    [[ "$built" == "$VERSION" ]] || die "$b is version $built, CMakeLists.txt says $VERSION"
    # Both architectures must run on the macOS version the installer promises.
    minos="$(xcrun vtool -show-build "$b/Contents/MacOS/$NAME" | awk '$1 == "minos" { print $2 }' | sort -u | xargs)"
    [[ "$minos" == "$MIN_OS" ]] || die "$b needs macOS $minos, CMakeLists.txt says $MIN_OS"
done

WORK="$(mktemp -d)"
trap 'rm -rf "$WORK"' EXIT
mkdir -p "$WORK/au/root" "$WORK/vst3/root" "$WORK/pkgs" "$WORK/au/scripts" "$OUT_DIR"
cp -R "$AU" "$WORK/au/root/"
cp -R "$VST3" "$WORK/vst3/root/"
# Drop extended attributes, so the payload has no "._" AppleDouble files.
xattr -cr "$WORK/au/root" "$WORK/vst3/root"

# --- Sign the plug-ins ------------------------------------------------------
# Without an identity, an ad-hoc signature: arm64 won't load a plug-in without one.
SIGN=(--sign -)
[[ -n "${SH_SIGN_APP:-}" ]] && SIGN=(--options runtime --timestamp --sign "$SH_SIGN_APP")
for b in "$WORK/au/root/$NAME.component" "$WORK/vst3/root/$NAME.vst3"; do
    codesign --force "${SIGN[@]}" "$b"
    codesign --verify --strict --verbose=2 "$b"
done

# --- Component packages -----------------------------------------------------
# Refresh the Audio Unit cache after installing, so hosts see the new version.
cat > "$WORK/au/scripts/postinstall" <<'EOS'
#!/bin/sh
killall -9 AudioComponentRegistrar >/dev/null 2>&1 || true
exit 0
EOS
chmod +x "$WORK/au/scripts/postinstall"

# Keep the bundles where we put them, even if an older copy sits elsewhere.
component_pkg() {
    local kind=$1 location=$2 extra=("${@:3}")
    pkgbuild --analyze --root "$WORK/$kind/root" "$WORK/$kind/components.plist" >/dev/null
    plutil -replace 0.BundleIsRelocatable -bool NO "$WORK/$kind/components.plist"
    pkgbuild --root "$WORK/$kind/root" \
        --component-plist "$WORK/$kind/components.plist" \
        --identifier "$ID_BASE.$kind" --version "$VERSION" \
        --install-location "$location" ${extra[@]+"${extra[@]}"} \
        "$WORK/pkgs/$kind.pkg"
}
component_pkg au "/Library/Audio/Plug-Ins/Components" --scripts "$WORK/au/scripts"
component_pkg vst3 "/Library/Audio/Plug-Ins/VST3"

# --- Installer window -------------------------------------------------------
fill() {
    sed -e "s/@VERSION@/$VERSION/g" -e "s/@ID@/$ID_BASE/g" -e "s/@MIN_OS@/$MIN_OS/g" -e "s/@NAME@/$NAME/g" \
        -e "s/@TITLE@/${NAME/ / | }/g" -e "s/@TAGLINE@/${TAGLINE//&/\\&amp;}/g" "$1"
}
mkdir "$WORK/resources"
for f in welcome conclusion; do fill "packaging/resources/$f.html" > "$WORK/resources/$f.html"; done
# Only mention presets for plugins that have them.
[[ -f source/PresetManager.cpp ]] || sed -i '' '/Presets/d' "$WORK/resources/conclusion.html"
fill packaging/distribution.xml > "$WORK/distribution.xml"

SIGN_ARGS=()
[[ -n "${SH_SIGN_INSTALLER:-}" ]] && SIGN_ARGS=(--sign "$SH_SIGN_INSTALLER" --timestamp)
rm -f "$PKG"
productbuild --distribution "$WORK/distribution.xml" \
    --package-path "$WORK/pkgs" \
    --resources "$WORK/resources" \
    ${SIGN_ARGS[@]+"${SIGN_ARGS[@]}"} "$PKG"

# --- Notarize ---------------------------------------------------------------
if [[ -n "${SH_NOTARY_PROFILE:-}" ]]; then
    NOTARY=(--keychain-profile "$SH_NOTARY_PROFILE")
    [[ -n "${SH_NOTARY_KEYCHAIN:-}" ]] && NOTARY+=(--keychain "$SH_NOTARY_KEYCHAIN")
    xcrun notarytool submit "$PKG" "${NOTARY[@]}" --wait --timeout 30m \
        --output-format plist > "$WORK/notary.plist" || { cat "$WORK/notary.plist"; die "notarization request failed"; }
    status="$(plutil -extract status raw "$WORK/notary.plist")"
    if [[ "$status" != Accepted ]]; then
        # Apple's log names the file and the reason.
        xcrun notarytool log "$(plutil -extract id raw "$WORK/notary.plist")" "${NOTARY[@]}" || true
        die "Apple answered: $status"
    fi
    xcrun stapler staple "$PKG"
    spctl --assess --type install --verbose=2 "$PKG"
fi

# For CI: what was built.
if [[ -n "${GITHUB_OUTPUT:-}" ]]; then
    { echo "pkg=$PKG"; echo "version=$VERSION"; echo "name=$NAME"
      echo "code=$CODE"; echo "maker=$MAKER"; } >> "$GITHUB_OUTPUT"
fi
echo "Built $PKG"
