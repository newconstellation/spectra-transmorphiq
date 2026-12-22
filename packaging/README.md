# macOS installer

This folder and `.github/workflows/installer.yml` are identical in every SPECTRA
repository. Everything plugin-specific (name, IDs, version, description) is read
from `CMakeLists.txt`. When you change something here, copy it to the others.

## What CI does

| When | Result |
|---|---|
| Pull request | Unsigned installer, test-installed and checked with `auval` |
| Merge to `main` | Signed, notarized installer, under Artifacts on the run's page |
| Tag `v<version>`, e.g. `v0.2.2` | The same, attached to a GitHub Release |

The tag must match the version in `CMakeLists.txt`. Without the `MACOS_SIGNING`
secret, installers come out unsigned and a tag does not make a release. Release
files in a public repository can be downloaded by anyone.

## Setting up signing (once)

1. In Keychain Access > My Certificates, select both **Developer ID Application**
   and **Developer ID Installer**, then File > Export Items, as a `.p12`.
2. At account.apple.com > Sign-In and Security, make an **App-Specific Password**.
3. Run this with the `.p12` and the repositories. It asks for the passwords,
   checks them with Apple and saves the `MACOS_SIGNING` secret in each one:

   ```sh
   packaging/make_signing_secret.sh ~/Desktop/spectra-signing.p12 \
       newconstellation/spectra-harmoniq newconstellation/spectra-transmorphiq \
       newconstellation/spectradynamiq
   ```

   (It uses the `gh` command. Without repositories it copies the value to the
   clipboard, to paste under Settings > Secrets and variables > Actions.)
4. Delete the `.p12`.

## Adding a plugin

1. Copy `packaging/` and `.github/workflows/installer.yml` to its repository.
2. In its `build-macos.yml`, copy over the `tags` trigger, the "Hand the plugins
   to the installer job" steps and the `installer` job (change the artefacts path).
3. Run `make_signing_secret.sh` for it.

## By hand on a Mac

`packaging/build_installer.sh` builds and writes `dist/<NAME>-<version>-macOS.pkg`.
The variables for signing are listed at the top of the script.
