#pragma once

#include "Crossover.h"

#include <array>
#include <cmath>

namespace tmq::dsp
{

/** The per-band engine on the Mid/Side signal, at the processing
    (oversampled) rate: crossover, then per band the processing for the
    band's part of the image, then the sum.

    So far each band carries its routing (Stereo, Mid, Side, M/S split) and
    its trim; the transient shaper and the saturator slot in per band in the
    next milestones. With every band neutral the output is the crossover's
    allpass sum: flat magnitude.

    Plain C++, no allocation; run on the audio thread. */
class BandEngine
{
public:
    static constexpr int numBands = Crossover4::numBands;

    /** Which part of the stereo image a band works on (as tmq::BandMode). */
    enum class Mode { stereo = 0, mid, side, split };

    struct BandSettings
    {
        bool on = true;
        Mode mode = Mode::stereo;
        double trimDb = 0.0;
    };

    static constexpr double gainSmoothingSeconds = 0.02;

    void prepare (double processingRate) noexcept
    {
        rate = processingRate > 0.0 ? processingRate : 48000.0;
        gainCoefficient = std::exp (-1.0 / (gainSmoothingSeconds * rate));
        smoother.prepare (rate, crossovers);
        smoother.snap();
        smoother.next (coefficients);
        updateGainTargets();
        snapGains();
        reset();
    }

    void reset() noexcept
    {
        for (auto& x : splitters)
            x.reset();
    }

    void setCrossovers (const CrossoverFrequencies& f) noexcept
    {
        crossovers = f;
        smoother.setTarget (f);
    }

    /** Jumps to the targets (on prepare, or when the processing restarts). */
    void snapToTargets() noexcept
    {
        smoother.snap();
        smoother.next (coefficients);
        snapGains();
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

    /** In place on Mid and Side (side may be null for mono). */
    void process (float* mid, float* side, int numSamples) noexcept
    {
        Crossover4::Bands bm {}, bs {};
        for (int i = 0; i < numSamples; ++i)
        {
            smoother.next (coefficients);
            stepGains();

            splitters[0].process (mid[i], coefficients, bm);
            double m = 0.0;
            for (size_t b = 0; b < numBands; ++b)
                m += gains[b][0] * bm[b];
            mid[i] = static_cast<float> (m);

            if (side != nullptr)
            {
                splitters[1].process (side[i], coefficients, bs);
                double s = 0.0;
                for (size_t b = 0; b < numBands; ++b)
                    s += gains[b][1] * bs[b];
                side[i] = static_cast<float> (s);
            }
        }
    }

    /** The coefficients in use right now, to keep a parallel path in phase. */
    const std::array<SvfCoefficients, 3>& currentCoefficients() const noexcept { return coefficients; }

    /** Linear gain applied to a band's channel (0 = Mid, 1 = Side) right now. */
    double bandGain (int band, int channel) const noexcept { return gains[(size_t) band][(size_t) channel]; }

private:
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
    std::array<Crossover4, 2> splitters;
    std::array<BandSettings, numBands> settings {};
    std::array<std::array<double, 2>, numBands> gains {}, targets {};
    int solo = -1;
};

} // namespace tmq::dsp
