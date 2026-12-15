#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>

namespace tmq::dsp
{

/** One channel of program-dependent saturation, ported from SPECTRA |
    HARMONIQ (AnalogSaturator, v0.2.2) with the TRANSMORPHIQ curves from
    docs/spec.md: added distortion grows with level squared or faster, so
    quiet material stays clean.

    Tape  x / (1 + |x|^2.5)^0.4, with hysteresis (a play operator whose loop
          widens with level) and high-frequency self-erasure. Odd harmonics.
    Tube  tanh with a bias that follows the envelope (0.05 + 0.35 e^2), so
          the 2nd harmonic grows faster than level, plus supply sag ("bloom").
    Iron  tanh, with the lows pre-emphasised before the curve and exactly
          de-emphasised after (core flux follows the integral of the
          voltage: lows saturate first), and a narrow hysteresis loop.
    Clip  linear below a knee at 0.5 (-6 dBFS after drive), a quadratic
          round-off into a hard ceiling at 1. The most transparent below the
          knee, the most aggressive above it. Odd harmonics.

    Asymmetry (-1..+1) biases whichever character is selected: + adds a bias
    before the curve that grows with level (more 2nd harmonic), - takes away
    the character's own bias and pushes harder into its odd knee (more 3rd).
    Every curve is normalised to unity slope at zero whatever the bias, so
    small signals pass unchanged; the bias leaves a DC offset on loud
    signals, which the caller removes (BandSaturator blocks DC on the
    distortion only).

    Anti-aliasing (AntiAlias, set in prepare()): antiderivative anti-aliasing
    (ADAA) on what the curve adds (f(x) - x) only, with the clean part through
    a matching delay, so small signals stay flat to the top whatever the mode.
    - off:   the bare curve, no delay.
    - adaa1: first order (the average of the curve along the line between
             the last two inputs); clean part through a half-sample allpass.
    - adaa2: second order (a triangle-weighted average over the last three
             inputs: steeper alias rejection), on the curve and on Tape's
             and Iron's hysteresis (a hard clamp, which would otherwise
             alias on its own); two samples late in all, the clean part
             through a two-sample delay.
    LatencyPad pads each to the same whole base-rate samples, so switching
    modes never changes the plugin's latency.

    prepare() takes the rate the saturator runs at (the oversampled rate).
    Real-time safe: no allocation. */
class AnalogSaturator
{
public:
    enum class Character { tape = 0, tube, iron, clip };
    enum class AntiAlias { off = 0, adaa1, adaa2 };

    void prepare (double processingRate, AntiAlias mode = AntiAlias::adaa1) noexcept;
    AntiAlias antiAlias() const noexcept { return aaMode; }

    /** The saturator's own delay at the rate it runs at, in samples. */
    static constexpr double delay (AntiAlias mode) noexcept
    {
        return mode == AntiAlias::adaa1 ? 0.5 : mode == AntiAlias::adaa2 ? 2.0 : 0.0;
    }
    void reset() noexcept;

    /** u is the signal already multiplied by the drive gain. */
    double process (double u, Character character) noexcept;

    /** -1..+1: odd (-) to even (+). Cheap; may be set every sample. */
    void setAsymmetry (double amount) noexcept { asymmetry = std::clamp (amount, -1.0, 1.0); }

    /** The static curves on their own (no bias, no layers): unity slope at 0. */
    static double shape (double x, Character character) noexcept;

    /** The clip curve's knee and ceiling. */
    static constexpr double clipKnee = 0.5, clipCeiling = 1.0;

    /** The delay the saturator puts on the clean part, for each mode:
        nothing (off), a half-sample allpass (adaa1), two samples (adaa2). */
    struct CleanDelay
    {
        void setMode (AntiAlias m) noexcept { mode = m; reset(); }
        double process (double x) noexcept
        {
            switch (mode)
            {
                case AntiAlias::off: return x;
                case AntiAlias::adaa2: { const auto y = out; out = in; in = x; return y; }
                case AntiAlias::adaa1: break;
            }
            out = (1.0 / 3.0) * x + in - (1.0 / 3.0) * out;
            in = x;
            return out;
        }
        void reset() noexcept { in = out = 0.0; }

    private:
        AntiAlias mode = AntiAlias::adaa1;
        double in = 0.0, out = 0.0;
    };

    /** The half-sample allpass on its own (the adaa1 clean delay). */
    struct HalfSampleDelay
    {
        static constexpr double coefficient = 1.0 / 3.0;   // first-order Thiran, D = 0.5
        double in = 0.0, out = 0.0;
        double process (double x) noexcept
        {
            out = coefficient * x + in - coefficient * out;
            in = x;
            return out;
        }
        void reset() noexcept { in = out = 0.0; }
    };

    /** Pads the saturator's delay (at the rate it runs at) out to whole
        base-rate samples, the same in every mode: 2 samples at 1x, one
        base-rate sample oversampled. adaa1 needs an integer delay plus a
        first-order Thiran allpass (1.5 samples at 1x); the others only an
        integer delay. */
    struct LatencyPad
    {
        /** Base-rate samples the saturator plus the pad add. */
        static constexpr int baseLatency (int factor) noexcept { return factor <= 1 ? 2 : 1; }

        void setOversamplingFactor (int factor, AntiAlias mode = AntiAlias::adaa1) noexcept
        {
            factor = std::clamp (factor, 1, 4);
            const auto total = factor == 1 ? 2.0 : static_cast<double> (factor);
            const auto pad = total - delay (mode);
            fractional = mode == AntiAlias::adaa1;
            // Thiran for D = 1.5 at 1x (as before), else 0.5 after an integer delay.
            const auto fraction = fractional ? (factor == 1 ? 1.5 : 0.5) : 0.0;
            integer = static_cast<int> (std::lround (pad - fraction));
            coefficient = (1.0 - fraction) / (1.0 + fraction);
            reset();
        }

        double process (double x) noexcept
        {
            if (integer > 0)
            {
                const auto delayed = line[(size_t) pos];
                line[(size_t) pos] = x;
                pos = pos + 1 == integer ? 0 : pos + 1;
                x = delayed;
            }
            if (! fractional)
                return x;
            out = coefficient * x + in - coefficient * out;
            in = x;
            return out;
        }

        void reset() noexcept
        {
            line = {};
            pos = 0;
            in = out = 0.0;
        }

    private:
        std::array<double, 4> line {};
        int integer = 0, pos = 0;
        bool fractional = true;
        double coefficient = -0.2, in = 0.0, out = 0.0;
    };

    /** tanh to within 3e-7, several times cheaper than std::tanh. */
    static double fastTanh (double x) noexcept;

    /** Tape's high-frequency self-erasure, on by default. */
    void setSelfErasure (bool on) noexcept { selfErasureOn = on; }

    /** Current envelope of the driven signal (for tests). */
    double envelope() const noexcept { return env; }

    /** TPT one-pole low-pass, with the linear form Iron's exact
        de-emphasis needs. */
    struct OnePole
    {
        double a = 0.0, s = 0.0;
        void setCoefficients (double hz, double rate) noexcept
        {
            const auto g = std::tan (std::numbers::pi * std::clamp (hz, 1.0, 0.49 * rate) / rate);
            a = g / (1.0 + g);
        }
        void reset() noexcept { s = 0.0; }
        double gain() const noexcept { return a; }
        double offset() const noexcept { return (1.0 - a) * s; }
        double processLowPass (double x) noexcept
        {
            const auto v = (x - s) * a;
            const auto lp = v + s;
            s = lp + v;
            return lp;
        }
    };

private:
    double hysteresis (double u, double width, double amount) noexcept;
    double hysteresis2 (double u, double width, double amount) noexcept;
    double looped (double u, double width, double amount) noexcept;
    double aligned (double u) noexcept;
    double antialiased (double x, Character character, double bias, double gain) noexcept;
    double antialiased2 (double x, Character character, double bias, double gain) noexcept;
    double shaped (double x, Character character, double bias, double gain) noexcept;

    double attack = 0.0, release = 0.0, slowAttack = 0.0, slowRelease = 0.0;
    double env = 0.0, slowEnv = 0.0, play = 0.0;
    double previousInput = 0.0;   // the curve's input one sample ago (ADAA)
    double asymmetry = 0.0;
    // F(k x1 + b) from the previous sample (ADAA), with the curve it was taken on.
    double cachedIntegral = 0.0, cachedBias = 0.0, cachedGain = 1.0;
    int cachedBase = -1;
    bool cachedValid = false;
    // Second order: the input two samples ago, F2(u) of the last input and
    // the first divided difference of F2 over the last two, with their curve.
    double hystV1 = 0.0, hystV2 = 0.0, hystU1 = 0.0, delayedInput = 0.0;   // ADAA 2 hysteresis
    double previousInput2 = 0.0, cached2Integral = 0.0, cached2Difference = 0.0;
    double cached2Bias = 0.0, cached2Gain = 1.0;
    int cached2Base = -1;
    bool cached2Valid = false;
    AntiAlias aaMode = AntiAlias::adaa1;
    CleanDelay cleanDelay;   // lines the clean part up with the first-order ADAA output
    bool selfErasureOn = true;
    OnePole hfSplit, fluxPre, fluxPost;
};

} // namespace tmq::dsp
