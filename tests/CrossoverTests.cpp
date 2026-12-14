#include "dsp/BandEngine.h"
#include "dsp/Crossover.h"
#include "TestSignals.h"

#include <gtest/gtest.h>

#include <cmath>
#include <complex>
#include <numbers>
#include <vector>

using namespace tmq::dsp;

namespace
{
    constexpr double fs = 48000.0;
    const std::array<double, 3> defaults { 120.0, 1000.0, 6000.0 };

    std::vector<double> logFrequencies (double lo = 20.0, double hi = 20000.0, int n = 61)
    {
        std::vector<double> f;
        for (int i = 0; i < n; ++i)
            f.push_back (lo * std::pow (hi / lo, i / double (n - 1)));
        return f;
    }

    double db (double v) { return 20.0 * std::log10 (v); }

    /** Runs a Crossover4 on an impulse and returns band b's output. */
    std::vector<double> impulseResponse (int band, const std::array<double, 3>& hz, int length = 1 << 14, double rate = fs)
    {
        std::array<SvfCoefficients, 3> c;
        for (size_t i = 0; i < 3; ++i)
            c[i].set (hz[i], rate);
        Crossover4 x;
        Crossover4::Bands out;
        std::vector<double> h ((size_t) length);
        for (int n = 0; n < length; ++n)
        {
            x.process (n == 0 ? 1.0 : 0.0, c, out);
            h[(size_t) n] = out[(size_t) band];
        }
        return h;
    }

    std::complex<double> dft (const std::vector<double>& h, double f, double rate = fs)
    {
        std::complex<double> sum = 0.0;
        for (size_t n = 0; n < h.size(); ++n)
            sum += h[n] * std::polar (1.0, -2.0 * std::numbers::pi * f * (double) n / rate);
        return sum;
    }
}

TEST (Crossover, NeutralSumIsFlat)
{
    // The plan's target is +-0.1 dB; the structure gives an exact allpass.
    for (double f : logFrequencies())
    {
        std::complex<double> sum = 0.0;
        for (int b = 0; b < 4; ++b)
            sum += Crossover4::response (b, defaults, f, fs);
        EXPECT_NEAR (db (std::abs (sum)), 0.0, 1.0e-9) << f;
    }
}

TEST (Crossover, TimeDomainMatchesTheTransferFunction)
{
    for (int b = 0; b < 4; ++b)
    {
        const auto h = impulseResponse (b, defaults);
        for (double f : { 50.0, 120.0, 400.0, 1000.0, 3000.0, 6000.0, 15000.0 })
        {
            const auto expected = Crossover4::response (b, defaults, f, fs);
            const auto got = dft (h, f);
            EXPECT_NEAR (std::abs (got - expected), 0.0, 1.0e-6) << "band " << b << " f " << f;
        }
    }
}

TEST (Crossover, SummedImpulseIsAnAllpassInTime)
{
    std::vector<double> sum (1 << 14, 0.0);
    for (int b = 0; b < 4; ++b)
    {
        const auto h = impulseResponse (b, defaults);
        for (size_t n = 0; n < sum.size(); ++n)
            sum[n] += h[n];
    }
    // Energy of an allpass impulse response is 1.
    double energy = 0.0;
    for (auto v : sum)
        energy += v * v;
    EXPECT_NEAR (energy, 1.0, 1.0e-6);

    // And CrossoverAllpass is that same sum.
    std::array<SvfCoefficients, 3> c;
    for (size_t i = 0; i < 3; ++i)
        c[i].set (defaults[i], fs);
    CrossoverAllpass ap;
    for (size_t n = 0; n < sum.size(); ++n)
        ASSERT_NEAR (ap.process (n == 0 ? 1.0 : 0.0, c), sum[n], 1.0e-12) << n;
}

TEST (Crossover, BandsCrossAtMinus6dB)
{
    for (int i = 0; i < 3; ++i)
    {
        const auto f = defaults[(size_t) i];
        EXPECT_NEAR (db (std::abs (Crossover4::response (i, defaults, f, fs))), -6.02, 0.05) << f;
        EXPECT_NEAR (db (std::abs (Crossover4::response (i + 1, defaults, f, fs))), -6.02, 0.05) << f;
    }
}

TEST (Crossover, BandsReject24dBPerOctave)
{
    // An octave and more away, each band is well down: the low band at 2 kHz,
    // the high band at 500 Hz.
    EXPECT_LT (db (std::abs (Crossover4::response (0, defaults, 960.0, fs))), -40.0);
    EXPECT_LT (db (std::abs (Crossover4::response (3, defaults, 750.0, fs))), -40.0);
}

TEST (Crossover, FrequenciesStayInOrderAndApart)
{
    const auto f = CrossoverFrequencies::ordered (5000.0, 200.0, 19990.0);
    EXPECT_LT (f.hz[0], f.hz[1]);
    EXPECT_LT (f.hz[1], f.hz[2]);
    EXPECT_GE (f.hz[1] / f.hz[0], CrossoverFrequencies::minRatio - 1e-9);
    EXPECT_GE (f.hz[2] / f.hz[1], CrossoverFrequencies::minRatio - 1e-9);
    EXPECT_LE (f.hz[2], CrossoverFrequencies::maxHz);

    const auto top = CrossoverFrequencies::ordered (20000.0, 20000.0, 20000.0);
    EXPECT_NEAR (top.hz[2], 20000.0, 1e-9);
    EXPECT_NEAR (top.hz[1], 20000.0 / CrossoverFrequencies::minRatio, 1e-6);

    const auto bottom = CrossoverFrequencies::ordered (20.0, 20.0, 20.0);
    EXPECT_NEAR (bottom.hz[0], 20.0, 1e-9);
    EXPECT_GT (bottom.hz[2], bottom.hz[1]);

    const auto fine = CrossoverFrequencies::ordered (120.0, 1000.0, 6000.0);
    EXPECT_EQ (fine.hz, defaults);
}

namespace
{
    /** Largest second difference of the output while a sine plays, relative
        to the steady state's: a step or click shows as a spike. */
    double sweepClickRatio (bool sweep, double* levelChangeDb = nullptr)
    {
        BandEngine engine;
        engine.setCrossovers (CrossoverFrequencies::ordered (120.0, 1000.0, 6000.0));
        engine.prepare (fs);
        const int total = (int) fs;
        std::vector<float> m ((size_t) total);
        for (int n = 0; n < total; ++n)
            m[(size_t) n] = (float) (0.5 * std::sin (2.0 * std::numbers::pi * 700.0 * n / fs));
        std::vector<float> in = m;

        double steady = 0.0, during = 0.0, inE = 0.0, outE = 0.0;
        constexpr int block = 64;
        for (int start = 0; start < total; start += block)
        {
            // Jump the first crossover across the tone and back, in big steps.
            if (sweep && start == total / 4)
                engine.setCrossovers (CrossoverFrequencies::ordered (2000.0, 3000.0, 6000.0));
            if (sweep && start == total / 2)
                engine.setCrossovers (CrossoverFrequencies::ordered (60.0, 1000.0, 6000.0));
            engine.process (m.data() + start, nullptr, block);
        }
        for (int n = 2; n < total; ++n)
        {
            const auto d2 = std::abs (m[(size_t) n] - 2.0 * m[(size_t) n - 1] + m[(size_t) n - 2]);
            (n < total / 4 ? steady : during) = std::max (n < total / 4 ? steady : during, (double) d2);
            if (n > total * 7 / 8)
            {
                inE += in[(size_t) n] * in[(size_t) n];
                outE += m[(size_t) n] * m[(size_t) n];
            }
        }
        if (levelChangeDb != nullptr)
            *levelChangeDb = 10.0 * std::log10 (outE / inE);
        return during / steady;
    }
}

TEST (Crossover, MovesWithoutZipperNoise)
{
    double level = 0.0;
    // A sudden jump in the parameter becomes a 20 ms glide: the output's
    // curvature stays within a few percent of the steady sine's.
    EXPECT_LT (sweepClickRatio (true, &level), 1.1);
    EXPECT_NEAR (level, 0.0, 0.01);   // and the neutral sum stays flat after the move
}

TEST (BandEngine, NeutralIsTheCrossoverAllpass)
{
    BandEngine engine;
    engine.prepare (fs);
    for (double f : { 40.0, 120.0, 1000.0, 6000.0, 15000.0 })
    {
        engine.reset();
        const auto g = tmq::test::measureGainDb ([&engine] (float* d, int n) { engine.process (d, nullptr, n); }, f, fs);
        EXPECT_NEAR (g, 0.0, 0.005) << f;
    }
}

namespace
{
    std::pair<double, double> midSideGainDb (BandEngine& engine, double f)
    {
        engine.reset();
        std::vector<float> m ((size_t) fs), s ((size_t) fs);
        for (size_t n = 0; n < m.size(); ++n)
            m[n] = s[n] = (float) (0.25 * std::sin (2.0 * std::numbers::pi * f * (double) n / fs));
        for (size_t start = 0; start < m.size(); start += 256)
            engine.process (m.data() + start, s.data() + start, (int) std::min<size_t> (256, m.size() - start));
        double e = 0.0, em = 0.0, es = 0.0;
        for (size_t n = m.size() / 2; n < m.size(); ++n)
        {
            const auto x = 0.25 * std::sin (2.0 * std::numbers::pi * f * (double) n / fs);
            e += x * x;
            em += (double) m[n] * m[n];
            es += (double) s[n] * s[n];
        }
        return { 10 * std::log10 (em / e), 10 * std::log10 (es / e) };
    }
}

TEST (BandEngine, TrimFollowsTheBandsMode)
{
    using Mode = BandEngine::Mode;
    BandEngine engine;
    engine.prepare (fs);

    // Low Mid (band 2, 120 Hz..1 kHz) at -6 dB, in each mode; measured mid-band.
    struct Case { Mode mode; double mid, side; };
    for (const auto& c : { Case { Mode::stereo, -6.0, -6.0 }, Case { Mode::mid, -6.0, 0.0 },
                           Case { Mode::side, 0.0, -6.0 }, Case { Mode::split, -6.0, -6.0 } })
    {
        engine.setBand (1, { true, c.mode, -6.0 });
        engine.snapToTargets();
        const auto [m, s] = midSideGainDb (engine, 350.0);
        EXPECT_NEAR (m, c.mid, 0.25) << (int) c.mode;
        EXPECT_NEAR (s, c.side, 0.25) << (int) c.mode;
    }

    // A band that is off ignores its trim.
    engine.setBand (1, { false, Mode::stereo, -6.0 });
    engine.snapToTargets();
    EXPECT_NEAR (midSideGainDb (engine, 350.0).first, 0.0, 0.01);
}

TEST (BandEngine, SoloPlaysOnlyThatBand)
{
    BandEngine engine;
    engine.prepare (fs);
    engine.setSolo (2);   // High Mid, 1..6 kHz
    engine.snapToTargets();
    EXPECT_NEAR (midSideGainDb (engine, 2500.0).first, 0.0, 0.5);
    EXPECT_LT (midSideGainDb (engine, 200.0).first, -30.0);
    EXPECT_LT (midSideGainDb (engine, 15000.0).first, -30.0);

    // Soloing a Mid band: the Side is silent.
    engine.setBand (2, { true, BandEngine::Mode::mid, 0.0 });
    engine.snapToTargets();
    const auto [m, s] = midSideGainDb (engine, 2500.0);
    EXPECT_NEAR (m, 0.0, 0.5);
    EXPECT_LT (s, -100.0);

    engine.setSolo (-1);
    engine.snapToTargets();
    EXPECT_NEAR (midSideGainDb (engine, 200.0).first, 0.0, 0.01);
}

TEST (Crossover4Pair, MatchesTwoSingleChannelCrossovers)
{
    // The SIMD-friendly pair must give, lane by lane, what Crossover4 gives,
    // also while the crossovers move (to rounding: a compiler may fuse
    // multiply-adds differently in the two).
    tmq::dsp::Crossover4 a, b;
    tmq::dsp::Crossover4Pair pair;
    tmq::dsp::CrossoverSmoother smoother;
    smoother.prepare (96000.0, tmq::dsp::CrossoverFrequencies {});
    std::array<tmq::dsp::SvfCoefficients, 3> c {};
    unsigned seed = 1;
    auto noise = [&seed] { seed = seed * 1664525u + 1013904223u; return static_cast<double> (seed >> 8) / 8388608.0 - 1.0; };
    for (int i = 0; i < 20000; ++i)
    {
        if (i == 5000)
            smoother.setTarget (tmq::dsp::CrossoverFrequencies::ordered (300.0, 2000.0, 9000.0));
        smoother.next (c);
        const auto x0 = noise(), x1 = noise();
        tmq::dsp::Crossover4::Bands o0, o1;
        tmq::dsp::Crossover4Pair::Bands op;
        a.process (x0, c, o0);
        b.process (x1, c, o1);
        pair.process ({ x0, x1 }, c, op);
        for (size_t band = 0; band < 4; ++band)
        {
            ASSERT_NEAR (op[band][0], o0[band], 1.0e-12) << i << " band " << band;
            ASSERT_NEAR (op[band][1], o1[band], 1.0e-12) << i << " band " << band;
        }
    }
}
