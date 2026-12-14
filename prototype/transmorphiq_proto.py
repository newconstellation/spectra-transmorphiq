"""
SPECTRA | TRANSMORPHIQ: reference prototype for the core maths.

Three parts, each written plainly so it can be plotted and checked before the
C++ is written (see docs/spec.md):

1. Crossover. Four bands from three Linkwitz-Riley 4th-order splits built
   from TPT state-variable filters, with allpass compensation on the lower
   bands so the neutral sum is an allpass (flat magnitude).
2. Transient shaper. Level-independent differential envelope: Attack acts
   on (fast - slow) in dB, Sustain on (long - fast) in dB, with a peak window so
   low tones do not ripple. Mirrors source/dsp/TransientShaper.h.
3. Saturation. THD versus Drive for the four characters (Tape, Tube, Iron
   from SPECTRA | HARMONIQ's AnalogSaturator, plus the new Clip) on a
   -12 dBFS sine, with the Drive knob's skewed travel marked.

Run:  python3 prototype/transmorphiq_proto.py   (writes PNGs into prototype/plots/)
Exits non-zero if a checked target fails.
"""

from __future__ import annotations

import math
import os
import sys

import numpy as np

import matplotlib

matplotlib.use("Agg")
import matplotlib.pyplot as plt  # noqa: E402

FS = 48000.0
HERE = os.path.dirname(os.path.abspath(__file__))
PLOTS = os.path.join(HERE, "plots")
SQRT2 = math.sqrt(2.0)

failures: list[str] = []


def check(ok: bool, what: str) -> None:
    print(("PASS  " if ok else "FAIL  ") + what)
    if not ok:
        failures.append(what)


# ---------------------------------------------------------------------------
# 1. Crossover
# ---------------------------------------------------------------------------


class Svf:
    """TPT state-variable filter (Zavalishin), as in source/dsp/Svf.h.

    Returns (low-pass, raw band-pass, high-pass) for one input sample.
    Butterworth when k = sqrt(2) (Q = 0.7071)."""

    def __init__(self, freq: float, fs: float = FS, k: float = SQRT2):
        self.k = k
        self.set_freq(freq, fs)
        self.ic1 = self.ic2 = 0.0

    def set_freq(self, freq: float, fs: float = FS) -> None:
        g = math.tan(math.pi * min(freq, 0.49 * fs) / fs)
        self.g = g
        self.a1 = 1.0 / (1.0 + g * (g + self.k))
        self.a2 = g * self.a1
        self.a3 = g * self.a2

    def tick(self, x: float) -> tuple[float, float, float]:
        v3 = x - self.ic2
        v1 = self.a1 * self.ic1 + self.a2 * v3
        v2 = self.ic2 + self.a2 * self.ic1 + self.a3 * v3
        self.ic1 = 2.0 * v1 - self.ic1
        self.ic2 = 2.0 * v2 - self.ic2
        hp = x - self.k * v1 - v2
        return v2, v1, hp


class LR4Split:
    """One Linkwitz-Riley 24 dB/oct split: LP = BW2_lp^2, HP = BW2_hp^2.

    LP + HP is the 2nd-order allpass (s^2 - sqrt2 s + 1)/(s^2 + sqrt2 s + 1).
    Squaring the Butterworth pair puts both outputs in phase at every
    frequency, so they sum to that allpass with no polarity flip."""

    def __init__(self, freq: float):
        self.lp = [Svf(freq), Svf(freq)]
        self.hp = [Svf(freq), Svf(freq)]

    def set_freq(self, freq: float) -> None:
        for f in self.lp + self.hp:
            f.set_freq(freq)

    def tick(self, x: float) -> tuple[float, float]:
        lo = self.lp[1].tick(self.lp[0].tick(x)[0])[0]
        hi = self.hp[1].tick(self.hp[0].tick(x)[2])[2]
        return lo, hi


class Allpass2:
    """The LR4 sum as one SVF: AP = x - 2k * v1 (k = sqrt2)."""

    def __init__(self, freq: float):
        self.f = Svf(freq)

    def set_freq(self, freq: float) -> None:
        self.f.set_freq(freq)

    def tick(self, x: float) -> float:
        _, bp, _ = self.f.tick(x)
        return x - 2.0 * self.f.k * bp


class Crossover4:
    """Input -> split1 -> [band1, rest] -> split2 -> [band2, rest] -> split3.

    band1 passes allpasses at xo2 and xo3, band2 one at xo3, so every band
    carries the same phase and the neutral sum is AP(xo1)*AP(xo2)*AP(xo3)."""

    def __init__(self, xo: tuple[float, float, float]):
        self.splits = [LR4Split(f) for f in xo]
        self.ap_b1 = [Allpass2(xo[1]), Allpass2(xo[2])]
        self.ap_b2 = Allpass2(xo[2])

    def set_freqs(self, xo) -> None:
        for s, f in zip(self.splits, xo):
            s.set_freq(f)
        self.ap_b1[0].set_freq(xo[1])
        self.ap_b1[1].set_freq(xo[2])
        self.ap_b2.set_freq(xo[2])

    def tick(self, x: float) -> tuple[float, float, float, float]:
        b1, rest = self.splits[0].tick(x)
        b2, rest = self.splits[1].tick(rest)
        b3, b4 = self.splits[2].tick(rest)
        b1 = self.ap_b1[1].tick(self.ap_b1[0].tick(b1))
        b2 = self.ap_b2.tick(b2)
        return b1, b2, b3, b4


def crossover_part() -> None:
    xo = (120.0, 1000.0, 6000.0)
    n = 1 << 15
    xover = Crossover4(xo)
    bands = np.zeros((4, n))
    for i in range(n):
        out = xover.tick(1.0 if i == 0 else 0.0)
        bands[:, i] = out
    spectra = np.fft.rfft(bands, axis=1)
    freqs = np.fft.rfftfreq(n, 1.0 / FS)
    total = spectra.sum(axis=0)
    sum_db = 20.0 * np.log10(np.abs(total[1:]))
    dev = float(np.max(np.abs(sum_db[freqs[1:] <= 20000.0])))
    check(dev <= 0.1, f"crossover neutral sum flat within +-0.1 dB, 20 Hz..20 kHz (max {dev:.2e} dB)")

    # Each band against the analog LR4 shape at its crossover: -6 dB there.
    for idx, f in enumerate(xo):
        k = int(round(f * n / FS))
        lo_db = 20 * math.log10(abs(spectra[idx, k]))
        hi_db = 20 * math.log10(abs(spectra[idx + 1, k]))
        check(abs(lo_db + 6.02) < 0.2 and abs(hi_db + 6.02) < 0.2,
              f"bands {idx + 1}/{idx + 2} cross at -6 dB at {f:.0f} Hz ({lo_db:.2f} / {hi_db:.2f} dB)")

    # Swept crossover: moving xo1 smoothly while noise plays must leave the
    # sum an allpass, so its spectrum stays near the input's. Here we just
    # check the per-sample retune is click free by comparing the sum against a
    # fixed-allpass reference energy.
    rng = np.random.default_rng(1)
    m = 24000
    noise = rng.standard_normal(m) * 0.1
    swept = Crossover4(xo)
    out_sum = np.zeros(m)
    for i in range(m):
        f1 = 120.0 * (2.0 ** (3.0 * i / m))   # 120 Hz -> 960 Hz over 0.5 s
        swept.set_freqs((f1, 1000.0 if f1 < 1000 else f1 * 1.05, 6000.0))
        out_sum[i] = sum(swept.tick(noise[i]))
    ratio_db = 10 * math.log10(np.mean(out_sum ** 2) / np.mean(noise ** 2))
    check(abs(ratio_db) < 0.2, f"sum keeps its level while xo1 sweeps per sample ({ratio_db:+.3f} dB)")

    fig, ax = plt.subplots(figsize=(9, 4.5))
    names = ["LO", "LM", "HM", "HI"]
    colours = ["#4fa9ff", "#9fe3ff", "#e39a5c", "#ff4a3d"]
    for b in range(4):
        ax.semilogx(freqs[1:], 20 * np.log10(np.abs(spectra[b, 1:]) + 1e-12), color=colours[b], label=names[b])
    ax.semilogx(freqs[1:], sum_db, color="black", lw=2, label="sum")
    for f in xo:
        ax.axvline(f, color="grey", lw=0.6, ls=":")
    ax.set_xlim(20, 20000)
    ax.set_ylim(-48, 6)
    ax.set_xlabel("Hz")
    ax.set_ylabel("dB")
    ax.set_title(f"LR4 crossover at 120 Hz / 1 kHz / 6 kHz: sum deviation {dev:.1e} dB")
    ax.grid(True, which="both", alpha=0.3)
    ax.legend(loc="lower center", ncol=5)
    fig.tight_layout()
    fig.savefig(os.path.join(PLOTS, "crossover_sum.png"), dpi=110)
    plt.close(fig)


# ---------------------------------------------------------------------------
# 2. Transient shaper
# ---------------------------------------------------------------------------

MAX_DB = 15.0


def coeff(ms: float, fs: float = FS) -> float:
    return math.exp(-1.0 / (ms * 0.001 * fs))


def transient_gain_db(x: np.ndarray, attack: float, sustain: float, speed: float = 1.0,
                      lowest_hz: float = 30.0) -> np.ndarray:
    """Per-sample gain in dB, as source/dsp/TransientShaper.h. attack,
    sustain in -1..+1 (-100..+100 %).

    fast: attack 0.1 ms, release 10 ms   (the level now)
    slow: attack 20 ms,  release 100 ms  (lags rises: finds onsets)
    long: attack 0.1 ms, release 500 ms  (lags falls: finds tails)
    Attack gain  = attack  * max(0, fast_dB - slow_dB)
    Sustain gain = sustain * max(0, long_dB - fast_dB)
    Each clamped to +-15 dB, summed, smoothed (0.5 ms). Speed scales every
    time constant. The followers read the rectified signal's maximum over
    the last half period of the band's lowest frequency, so low tones do not
    ripple and rises still arrive at once."""
    k = speed
    fa, fr = coeff(0.1 * k), coeff(10.0 * k)
    sa, sr = coeff(20.0 * k), coeff(100.0 * k)
    la, lr = coeff(0.1 * k), coeff(500.0 * k)
    window = max(1, int(round(0.5 * FS / max(lowest_hz, 10.0))))
    rect = np.abs(x)
    # Sliding maximum over the last `window` samples.
    padded = np.concatenate([np.zeros(window - 1), rect])
    peaks = np.lib.stride_tricks.sliding_window_view(padded, window).max(axis=1)
    sm = coeff(0.5)
    env = [0.0, 0.0, 0.0]
    coeffs = [(fa, fr), (sa, sr), (la, lr)]
    g = 0.0
    out = np.zeros_like(x)
    floor = 1e-6   # -120 dBFS
    for i, v in enumerate(peaks):
        for j, (a, r) in enumerate(coeffs):
            env[j] = v + (a if v > env[j] else r) * (env[j] - v)
        fast_db = 20.0 * math.log10(env[0] + floor)
        onset = fast_db - 20.0 * math.log10(env[1] + floor)
        tail = 20.0 * math.log10(env[2] + floor) - fast_db
        target = (min(MAX_DB, max(-MAX_DB, attack * max(0.0, onset)))
                  + min(MAX_DB, max(-MAX_DB, sustain * max(0.0, tail))))
        g = target + sm * (g - target)
        out[i] = g
    return out


def kick(fs: float = FS, length: float = 0.5) -> np.ndarray:
    t = np.arange(int(length * fs)) / fs
    f = 50.0 + 110.0 * np.exp(-t / 0.03)
    phase = 2 * np.pi * np.cumsum(f) / fs
    body = np.sin(phase) * np.exp(-t / 0.18)
    click = np.random.default_rng(2).standard_normal(len(t)) * np.exp(-t / 0.002) * 0.3
    return 0.8 * (body + click)


def snare(fs: float = FS, length: float = 0.4) -> np.ndarray:
    t = np.arange(int(length * fs)) / fs
    tone = np.sin(2 * np.pi * 190 * t) * np.exp(-t / 0.05)
    noise = np.random.default_rng(3).standard_normal(len(t)) * np.exp(-t / 0.09) * 0.6
    return 0.7 * (tone + noise) * (1 - np.exp(-t / 0.0004))


def transient_part() -> None:
    pad = np.zeros(int(0.05 * FS))
    signals = {"Kick": np.concatenate([pad, kick()]), "Snare": np.concatenate([pad, snare()])}
    settings = [(1.0, 0.0), (-1.0, 0.0), (0.0, 1.0), (0.0, -1.0), (0.5, -0.5)]
    labels = ["Attack +100%", "Attack -100%", "Sustain +100%", "Sustain -100%", "Atk +50% / Sus -50%"]
    colours = ["#4fa9ff", "#ff4a3d", "#2b9a4a", "#b8723f", "#7a4fd0"]

    fig, axes = plt.subplots(2, 2, figsize=(12, 7), sharex="col")
    for col, (name, x) in enumerate(signals.items()):
        t_ms = np.arange(len(x)) / FS * 1000.0
        axes[0, col].plot(t_ms, x, color="#888", lw=0.6, label="input")
        for (a, s), lab, c in zip(settings[:3], labels[:3], colours[:3]):
            y = x * 10 ** (transient_gain_db(x, a, s) / 20.0)
            axes[0, col].plot(t_ms, y, color=c, lw=0.5, alpha=0.7, label=lab)
        axes[0, col].set_title(f"{name}: waveform")
        axes[0, col].legend(fontsize=7, loc="upper right")
        for (a, s), lab, c in zip(settings, labels, colours):
            axes[1, col].plot(t_ms, transient_gain_db(x, a, s), color=c, label=lab)
        axes[1, col].set_title(f"{name}: shaper gain (dB)")
        axes[1, col].set_xlabel("ms")
        axes[1, col].set_ylim(-16, 16)
        axes[1, col].grid(alpha=0.3)
        axes[1, col].legend(fontsize=7, loc="upper right")
        axes[0, col].set_xlim(0, 350)
    fig.tight_layout()
    fig.savefig(os.path.join(PLOTS, "transient_shaper.png"), dpi=110)
    plt.close(fig)

    # Checks: zero amounts are exactly 0 dB; level independence over +-20 dB;
    # attack boost lifts the first 5 ms of the kick.
    x = signals["Kick"]
    check(np.max(np.abs(transient_gain_db(x, 0.0, 0.0))) == 0.0, "zero Attack and Sustain give exactly 0 dB")
    ref = transient_gain_db(x, 1.0, 1.0)
    worst = 0.0
    for level_db in (-20.0, 20.0):
        g = transient_gain_db(x * 10 ** (level_db / 20.0), 1.0, 1.0)
        live = np.abs(x) > 1e-4   # ignore the silent pre-roll
        worst = max(worst, float(np.max(np.abs(g - ref)[live])))
    check(worst < 0.05, f"gain curve the same at -20/0/+20 dB input (max diff {worst:.3f} dB)")
    onset = len(pad)
    first5 = slice(onset, onset + int(0.005 * FS))
    boost = float(np.mean(transient_gain_db(x, 1.0, 0.0)[first5]))
    check(boost > 3.0, f"Attack +100% lifts the kick's first 5 ms (mean {boost:+.1f} dB)")


# ---------------------------------------------------------------------------
# 3. Saturation: THD versus Drive
# ---------------------------------------------------------------------------

TUBE_BIAS = 0.25
CLIP_KNEE = 0.5      # -6 dBFS after drive
CLIP_CEIL = 1.0


def tape(x):
    a = np.abs(x)
    return x / (1.0 + a * a * np.sqrt(a)) ** 0.4


def tube(x):
    t = math.tanh(TUBE_BIAS)
    return (np.tanh(x + TUBE_BIAS) - t) / (1.0 - t * t)


def iron(x):
    return np.sign(x) * (1.0 - np.exp(-np.abs(x)))


def clip(x):
    """Linear below the knee, a quadratic round-off to a hard ceiling.

    For k <= |x| < 2c - k:  y = |x| - (|x| - k)^2 / (4 (c - k)),  slope 1 at
    the knee and 0 at the ceiling (C1). Odd symmetric: odd harmonics only."""
    k, c = CLIP_KNEE, CLIP_CEIL
    a = np.abs(x)
    y = np.where(a < k, a, np.where(a < 2 * c - k, a - (a - k) ** 2 / (4 * (c - k)), c))
    return np.sign(x) * y


def clip_integral(x):
    """Antiderivative of clip(), for ADAA (even, piecewise polynomial)."""
    k, c = CLIP_KNEE, CLIP_CEIL
    a = np.abs(x)
    w = 2 * c - k
    f_lin = 0.5 * a * a
    f_knee = 0.5 * a * a - (a - k) ** 3 / (12 * (c - k))
    at_w = 0.5 * w * w - (w - k) ** 3 / (12 * (c - k))
    return np.where(a < k, f_lin, np.where(a < w, f_knee, at_w + c * (a - w)))


def tube_level_bias(x):
    """Proposed Tube: the bias grows with the driven level (0.05 + 0.35 e^2,
    e = the envelope, here the steady sine's peak), so the 2nd harmonic
    grows with level squared instead of linearly. HARMONIQ's tube already
    adds 0.35 e^2 on top of a static 0.25; this drops the static part."""
    e = min(float(np.max(np.abs(x))), 1.5)
    b = 0.05 + 0.35 * e * e
    t = math.tanh(b)
    return (np.tanh(x + b) - t) / (1.0 - t * t)


def iron_tanh(x):
    """Proposed Iron: tanh, a cubic onset (THD grows with level squared).
    Iron's character then comes from the low-frequency flux emphasis and its
    hysteresis, which stay as in AnalogSaturator."""
    return np.tanh(x)


# Proposed set for TRANSMORPHIQ (checked), and HARMONIQ's static curves for reference.
CURVES = {"Tape": tape, "Tube": tube_level_bias, "Iron": iron_tanh, "Clip": clip}
REFERENCE = {"Tube (HARMONIQ)": tube, "Iron (HARMONIQ)": iron}
CHAR_COLOURS = {"Tape": "#b8723f", "Tube": "#e5a06a", "Iron": "#4fa9ff", "Clip": "#ff4a3d",
                "Tube (HARMONIQ)": "#e5a06a", "Iron (HARMONIQ)": "#4fa9ff"}


def thd(curve, level: float, drive_db: float) -> float:
    """THD of curve(g*x)/g for a sine of peak `level` (static curve, no aliasing:
    one exact period sampled densely)."""
    n = 4096
    g = 10 ** (drive_db / 20.0)
    x = level * np.sin(2 * np.pi * np.arange(n) / n)
    y = curve(g * x) / g
    s = np.abs(np.fft.rfft(y))
    fund = s[1]
    harm = np.sqrt(np.sum(s[2:200] ** 2))
    return harm / fund


DRIVE_MIN, DRIVE_MAX, DRIVE_CENTRE = -30.0, 24.0, -6.0


def drive_at(travel: float) -> float:
    """JUCE NormalisableRange with setSkewForCentre(-6): travel 0..1 -> dB."""
    skew = math.log(0.5) / math.log((DRIVE_CENTRE - DRIVE_MIN) / (DRIVE_MAX - DRIVE_MIN))
    return DRIVE_MIN + (DRIVE_MAX - DRIVE_MIN) * travel ** (1.0 / skew)


def saturation_part() -> None:
    level = 10 ** (-12 / 20.0)
    travel = np.linspace(0, 1, 109)
    drives = np.array([drive_at(t) for t in travel])
    fig, axes = plt.subplots(1, 2, figsize=(12, 4.5))
    print("THD at -12 dBFS (static curves; the real saturator's level-dependent layers add a little):")
    print("                    " + "  ".join(f"{p:>5.0f}%" for p in (50, 70, 85, 100)))
    for name, curve in {**CURVES, **REFERENCE}.items():
        ref = name in REFERENCE
        style = dict(color=CHAR_COLOURS[name], label=name, ls="--" if ref else "-", lw=0.9 if ref else 1.6)
        t = np.array([thd(curve, level, d) for d in drives]) * 100.0
        axes[0].semilogy(drives, np.maximum(t, 1e-4), **style)
        axes[1].semilogy(travel * 100, np.maximum(t, 1e-4), **style)
        row = [thd(curve, level, drive_at(p / 100)) * 100 for p in (50, 70, 85, 100)]
        print(f"  {name:16s}  " + "  ".join(f"{v:5.2f}%" for v in row))
        if not ref:
            check(row[0] < 1.0, f"{name}: under 1% THD at half travel ({row[0]:.2f}%)")

    # ADAA residual check for the new Clip: antiderivative slope equals clip().
    xs = np.linspace(-3, 3, 6001)
    h = 1e-6
    deriv = (clip_integral(xs + h) - clip_integral(xs - h)) / (2 * h)
    err = float(np.max(np.abs(deriv - clip(xs))))
    check(err < 1e-5, f"Clip antiderivative matches the curve (max error {err:.1e})")

    for ax in axes:
        ax.axhline(1.0, color="grey", lw=0.6, ls=":")
        ax.axhline(3.0, color="grey", lw=0.6, ls=":")
        ax.set_ylim(1e-3, 100)
        ax.set_ylabel("THD (%)")
        ax.grid(True, which="both", alpha=0.3)
        ax.legend()
    axes[0].set_xlabel("Drive (dB)")
    axes[0].set_title("THD vs Drive, -12 dBFS sine")
    axes[1].set_xlabel("Drive knob travel (%)  [centre = -6 dB]")
    axes[1].axvline(50, color="grey", lw=0.6)
    axes[1].axvline(70, color="grey", lw=0.6)
    axes[1].set_title("THD vs knob travel")
    fig.tight_layout()
    fig.savefig(os.path.join(PLOTS, "thd_vs_drive.png"), dpi=110)
    plt.close(fig)

    # Transfer curves for reference.
    fig, ax = plt.subplots(figsize=(6, 4.5))
    xs = np.linspace(-3, 3, 1201)
    ax.plot(xs, xs, color="#ccc", lw=0.8)
    for name, curve in CURVES.items():
        ax.plot(xs, curve(xs), color=CHAR_COLOURS[name], label=name)
    ax.set_ylim(-1.6, 1.6)
    ax.grid(alpha=0.3)
    ax.legend()
    ax.set_title("Static transfer curves (after drive; Tube at the envelope cap)")
    fig.tight_layout()
    fig.savefig(os.path.join(PLOTS, "transfer_curves.png"), dpi=110)
    plt.close(fig)


if __name__ == "__main__":
    os.makedirs(PLOTS, exist_ok=True)
    crossover_part()
    transient_part()
    saturation_part()
    if failures:
        print(f"\n{len(failures)} check(s) failed")
        sys.exit(1)
    print("\nAll checks passed")
