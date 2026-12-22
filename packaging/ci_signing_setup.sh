#!/usr/bin/env bash
# CI only: unpacks the MACOS_SIGNING secret (see make_signing_secret.sh) into a
# temporary keychain and tells build_installer.sh to sign and notarize with it.
# Without the secret it does nothing, and the installer comes out unsigned.
set -euo pipefail

if [[ -z "${MACOS_SIGNING:-}" ]]; then
    echo "::notice::No MACOS_SIGNING secret here, building an unsigned installer."
    echo "signed=false" >> "$GITHUB_OUTPUT"
    exit 0
fi

BLOB="$(printf %s "$MACOS_SIGNING" | tr -d '[:space:]' | base64 --decode)"
get() { sed -n "s/^$1=//p" <<< "$BLOB" | base64 --decode; }
P12_PASSWORD="$(get P12_PASSWORD)"; echo "::add-mask::$P12_PASSWORD"
APP_PASSWORD="$(get APP_PASSWORD)"; echo "::add-mask::$APP_PASSWORD"
APPLE_ID="$(get APPLE_ID)";         echo "::add-mask::$APPLE_ID"
TEAM_ID="$(get TEAM_ID)"

KC="$RUNNER_TEMP/spectra-signing.keychain-db"
KC_PASSWORD="$(uuidgen)"
P12="$RUNNER_TEMP/spectra-signing.p12"
trap 'rm -f "$P12"' EXIT
get P12 > "$P12"

security create-keychain -p "$KC_PASSWORD" "$KC"
security set-keychain-settings -lut 7200 "$KC"
security unlock-keychain -p "$KC_PASSWORD" "$KC"
security import "$P12" -k "$KC" -P "$P12_PASSWORD" -f pkcs12 \
    -T /usr/bin/codesign -T /usr/bin/productbuild
# Apple's Developer ID intermediates, in case the export or the runner lacks them.
for ca in DeveloperIDCA DeveloperIDG2CA; do
    curl -fsSL -o "$RUNNER_TEMP/$ca.cer" "https://www.apple.com/certificateauthority/$ca.cer"
    security import "$RUNNER_TEMP/$ca.cer" -k "$KC" || true
done
security set-key-partition-list -S apple-tool:,apple: -s -k "$KC_PASSWORD" "$KC" >/dev/null
security list-keychains -d user -s "$KC" login.keychain-db

identity() { security find-identity -v "$KC" | sed -nE "s/.*\"(Developer ID $1: [^\"]+)\".*/\1/p" | head -n 1; }
APP="$(identity Application)"
INST="$(identity Installer)"
[[ -n "$APP" ]]  || { echo "::error::The .p12 has no valid Developer ID Application certificate with its key."; exit 1; }
[[ -n "$INST" ]] || { echo "::error::The .p12 has no valid Developer ID Installer certificate with its key."; exit 1; }

xcrun notarytool store-credentials spectra-ci --keychain "$KC" \
    --apple-id "$APPLE_ID" --team-id "$TEAM_ID" --password "$APP_PASSWORD"

{
    echo "SH_SIGN_APP=$APP"
    echo "SH_SIGN_INSTALLER=$INST"
    echo "SH_NOTARY_PROFILE=spectra-ci"
    echo "SH_NOTARY_KEYCHAIN=$KC"
} >> "$GITHUB_ENV"
echo "signed=true" >> "$GITHUB_OUTPUT"
