#!/usr/bin/env bash
# Run once on your Mac. Packs the signing certificates and the notarization
# login into one value, and saves it as the MACOS_SIGNING secret of each GitHub
# repository you name. Without any, it goes on the clipboard to paste there.
#
#   packaging/make_signing_secret.sh ~/Desktop/spectra-signing.p12 owner/repo ...
#
# The .p12 comes from Keychain Access: select both the "Developer ID Application"
# and the "Developer ID Installer" certificates, File > Export Items.
# The passwords go to Apple (to check them) and, encrypted, to GitHub. Nothing
# is written to disk.
set -euo pipefail

P12="${1:-}"
[[ -f "$P12" ]] || { echo "usage: $0 <certificates.p12> [owner/repo ...]"; exit 1; }
shift

read -rsp "Password you gave the .p12: " P12_PASSWORD; echo
read -rp  "Apple ID (email) of the developer account: " APPLE_ID
read -rp  "Team ID (10 characters): " TEAM_ID
read -rsp "App-specific password (from account.apple.com): " APP_PASSWORD; echo

# Check the login with Apple before it goes to GitHub.
xcrun notarytool history --apple-id "$APPLE_ID" --team-id "$TEAM_ID" --password "$APP_PASSWORD" >/dev/null \
    || { echo "Apple refused that Apple ID, team ID or app-specific password."; exit 1; }

enc() { base64 | tr -d '\n'; }
BLOB="$({
    echo "P12=$(enc < "$P12")"
    echo "P12_PASSWORD=$(printf %s "$P12_PASSWORD" | enc)"
    echo "APPLE_ID=$(printf %s "$APPLE_ID" | enc)"
    echo "TEAM_ID=$(printf %s "$TEAM_ID" | enc)"
    echo "APP_PASSWORD=$(printf %s "$APP_PASSWORD" | enc)"
} | enc)"

if [[ $# -gt 0 ]]; then
    for repo in "$@"; do printf %s "$BLOB" | gh secret set MACOS_SIGNING --repo "$repo"; done
else
    printf %s "$BLOB" | pbcopy
    echo "Copied. Paste it as the MACOS_SIGNING secret in each repository"
    echo "(Settings > Secrets and variables > Actions)."
fi
echo "Done. You can delete $P12 now."
