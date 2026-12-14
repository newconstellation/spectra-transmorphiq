# SPECTRA | TRANSMORPHIQ

A four-band transient shaper and harmonic saturator. Each band shapes attack
and sustain, then saturates (Tape, Tube, Iron or Clip), on the full stereo
signal, the Mid, the Side, or Mid and Side with separate settings. A SPECTRA
plugin, built with JUCE 8 on the SPECTRA | HARMONIQ skeleton.

Status: early development. macOS (AU, VST3) first; AAX and Windows later.
The engineering spec is [docs/spec.md](docs/spec.md).

## Building (macOS)

Needs CMake 3.22+ and Xcode. JUCE and GoogleTest are fetched automatically.

```sh
cmake -S . -B build -G Xcode -DSH_COPY_PLUGIN=ON
cmake --build build --config Release
ctest --test-dir build -C Release
auval -v aufx Tmq1 Sptr
```

(Without Homebrew, CMake is `/Applications/CMake.app/Contents/bin/cmake`.
With Ninja, `-G Ninja -DCMAKE_BUILD_TYPE=Release` works too.)

With `SH_COPY_PLUGIN=ON` the AU and VST3 are copied into
`~/Library/Audio/Plug-Ins/` after each build. Unsigned development builds are
fine for local testing.

On Linux the DSP tests and the processor tests build too (with the X11,
FreeType, ALSA and GL development packages installed); CI runs on macOS.

## Installer (macOS)

```sh
packaging/build_installer.sh
```

Builds a universal (Apple silicon + Intel) Release and writes
`dist/SPECTRA-TRANSMORPHIQ-<version>-macOS.pkg`, which installs the AU and
VST3 into `/Library/Audio/Plug-Ins/`. The version comes from `project()` in
`CMakeLists.txt`. Raise it (at least the last number) for every build you
install for testing: macOS and DAWs cache Audio Units by version, and can keep
loading an older copy otherwise.

Signing and notarization are optional, through environment variables:

| Variable | What |
|---|---|
| `SH_SIGN_APP` | "Developer ID Application: …" identity, signs the plug-ins |
| `SH_SIGN_INSTALLER` | "Developer ID Installer: …" identity, signs the .pkg |
| `SH_NOTARY_PROFILE` | `notarytool` keychain profile, notarizes and staples the .pkg |

## Layout

| Path | What |
|---|---|
| `source/dsp/` | Plain C++ DSP core (no JUCE), unit tested |
| `source/` | JUCE plugin: parameters, processor, presets, editor |
| `source/ui/` | SPECTRA UI kit: theme, fonts, knobs and switches |
| `tests/` | GoogleTest suites for the DSP and the processor |
| `prototype/` | Python reference for the crossover, transient shaper and saturation curves, with plots |
| `docs/` | Spec |
| `packaging/` | macOS installer |
