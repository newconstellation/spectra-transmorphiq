#pragma once

#include "BandSaturator.h"
#include "Crossover.h"
#include "TransientShaper.h"

#include <algorithm>
#include <array>
#include <cmath>

namespace tmq::dsp
{

/** The per-band engine on the Mid/Side signal, at the processing
    (oversampled) rate: crossover, then per band the processing for the
    band's part of the image, then the sum.

    Per band: routing (Stereo, Mid, Side, M/S split), the transient shaper
    on the band's part of the image, the saturator (BandSaturator), in the
    order the Order switch sets, and the band's trim. With every band
    neutral and Sat Mix at 0 the output is the crossover's allpass sum, one
    saturator latency late: flat magnitude.

    Changing the order dips the output (5 ms out, switch, 5 ms in) instead
    of crossfading: both orders would have to run, with their own state, to
    crossfade.

    Plain C++, no allocation; run on the audio thread. */
class BandEngine
{
public:
    static constexpr int numBands = Crossover4::numBands;

    /** Which part of the stereo image a band works on (as tmq::BandMode). */
    enum class Mode { stereo = 0, mid, side, split };

    /** Order inside each band (as tmq::Order). */
    enum class Order { transientFirst = 0, saturationFirst };

    static constexpr double orderFadeSeconds = 0.005;

    struct BandSettings
    {
        bool on = true;
        Mode mode = Mode::stereo;
        double trimDb = 0.0;
    };

    static constexpr double gainSmoothingSeconds = 0.02;

    /** Lowest frequency the bottom band's detector holds for (Hz). */
    static constexpr double lowestBandHz = 30.0;

    /** maxDelaySamples: room for the lookahead, at the processing rate.
        oversamplingFactor: processing rate / base rate (for the saturators'
        latency pad). */
    void prepare (double processingRate, int maxDelaySamples = 0, int oversamplingFactor = 1,
                  AnalogSaturator::AntiAlias antiAlias = AnalogSaturator::AntiAlias::adaa1)
    {
        rate = processingRate > 0.0 ? processingRate : 48000.0;
        for (int b = 0; b < numBands; ++b)
        {
            shapers[(size_t) b].prepare (rate, lowestFrequency (b), maxDelaySamples);
            saturators[(size_t) b].prepare (rate, oversamplingFactor, antiAlias);
        }
        orderStep = 1.0 / std::max (1.0, orderFadeSeconds * rate);
        order = targetOrder;
        orderGain = 1.0;
        gainCoefficient = std::exp (-1.0 / (gainSmoothingSeconds * rate));
        traceHop = std::max (1, (int) std::lround (traceSeconds * rate));
        clearTelemetry();
        smoother.prepare (rate, crossovers);
        smoother.snap();
        smoother.next (coefficients);
        updateGainTargets();
        snapGains();
        reset();
    }

    void reset() noexcept
    {
        splitter.reset();
        for (auto& t : shapers)
            t.reset();
        for (auto& t : saturators)
            t.reset();
    }

    /** Base-rate samples the saturators add (the same on every band). */
    static constexpr int saturationLatency (int oversamplingFactor) noexcept { return BandSaturator::latency (oversamplingFactor); }

    void setCrossovers (const CrossoverFrequencies& f) noexcept
    {
        crossovers = f;
        smoother.setTarget (f);
        for (int b = 0; b < numBands; ++b)
            shapers[(size_t) b].setLowestFrequency (lowestFrequency (b));
    }

    void setShaper (int band, const TransientShaper::Settings& s) noexcept { shapers[(size_t) band].setSettings (s); }

    void setSaturation (int band, const BandSaturator::Settings& s) noexcept { saturators[(size_t) band].setSettings (s); }

    void setOrder (Order o) noexcept { targetOrder = o; }

    /** Auto-gain match of a band's saturator right now (linear). */
    double saturationAutoGain (int band) const noexcept { return saturators[(size_t) band].autoGain(); }

    /** Lookahead: every band's audio is delayed the same, the detectors less. */
    void setDelays (int audioSamples, int detectorSamples) noexcept
    {
        for (auto& t : shapers)
            t.setDelays (audioSamples, detectorSamples);
    }

    /** Current transient gain of a band (channel 0 = Mid, 1 = Side), in dB. */
    double shaperGainDb (int band, int channel) const noexcept { return shapers[(size_t) band].getGainDb (channel); }

    /** Jumps to the targets (on prepare, or when the processing restarts). */
    void snapToTargets() noexcept
    {
        smoother.snap();
        smoother.next (coefficients);
        snapGains();
        for (auto& t : saturators)
            t.snap();
        order = targetOrder;
        orderGain = 1.0;
    }

    void setBand (int band, const BandSettings& s) noexcept
    {
        settings[(size_t) band] = s;
        updateGainTargets();
    }

    /** -1 for none; otherwise only that band's region (and part of the image) plays. */
    void setSolo (int band) noexcept
    {
        solo = band >= 0 && band < numBands ? band : -1;
        updateGainTargets();
    }

    // ---- Telemetry for the editor (read by the caller after process()) ----

    /** One step of the gain trace: per band and channel (0 = Mid, 1 = Side),
        the transient gain in dB furthest from 0 over the step. */
    struct TraceFrame { std::array<std::array<float, 2>, numBands> db {}; };
    static constexpr double traceSeconds = 0.002;
    static constexpr int maxTraceFrames = 256;

    /** The trace frames completed since the last call; resets the list. */
    int takeTraceFrames (const TraceFrame*& frames) noexcept
    {
        frames = traceFrames.data();
        const auto n = numTraceFrames;
        numTraceFrames = 0;
        return n;
    }

    /** Peak level of a band's signal where it enters the saturator (before
        the drive), since the last call: max(|L|, |R|) for a Stereo band,
        the larger of the processed channels otherwise. Linear. */
    float takeSaturatorInputPeak (int band) noexcept
    {
        const auto p = saturatorPeak[(size_t) band];
        saturatorPeak[(size_t) band] = 0.0f;
        return p;
    }

    void clearTelemetry() noexcept
    {
        numTraceFrames = 0;
        traceCount = 0;
        traceHold = {};
        saturatorPeak = {};
    }

    /** In place on Mid and Side (side may be null for mono). */
    void process (float* mid, float* side, int numSamples) noexcept
    {
        Crossover4Pair::Bands split {};
        for (int i = 0; i < numSamples; ++i)
        {
            smoother.next (coefficients);
            stepGains();
            stepOrder();
            const bool saturationFirst = order == Order::saturationFirst;

            splitter.process ({ static_cast<double> (mid[i]), side != nullptr ? static_cast<double> (side[i]) : 0.0 },
                              coefficients, split);

            double m = 0.0, s = 0.0;
            for (size_t b = 0; b < numBands; ++b)
            {
                auto bandMid = static_cast<float> (split[b][0]);
                auto bandSide = side != nullptr ? static_cast<float> (split[b][1]) : 0.0f;
                if (saturationFirst)
                {
                    notePeak (b, bandMid, bandSide);
                    saturators[b].process (bandMid, bandSide);
                }
                shapers[b].process (bandMid, bandSide);
                if (! saturationFirst)
                {
                    notePeak (b, bandMid, bandSide);
                    saturators[b].process (bandMid, bandSide);
                }
                for (size_t ch = 0; ch < 2; ++ch)
                {
                    const auto db = static_cast<float> (shapers[b].getGainDb ((int) ch));
                    auto& hold = traceHold.db[b][ch];
                    if (std::abs (db) > std::abs (hold))
                        hold = db;
                }
                m += gains[b][0] * bandMid;
                s += gains[b][1] * bandSide;
            }
            mid[i] = static_cast<float> (orderGain * m);
            if (side != nullptr)
                side[i] = static_cast<float> (orderGain * s);

            if (++traceCount >= traceHop)
            {
                traceCount = 0;
                if (numTraceFrames < maxTraceFrames)
                    traceFrames[(size_t) numTraceFrames++] = traceHold;
                traceHold = {};
            }
        }
    }

    /** The coefficients in use right now, to keep a parallel path in phase. */
    const std::array<SvfCoefficients, 3>& currentCoefficients() const noexcept { return coefficients; }

    /** Linear gain applied to a band's channel (0 = Mid, 1 = Side) right now. */
    double bandGain (int band, int channel) const noexcept { return gains[(size_t) band][(size_t) channel]; }

private:
    double lowestFrequency (int band) const noexcept
    {
        return band == 0 ? lowestBandHz : crossovers.hz[(size_t) band - 1];
    }

    void notePeak (size_t b, float m, float s) noexcept
    {
        const auto mode = settings[b].mode;
        const auto level = mode == Mode::stereo ? std::abs (m) + std::abs (s)          // max(|M + S|, |M - S|)
                         : mode == Mode::mid ? std::abs (m)
                         : mode == Mode::side ? std::abs (s)
                                              : std::max (std::abs (m), std::abs (s));
        saturatorPeak[b] = std::max (saturatorPeak[b], level);
    }

    static bool appliesTo (Mode mode, int channel) noexcept
    {
        return mode == Mode::stereo || mode == Mode::split || (mode == Mode::mid) == (channel == 0);
    }

    void updateGainTargets() noexcept
    {
        for (size_t b = 0; b < numBands; ++b)
        {
            const auto& s = settings[b];
            const auto trim = std::pow (10.0, s.trimDb / 20.0);
            for (int ch = 0; ch < 2; ++ch)
            {
                const bool applies = appliesTo (s.mode, ch);
                double g = s.on && applies ? trim : 1.0;
                if (solo >= 0)
                    g = (int) b == solo && applies ? g : 0.0;
                targets[b][(size_t) ch] = g;
            }
        }
    }

    void snapGains() noexcept { gains = targets; }

    void stepOrder() noexcept
    {
        if (order != targetOrder)
        {
            orderGain = std::max (0.0, orderGain - orderStep);
            if (orderGain <= 0.0)
                order = targetOrder;
        }
        else if (orderGain < 1.0)
            orderGain = std::min (1.0, orderGain + orderStep);
    }

    void stepGains() noexcept
    {
        for (size_t b = 0; b < numBands; ++b)
            for (size_t ch = 0; ch < 2; ++ch)
            {
                auto& g = gains[b][ch];
                const auto t = targets[b][ch];
                g = std::abs (t - g) < 1.0e-7 ? t : t + gainCoefficient * (g - t);
            }
    }

    double rate = 48000.0, gainCoefficient = 0.0;
    CrossoverFrequencies crossovers;
    CrossoverSmoother smoother;
    std::array<SvfCoefficients, 3> coefficients {};
    Crossover4Pair splitter;   // Mid and Side together
    std::array<TransientShaper, numBands> shapers;
    std::array<BandSaturator, numBands> saturators;
    Order order = Order::transientFirst, targetOrder = Order::transientFirst;
    double orderGain = 1.0, orderStep = 1.0;
    std::array<BandSettings, numBands> settings {};
    std::array<std::array<double, 2>, numBands> gains {}, targets {};
    int solo = -1;

    std::array<TraceFrame, maxTraceFrames> traceFrames {};
    TraceFrame traceHold {};
    int numTraceFrames = 0, traceCount = 0, traceHop = 96;
    std::array<float, numBands> saturatorPeak {};
};

} // namespace tmq::dsp
