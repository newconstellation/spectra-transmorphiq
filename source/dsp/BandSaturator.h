#pragma once

#include "AnalogSaturator.h"

#include <algorithm>
#include <array>
#include <cmath>

namespace tmq::dsp
{

/** One band's saturation on the Mid/Side pair, at the processing rate.

    Drive in, divide out: the saturator sees the band times the drive gain,
    and its output is divided by it again, so small signals keep unity gain
    and Drive changes how far into the curve the band goes. On top of that:

    - Auto-gain on: a slow RMS match (300 ms) of the saturated band to the
      clean one, so heavy drive does not lose level either: Drive changes
      colour, not loudness. Off: the drive gain stays in, as on hardware
      (louder as it is pushed, quieter below 0 dB).
    - Blend Parallel: the band crossfades from clean to saturated with Sat
      Mix. Blend Harmonics: the clean band stays as it is and Sat Mix adds
      only the distortion products: the residual minus its part in phase
      with the clean band (a running least-squares projection), so the
      band's own level and dynamics are not squashed.
    - Domain: Stereo bands saturate Left and Right; M|S, Mid and Side bands
      saturate Mid and Side. Mid or Side alone leaves the other channel clean.
    - Character and domain changes crossfade (10 ms) between two saturator
      instances; every other setting is smoothed.

    The distortion (saturated minus clean) is DC blocked before use, which
    removes the offset the bias leaves and leaves the clean band untouched.
    Every path is padded to whole base-rate samples: latency(factor).

    Plain C++, no allocation; run on the audio thread. */
class BandSaturator
{
public:
    using Character = AnalogSaturator::Character;
    using AntiAlias = AnalogSaturator::AntiAlias;
    enum class Domain { leftRight = 0, midSide };

    struct Settings
    {
        double driveDb = -6.0;
        Character character = Character::tape;
        double asymmetry = 0.0;          // -1..+1
        bool harmonicsOnly = false;
        double mix = 1.0;                // 0..1
        bool autoGain = true;
        Domain domain = Domain::leftRight;
        std::array<bool, 2> applies { true, true };   // Mid, Side
    };

    static constexpr double fadeSeconds = 0.01, smoothingSeconds = 0.02;
    static constexpr double autoGainSeconds = 0.3, projectionSeconds = 0.05;
    static constexpr double dcBlockHz = 3.0;
    static constexpr double minAutoGain = 0.25, maxAutoGain = 4.0;   // -12..+12 dB

    /** Base-rate samples every band's path is delayed by. */
    static constexpr int latency (int factor) noexcept { return AnalogSaturator::LatencyPad::baseLatency (factor); }

    void prepare (double processingRate, int oversamplingFactor, AntiAlias antiAlias = AntiAlias::adaa1) noexcept
    {
        rate = processingRate > 0.0 ? processingRate : 48000.0;
        for (auto& inst : instances)
        {
            for (auto& s : inst.sat)
                s.prepare (rate, antiAlias);
            for (auto& c : inst.clean)
                c.setMode (antiAlias);
        }
        for (auto& c : clean)
            c.setMode (antiAlias);
        for (auto& p : pads)
            p.setOversamplingFactor (oversamplingFactor, antiAlias);
        smoothing = std::exp (-1.0 / (smoothingSeconds * rate));
        autoGainCoefficient = std::exp (-1.0 / (autoGainSeconds * rate));
        projectionCoefficient = std::exp (-1.0 / (projectionSeconds * rate));
        dcCoefficient = std::exp (-2.0 * 3.141592653589793 * dcBlockHz / rate);
        fadeStep = 1.0 / std::max (1.0, fadeSeconds * rate);
        reset();
    }

    void reset() noexcept
    {
        for (auto& inst : instances)
            resetInstance (inst);
        for (auto& c : clean)
            c.reset();
        for (auto& p : pads)
            p.reset();
        resetMeasurements();
        incoming = 1.0;
        snap();
    }

    void setSettings (const Settings& s) noexcept
    {
        auto& current = instances[(size_t) active];
        if (s.character != current.character || s.domain != current.domain)
        {
            if (incoming >= 1.0)
            {
                active ^= 1;
                incoming = 0.0;
            }
            auto& next = instances[(size_t) active];
            resetInstance (next);
            next.character = s.character;
            next.domain = s.domain;
        }
        settings = s;
        updateTargets();
    }

    /** Jumps every smoothed value to its target. */
    void snap() noexcept
    {
        drive = targetDrive;
        asymmetry = settings.asymmetry;
        mix = targetMix;
        harmonics = settings.harmonicsOnly ? 1.0 : 0.0;
        autoWeight = settings.autoGain ? 1.0 : 0.0;
        incoming = 1.0;
        inverseDrive = 1.0 / drive;
        settled = true;
    }

    void process (float& midSample, float& sideSample) noexcept
    {
        step();

        const double in[2] { midSample, sideSample };
        double c[2], r[2] { 0.0, 0.0 };
        for (size_t ch = 0; ch < 2; ++ch)
            c[ch] = clean[ch].process (in[ch]);

        const bool running = mix[0] > 0.0 || mix[1] > 0.0 || targetMix[0] > 0.0 || targetMix[1] > 0.0;
        if (! running)
        {
            // Sat Mix at 0 (or the band off): only the clean band, padded.
            if (! idle)
            {
                idle = true;
                for (auto& inst : instances)
                    resetInstance (inst);
                resetMeasurements();
                projecting = measuring = false;
            }
            midSample = static_cast<float> (pads[0].process (c[0]));
            sideSample = static_cast<float> (pads[1].process (c[1]));
            return;
        }
        else
        {
            idle = false;
            saturate (instances[(size_t) active], in, incoming, r);
            if (incoming < 1.0)
                saturate (instances[(size_t) (active ^ 1)], in, 1.0 - incoming, r);
        }

        // The harmonics projection and the auto-gain measurement only run
        // while they are heard (they restart when they come back).
        const bool project = harmonics > 0.0 || settings.harmonicsOnly;
        const bool measure = autoWeight > 0.0 || settings.autoGain;
        if (project != projecting)
        {
            projection = {};
            projecting = project;
        }
        if (measure != measuring)
        {
            msIn = msOut = 0.0;
            matchGain = 1.0;
            measuring = measure;
        }

        double inPower = 0.0, outPower = 0.0, wet[2], h[2] { 0.0, 0.0 };
        for (size_t ch = 0; ch < 2; ++ch)
        {
            // DC block the distortion only: the bias's offset goes, the clean band stays.
            auto& dc = dcBlock[ch];
            const auto y = r[ch] - dc.x1 + dcCoefficient * dc.y1;
            dc.x1 = r[ch];
            dc.y1 = y;
            r[ch] = y;

            wet[ch] = c[ch] + r[ch];

            // Harmonics: the residual less its part in phase with the clean band.
            if (project)
            {
                auto& p = projection[ch];
                p.cross = r[ch] * c[ch] + projectionCoefficient * (p.cross - r[ch] * c[ch]);
                p.power = c[ch] * c[ch] + projectionCoefficient * (p.power - c[ch] * c[ch]);
                h[ch] = r[ch] - p.cross / (p.power + 1.0e-12) * c[ch];
            }

            if (measure && settings.applies[ch])
            {
                inPower += c[ch] * c[ch];
                outPower += wet[ch] * wet[ch];
            }
        }

        if (measure)
        {
            msIn = inPower + autoGainCoefficient * (msIn - inPower);
            msOut = outPower + autoGainCoefficient * (msOut - outPower);
            constexpr double silence = 1.0e-10;   // -100 dB: silence gives a ratio of 1
            matchGain = std::clamp (std::sqrt ((msIn + silence) / (msOut + silence)), minAutoGain, maxAutoGain);
        }

        const auto parallelGain = autoWeight * matchGain + (1.0 - autoWeight) * drive;
        const auto harmonicsGain = autoWeight + (1.0 - autoWeight) * drive;

        double out[2];
        for (size_t ch = 0; ch < 2; ++ch)
        {
            const auto parallel = parallelGain * wet[ch] - c[ch];
            const auto added = harmonicsGain * h[ch];
            out[ch] = pads[ch].process (c[ch] + mix[ch] * (parallel + harmonics * (added - parallel)));
        }
        midSample = static_cast<float> (out[0]);
        sideSample = static_cast<float> (out[1]);
    }

    /** The auto-gain's RMS match right now (linear). */
    double autoGain() const noexcept { return matchGain; }

private:
    struct Instance
    {
        Character character = Character::tape;
        Domain domain = Domain::leftRight;
        std::array<AnalogSaturator, 2> sat;
        std::array<AnalogSaturator::CleanDelay, 2> clean;
    };

    struct DcBlock { double x1 = 0.0, y1 = 0.0; };
    struct Projection { double cross = 0.0, power = 0.0; };

    static void resetInstance (Instance& inst) noexcept
    {
        for (auto& s : inst.sat)
            s.reset();
        for (auto& c : inst.clean)
            c.reset();
    }

    void resetMeasurements() noexcept
    {
        dcBlock = {};
        projection = {};
        msIn = msOut = 0.0;
        matchGain = 1.0;
    }

    /** Adds weight * (saturated - clean), as Mid/Side, to r. */
    void saturate (Instance& inst, const double (&in)[2], double weight, double (&r)[2]) noexcept
    {
        const bool lr = inst.domain == Domain::leftRight;
        const double x[2] { lr ? in[0] + in[1] : in[0], lr ? in[0] - in[1] : in[1] };
        double d[2];
        for (size_t ch = 0; ch < 2; ++ch)
        {
            auto& s = inst.sat[ch];
            s.setAsymmetry (asymmetry);
            d[ch] = s.process (drive * x[ch], inst.character) * inverseDrive - inst.clean[ch].process (x[ch]);
        }
        if (lr)
        {
            r[0] += weight * 0.5 * (d[0] + d[1]);
            r[1] += weight * 0.5 * (d[0] - d[1]);
        }
        else
        {
            r[0] += weight * d[0];
            r[1] += weight * d[1];
        }
    }

    void updateTargets() noexcept
    {
        targetDrive = std::pow (10.0, std::clamp (settings.driveDb, -48.0, 48.0) / 20.0);
        for (size_t ch = 0; ch < 2; ++ch)
            targetMix[ch] = settings.applies[ch] ? std::clamp (settings.mix, 0.0, 1.0) : 0.0;
        settled = false;
    }

    static double glide (double value, double target, double coefficient) noexcept
    {
        return std::abs (target - value) < 1.0e-9 ? target : target + coefficient * (value - target);
    }

    void step() noexcept
    {
        if (settled)
            return;
        drive = glide (drive, targetDrive, smoothing);
        inverseDrive = 1.0 / drive;
        asymmetry = glide (asymmetry, settings.asymmetry, smoothing);
        for (size_t ch = 0; ch < 2; ++ch)
            mix[ch] = glide (mix[ch], targetMix[ch], smoothing);
        harmonics = glide (harmonics, settings.harmonicsOnly ? 1.0 : 0.0, smoothing);
        autoWeight = glide (autoWeight, settings.autoGain ? 1.0 : 0.0, smoothing);
        incoming = std::min (1.0, incoming + fadeStep);
        settled = isSettled();
    }

    bool isSettled() const noexcept
    {
        auto at = [] (double v, double t) { return ! (v < t) && ! (t < v); };
        return at (drive, targetDrive) && at (asymmetry, settings.asymmetry) && at (mix[0], targetMix[0])
            && at (mix[1], targetMix[1]) && at (harmonics, settings.harmonicsOnly ? 1.0 : 0.0)
            && at (autoWeight, settings.autoGain ? 1.0 : 0.0) && incoming >= 1.0;
    }

    double rate = 48000.0, smoothing = 0.0, autoGainCoefficient = 0.0, projectionCoefficient = 0.0;
    double dcCoefficient = 0.0, fadeStep = 1.0;
    Settings settings;
    std::array<Instance, 2> instances;
    int active = 0;
    double incoming = 1.0;   // weight of the active instance while a change fades in
    bool idle = false;

    std::array<AnalogSaturator::CleanDelay, 2> clean;
    std::array<AnalogSaturator::LatencyPad, 2> pads;
    std::array<DcBlock, 2> dcBlock {};
    std::array<Projection, 2> projection {};
    double msIn = 0.0, msOut = 0.0, matchGain = 1.0;
    bool projecting = true, measuring = true;

    bool settled = false;
    double inverseDrive = 2.0;
    double targetDrive = 0.5, drive = 0.5, asymmetry = 0.0, harmonics = 0.0, autoWeight = 1.0;
    std::array<double, 2> targetMix { 1.0, 1.0 }, mix { 1.0, 1.0 };
};

} // namespace tmq::dsp
