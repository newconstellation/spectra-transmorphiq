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

Three peak followers on the rectified band signal (linked across Mid and
Side by default; Mid-only and Side-only bands detect on their own channel):

| Follower | Attack | Release | Finds |
|---|---|---|---|
| fast | 0.1 ms | 10 ms | the level now |
| slow | 20 ms | 100 ms | onsets (it lags rises) |
| long | 0.1 ms | 500 ms | tails (it lags falls) |

Attack gain = `atk × max(0, fast_dB − slow_dB)`, Sustain gain =
`sus × max(0, long_dB − fast_dB)`, each clamped to ±15 dB, summed, smoothed
(0.5 ms) and applied as a VCA. Because it works on dB differences, the gain
curve does not depend on input level (identical within 0.05 dB over ±20 dB).
Speed scales every time constant ×0.5 to ×2.

Why a third follower: a follower only sees a tail as falling if the tail
decays faster than the follower releases. A kick's body (about 180 ms)
outlasts the slow follower's 100 ms, so against it Sustain +100% moved the
kick's tail only about 2 dB. Against the 500 ms follower it is about 12 dB
at 250 ms.

Peak window: the followers read the rectified signal's maximum over the
last half period of the band's lowest frequency (30 Hz for the low band,
the crossover below it for the others). Without it the fast follower
rippled with each half cycle of a 50 Hz body, and the gain wobbled by
several dB; with it a steady 50 Hz tone holds the gain within 0.001 dB.
Rises still reach the followers at once.

Lookahead (0 to 5 ms): while it is on, every band's audio waits a fixed
5 ms, reported as latency, and the detectors read (5 ms − lookahead)
earlier. Moving the lookahead time changes neither the latency nor the
audio path. Off, it adds nothing.

In M|S split, `satk`/`ssus` drive the Side; in the other modes the Side
follows the Mid amounts. Per-band gain is exposed for the gain-change meters.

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

### As built (Saturation PR)

THD on a −12 dBFS 1 kHz sine at 2x, the real saturator with its layers
(`AnalogSaturatorTests`), at 50 / 70 / 85 % travel: Tape 0.38 / 2.5 / 12 %,
Tube 0.37 / 3.1 / 22 %, Iron 0.20 / 2.1 / 11 %, Clip 0.00 / 0.00 / 9.9 %.
In the full plugin at the default drive: 0.19 / 0.16 / 0.07 / 0.00 %.

- Drive in, divide out: each band's saturator sees band × drive and its
  output is divided by the drive again, so small signals keep unity gain.
  `drive_all` adds to every band's drive.
- Auto-gain on: a slow (300 ms) RMS match of the saturated band to the clean
  band, limited to ±12 dB. Off: the drive gain stays in (louder as it is
  pushed, quieter below 0 dB), as on hardware.
- Blend Parallel: Sat Mix crossfades the band from clean to saturated.
  Blend Harmonics: the clean band stays as it is and Sat Mix adds only the
  distortion products, i.e. the residual (saturated − clean) less its part in
  phase with the clean band (a running least-squares projection, 50 ms), so
  the band's own level and dynamics are not squashed.
- Stereo bands saturate Left and Right; M|S bands Mid and Side; Mid or Side
  bands only that channel. Off bands pass clean, with the same latency.
- Asymmetry: + adds a level-dependent bias, a·(0.05 + 0.45·e²), before any
  curve (normalised to unity slope); − scales the character's own bias by
  (1 + a) and drives the curve up to +3 dB harder (divided out after). The
  bias's DC is removed by a 3 Hz DC blocker on the residual only.
- Character and Stereo↔M/S changes crossfade over 10 ms between two
  saturator instances; drive, asymmetry, Sat Mix, blend and auto-gain glide
  (20 ms). The Order switch dips the band sum (5 ms out, switch, 5 ms in):
  crossfading would need both orders running with their own state.
- Latency: the ADAA half-sample plus `LatencyPad` give 2 samples at 1x and
  1 at 2x/4x, on every band. At 1x the pad is two Thiran allpasses, so the
  Mix's dry side runs the same chain in place of its last 2 samples of delay
  (in phase up to 18 kHz). Reported latency is now 2 (1x), 50/61 (max
  quality 2x/4x) and 32/39 (standard).

### Anti-alias modes (prototype, for A/B listening)

`aa` (Anti-alias, not automatable, default ADAA): Off, ADAA (first order, as
built above) or ADAA 2 (second order: the curve's second antiderivative, a
triangle-weighted average over the last three inputs, plus second-order ADAA
on Tape's and Iron's hysteresis clamp, which first-order ADAA left aliasing).
Every mode pads to the same latency (`LatencyPad`), so switching never moves
the plugin's latency. Results and reading: docs/adaa-measurements.md
(`tm_alias`). Default ADAA 2 since v0.0.9: J's listening test (2026-12-17) found 2x + ADAA 2 noticeably more open and wide in the top end.

## CPU

`tm_bench` (tests/ProcessorBench.cpp, built with the plugin, not run by
ctest) renders 20 s of programme-like audio through set scenarios and prints
ms per second of audio. macOS CI runs it as an informational step. Pass an
output path to dump the audio, so two builds can be compared sample for
sample (`cmp`).

What keeps it down:
- The crossover runs Mid and Side as two lanes of one SIMD register
  (`Crossover4Pair`), and each split's first Butterworth stage is shared by
  its low and high sides.
- The transient shaper's followers always run (so an amount turned up starts
  from the real envelope), but the dB maths and gain only run when an amount
  is set or a gain is still settling.
- A band's saturator at Sat Mix 0 (or off) only pads the clean band. Its
  harmonics projection and auto-gain meter run only while they are heard,
  its smoothers are skipped once settled, and the ADAA reuses the previous
  sample's antiderivative when the curve has not moved.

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

## Editor (v0.1.0)

Built from the approved HTML mockup (`tools/measure_layout.js` measures it in Chromium, `tools/gen_layout.py` writes `source/ui/LayoutData.h`), drawn at 1280 x 866 and scaled (half to 1.5x, fixed aspect).

- **Display**: the output spectrum (FFT of the mono sum, +3 dB/oct tilt) split into the four band regions. Each region scrolls 1.25 s of its band's real transient gain: the engine keeps, per band and channel, the gain furthest from 0 over each 2 ms step (`BandEngine::TraceFrame`), and the processor hands them to the editor in a lock-free ring (`traceValue`). Drag a crossover line or a region (both edges), Shift for fine, double-click a line to reset.
- **Gain meters**: the largest gain over the last 60 ms from the same trace; Mid and Side side by side in M|S.
- **Character Scope**: the focused band's live peak where it enters the saturator (`takeSaturatorInputPeak`, before the drive). The curve and the H2..H9 bars come from running a real `AnalogSaturator` (character, drive + Drive All, asymmetry; no anti-aliasing) on a sine at the band's centre frequency and live level until its followers settle, so Tube's level-dependent bias, Tape's loop and Iron's lows-first core show as they sound. Recomputed only when the settings change or the level moves by 0.25 dB.
- **Anti-alias**: shown as a tag beside the Oversample switch; it and the oversampling filter are set from the menu (click the tag, or right-click Oversample). Anti-alias is a session setting like Oversampling: presets and A/B leave it alone.
- **Factory presets**: the mockup's seven (Drums: Punch & Glue, Kick Snap, Fat Snare, Room Tamer; Mix Bus: Gentle Colour; Master: Open Transients; Utility: Init). A new instance still starts at Init.
