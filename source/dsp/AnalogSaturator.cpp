#include "AnalogSaturator.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>

namespace tmq::dsp
{

namespace
{
    // Envelope of the driven signal: fast peak follower, plus a slow one for tube sag.
    constexpr double attackSeconds = 0.002, releaseSeconds = 0.08;
    constexpr double sagAttackSeconds = 0.03, sagReleaseSeconds = 0.35;

    // Tape
    constexpr double tapeLoopWidth = 0.2;     // play-operator half width at envelope 1
    constexpr double tapeLoopAmount = 0.3;    // how much of the lagging magnetisation is heard
    constexpr double selfErasureHz = 8000.0;  // above this, highs compress with level
    constexpr double selfErasure = 0.5;

    // Tube: the bias follows the envelope, with no static part beyond a
    // trace, so the 2nd harmonic grows with level squared (docs/spec.md).
    constexpr double tubeBias = 0.05;
    constexpr double tubeBiasSwing = 0.35;
    constexpr double tubeSag = 0.12;

    // Iron
    constexpr double fluxHz = 120.0;          // below this the core sees extra flux
    constexpr double fluxEmphasis = 1.0;      // up to +6 dB more drive for the lows
    constexpr double ironLoopWidth = 0.12;
    constexpr double ironLoopAmount = 0.15;

    // Asymmetry: + adds this bias (grows with level like the tube's), -
    // removes the character's bias and drives the odd knee up to +3 dB harder.
    constexpr double asymBias = 0.05, asymBiasSwing = 0.45;
    constexpr double asymOddGain = 0.4;
    constexpr double maxBias = 1.0;
    constexpr double maxClipBias = 0.45;      // stays below the clip knee

    constexpr double maxEnvelope = 1.5;       // caps the level-dependent layers

    /** Bitwise-equal doubles (a cache key, not a tolerance test). */
    bool exactly (double a, double b) noexcept { return ! (a < b) && ! (b < a); }

    double coefficient (double seconds, double rate) noexcept { return std::exp (-1.0 / (seconds * rate)); }

    double follow (double state, double level, double up, double down) noexcept
    {
        const auto c = level > state ? up : down;
        return level + c * (state - level);
    }

    // ---- The odd base curves: value, slope and antiderivative ----

    double tapeCurve (double a) noexcept   // a >= 0
    {
        return a / std::pow (1.0 + a * a * std::sqrt (a), 0.4);
    }

    /** The tape curve has no closed-form integral: tabulate it once (at load,
        never on the audio thread) and read it with cubic Hermite
        interpolation, which uses the exact slope at each node. */
    class TapeIntegral
    {
    public:
        TapeIntegral()
        {
            slope[0] = 0.0;
            value[0] = 0.0;
            for (int i = 1; i <= cells; ++i)
            {
                // Simpson's rule on 8 sub-intervals per cell.
                const auto x0 = (i - 1) * step;
                constexpr int sub = 8;
                const auto hs = step / sub;
                double sum = tapeCurve (x0) + tapeCurve (x0 + step);
                for (int k = 1; k < sub; ++k)
                    sum += (k % 2 == 1 ? 4.0 : 2.0) * tapeCurve (x0 + k * hs);
                value[static_cast<size_t> (i)] = value[static_cast<size_t> (i - 1)] + sum * hs / 3.0;
                slope[static_cast<size_t> (i)] = tapeCurve (i * step);
            }
        }

        double operator() (double x) const noexcept   // F(x), even
        {
            const auto a = std::abs (x);
            if (a >= range)
            {
                // Past the table the curve is 1 - 0.4 a^-2.5 + ...: integrate that.
                constexpr double c = 0.4 / 1.5;
                return value[cells] + (a - range) + c * (std::pow (a, -1.5) - std::pow (range, -1.5));
            }
            const auto pos = a / step;
            const auto i = static_cast<size_t> (pos);
            const auto t = pos - static_cast<double> (i);
            const auto t2 = t * t, t3 = t2 * t;
            return (2.0 * t3 - 3.0 * t2 + 1.0) * value[i] + (t3 - 2.0 * t2 + t) * step * slope[i]
                 + (3.0 * t2 - 2.0 * t3) * value[i + 1] + (t3 - t2) * step * slope[i + 1];
        }

    private:
        static constexpr int cells = 8192;
        static constexpr double range = 64.0, step = range / cells;
        std::array<double, cells + 1> value {}, slope {};
    };

    const TapeIntegral tapeIntegral;

    double logCosh (double x) noexcept   // antiderivative of tanh, without overflow
    {
        const auto a = std::abs (x);
        return a + std::log1p (std::exp (-2.0 * a)) - std::numbers::ln2;
    }

    constexpr double clipK = AnalogSaturator::clipKnee, clipC = AnalogSaturator::clipCeiling;
    constexpr double clipEnd = 2.0 * clipC - clipK;   // where the knee meets the ceiling

    double clipCurve (double x) noexcept
    {
        const auto a = std::abs (x);
        double y = clipC;
        if (a < clipK)
            y = a;
        else if (a < clipEnd)
            y = a - (a - clipK) * (a - clipK) / (4.0 * (clipC - clipK));
        return std::copysign (y, x);
    }

    double clipSlope (double x) noexcept
    {
        const auto a = std::abs (x);
        if (a < clipK)
            return 1.0;
        if (a < clipEnd)
            return 1.0 - (a - clipK) / (2.0 * (clipC - clipK));
        return 0.0;
    }

    double clipIntegral (double x) noexcept   // even, piecewise polynomial
    {
        const auto a = std::abs (x);
        if (a < clipK)
            return 0.5 * a * a;
        const auto knee = [] (double v) { return 0.5 * v * v - (v - clipK) * (v - clipK) * (v - clipK) / (12.0 * (clipC - clipK)); };
        if (a < clipEnd)
            return knee (a);
        return knee (clipEnd) + clipC * (a - clipEnd);
    }

    enum class Base { tape, tanh, clip };

    Base baseOf (AnalogSaturator::Character c) noexcept
    {
        switch (c)
        {
            case AnalogSaturator::Character::tape: return Base::tape;
            case AnalogSaturator::Character::clip: return Base::clip;
            case AnalogSaturator::Character::tube:
            case AnalogSaturator::Character::iron: break;
        }
        return Base::tanh;
    }

    double curve (Base b, double x) noexcept
    {
        switch (b)
        {
            case Base::tape: return std::copysign (tapeCurve (std::abs (x)), x);
            case Base::tanh: return AnalogSaturator::fastTanh (x);
            case Base::clip: return clipCurve (x);
        }
        return x;
    }

    double slope (Base b, double x) noexcept
    {
        switch (b)
        {
            case Base::tape:
            {
                const auto a = std::abs (x);
                return std::pow (1.0 + a * a * std::sqrt (a), -1.4);
            }
            case Base::tanh:
            {
                const auto t = AnalogSaturator::fastTanh (x);
                return 1.0 - t * t;
            }
            case Base::clip: return clipSlope (x);
        }
        return 1.0;
    }

    double integral (Base b, double x) noexcept
    {
        switch (b)
        {
            case Base::tape: return tapeIntegral (x);
            case Base::tanh: return logCosh (x);
            case Base::clip: return clipIntegral (x);
        }
        return 0.5 * x * x;
    }
}

double AnalogSaturator::fastTanh (double x) noexcept
{
    // Rational approximation (as used by Eigen), clamped where tanh is within
    // 3e-7 of +-1. Max error about 2.6e-7.
    constexpr double limit = 7.90531110763549805;
    x = std::clamp (x, -limit, limit);
    const auto x2 = x * x;
    auto p = -2.76076847742355e-16;
    p = p * x2 + 2.00018790482477e-13;
    p = p * x2 - 8.60467152213735e-11;
    p = p * x2 + 5.12229709037114e-08;
    p = p * x2 + 1.48572235717979e-05;
    p = p * x2 + 6.37261928875436e-04;
    p = p * x2 + 4.89352455891786e-03;
    auto q = 1.19825839466702e-06;
    q = q * x2 + 1.18534705686654e-04;
    q = q * x2 + 2.26843463243900e-03;
    q = q * x2 + 4.89352518554385e-03;
    return x * p / q;
}

double AnalogSaturator::shape (double x, Character character) noexcept
{
    return curve (baseOf (character), x);
}

double AnalogSaturator::antialiased (double x, Character character, double bias, double gain) noexcept
{
    // The curve in use is the base curve, shifted by the bias, driven by
    // `gain` and normalised to unity slope at zero:
    //   g(v) = (f(k v + b) - f(b)) / (k f'(b)),
    //   G(v) = (F(k v + b) / k - f(b) v) / (k f'(b))   (its antiderivative).
    // First-order ADAA of the residual g(x) - x:
    //   y = x + (G(x) - G(x1)) / (x - x1) - (x + x1) / 2.
    // When the input barely moved the quotient is ill conditioned: use the
    // residual at the midpoint instead (the same value to second order).
    const auto x1 = previousInput;
    previousInput = x;
    const auto dx = x - x1;

    // ADAA delays what it acts on by half a sample: the clean part goes
    // through a half-sample allpass so the two stay in step.
    const auto clean = cleanDelay.process (x);

    const auto base = baseOf (character);
    const auto k = gain, b = bias;
    const auto biased = b > 0.0;   // never negative
    const auto fb = biased ? curve (base, b) : 0.0;
    const auto norm = 1.0 / (k * (biased ? slope (base, b) : 1.0));

    if (std::abs (dx) < 1.0e-5)
    {
        cachedValid = false;
        const auto m = 0.5 * (x + x1);
        return clean + (curve (base, k * m + b) - fb) * norm - m;
    }

    // F at the previous input was computed one sample ago; reuse it when the
    // curve (character, bias, drive into it) has not moved since.
    const auto now = integral (base, k * x + b);
    const bool same = cachedValid && cachedBase == static_cast<int> (base) && exactly (cachedBias, b) && exactly (cachedGain, k);
    const auto before = same ? cachedIntegral : integral (base, k * x1 + b);
    cachedIntegral = now;
    cachedBase = static_cast<int> (base);
    cachedBias = b;
    cachedGain = k;
    cachedValid = true;
    const auto difference = (now - before) / k - fb * dx;
    return clean + difference * norm / dx - 0.5 * (x + x1);
}

void AnalogSaturator::prepare (double processingRate) noexcept
{
    const auto rate = processingRate > 0.0 ? processingRate : 48000.0;
    attack = coefficient (attackSeconds, rate);
    release = coefficient (releaseSeconds, rate);
    slowAttack = coefficient (sagAttackSeconds, rate);
    slowRelease = coefficient (sagReleaseSeconds, rate);
    hfSplit.setCoefficients (selfErasureHz, rate);
    fluxPre.setCoefficients (fluxHz, rate);
    fluxPost.setCoefficients (fluxHz, rate);
    reset();
}

void AnalogSaturator::reset() noexcept
{
    env = slowEnv = play = previousInput = 0.0;
    cachedValid = false;
    cleanDelay.reset();
    hfSplit.reset();
    fluxPre.reset();
    fluxPost.reset();
}

double AnalogSaturator::hysteresis (double u, double width, double amount) noexcept
{
    // Play operator: the state only moves once the input has travelled more
    // than `width` away from it, so it lags on every reversal.
    play = std::clamp (play, u - width, u + width);
    return u + amount * (play - u);
}

double AnalogSaturator::process (double u, Character character) noexcept
{
    env = follow (env, std::abs (u), attack, release);
    const auto e = std::min (env, maxEnvelope);
    const auto e2 = e * e;

    // Bias and odd push from the character and the Asymmetry.
    const auto ownBias = character == Character::tube ? tubeBias + tubeBiasSwing * e2 : 0.0;
    double bias = ownBias, gain = 1.0;
    if (asymmetry >= 0.0)
        bias += asymmetry * (asymBias + asymBiasSwing * e2);
    else
    {
        bias *= 1.0 + asymmetry;
        gain = 1.0 - asymOddGain * asymmetry;
    }
    bias = std::min (bias, character == Character::clip ? maxClipBias : maxBias);

    switch (character)
    {
        case Character::tape:
        {
            const auto y = antialiased (hysteresis (u, tapeLoopWidth * e2, tapeLoopAmount), character, bias, gain);
            if (! selfErasureOn)
                return y;
            const auto lows = hfSplit.processLowPass (y);
            return lows + (y - lows) / (1.0 + selfErasure * e2);
        }

        case Character::tube:
        {
            slowEnv = follow (slowEnv, std::abs (u), slowAttack, slowRelease);
            const auto s = std::min (slowEnv, maxEnvelope);
            return antialiased (u / (1.0 + tubeSag * s * s), character, bias, gain);
        }

        case Character::iron:
        {
            // Pre-emphasise the lows (H = 1 + k*LP), saturate, then apply the
            // exact inverse 1 / (1 + k*LP), solved without delay from the TPT
            // one-pole's linear form. Small signals come out unchanged; loud
            // lows saturate harder than highs, as in a real core.
            const auto pre = fluxPre.processLowPass (u);
            const auto s = antialiased (hysteresis (u + fluxEmphasis * pre, ironLoopWidth * e2, ironLoopAmount), character, bias, gain);
            const auto a = fluxPost.gain(), offset = fluxPost.offset();
            const auto y = (s - fluxEmphasis * offset) / (1.0 + fluxEmphasis * a);
            fluxPost.processLowPass (y);
            return y;
        }

        case Character::clip:
            return antialiased (u, character, bias, gain);
    }
    return u;
}

} // namespace tmq::dsp
