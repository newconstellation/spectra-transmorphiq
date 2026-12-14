#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <complex>
#include <numbers>

namespace tmq::dsp
{

/** Four-band Linkwitz-Riley crossover (24 dB/oct) built from trapezoidal
    (TPT) state-variable filters, double precision. See
    prototype/transmorphiq_proto.py for the reference.

    Topology, per channel:
        x -> split(xo1) -> band 1 | rest -> split(xo2) -> band 2 | rest -> split(xo3) -> band 3 | band 4
    Each split is an LR4 pair: two cascaded Butterworth low-passes and two
    cascaded Butterworth high-passes, whose sum is the 2nd-order allpass
    AP(fc). Band 1 then passes AP(xo2) and AP(xo3), band 2 passes AP(xo3), so
    every band carries the same phase and the four sum to
    AP(xo1) * AP(xo2) * AP(xo3): flat magnitude.

    The coefficients are shared by every channel and may change every
    sample (the TPT structure stays well behaved under modulation). Plain
    C++, no allocation; run on the audio thread. */

/** Coefficients of one Butterworth (Q = 1/sqrt2) TPT SVF at one frequency. */
struct SvfCoefficients
{
    static constexpr double k = std::numbers::sqrt2;
    double g = 0.0, a1 = 1.0, a2 = 0.0, a3 = 0.0;

    void set (double freqHz, double sampleRate) noexcept
    {
        const auto f = std::clamp (freqHz, 1.0, 0.49 * sampleRate);
        g = std::tan (std::numbers::pi * f / sampleRate);
        a1 = 1.0 / (1.0 + g * (g + k));
        a2 = g * a1;
        a3 = g * a2;
    }
};

/** State of one SVF. tick() returns the low-pass, raw band-pass and high-pass. */
struct SvfState
{
    double ic1 = 0.0, ic2 = 0.0;

    void tick (const SvfCoefficients& c, double x, double& lp, double& bp, double& hp) noexcept
    {
        const auto v3 = x - ic2;
        const auto v1 = c.a1 * ic1 + c.a2 * v3;
        const auto v2 = ic2 + c.a2 * ic1 + c.a3 * v3;
        ic1 = 2.0 * v1 - ic1;
        ic2 = 2.0 * v2 - ic2;
        lp = v2;
        bp = v1;
        hp = x - SvfCoefficients::k * v1 - v2;
    }

    double lowPass (const SvfCoefficients& c, double x) noexcept  { double lp, bp, hp; tick (c, x, lp, bp, hp); return lp; }
    double highPass (const SvfCoefficients& c, double x) noexcept { double lp, bp, hp; tick (c, x, lp, bp, hp); return hp; }

    /** The LR4 sum: AP = x - 2k * bp (2nd-order allpass, Q = 1/sqrt2). */
    double allPass (const SvfCoefficients& c, double x) noexcept
    {
        double lp, bp, hp;
        tick (c, x, lp, bp, hp);
        return x - 2.0 * SvfCoefficients::k * bp;
    }

    void reset() noexcept { ic1 = ic2 = 0.0; }
};

/** The three crossover frequencies, kept in order and apart. */
struct CrossoverFrequencies
{
    /** Neighbouring crossovers stay at least this ratio apart (about 1/3 octave). */
    static constexpr double minRatio = 1.26;
    static constexpr double minHz = 20.0, maxHz = 20000.0;

    std::array<double, 3> hz { 120.0, 1000.0, 6000.0 };

    /** Orders the requested frequencies: each one is pushed up past the one
        below it if needed, then, from the top, pushed down below the one
        above, so the three always fit between minHz and maxHz. */
    static CrossoverFrequencies ordered (double a, double b, double c) noexcept
    {
        CrossoverFrequencies f { { a, b, c } };
        for (auto& v : f.hz)
            v = std::clamp (v, minHz, maxHz);
        f.hz[1] = std::max (f.hz[1], f.hz[0] * minRatio);
        f.hz[2] = std::max (f.hz[2], f.hz[1] * minRatio);
        f.hz[2] = std::min (f.hz[2], maxHz);
        f.hz[1] = std::min (f.hz[1], f.hz[2] / minRatio);
        f.hz[0] = std::min (f.hz[0], f.hz[1] / minRatio);
        return f;
    }
};

/** Glides the crossover frequencies towards their targets, in octaves, so a
    move is smooth and its speed does not depend on the distance. */
class CrossoverSmoother
{
public:
    static constexpr double timeSeconds = 0.02;

    void prepare (double sampleRate, const CrossoverFrequencies& start) noexcept
    {
        rate = sampleRate > 0.0 ? sampleRate : 48000.0;
        coefficient = std::exp (-1.0 / (timeSeconds * rate));
        for (size_t i = 0; i < 3; ++i)
            current[i] = target[i] = std::log2 (start.hz[i]);
        dirty = true;
    }

    void setTarget (const CrossoverFrequencies& f) noexcept
    {
        for (size_t i = 0; i < 3; ++i)
            target[i] = std::log2 (f.hz[i]);
    }

    void snap() noexcept
    {
        current = target;
        dirty = true;
    }

    /** Advances one sample. Returns true when the coefficients changed. */
    bool next (std::array<SvfCoefficients, 3>& coefficients) noexcept
    {
        bool moving = false;
        for (size_t i = 0; i < 3; ++i)
        {
            const auto d = target[i] - current[i];
            if (std::abs (d) > 1.0e-7)
            {
                current[i] = target[i] - coefficient * d;
                moving = true;
            }
            else
            {
                current[i] = target[i];
            }
        }
        if (! moving && ! dirty)
            return false;
        for (size_t i = 0; i < 3; ++i)
            coefficients[i].set (std::exp2 (current[i]), rate);
        dirty = moving;   // one more update lands exactly on the target
        return true;
    }

    double currentHz (int index) const noexcept { return std::exp2 (current[(size_t) index]); }

private:
    double rate = 48000.0, coefficient = 0.0;
    std::array<double, 3> current {}, target {};
    bool dirty = true;
};

/** One channel of the four-band split. */
class Crossover4
{
public:
    static constexpr int numBands = 4;
    using Bands = std::array<double, numBands>;

    void process (double x, const std::array<SvfCoefficients, 3>& c, Bands& out) noexcept
    {
        double rest = x;
        for (size_t s = 0; s < 3; ++s)
        {
            // The first Butterworth of the low and the high side see the same
            // input with the same coefficients: one SVF gives both.
            double lp1, bp1, hp1;
            first[s].tick (c[s], rest, lp1, bp1, hp1);
            out[s] = lowSecond[s].lowPass (c[s], lp1);
            rest = highSecond[s].highPass (c[s], hp1);
        }
        out[3] = rest;

        // Phase compensation for the lower bands.
        out[0] = ap0b.allPass (c[2], ap0a.allPass (c[1], out[0]));
        out[1] = ap1.allPass (c[2], out[1]);
    }

    void reset() noexcept
    {
        for (auto* stage : { &first, &lowSecond, &highSecond })
            for (auto& f : *stage)
                f.reset();
        ap0a.reset();
        ap0b.reset();
        ap1.reset();
    }

    /** Transfer function of one band at a frequency (for tests and the display). */
    static std::complex<double> response (int band, const std::array<double, 3>& crossoverHz,
                                          double freqHz, double sampleRate) noexcept
    {
        using C = std::complex<double>;
        const auto z = std::polar (1.0, 2.0 * std::numbers::pi * freqHz / sampleRate);
        auto stage = [&] (double fc)
        {
            const auto g = std::tan (std::numbers::pi * std::clamp (fc, 1.0, 0.49 * sampleRate) / sampleRate);
            const C s = (z - 1.0) / ((z + 1.0) * g);
            const C d = s * s + SvfCoefficients::k * s + 1.0;
            struct R { C lp, hp, ap; };
            const C lp = 1.0 / d, hp = s * s / d;
            return R { lp * lp, hp * hp, (s * s - SvfCoefficients::k * s + 1.0) / d };
        };
        const auto s0 = stage (crossoverHz[0]), s1 = stage (crossoverHz[1]), s2 = stage (crossoverHz[2]);
        switch (band)
        {
            case 0:  return s0.lp * s1.ap * s2.ap;
            case 1:  return s0.hp * s1.lp * s2.ap;
            case 2:  return s0.hp * s1.hp * s2.lp;
            default: return s0.hp * s1.hp * s2.hp;
        }
    }

private:
    std::array<SvfState, 3> first {}, lowSecond {}, highSecond {};
    SvfState ap0a, ap0b, ap1;
};

/** Two channels of Crossover4 (Mid and Side) in lock step, laid out so the
    compiler can run both lanes in one SIMD register (SSE2 / NEON). The same
    arithmetic as Crossover4, lane by lane (identical up to how the compiler
    fuses multiply-adds). */
class Crossover4Pair
{
public:
    static constexpr int numBands = Crossover4::numBands;
    using Lanes = std::array<double, 2>;
    using Bands = std::array<Lanes, numBands>;   // [band][lane]

    void process (const Lanes& x, const std::array<SvfCoefficients, 3>& c, Bands& out) noexcept
    {
        Lanes rest = x;
        for (size_t s = 0; s < 3; ++s)
        {
            Lanes lp1, hp1, lp2, hp2;
            first[s].tick (c[s], rest, &lp1, &hp1);
            lowSecond[s].tick (c[s], lp1, &lp2, nullptr);
            highSecond[s].tick (c[s], hp1, nullptr, &hp2);
            out[s] = lp2;
            rest = hp2;
        }
        out[3] = rest;
        out[0] = ap0b.allPass (c[2], ap0a.allPass (c[1], out[0]));
        out[1] = ap1.allPass (c[2], out[1]);
    }

    void reset() noexcept
    {
        for (auto* stage : { &first, &lowSecond, &highSecond })
            for (auto& f : *stage)
                f.reset();
        ap0a.reset();
        ap0b.reset();
        ap1.reset();
    }

private:
    struct State
    {
        Lanes ic1 {}, ic2 {};

        void tick (const SvfCoefficients& c, const Lanes& x, Lanes* lp, Lanes* hp) noexcept
        {
            Lanes v1, v2;
            for (size_t i = 0; i < 2; ++i)
            {
                const auto v3 = x[i] - ic2[i];
                v1[i] = c.a1 * ic1[i] + c.a2 * v3;
                v2[i] = ic2[i] + c.a2 * ic1[i] + c.a3 * v3;
                ic1[i] = 2.0 * v1[i] - ic1[i];
                ic2[i] = 2.0 * v2[i] - ic2[i];
            }
            if (lp != nullptr)
                *lp = v2;
            if (hp != nullptr)
                for (size_t i = 0; i < 2; ++i)
                    (*hp)[i] = x[i] - SvfCoefficients::k * v1[i] - v2[i];
        }

        Lanes allPass (const SvfCoefficients& c, const Lanes& x) noexcept
        {
            Lanes out;
            for (size_t i = 0; i < 2; ++i)
            {
                const auto v3 = x[i] - ic2[i];
                const auto v1 = c.a1 * ic1[i] + c.a2 * v3;
                const auto v2 = ic2[i] + c.a2 * ic1[i] + c.a3 * v3;
                ic1[i] = 2.0 * v1 - ic1[i];
                ic2[i] = 2.0 * v2 - ic2[i];
                out[i] = x[i] - 2.0 * SvfCoefficients::k * v1;
            }
            return out;
        }

        void reset() noexcept { ic1 = {}; ic2 = {}; }
    };

    std::array<State, 3> first {}, lowSecond {}, highSecond {};
    State ap0a, ap0b, ap1;
};

/** The crossover's neutral sum on its own, AP(xo1) * AP(xo2) * AP(xo3): puts
    a parallel (dry) path in phase with the summed bands. */
class CrossoverAllpass
{
public:
    double process (double x, const std::array<SvfCoefficients, 3>& c) noexcept
    {
        for (size_t s = 0; s < 3; ++s)
            x = ap[s].allPass (c[s], x);
        return x;
    }

    void reset() noexcept
    {
        for (auto& f : ap)
            f.reset();
    }

private:
    std::array<SvfState, 3> ap {};
};

} // namespace tmq::dsp
