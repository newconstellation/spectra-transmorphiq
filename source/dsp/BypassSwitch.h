#pragma once

#include <algorithm>
#include <cmath>
#include <numbers>

namespace tmq::dsp
{

/** Bypass as a dip, not a crossfade: the sound that is playing fades out,
    the output stays muted for as long as the processing needs to settle,
    then the other sound fades in.

    A crossfade between the processed and the dry signal plays both at once,
    so their phase differences (EQ, cuts, saturation) comb and pop while it
    runs. Worse, the processing is skipped while bypassed and restarts from
    clean state: its filters, the oversamplers and the dynamics ring for a
    few ms, which a crossfade lets through.

    Going in:  processed fades out, dry fades in (the dry path never stops).
    Coming out: dry fades out, then the output holds silent until the
    processing, restarted when the switch was pressed, has run for the
    plugin's latency plus a settling time, then the processed signal fades in.
    Pressing again mid-way turns round smoothly.

    Plain C++, no allocation. Not thread safe: run on the audio thread. */
class BypassSwitch
{
public:
    static constexpr double fadeOutMs = 5.0, fadeInMs = 8.0, settleMs = 30.0;

    void prepare (double sampleRate, bool bypassed) noexcept
    {
        fs = sampleRate > 0.0 ? sampleRate : 48000.0;
        outStep = 1.0 / std::max (1.0, fadeOutMs * 0.001 * fs);
        inStep = 1.0 / std::max (1.0, fadeInMs * 0.001 * fs);
        target = playingDry = bypassed;
        level = 1.0;
        processedAge = 1 << 30;
        setLatency (latency);
    }

    /** The plugin's latency: the processed path needs that long to fill. */
    void setLatency (int samples) noexcept
    {
        latency = std::max (0, samples);
        settleSamples = latency + static_cast<int> (std::lround (settleMs * 0.001 * fs));
    }

    void setBypassed (bool bypassed) noexcept { target = bypassed; }

    /** True when the output is the dry signal at full level and staying so:
        the processing can be skipped. */
    bool isFullyBypassed() const noexcept { return target && playingDry && level >= 1.0; }

    /** Call when the processing restarts from clean state. */
    void processingRestarted() noexcept { processedAge = 0; }

    /** The gains for the next sample: processed and dry. */
    void next (float& processedGain, float& dryGain) noexcept
    {
        if (processedAge < (1 << 30))
            ++processedAge;

        if (target != playingDry)
        {
            // Fade out what is playing; at silence, switch over.
            level -= outStep;
            if (level <= 0.0)
            {
                level = 0.0;
                playingDry = target;
            }
        }
        else if (playingDry || processedAge >= settleSamples || level > 0.0)
        {
            // Fade in (the processed signal only once it has settled, unless
            // it was never interrupted).
            level = std::min (1.0, level + inStep);
        }

        // Raised cosine: no corner at either end of the fade.
        const auto g = static_cast<float> (0.5 - 0.5 * std::cos (std::numbers::pi * level));
        processedGain = playingDry ? 0.0f : g;
        dryGain = playingDry ? g : 0.0f;
    }

private:
    double fs = 48000.0, outStep = 0.0, inStep = 0.0, level = 1.0;
    bool target = false, playingDry = false;
    int latency = 0, settleSamples = 0, processedAge = 1 << 30;
};

} // namespace tmq::dsp
