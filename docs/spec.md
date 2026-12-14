# SPECTRA | TRANSMORPHIQ: v1 spec

A four-band transient shaper and harmonic saturator. Each band shapes attack
and sustain, then saturates, on the full stereo signal, the Mid, the Side, or
Mid and Side with separate settings. The full plan of record (reuse list,
lessons learned, GUI mapping, milestones, decisions) is the handoff doc; this
page is the short engineering summary the code is built against.

## Identity

| | |
|---|---|
| Product / plugin name | SPECTRA TRANSMORPHIQ |
| Company, manufacturer code | SPECTRA, `Sptr` |
| Plugin code | `Tmq1` (AU `aufx Tmq1 Sptr`) |
| Bundle ID | `com.spectra.transmorphiq` |
| VST3 categories | Fx, Dynamics, Distortion |
| Presets | `~/Library/Application Support/SPECTRA/SPECTRA TRANSMORPHIQ/Presets/*.tmpreset` |
| Formats, v1 | macOS AU + VST3 (universal), Standalone for development |

## Signal flow

1. Input gain, encode to Mid/Side.
2. Upsample once (1x / 2x / 4x). Two FIR designs (JUCE max quality and
   standard), picked from the Oversample switch's right-click menu, until the
   listening test decides.
3. Crossover: three Linkwitz-Riley 24 dB/oct splits (TPT SVFs) in a chain,
   with 2nd-order allpasses on the lower bands so every band carries the same
   phase. The neutral sum is an allpass (flat magnitude). Crossovers glide
   to new settings in octaves (20 ms), retuning every sample, and stay in
   order at least 1.26x (about 1/3 octave) apart.
4. Per band, in the order set by `order` (default Transient → Saturation):
   - transient shaper on the band's channel (ST, M, S, or M|S with separate
     Mid and Side Attack/Sustain);
   - saturator (Tape, Tube, Iron, Clip) with Drive, ADAA, auto-gain,
     Parallel or Harmonics-only blend, and Sat Mix;
   - band trim.
5. Sum, DC block, downsample, decode M/S, width.
6. Global Mix against the latency-matched dry path, output trim, bypass dip
   (BypassSwitch: fade out, mute while the processing settles, fade in).
   The Mix's dry side passes the crossover's allpass (AP(xo1)·AP(xo2)·AP(xo3)),
   so wet and dry blend in phase; without it, a 50% Mix would null at every
   crossover, where the allpass is at −180°. The bypass dry side stays the
   plain delayed input.

Every parallel path (dry, per band) carries the same latency. Oversampling is
not automatable; its latency (and lookahead's, when on) is reported.

## Transient shaper

Two peak followers on the rectified band signal (optionally linked across
L/R or M/S):

| Follower | Attack | Release |
|---|---|---|
| fast | 0.1 ms | 10 ms |
| slow | 20 ms | 100 ms |

`d = fast_dB − slow_dB`. Attack gain = `atk × max(0, d)`, Sustain gain =
`sus × max(0, −d)`, each clamped to ±15 dB, summed, smoothed (0.5 ms) and
applied as a VCA. Because it works on a dB difference, the gain curve does not
depend on input level (prototype: identical within 0.001 dB over ±20 dB).
Speed scales all four time constants ×0.5 to ×2. Optional lookahead 0 to 5 ms.

Seen in the prototype: on a kick the fast follower's 10 ms release ripples
with the 50 Hz body, so the sustain gain wobbles about ±1 dB on the low band.
The C++ will either default the low band to a slower Speed or smooth the
follower; decide in the Transient shaper PR with a test for it.

## Saturation

Drive −30 to +24 dB, skewed so half travel is −6 dB. Target on a −12 dBFS
sine: under 1% THD at half travel, about 3% at 70%, heavy only in the top
third.

The prototype (static curves, `prototype/plots/thd_vs_drive.png`) shows that
HARMONIQ's Tube (static bias 0.25) and Iron (`sign·(1 − e^−|x|)`) miss the
half-travel target (1.5% and 1.1%), because their distortion only grows
linearly with level. Proposed for TRANSMORPHIQ, both scaling with level
squared, both under target:

| Character | Curve | THD at 50% / 70% / 85% travel |
|---|---|---|
| Tape | HARMONIQ's `x / (1 + |x|^2.5)^0.4`, hysteresis, self-erasure | 0.06% / 1.6% / 12% |
| Tube | biased tanh, bias `0.05 + 0.35·e²` (drops the 0.25 static part) | 0.37% / 3.3% / 25% |
| Iron | `tanh`, plus HARMONIQ's low-frequency flux emphasis and hysteresis | 0.13% / 1.8% / 11% |
| Clip | new: linear to −6 dBFS, quadratic knee, hard ceiling at 0 dBFS, ADAA | 0% / 0% / 9.9% |

These are proposals to confirm by ear in the Saturation PR. Tape's head bump
is not ported (it would stack across bands). Self-erasure stays per band.

Clip, for `k = 0.5`, `c = 1`:
`y = x` for `|x| < k`; `y = sign(x)·(|x| − (|x| − k)² / (4(c − k)))` up to
`|x| = 2c − k`; `y = sign(x)·c` above. Its antiderivative is piecewise
polynomial, so ADAA is exact and cheap.

Asymmetry (`asym`, per band, −100 to +100 %, default 0, added by J on
2026-12-14): biases whichever character is selected toward even (2nd, +) or
odd (3rd, −) harmonics, so 2nd on the lows and 3rd on the highs is one move.
It is not a fifth character. Built in the Saturation PR: + adds a DC bias
before the curve (removed after, normalised to unity small-signal slope, like
Tube's), − reduces any bias the character has and leans on its odd knee. At 0
every character sounds as specified above.

Auto-gain (on by default) compensates the drive so Drive changes colour, not
loudness: within 1 dB RMS across the range.

## Parameters

IDs are permanent from the first build J tests. Band prefixes `b1` (Low),
`b2` (Low Mid), `b3` (High Mid), `b4` (High).

Per band: `on`, `mode` (ST/M/S/M|S), `atk`, `sus`, `satk`, `ssus`, `speed`,
`drive`, `char`, `asym`, `blend`, `satmix`, `trim`.

Global: `in_gain`, `xo1`, `xo2`, `xo3`, `order`, `link`, `lookahead`,
`autogain`, `drive_all`, `mix`, `out_gain`, `width`, `os`, `bypass`.

Ranges and defaults are in `source/Parameters.cpp` and the handoff doc.
`drive_all` is the drawer's "Drive all" offset (−12 to +12 dB, default 0),
added to every band's drive.

## Milestones

One PR each, green on macOS CI (build, ctest, auval, pluginval):
Skeleton (with this spec and the prototype) → Crossover → Transient shaper →
Saturation → HTML mockup → Editor → CPU → Mac build and install → signed
installer → demo. Transient-driven saturation follows the initial build.
