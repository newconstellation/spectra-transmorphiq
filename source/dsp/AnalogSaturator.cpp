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
            prefix[0] = 0.0;
            for (size_t i = 0; i < cells; ++i)
                prefix[i + 1] = prefix[i] + cellIntegral (i, 1.0);
        }

        /** F2(x), the integral of F from 0: odd. On each cell it is the exact
            integral of the cubic Hermite F above (a quartic), so the two stay
            consistent, which ADAA 2's divided differences need. */
        double second (double x) const noexcept
        {
            const auto a = std::abs (x);
            double y;
            if (a >= range)
            {
                constexpr double c = 0.4 / 1.5;
                const auto d = a - range;
                y = prefix[cells] + (value[cells] - c * std::pow (range, -1.5)) * d + 0.5 * d * d
                  - 2.0 * c * (1.0 / std::sqrt (a) - 1.0 / std::sqrt (range));
            }
            else
            {
                const auto pos = a / step;
                const auto i = static_cast<size_t> (pos);
                y = prefix[i] + cellIntegral (i, pos - static_cast<double> (i));
            }
            return std::copysign (y, x);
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
        /** Integral of the cubic Hermite over cell i from 0 to t (0..1). */
        double cellIntegral (size_t i, double t) const noexcept
        {
            const auto t2 = t * t, t3 = t2 * t, t4 = t3 * t;
            return step * ((0.5 * t4 - t3 + t) * value[i] + (0.25 * t4 - t3 * (2.0 / 3.0) + 0.5 * t2) * step * slope[i]
                         + (t3 - 0.5 * t4) * value[i + 1] + (0.25 * t4 - t3 / 3.0) * step * slope[i + 1]);
        }

        static constexpr int cells = 8192;
        static constexpr double range = 64.0, step = range / cells;
        std::array<double, cells + 1> value {}, slope {}, prefix {};
    };

    const TapeIntegral tapeIntegral;

    double logCosh (double x) noexcept   // antiderivative of tanh, without overflow
    {
        const auto a = std::abs (x);
        return a + std::log1p (std::exp (-2.0 * a)) - std::numbers::ln2;
    }

    /** Li2(z) for z in [-1, 0], from its Bernoulli series in u = -ln(1 - z)
        (|u| <= ln 2, so it converges to double precision in a few terms). */
    double dilogarithm (double z) noexcept
    {
        const auto u = -std::log1p (-z), u2 = u * u;
        auto p = 4.518980029619918e-16;
        p = p * u2 - 1.9939295860721074e-14;
        p = p * u2 + 8.921691020456452e-13;
        p = p * u2 - 4.0647616451442256e-11;
        p = p * u2 + 1.8978869988971e-09;
        p = p * u2 - 9.185773074661964e-08;
        p = p * u2 + 4.72411186696901e-06;
        p = p * u2 - 0.0002777777777777778;
        p = p * u2 + 0.027777777777777776;
        p = p * u2 + 1.0;
        return u * p - 0.25 * u2;
    }

    /** Integral of log cosh from 0: odd. For a >= 0,
        a^2/2 - a ln 2 + (Li2(-e^-2a) + pi^2/12) / 2. */
    double logCoshIntegral (double x) noexcept
    {
        const auto a = std::abs (x);
        const auto y = 0.5 * a * a - a * std::numbers::ln2 + 0.5 * (dilogarithm (-std::exp (-2.0 * a)) + std::numbers::pi * std::numbers::pi / 12.0);
        return std::copysign (y, x);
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

    double clipIntegral2 (double x) noexcept   // odd, piecewise polynomial
    {
        const auto a = std::abs (x);
        const auto knee = [] (double v) { return v * v * v / 6.0 - std::pow (v - clipK, 4.0) / (48.0 * (clipC - clipK)); };
        double y;
        if (a < clipK)
            y = a * a * a / 6.0;
        else if (a < clipEnd)
            y = knee (a);
        else
        {
            const auto d = a - clipEnd;
            y = knee (clipEnd) + clipIntegral (clipEnd) * d + 0.5 * clipC * d * d;
        }
        return std::copysign (y, x);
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

    double integral2 (Base b, double x) noexcept
    {
        switch (b)
        {
            case Base::tape: return tapeIntegral.second (x);
            case Base::tanh: return logCoshIntegral (x);
            case Base::clip: return clipIntegral2 (x);
        }
        return x * x * x / 6.0;
    }

    // ADAA 2 tolerances: below these spreads the divided differences lose
    // precision, and short Taylor forms are used instead.
    constexpr double firstTolerance = 1.0e-2, secondTolerance = 1.0e-3;

    /** A curve for second-order ADAA: f, f', F1 and F2 (F1' = f, F2' = F1). */
    template <typename Value, typename Slope, typename First, typename Second>
    struct Curve2
    {
        Value f; Slope df; First F1; Second F2;
        double tolerance1 = firstTolerance, tolerance2 = secondTolerance;

        /** First divided difference of F2 between a and b given F2 at both:
            the mean of F1 over [a, b]. Close together, F1 at the midpoint
            plus its second-order term (error ~ d^4 f'' / 1920). */
        double mean (double a, double b, double f2a, double f2b) const noexcept
        {
            const auto d = a - b;
            if (std::abs (d) > tolerance1)
                return (f2a - f2b) / d;
            const auto m = 0.5 * (a + b);
            return F1 (m) + d * d * df (m) / 24.0;
        }

        /** 2 F2[u0, u1, u2]: the average of f over the triangle the three
            points span, weighted as a linear B-spline (Bilbao et al.), from
            F2 at u1 and the divided differences D(u0, u1) and D(u1, u2). */
        double average (double u0, double u1, double u2, double f2u1, double d01, double d12) const noexcept
        {
            const auto spread = u0 - u2;
            if (std::abs (spread) > tolerance2)
                return 2.0 * (d01 - d12) / spread;
            // u0 and u2 (nearly) meet: the triangle folds onto the line from
            // their midpoint to u1, weighted 2 (1 - s).
            const auto m = 0.5 * (u0 + u2), delta = u1 - m;
            if (std::abs (delta) > tolerance1)
                return 2.0 / delta * ((f2u1 - F2 (m)) / delta - F1 (m));
            return f (m + delta / 3.0);
        }
    };

    template <typename A, typename B, typename C, typename D>
    Curve2<A, B, C, D> curve2 (A a, B b, C c, D d, double t1 = firstTolerance, double t2 = secondTolerance)
    {
        return { a, b, c, d, t1, t2 };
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

double AnalogSaturator::antialiased2 (double x, Character character, double bias, double gain) noexcept
{
    // Second-order ADAA of the same normalised curve g: the average of f
    // over the triangle spanned by the last three inputs (u = k v + b) gives
    // g's as (that - f(b)) / (k f'(b)); the identity's is the mean of the
    // three inputs, which the residual subtracts. The clean part is the
    // input one sample ago.
    const auto x1 = previousInput, x2 = previousInput2;
    previousInput2 = x1;
    previousInput = x;

    const auto base = baseOf (character);
    const auto k = gain, b = bias;
    const auto biased = b > 0.0;
    const auto fb = biased ? curve (base, b) : 0.0;
    const auto norm = 1.0 / (k * (biased ? slope (base, b) : 1.0));
    const auto u0 = k * x + b, u1 = k * x1 + b, u2 = k * x2 + b;
    const auto c = curve2 ([base] (double v) { return curve (base, v); }, [base] (double v) { return slope (base, v); },
                           [base] (double v) { return integral (base, v); }, [base] (double v) { return integral2 (base, v); });

    // F2(u1) and D(u1, u2) were taken one sample ago: reuse them when the
    // curve has not moved since.
    const bool same = cached2Valid && cached2Base == static_cast<int> (base) && exactly (cached2Bias, b) && exactly (cached2Gain, k);
    const auto f0 = integral2 (base, u0);
    const auto f1 = same ? cached2Integral : integral2 (base, u1);
    const auto d01 = c.mean (u0, u1, f0, f1);
    const auto d12 = same ? cached2Difference : c.mean (u1, u2, f1, integral2 (base, u2));
    cached2Integral = f0;
    cached2Difference = d01;
    cached2Base = static_cast<int> (base);
    cached2Bias = b;
    cached2Gain = k;
    cached2Valid = true;

    return x1 + (c.average (u0, u1, u2, f1, d01, d12) - fb) * norm - (x + x1 + x2) / 3.0;
}

double AnalogSaturator::hysteresis2 (double u, double width, double amount) noexcept
{
    // The play operator is u + clamp(p - u, -w, w), p its last output: a
    // hard clamp of v = p - u, whose corners alias on their own. The state
    // stays exact; what is heard is u one sample late plus the second-order
    // ADAA of the clamp over the last three v (one sample late too).
    const auto v = play - u;
    play = u + std::clamp (v, -width, width);

    const auto w = width;
    const auto c = curve2 ([w] (double t) { return std::clamp (t, -w, w); },
                           [w] (double t) { return std::abs (t) < w ? 1.0 : 0.0; },
                           [w] (double t) { const auto a = std::abs (t); return a < w ? 0.5 * a * a : w * a - 0.5 * w * w; },
                           [w] (double t)
                           {
                               const auto a = std::abs (t);
                               return std::copysign (a < w ? a * a * a / 6.0 : 0.5 * w * a * a - 0.5 * w * w * a + w * w * w / 6.0, t);
                           },
                           1.0e-5, 1.0e-5);
    const auto f0 = c.F2 (v), f1 = c.F2 (hystV1);
    const auto average = c.average (v, hystV1, hystV2, f1, c.mean (v, hystV1, f0, f1), c.mean (hystV1, hystV2, f1, c.F2 (hystV2)));
    hystV2 = hystV1;
    hystV1 = v;
    const auto late = hystU1;
    hystU1 = u;
    return late + amount * average;
}

double AnalogSaturator::shaped (double x, Character character, double bias, double gain) noexcept
{
    switch (aaMode)
    {
        case AntiAlias::adaa1: return antialiased (x, character, bias, gain);
        case AntiAlias::adaa2: return antialiased2 (x, character, bias, gain);
        case AntiAlias::off: break;
    }
    const auto base = baseOf (character);
    const auto biased = bias > 0.0;
    const auto fb = biased ? curve (base, bias) : 0.0;
    return (curve (base, gain * x + bias) - fb) / (gain * (biased ? slope (base, bias) : 1.0));
}

void AnalogSaturator::prepare (double processingRate, AntiAlias mode) noexcept
{
    aaMode = mode;
    cleanDelay.setMode (AntiAlias::adaa1);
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
    env = slowEnv = play = previousInput = previousInput2 = 0.0;
    hystV1 = hystV2 = hystU1 = delayedInput = 0.0;
    cachedValid = cached2Valid = false;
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

double AnalogSaturator::looped (double u, double width, double amount) noexcept
{
    return aaMode == AntiAlias::adaa2 ? hysteresis2 (u, width, amount) : hysteresis (u, width, amount);
}

double AnalogSaturator::aligned (double u) noexcept
{
    // ADAA 2: the characters without hysteresis wait the sample it takes.
    if (aaMode != AntiAlias::adaa2)
        return u;
    const auto late = delayedInput;
    delayedInput = u;
    return late;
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
            const auto y = shaped (looped (u, tapeLoopWidth * e2, tapeLoopAmount), character, bias, gain);
            if (! selfErasureOn)
                return y;
            const auto lows = hfSplit.processLowPass (y);
            return lows + (y - lows) / (1.0 + selfErasure * e2);
        }

        case Character::tube:
        {
            slowEnv = follow (slowEnv, std::abs (u), slowAttack, slowRelease);
            const auto s = std::min (slowEnv, maxEnvelope);
            return shaped (aligned (u / (1.0 + tubeSag * s * s)), character, bias, gain);
        }

        case Character::iron:
        {
            // Pre-emphasise the lows (H = 1 + k*LP), saturate, then apply the
            // exact inverse 1 / (1 + k*LP), solved without delay from the TPT
            // one-pole's linear form. Small signals come out unchanged; loud
            // lows saturate harder than highs, as in a real core.
            const auto pre = fluxPre.processLowPass (u);
            const auto s = shaped (looped (u + fluxEmphasis * pre, ironLoopWidth * e2, ironLoopAmount), character, bias, gain);
            const auto a = fluxPost.gain(), offset = fluxPost.offset();
            const auto y = (s - fluxEmphasis * offset) / (1.0 + fluxEmphasis * a);
            fluxPost.processLowPass (y);
            return y;
        }

        case Character::clip:
            return shaped (aligned (u), character, bias, gain);
    }
    return u;
}

} // namespace tmq::dsp
