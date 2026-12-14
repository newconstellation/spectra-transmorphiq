#!/usr/bin/env bash
# Builds a macOS installer (.pkg) for SPECTRA TRANSMORPHIQ with the AU and VST3.
#
#   packaging/build_installer.sh            # build universal Release + package
#   packaging/build_installer.sh --no-build # package what's already in build-release
#
# Optional signing and notarization, through environment variables:
#   SH_SIGN_APP="Developer ID Application: Your Name (TEAMID)"   signs the plug-ins
#   SH_SIGN_INSTALLER="Developer ID Installer: Your Name (TEAMID)" signs the .pkg
#   SH_NOTARY_PROFILE=<keychain profile>   notarizes and staples the .pkg
#     (create the profile once with: xcrun notarytool store-credentials <name>)
# Without them you get an unsigned installer, fine for your own Macs; others
# will see a Gatekeeper warning and need to right-click > Open.
set -euo pipefail

cd "$(dirname "$0")/.."
ROOT="$(pwd)"
BUILD_DIR="$ROOT/build-release"
OUT_DIR="$ROOT/dist"
NAME="SPECTRA TRANSMORPHIQ"
ID_BASE="com.spectra.transmorphiq"
VERSION="$(sed -nE 's/^project\(SPECTRA_TRANSMORPHIQ VERSION ([0-9.]+).*/\1/p' CMakeLists.txt)"

CMAKE="$(command -v cmake || true)"
[[ -z "$CMAKE" && -x /Applications/CMake.app/Contents/bin/cmake ]] && CMAKE=/Applications/CMake.app/Contents/bin/cmake
[[ -z "$CMAKE" ]] && { echo "cmake not found (install it or CMake.app)"; exit 1; }

if [[ "${1:-}" != "--no-build" ]]; then
    GEN=(-G Xcode)
    command -v ninja >/dev/null && GEN=(-G Ninja -DCMAKE_BUILD_TYPE=Release)
    # Universal (Apple silicon + Intel), no tests, no copying into your own plug-in folders.
    "$CMAKE" -S . -B "$BUILD_DIR" "${GEN[@]}" \
        -DCMAKE_OSX_ARCHITECTURES="arm64;x86_64" \
        -DSH_BUILD_TESTS=OFF -DSH_COPY_PLUGIN=OFF
    "$CMAKE" --build "$BUILD_DIR" --config Release --target SpectraTransmorphiq_AU SpectraTransmorphiq_VST3
fi

ART="$BUILD_DIR/SpectraTransmorphiq_artefacts/Release"
AU="$ART/AU/$NAME.component"
VST3="$ART/VST3/$NAME.vst3"
for b in "$AU" "$VST3"; do [[ -d "$b" ]] || { echo "missing $b"; exit 1; }; done

WORK="$(mktemp -d)"
trap 'rm -rf "$WORK"' EXIT
mkdir -p "$WORK/au/root" "$WORK/vst3/root" "$WORK/pkgs" "$WORK/au/scripts" "$OUT_DIR"
cp -R "$AU" "$WORK/au/root/"
cp -R "$VST3" "$WORK/vst3/root/"
# Drop extended attributes, so the payload has no "._" AppleDouble files.
xattr -cr "$WORK/au/root" "$WORK/vst3/root"

if [[ -n "${SH_SIGN_APP:-}" ]]; then
    for b in "$WORK/au/root/$NAME.component" "$WORK/vst3/root/$NAME.vst3"; do
        codesign --force --deep --options runtime --timestamp --sign "$SH_SIGN_APP" "$b"
    done
else
    # Ad-hoc signature: needed for arm64 to load at all.
    for b in "$WORK/au/root/$NAME.component" "$WORK/vst3/root/$NAME.vst3"; do
        codesign --force --deep --sign - "$b"
    done
fi

# Refresh the Audio Unit cache after installing, so hosts see the new version.
cat > "$WORK/au/scripts/postinstall" <<'EOF'
#!/bin/sh
killall -9 AudioComponentRegistrar >/dev/null 2>&1 || true
exit 0
EOF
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

sed -e "s/@VERSION@/$VERSION/g" -e "s/@ID@/$ID_BASE/g" packaging/distribution.xml > "$WORK/distribution.xml"

PKG="$OUT_DIR/SPECTRA-TRANSMORPHIQ-$VERSION-macOS.pkg"
SIGN_ARGS=()
[[ -n "${SH_SIGN_INSTALLER:-}" ]] && SIGN_ARGS=(--sign "$SH_SIGN_INSTALLER" --timestamp)
productbuild --distribution "$WORK/distribution.xml" \
    --package-path "$WORK/pkgs" \
    --resources packaging/resources \
    ${SIGN_ARGS[@]+"${SIGN_ARGS[@]}"} "$PKG"

if [[ -n "${SH_NOTARY_PROFILE:-}" ]]; then
    [[ -n "${SH_SIGN_INSTALLER:-}" ]] || { echo "notarizing needs SH_SIGN_INSTALLER"; exit 1; }
    xcrun notarytool submit "$PKG" --keychain-profile "$SH_NOTARY_PROFILE" --wait
    xcrun stapler staple "$PKG"
fi

echo "Built $PKG"
