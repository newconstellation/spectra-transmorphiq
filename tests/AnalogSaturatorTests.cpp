#include "dsp/AnalogSaturator.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <numbers>
#include <vector>

using tmq::dsp::AnalogSaturator;
using Character = AnalogSaturator::Character;

namespace
{
    constexpr double fs = 48000.0;
    constexpr Character allCharacters[] { Character::tape, Character::tube, Character::iron, Character::clip };

    /** Level in dB of one frequency over x[start..], by Goertzel. */
    double toneDb (const std::vector<double>& x, double freq, size_t start, double rate = fs)
    {
        const auto w = 2.0 * std::numbers::pi * freq / rate;
        const auto coeff = 2.0 * std::cos (w);
        double s1 = 0, s2 = 0;
        for (auto i = start; i < x.size(); ++i)
        {
            const auto s0 = x[i] + coeff * s1 - s2;
            s2 = s1;
            s1 = s0;
        }
        const auto n = static_cast<double> (x.size() - start);
        const auto power = s1 * s1 + s2 * s2 - coeff * s1 * s2;
        return 20.0 * std::log10 (std::max (2.0 * std::sqrt (std::max (power, 0.0)) / n, 1e-15));
    }

    double amplitude (double dB) { return std::pow (10.0, dB / 20.0); }

    /** Runs a sine of `amp` (already driven) through a fresh saturator. */
    using AntiAlias = AnalogSaturator::AntiAlias;

    std::vector<double> run (Character c, double freq, double amp, double rate = fs, double asym = 0.0, int seconds = 1,
                             AntiAlias mode = AntiAlias::adaa1)
    {
        AnalogSaturator s;
        s.prepare (rate, mode);
        s.setAsymmetry (asym);
        const auto n = static_cast<size_t> (rate * seconds);
        std::vector<double> y (n);
        for (size_t i = 0; i < n; ++i)
            y[i] = s.process (amp * std::sin (2.0 * std::numbers::pi * freq * static_cast<double> (i) / rate), c);
        return y;
    }

    /** THD in % of a 1 kHz sine at 96 kHz (the default 2x), harmonics 2 to 9. */
    double thdPercent (Character c, double amp, double asym = 0.0)
    {
        constexpr double rate = 2.0 * fs;
        const auto y = run (c, 1000.0, amp, rate, asym);
        const auto start = static_cast<size_t> (rate / 2);
        double harmonics = 0.0;
        for (int h = 2; h <= 9; ++h)
            harmonics += std::pow (amplitude (toneDb (y, 1000.0 * h, start, rate)), 2.0);
        return 100.0 * std::sqrt (harmonics) / amplitude (toneDb (y, 1000.0, start, rate));
    }

    /** Drive in dB at a fraction of the knob's travel: -30..+24 with -6 at the centre. */
    double driveAt (double travel)
    {
        const auto skew = std::log (0.5) / std::log (24.0 / 54.0);
        return -30.0 + 54.0 * std::pow (travel, 1.0 / skew);
    }

    double db (double x) { return 20.0 * std::log10 (x); }
    double harmonicDb (const std::vector<double>& y, int h, double f = 1000.0) { return toneDb (y, h * f, 24000) - toneDb (y, f, 24000); }
}

TEST (AnalogSaturator, TransparentAtLowLevel)
{
    for (auto c : allCharacters)
        for (auto f : { 60.0, 1000.0, 10000.0 })
        {
            const auto y = run (c, f, 0.01);
            EXPECT_NEAR (toneDb (y, f, 24000), db (0.01), 0.1) << static_cast<int> (c) << " at " << f;
            EXPECT_LT (toneDb (y, 3 * f, 24000) - db (0.01), -60.0) << static_cast<int> (c) << " at " << f;
            EXPECT_LT (toneDb (y, 2 * f, 24000) - db (0.01), -60.0) << static_cast<int> (c) << " at " << f;
        }
}

TEST (AnalogSaturator, MeetsTheThdTargetsAcrossTheDriveTravel)
{
    // docs/spec.md: on a -12 dBFS sine, under 1% THD at half travel, heavy
    // only in the top third. Values printed for the PR.
    const auto level = amplitude (-12.0);
    for (auto c : allCharacters)
    {
        const auto half = thdPercent (c, level * amplitude (driveAt (0.5)));
        const auto seventy = thdPercent (c, level * amplitude (driveAt (0.7)));
        const auto heavy = thdPercent (c, level * amplitude (driveAt (0.85)));
        std::printf ("  character %d: THD %.2f%% / %.2f%% / %.2f%% at 50/70/85%% travel\n", static_cast<int> (c), half, seventy, heavy);
        EXPECT_LT (half, 1.0) << static_cast<int> (c);
        EXPECT_LT (seventy, 6.0) << static_cast<int> (c);
        EXPECT_GT (heavy, 5.0) << static_cast<int> (c);
        if (c != Character::clip)   // Clip stays linear until its knee
        {
            EXPECT_GT (seventy, 0.5) << static_cast<int> (c);
        }
    }
}

TEST (AnalogSaturator, ClipIsLinearBelowItsKneeAndBoundedAbove)
{
    EXPECT_LT (thdPercent (Character::clip, 0.45), 0.01);
    double peak = 0.0;
    for (auto v : run (Character::clip, 1000.0, 8.0, 2.0 * fs))
        peak = std::max (peak, std::abs (v));
    EXPECT_LT (peak, AnalogSaturator::clipCeiling * 1.05);
}

TEST (AnalogSaturator, TapeHysteresisLagsOnReversals)
{
    auto loopArea = [] (double amp)
    {
        AnalogSaturator s;
        s.prepare (fs);
        const int period = 4800;
        double area = 0.0;
        for (int i = 0; i < period * 10; ++i)
        {
            const auto phase = static_cast<double> (i % period) / period;
            const auto tri = amp * (phase < 0.5 ? 4.0 * phase - 1.0 : 3.0 - 4.0 * phase);
            const auto y = s.process (tri, Character::tape);
            if (i >= period * 9)
                area += (phase < 0.5 ? -y : y) / amp;
        }
        return area / period;
    };
    EXPECT_GT (loopArea (1.0), 0.01);
    EXPECT_LT (loopArea (0.01), loopArea (1.0) / 20.0);
}

TEST (AnalogSaturator, TapeCompressesHighsAsLevelRises)
{
    constexpr double rate = 2.0 * fs;
    auto squash = [] (double f)
    {
        return toneDb (run (Character::tape, f, 1.0, rate), f, 48000, rate)
             - toneDb (run (Character::tape, f, 0.01, rate), f, 48000, rate) - 40.0;
    };
    EXPECT_LT (squash (12000.0), squash (1000.0) - 1.5);
}

TEST (AnalogSaturator, SymmetricCharactersStayOddHarmonicOnly)
{
    for (auto c : { Character::tape, Character::iron, Character::clip })
    {
        const auto y = run (c, 1000.0, 1.0);
        EXPECT_GT (harmonicDb (y, 3), -40.0) << static_cast<int> (c);
        EXPECT_LT (harmonicDb (y, 2), -90.0) << static_cast<int> (c);
    }
}

TEST (AnalogSaturator, TubeSecondHarmonicGrowsFasterThanLevel)
{
    // The bias follows the envelope: relative H2 grows by more than the
    // 6 dB per doubling a static bias gives (about 12 dB here).
    auto h2 = [] (double amp) { return harmonicDb (run (Character::tube, 1000.0, amp), 2); };
    EXPECT_GT (h2 (0.5) - h2 (0.125), 2.0 * 6.0 + 4.0);
}

TEST (AnalogSaturator, TubeSagsAfterLoudPassagesAndRecovers)
{
    AnalogSaturator s;
    s.prepare (fs);
    auto probeGain = [&] (int samples, double amp)
    {
        double peak = 0.0;
        for (int i = 0; i < samples; ++i)
        {
            const auto y = std::abs (s.process (amp * std::sin (2.0 * std::numbers::pi * 1000.0 * i / fs), Character::tube));
            if (i >= 16)
                peak = std::max (peak, y);
        }
        return peak / amp;
    };
    const auto before = probeGain (4800, 0.05);
    probeGain (24000, 1.2);
    const auto rightAfter = probeGain (480, 0.05);
    probeGain (96000, 0.05);
    const auto later = probeGain (4800, 0.05);
    EXPECT_LT (rightAfter, before * 0.97);
    EXPECT_NEAR (later, before, before * 0.005);
}

TEST (AnalogSaturator, IronSaturatesLowsHarderThanHighs)
{
    auto thirdDb = [] (double f) { return harmonicDb (run (Character::iron, f, 0.5), 3, f); };
    EXPECT_GT (thirdDb (40.0), thirdDb (2000.0) + 4.0);
}

TEST (AnalogSaturator, PositiveAsymmetryAddsEvenHarmonicsToAnyCharacter)
{
    for (auto c : allCharacters)
    {
        const auto plain = harmonicDb (run (c, 1000.0, 0.8), 2);
        const auto even = harmonicDb (run (c, 1000.0, 0.8, fs, 1.0), 2);
        EXPECT_GT (even, std::max (plain + 6.0, -45.0)) << static_cast<int> (c);
    }
}

TEST (AnalogSaturator, NegativeAsymmetryLeansOdd)
{
    // Tube loses its bias (H2 falls away) and every character gains H3.
    const auto tube = harmonicDb (run (Character::tube, 1000.0, 0.5), 2);
    const auto tubeOdd = harmonicDb (run (Character::tube, 1000.0, 0.5, fs, -1.0), 2);
    EXPECT_LT (tubeOdd, tube - 30.0);
    for (auto c : allCharacters)
        EXPECT_GT (harmonicDb (run (c, 1000.0, 0.6, fs, -1.0), 3), harmonicDb (run (c, 1000.0, 0.6), 3) + 2.0) << static_cast<int> (c);
}

TEST (AnalogSaturator, AsymmetryKeepsSmallSignalsClean)
{
    for (auto c : allCharacters)
        for (auto a : { -1.0, 1.0 })
        {
            const auto y = run (c, 1000.0, 0.001, fs, a);
            EXPECT_NEAR (toneDb (y, 1000.0, 24000), db (0.001), 0.05) << static_cast<int> (c) << " asym " << a;
            EXPECT_LT (harmonicDb (y, 2), -55.0) << static_cast<int> (c) << " asym " << a;
        }
}

TEST (AnalogSaturator, TimeConstantsHoldAcrossOversampling)
{
    auto envAfter = [] (double rate)
    {
        AnalogSaturator s;
        s.prepare (rate);
        for (int i = 0; i < static_cast<int> (0.05 * rate); ++i)
            s.process (0.8 * std::sin (2.0 * std::numbers::pi * 100.0 * i / rate), Character::tape);
        return s.envelope();
    };
    EXPECT_NEAR (envAfter (fs), envAfter (4 * fs), 0.02);
}

TEST (AnalogSaturator, AntiAliasingLowersAliases)
{
    // A loud 7 kHz tone at 48 kHz: its 5th harmonic folds to 13 kHz and its
    // 7th to 1 kHz. With ADAA those land well below the bare curve's.
    for (const auto c : allCharacters)
    {
        const auto y = run (c, 7000.0, 2.0);
        std::vector<double> bare (y.size());
        for (size_t i = 0; i < bare.size(); ++i)
            bare[i] = AnalogSaturator::shape (2.0 * std::sin (2.0 * std::numbers::pi * 7000.0 * static_cast<double> (i) / fs), c);
        EXPECT_LT (toneDb (y, 13000, 24000), toneDb (bare, 13000, 24000) - 9.0) << static_cast<int> (c);
        EXPECT_LT (toneDb (y, 1000, 24000), toneDb (bare, 1000, 24000) - 9.0) << static_cast<int> (c);
    }
}

TEST (AnalogSaturator, SmallSignalsStayFlatToTheTop)
{
    for (const auto mode : { AntiAlias::off, AntiAlias::adaa1, AntiAlias::adaa2 })
        for (const auto c : allCharacters)
            for (const auto f : { 1000.0, 15000.0, 20000.0 })
                EXPECT_NEAR (toneDb (run (c, f, 0.001, fs, 0.0, 1, mode), f, 24000), db (0.001), 0.05)
                    << static_cast<int> (c) << " at " << f << " mode " << static_cast<int> (mode);
}

TEST (AnalogSaturator, SecondOrderLowersAliasesFurther)
{
    // The same loud 7 kHz tone at 48 kHz: the aliases at 13 kHz and 1 kHz
    // drop from the bare curve to ADAA, and again to ADAA 2.
    for (const auto c : allCharacters)
    {
        const auto off = run (c, 7000.0, 2.0, fs, 0.0, 1, AntiAlias::off);
        const auto first = run (c, 7000.0, 2.0, fs, 0.0, 1, AntiAlias::adaa1);
        const auto second = run (c, 7000.0, 2.0, fs, 0.0, 1, AntiAlias::adaa2);
        for (const auto alias : { 13000.0, 1000.0 })
        {
            const auto a0 = toneDb (off, alias, 24000), a1 = toneDb (first, alias, 24000), a2 = toneDb (second, alias, 24000);
            std::printf ("char %d alias %5.0f Hz: off %6.1f  adaa %6.1f  adaa2 %6.1f dB\n", static_cast<int> (c), alias, a0, a1, a2);
            EXPECT_LT (a1, a0 - 6.0) << static_cast<int> (c) << " " << alias;
            EXPECT_LT (a2, a1 - 3.0) << static_cast<int> (c) << " " << alias;
        }
    }
}

TEST (AnalogSaturator, EveryModeKeepsTheCharactersSound)
{
    // At 2x on a 1 kHz tone, aliasing is negligible: all three modes should
    // give the same THD (the anti-aliasing must not change the colour).
    for (const auto c : allCharacters)
    {
        constexpr double rate = 2.0 * fs;
        auto thd = [&] (AntiAlias mode)
        {
            const auto y = run (c, 1000.0, 1.2, rate, 0.3, 1, mode);
            double h = 0.0;
            for (int k = 2; k <= 9; ++k)
                h += std::pow (amplitude (toneDb (y, 1000.0 * k, 48000, rate)), 2.0);
            return 100.0 * std::sqrt (h) / amplitude (toneDb (y, 1000.0, 48000, rate));
        };
        const auto t1 = thd (AntiAlias::adaa1);
        EXPECT_NEAR (thd (AntiAlias::off), t1, 0.03 * t1 + 0.01) << static_cast<int> (c);
        EXPECT_NEAR (thd (AntiAlias::adaa2), t1, 0.03 * t1 + 0.01) << static_cast<int> (c);
    }
}

TEST (AnalogSaturator, SecondAntiderivativesMatchTheCurves)
{
    // ADAA 2 on a ramp is the curve itself (two samples late): checks
    // F2 against f for every base curve, across the bias and drive range.
    for (const auto c : allCharacters)
    {
        AnalogSaturator s, bare;
        s.prepare (fs, AntiAlias::adaa2);
        bare.prepare (fs, AntiAlias::off);
        double worst = 0.0, previous = 0.0, older = 0.0;
        // Steps of 0.03: past the Taylor fallbacks, so F2 itself is used.
        for (int i = 0; i < 400; ++i)
        {
            const auto u = -6.0 + 12.0 * i / 400.0;
            const auto y = s.process (u, c);
            if (i > 60)   // after the envelope (and with it the bias) has settled
                worst = std::max (worst, std::abs (y - older));
            older = previous;
            previous = bare.process (u, c);
        }
        EXPECT_LT (worst, 3.0e-3) << static_cast<int> (c);
    }
}

TEST (AnalogSaturator, FastTanhIsAccurate)
{
    double worst = 0.0;
    for (double x = -12.0; x <= 12.0; x += 0.0007)
        worst = std::max (worst, std::abs (AnalogSaturator::fastTanh (x) - std::tanh (x)));
    EXPECT_LT (worst, 1.0e-6);
}
