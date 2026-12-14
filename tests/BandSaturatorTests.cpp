#include "dsp/BandSaturator.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <numbers>
#include <vector>

using tmq::dsp::BandSaturator;
using Character = BandSaturator::Character;

namespace
{
    constexpr double fs = 48000.0;
    constexpr Character allCharacters[] { Character::tape, Character::tube, Character::iron, Character::clip };

    struct Stereo
    {
        std::vector<double> mid, side;
    };

    /** Runs Mid (and Side) sines through a band saturator at `factor` x 48 kHz. */
    Stereo run (BandSaturator::Settings settings, double freq, double midAmp, double sideAmp = 0.0,
                int factor = 2, double seconds = 1.0)
    {
        const auto rate = fs * factor;
        BandSaturator sat;
        sat.prepare (rate, factor);
        sat.setSettings (settings);
        sat.snap();
        const auto n = static_cast<size_t> (rate * seconds);
        Stereo out { std::vector<double> (n), std::vector<double> (n) };
        for (size_t i = 0; i < n; ++i)
        {
            const auto phase = 2.0 * std::numbers::pi * freq * static_cast<double> (i) / rate;
            auto m = static_cast<float> (midAmp * std::sin (phase));
            auto s = static_cast<float> (sideAmp * std::cos (phase));
            sat.process (m, s);
            out.mid[i] = m;
            out.side[i] = s;
        }
        return out;
    }

    /** Amplitude and phase (radians) of one frequency over x[start..]. */
    std::pair<double, double> tone (const std::vector<double>& x, double freq, double rate, size_t start)
    {
        double re = 0.0, im = 0.0;
        for (auto i = start; i < x.size(); ++i)
        {
            const auto w = 2.0 * std::numbers::pi * freq * static_cast<double> (i) / rate;
            re += x[i] * std::cos (w);
            im -= x[i] * std::sin (w);
        }
        const auto n = static_cast<double> (x.size() - start);
        return { 2.0 * std::hypot (re, im) / n, std::atan2 (im, re) };
    }

    double rms (const std::vector<double>& x, size_t start)
    {
        double sum = 0.0;
        for (auto i = start; i < x.size(); ++i)
            sum += x[i] * x[i];
        return std::sqrt (sum / static_cast<double> (x.size() - start));
    }

    double db (double x) { return 20.0 * std::log10 (std::max (x, 1.0e-15)); }

    BandSaturator::Settings withDrive (double driveDb, Character c = Character::tape)
    {
        BandSaturator::Settings s;
        s.driveDb = driveDb;
        s.character = c;
        return s;
    }
}

TEST (BandSaturator, LatencyIsWholeBaseSamples)
{
    EXPECT_EQ (BandSaturator::latency (1), 2);
    EXPECT_EQ (BandSaturator::latency (2), 1);
    EXPECT_EQ (BandSaturator::latency (4), 1);
}

TEST (BandSaturator, SmallSignalsAreTheInputDelayedByTheLatency)
{
    // Quiet tones come out at unity gain and with the phase of a pure delay
    // of latency(factor) base samples, at every factor and character.
    for (const int factor : { 1, 2, 4 })
        for (const auto c : allCharacters)
            for (const auto f : { 100.0, 1000.0, 10000.0 })
            {
                const auto rate = fs * factor;
                const auto out = run (withDrive (0.0, c), f, 0.001, 0.0, factor, 0.5);
                const auto [amp, phase] = tone (out.mid, f, rate, out.mid.size() / 2);
                const auto delaySamples = BandSaturator::latency (factor) * factor;
                const auto expected = -std::numbers::pi / 2.0 - 2.0 * std::numbers::pi * f * delaySamples / rate;
                const auto error = std::remainder (phase - expected, 2.0 * std::numbers::pi);
                EXPECT_NEAR (db (amp / 0.001), 0.0, 0.05) << factor << "x, " << static_cast<int> (c) << " at " << f;
                // Thiran allpasses, not exact delays: a little phase error at
                // the top (10 degrees at 10 kHz at 1x, 1 at 2x), a fraction of a
                // degree below. The processor matches the 1x chain on the Mix dry side.
                EXPECT_LT (std::abs (error), f > 5000.0 ? (factor == 1 ? 0.2 : 0.03) : 0.01) << factor << "x, " << static_cast<int> (c) << " at " << f;
            }
}

TEST (BandSaturator, AutoGainKeepsRmsWithinOneDbAcrossTheDriveRange)
{
    const auto level = std::pow (10.0, -12.0 / 20.0);
    for (const auto c : allCharacters)
        for (double drive = -30.0; drive <= 24.0; drive += 6.0)
        {
            const auto out = run (withDrive (drive, c), 1000.0, level, 0.0, 2, 1.5);
            const auto change = db (rms (out.mid, out.mid.size() / 2) / (level / std::sqrt (2.0)));
            EXPECT_LT (std::abs (change), 1.0) << static_cast<int> (c) << " at " << drive << " dB";
        }
}

TEST (BandSaturator, WithoutAutoGainDriveIsGain)
{
    auto s = withDrive (12.0);
    s.autoGain = false;
    const auto out = run (s, 1000.0, 0.001);
    EXPECT_NEAR (db (tone (out.mid, 1000.0, 2 * fs, 48000).first / 0.001), 12.0, 0.05);
}

TEST (BandSaturator, HarmonicsOnlyKeepsTheCleanBandAndAddsDistortion)
{
    // Heavy drive: Parallel squashes the fundamental's peaks (the auto-gain
    // restores the RMS, not the shape); Harmonics leaves the clean band as
    // it is and adds the products on top.
    auto s = withDrive (18.0, Character::clip);
    s.harmonicsOnly = true;
    const auto level = 0.25;
    const auto out = run (s, 1000.0, level, 0.0, 2, 1.0);
    const auto start = out.mid.size() / 2;
    EXPECT_NEAR (db (tone (out.mid, 1000.0, 2 * fs, start).first / level), 0.0, 0.3);
    EXPECT_GT (db (tone (out.mid, 3000.0, 2 * fs, start).first / level), -30.0);
}

TEST (BandSaturator, SatMixAtZeroIsClean)
{
    auto s = withDrive (24.0, Character::clip);
    s.mix = 0.0;
    const auto out = run (s, 1000.0, 0.5);
    const auto start = out.mid.size() / 2;
    EXPECT_LT (db (tone (out.mid, 3000.0, 2 * fs, start).first), -120.0);
    EXPECT_NEAR (db (tone (out.mid, 1000.0, 2 * fs, start).first / 0.5), 0.0, 0.01);
}

TEST (BandSaturator, MidOnlyLeavesSideClean)
{
    auto s = withDrive (18.0, Character::tape);
    s.domain = BandSaturator::Domain::midSide;
    s.applies = { true, false };
    const auto out = run (s, 1000.0, 0.3, 0.3);
    const auto start = out.mid.size() / 2;
    EXPECT_GT (db (tone (out.mid, 3000.0, 2 * fs, start).first / 0.3), -40.0);
    EXPECT_LT (db (tone (out.side, 3000.0, 2 * fs, start).first / 0.3), -100.0);
    EXPECT_NEAR (db (tone (out.side, 1000.0, 2 * fs, start).first / 0.3), 0.0, 0.01);
}

TEST (BandSaturator, StereoSaturatesLeftAndRightSeparately)
{
    // A signal only on the left (Mid = Side): in the Left/Right domain the
    // right channel stays silent, so Mid and Side stay equal.
    auto s = withDrive (18.0, Character::tube);
    BandSaturator sat;
    sat.prepare (2 * fs, 2);
    sat.setSettings (s);
    sat.snap();
    double worst = 0.0, peak = 0.0;
    for (int i = 0; i < 96000; ++i)
    {
        auto m = static_cast<float> (0.2 * std::sin (2.0 * std::numbers::pi * 300.0 * i / (2 * fs)));
        auto sd = m;
        sat.process (m, sd);
        if (i > 48000)
        {
            worst = std::max (worst, static_cast<double> (std::abs (m - sd)));
            peak = std::max (peak, static_cast<double> (std::abs (m)));
        }
    }
    EXPECT_GT (peak, 0.1);
    EXPECT_LT (worst, 1.0e-4 * peak);
}

TEST (BandSaturator, AsymmetryLeavesNoDcOffset)
{
    auto s = withDrive (18.0, Character::tape);
    s.asymmetry = 1.0;
    const auto out = run (s, 200.0, 0.3, 0.0, 2, 2.0);
    double mean = 0.0;
    const auto start = out.mid.size() / 2;
    for (auto i = start; i < out.mid.size(); ++i)
        mean += out.mid[i];
    mean /= static_cast<double> (out.mid.size() - start);
    EXPECT_GT (db (tone (out.mid, 400.0, 2 * fs, start).first / 0.3), -40.0);   // the bias is there
    EXPECT_LT (std::abs (mean), 1.0e-4);
}

TEST (BandSaturator, CharacterChangesCrossfadeWithoutClicks)
{
    // A low, loud tone: the biggest sample-to-sample step after switching
    // Tape -> Clip -> Tube stays close to the steady signal's own steps.
    const auto rate = 2 * fs;
    BandSaturator sat;
    sat.prepare (rate, 2);
    auto s = withDrive (12.0, Character::tape);
    sat.setSettings (s);
    sat.snap();
    double previous = 0.0, steadyStep = 0.0, switchStep = 0.0;
    for (int i = 0; i < static_cast<int> (rate); ++i)
    {
        if (i == 48000)
        {
            s.character = Character::clip;
            sat.setSettings (s);
        }
        if (i == 60000)
        {
            s.character = Character::tube;
            sat.setSettings (s);
        }
        auto m = static_cast<float> (0.3 * std::sin (2.0 * std::numbers::pi * 100.0 * i / rate));
        auto sd = 0.0f;
        sat.process (m, sd);
        const auto stepSize = std::abs (m - previous);
        previous = m;
        if (i > 24000 && i < 48000)
            steadyStep = std::max (steadyStep, stepSize);
        if (i >= 48000 && i < 72000)
            switchStep = std::max (switchStep, stepSize);
    }
    EXPECT_LT (switchStep, steadyStep * 1.5);
}
