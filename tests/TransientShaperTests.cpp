#include "dsp/TransientShaper.h"

#include <gtest/gtest.h>

#include <cmath>
#include <cstdio>
#include <numbers>
#include <random>
#include <vector>

using tmq::dsp::TransientShaper;

namespace
{
    constexpr double fs = 48000.0;
    constexpr int onset = 2400;   // 50 ms of silence before each hit

    /** The prototype's synthetic kick: a 160 -> 50 Hz sweep with a click. */
    std::vector<float> kick (double level = 1.0)
    {
        std::vector<float> x ((size_t) (onset + 0.5 * fs), 0.0f);
        std::mt19937 rng (2);
        std::normal_distribution<double> noise;
        double phase = 0.0;
        for (size_t n = onset; n < x.size(); ++n)
        {
            const auto t = (double) (n - onset) / fs;
            phase += 2.0 * std::numbers::pi * (50.0 + 110.0 * std::exp (-t / 0.03)) / fs;
            const auto body = std::sin (phase) * std::exp (-t / 0.18);
            const auto click = noise (rng) * std::exp (-t / 0.002) * 0.3;
            x[n] = (float) (level * 0.8 * (body + click));
        }
        return x;
    }

    struct Run
    {
        std::vector<float> mid, side;
        std::vector<double> gainDb;
    };

    Run run (std::vector<float> mid, TransientShaper::Settings s, std::vector<float> side = {},
             double lowestHz = 30.0, int audioDelay = 0, int detectorDelay = 0)
    {
        if (side.empty())
            side.assign (mid.size(), 0.0f);
        TransientShaper t;
        t.prepare (fs, lowestHz, 512);
        t.setSettings (s);
        t.setDelays (audioDelay, detectorDelay);
        Run r;
        r.gainDb.resize (mid.size());
        for (size_t n = 0; n < mid.size(); ++n)
        {
            t.process (mid[n], side[n]);
            r.gainDb[n] = t.getGainDb (0);
        }
        r.mid = std::move (mid);
        r.side = std::move (side);
        return r;
    }

    TransientShaper::Settings amounts (double attack, double sustain)
    {
        TransientShaper::Settings s;
        s.attack = s.sideAttack = attack;
        s.sustain = s.sideSustain = sustain;
        return s;
    }

    double meanDb (const std::vector<double>& g, int from, int length)
    {
        double sum = 0.0;
        for (int n = from; n < from + length; ++n)
            sum += g[(size_t) n];
        return sum / length;
    }

    double rmsDb (const std::vector<float>& x, int from, int length)
    {
        double e = 0.0;
        for (int n = from; n < from + length; ++n)
            e += (double) x[(size_t) n] * x[(size_t) n];
        return 10.0 * std::log10 (e / length);
    }

    const int fiveMs = (int) (0.005 * fs);
}

TEST (TransientShaper, ZeroAmountsAreBitTransparent)
{
    std::mt19937 rng (7);
    std::uniform_real_distribution<float> u (-1.0f, 1.0f);
    std::vector<float> m (20000), s (20000);
    for (size_t n = 0; n < m.size(); ++n)
    {
        m[n] = u (rng);
        s[n] = u (rng);
    }
    const auto r = run (m, amounts (0.0, 0.0), s);
    EXPECT_EQ (r.mid, m);
    EXPECT_EQ (r.side, s);

    // With lookahead on: the same samples, later.
    const auto d = run (m, amounts (0.0, 0.0), s, 30.0, 100, 20);
    for (size_t n = 100; n < m.size(); ++n)
        ASSERT_EQ (d.mid[n], m[n - 100]) << n;
}

TEST (TransientShaper, AttackLiftsTheKicksFirst5ms)
{
    const auto x = kick();
    const auto full = run (x, amounts (1.0, 0.0));
    const auto half = run (x, amounts (0.5, 0.0));
    const auto cut = run (x, amounts (-1.0, 0.0));

    const auto gFull = meanDb (full.gainDb, onset, fiveMs);
    const auto gHalf = meanDb (half.gainDb, onset, fiveMs);
    const auto gCut = meanDb (cut.gainDb, onset, fiveMs);
    std::printf ("first 5 ms: +100%% %.2f dB, +50%% %.2f dB, -100%% %.2f dB\n", gFull, gHalf, gCut);

    EXPECT_GT (gFull, 6.0);
    EXPECT_LE (gFull, TransientShaper::maxGainDb);
    EXPECT_NEAR (gCut, -gFull, 0.01);                 // a cut mirrors the boost
    // Half the amount: at least half the lift (the +-15 dB clamp holds the
    // full setting back on the sharpest part of the hit), never more.
    EXPECT_GT (gHalf, 0.5 * gFull);
    EXPECT_LT (gHalf, gFull);

    // The audio itself: the onset is louder by about the gain shown.
    const auto lift = rmsDb (full.mid, onset, fiveMs) - rmsDb (x, onset, fiveMs);
    EXPECT_GT (lift, 6.0);

    // Attack leaves the tail alone.
    const auto tail = (int) (0.3 * fs);
    EXPECT_NEAR (meanDb (full.gainDb, onset + tail, fiveMs * 10), 0.0, 0.5);
}

TEST (TransientShaper, SustainActsOnTheTail)
{
    const auto x = kick();
    const auto up = run (x, amounts (0.0, 1.0));
    const auto down = run (x, amounts (0.0, -1.0));
    const auto tail = onset + (int) (0.25 * fs);
    std::printf ("tail: sustain +100%% %.2f dB, -100%% %.2f dB\n", meanDb (up.gainDb, tail, fiveMs * 10), meanDb (down.gainDb, tail, fiveMs * 10));
    EXPECT_GT (meanDb (up.gainDb, tail, fiveMs * 10), 2.0);
    EXPECT_LT (meanDb (down.gainDb, tail, fiveMs * 10), -2.0);
    // and leaves the onset alone
    EXPECT_NEAR (meanDb (up.gainDb, onset, fiveMs / 5), 0.0, 0.5);
}

TEST (TransientShaper, GainDoesNotDependOnInputLevel)
{
    const auto ref = run (kick (1.0), amounts (1.0, 1.0)).gainDb;
    for (double levelDb : { -20.0, 20.0 })
    {
        const auto g = run (kick (std::pow (10.0, levelDb / 20.0)), amounts (1.0, 1.0)).gainDb;
        double worst = 0.0;
        for (size_t n = onset; n < g.size(); ++n)
            worst = std::max (worst, std::abs (g[n] - ref[n]));
        EXPECT_LT (worst, 0.05) << levelDb;
    }
}

TEST (TransientShaper, SteadyLowToneDoesNotWobble)
{
    // A steady 50 Hz tone (a kick's body, a bass note) in the low band: the
    // hold keeps the followers from rippling with each half cycle.
    std::vector<float> x ((size_t) fs);
    for (size_t n = 0; n < x.size(); ++n)
        x[n] = (float) (0.5 * std::sin (2.0 * std::numbers::pi * 50.0 * (double) n / fs));
    const auto r = run (x, amounts (1.0, 1.0), {}, 30.0);
    double lo = 1e9, hi = -1e9;
    for (size_t n = x.size() / 2; n < x.size(); ++n)
    {
        lo = std::min (lo, r.gainDb[n]);
        hi = std::max (hi, r.gainDb[n]);
    }
    std::printf ("50 Hz steady: gain %.3f .. %.3f dB\n", lo, hi);
    EXPECT_LT (hi - lo, 0.5);

    // Same idea in the Low Mid band (lowest 120 Hz) with a 150 Hz tone.
    for (size_t n = 0; n < x.size(); ++n)
        x[n] = (float) (0.5 * std::sin (2.0 * std::numbers::pi * 150.0 * (double) n / fs));
    const auto r2 = run (x, amounts (1.0, 1.0), {}, 120.0);
    lo = 1e9, hi = -1e9;
    for (size_t n = x.size() / 2; n < x.size(); ++n)
    {
        lo = std::min (lo, r2.gainDb[n]);
        hi = std::max (hi, r2.gainDb[n]);
    }
    EXPECT_LT (hi - lo, 0.5);
}

TEST (TransientShaper, MidOnlyLeavesTheSideAlone)
{
    const auto x = kick();
    auto s = amounts (1.0, 1.0);
    s.channels = TransientShaper::Channels::mid;
    const auto r = run (x, s, x);
    EXPECT_EQ (r.side, x);
    EXPECT_GT (rmsDb (r.mid, onset, fiveMs) - rmsDb (x, onset, fiveMs), 6.0);
}

TEST (TransientShaper, LinkedDetectionMovesMidAndSideTogether)
{
    // The hit is on the Mid only; the Side carries a steady tone.
    const auto m = kick();
    std::vector<float> side (m.size());
    for (size_t n = 0; n < side.size(); ++n)
        side[n] = (float) (0.05 * std::sin (2.0 * std::numbers::pi * 3000.0 * (double) n / fs));

    auto s = amounts (1.0, 0.0);
    s.link = true;
    const auto linked = run (m, s, side);
    s.link = false;
    const auto unlinked = run (m, s, side);
    const auto sideAlone = run (std::vector<float> (m.size(), 0.0f), s, side);
    // Unlinked, the Side follows only its own level: the Mid's hit changes nothing.
    EXPECT_EQ (unlinked.side, sideAlone.side);
    // Linked, the Side is lifted with the Mid's hit.
    EXPECT_GT (rmsDb (linked.side, onset, fiveMs) - rmsDb (sideAlone.side, onset, fiveMs), 6.0);
}

TEST (TransientShaper, LookaheadRaisesTheGainBeforeTheHit)
{
    const auto x = kick();
    // Audio 240 samples late (5 ms), detector 144 earlier than the audio (3 ms lookahead).
    const auto r = run (x, amounts (1.0, 0.0), {}, 30.0, 240, 96);
    const auto heard = onset + 240;   // the hit as it comes out
    EXPECT_GT (r.gainDb[(size_t) heard], 6.0);   // already up when the hit arrives
    const auto plain = run (x, amounts (1.0, 0.0));
    EXPECT_LT (plain.gainDb[(size_t) onset], 1.0);   // without lookahead it starts from 0
}

TEST (TransientShaper, SpeedStretchesTheWindow)
{
    const auto x = kick();
    auto s = amounts (1.0, 0.0);
    s.speed = 0.5;
    const auto fast = run (x, s);
    s.speed = 2.0;
    const auto slow = run (x, s);
    // A slower detector keeps the boost up for longer after the onset.
    EXPECT_GT (meanDb (slow.gainDb, onset + 4 * fiveMs, 4 * fiveMs), meanDb (fast.gainDb, onset + 4 * fiveMs, 4 * fiveMs) + 1.0);
}
