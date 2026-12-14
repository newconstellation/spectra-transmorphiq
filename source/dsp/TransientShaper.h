#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <vector>

namespace tmq::dsp
{

/** Level-independent transient shaper for one band, on Mid and Side
    (differential envelope; see docs/spec.md and the prototype).

    Three peak followers on the rectified band signal:
        fast  attack 0.1 ms, release 10 ms    (the level now)
        slow  attack 20 ms,  release 100 ms   (lags rises: finds onsets)
        long  attack 0.1 ms, release 500 ms   (lags falls: finds tails)
        Attack gain  = attack  * max(0, fast_dB - slow_dB)   clamped to +-15 dB
        Sustain gain = sustain * max(0, long_dB - fast_dB)   clamped to +-15 dB
    The sum is smoothed (0.5 ms) and applied as a VCA. Because the gain is a
    function of dB differences, it does not depend on the input level.

    The sustain side needs its own long release: a follower only sees a
    tail as falling if the tail decays faster than the follower releases, and
    a kick's body (about 180 ms) outlasts the slow follower's 100 ms, so
    against that one the tail barely registers (about 2 dB at +100 %).

    Speed scales every time constant (x0.5 faster .. x2 slower).

    Peak window: a peak follower ripples on low frequencies, where a half
    cycle is longer than its release (a 50 Hz kick body against a 10 ms
    release swings the fast envelope by several dB each half cycle). The
    followers therefore read the rectified signal's maximum over the last
    half period of the band's lowest frequency (a sliding window), so a
    steady tone reads as steady and a decaying one decays smoothly. A rise
    still reaches the followers at once: attacks are not delayed.

    Detection runs on Mid and Side together (linked: the larger of the two)
    or on each on its own. Mid-only and Side-only bands detect on their own
    channel.

    Lookahead: the audio and the detector each read a short history ring.
    The audio delay stays fixed while lookahead is on (the plugin reports
    it as latency); the lookahead time only moves the detector's read
    point, so changing it never interrupts the audio.

    Plain C++; memory is allocated in prepare() only. */
class TransientShaper
{
    /** Exact test against zero, without a float-equality warning. */
    static bool isZero (double v) noexcept { return std::fpclassify (v) == FP_ZERO; }

public:
    static constexpr double maxGainDb = 15.0;
    static constexpr double fastAttackMs = 0.1, fastReleaseMs = 10.0;
    static constexpr double slowAttackMs = 20.0, slowReleaseMs = 100.0;
    static constexpr double longAttackMs = 0.1, longReleaseMs = 500.0;
    static constexpr double smoothingMs = 0.5;
    static constexpr double maxLookaheadMs = 5.0;
    static constexpr double minLowestHz = 10.0;   // longest peak window: half of 1/10 Hz

    /** Which channels the band works on. */
    enum class Channels { both = 0, mid, side };

    struct Settings
    {
        double attack = 0.0, sustain = 0.0;           // -1..+1, Mid (and Stereo)
        double sideAttack = 0.0, sideSustain = 0.0;   // -1..+1, Side
        double speed = 1.0;                           // x0.5..x2
        Channels channels = Channels::both;
        bool link = true;
    };

    /** rate: the processing rate. lowestHz: the band's lowest frequency (for
        the peak window). maxDelaySamples: room for the lookahead delay. */
    void prepare (double processingRate, double lowestHz, int maxDelaySamples)
    {
        rate = processingRate > 0.0 ? processingRate : 48000.0;
        const auto maxWindow = static_cast<size_t> (std::ceil (0.5 * rate / minLowestHz)) + 2;
        for (auto& d : detectors)
            d.window.allocate (maxWindow);
        setLowestFrequency (lowestHz);
        smoothing = coefficient (smoothingMs);
        const auto size = static_cast<size_t> (std::max (1, maxDelaySamples + 1));
        for (auto& line : delayLines)
            line.assign (size, 0.0f);
        applySpeed();
        reset();
    }

    void setLowestFrequency (double hz) noexcept
    {
        windowSamples = std::max (1, static_cast<int> (std::lround (0.5 * rate / std::max (hz, minLowestHz))));
    }

    /** Delays at the processing rate: the audio's, and the detector's (the
        lookahead is their difference; the detector's is never longer). */
    void setDelays (int audioSamples, int detectorSamples) noexcept
    {
        const auto maxDelay = static_cast<int> (delayLines[0].size()) - 1;
        audioDelay = std::clamp (audioSamples, 0, maxDelay);
        detectorDelay = std::clamp (detectorSamples, 0, audioDelay);
    }

    void setSettings (const Settings& s) noexcept
    {
        const bool speedChanged = ! isZero (s.speed - settings.speed);
        settings = s;
        if (speedChanged)
            applySpeed();
    }

    void reset() noexcept
    {
        for (auto& d : detectors)
            d.reset();
        gainDb = { 0.0, 0.0 };
        for (auto& line : delayLines)
            std::fill (line.begin(), line.end(), 0.0f);
        writePos = 0;
    }

    /** True when nothing would change the signal: no amounts, gain settled at 0 dB. */
    bool isNeutral() const noexcept
    {
        return isZero (settings.attack) && isZero (settings.sustain) && isZero (settings.sideAttack)
            && isZero (settings.sideSustain) && isZero (gainDb[0]) && isZero (gainDb[1]);
    }

    /** One sample of Mid and Side (side may be ignored for mono: pass 0). */
    void process (float& mid, float& side) noexcept
    {
        if (audioDelay > 0)
        {
            const auto size = static_cast<int> (delayLines[0].size());
            delayLines[0][(size_t) writePos] = mid;
            delayLines[1][(size_t) writePos] = side;
            auto at = [this, size] (int delay) { const auto p = writePos - delay; return (size_t) (p < 0 ? p + size : p); };
            const auto d = at (detectorDelay), a = at (audioDelay);
            detectMid = delayLines[0][d];
            detectSide = delayLines[1][d];
            mid = delayLines[0][a];
            side = delayLines[1][a];
            writePos = writePos + 1 == size ? 0 : writePos + 1;
        }
        else
        {
            detectMid = mid;
            detectSide = side;
        }

        // The followers always run (cheap), so turning an amount up starts
        // from the programme's real envelope. The dB conversions and gains
        // only run while something can change the signal.
        const auto am = std::abs (static_cast<double> (detectMid)), as = std::abs (static_cast<double> (detectSide));
        const Detector* midDetector = &detectors[0];
        const Detector* sideDetector = &detectors[0];
        switch (settings.channels)
        {
            case Channels::mid:  detectors[0].update (am, *this); break;
            case Channels::side: detectors[1].update (as, *this); midDetector = sideDetector = &detectors[1]; break;
            case Channels::both:
                if (settings.link)
                {
                    detectors[0].update (std::max (am, as), *this);
                }
                else
                {
                    detectors[0].update (am, *this);
                    detectors[1].update (as, *this);
                    sideDetector = &detectors[1];
                }
                break;
        }

        if (isNeutral())
            return;

        const bool midOn = settings.channels != Channels::side;
        const bool sideOn = settings.channels != Channels::mid;
        const bool needOnset = ! (isZero (settings.attack) && isZero (settings.sideAttack));
        const bool needTail = ! (isZero (settings.sustain) && isZero (settings.sideSustain));
        const auto dMid = midDetector->difference (needOnset, needTail);
        const auto dSide = sideDetector == midDetector ? dMid : sideDetector->difference (needOnset, needTail);
        const auto targetMid = midOn ? target (dMid, settings.attack, settings.sustain) : 0.0;
        const auto targetSide = sideOn ? target (dSide, settings.sideAttack, settings.sideSustain) : 0.0;
        mid = static_cast<float> (mid * smoothAndGain (0, targetMid));
        side = static_cast<float> (side * smoothAndGain (1, targetSide));
    }

    /** Current gain change in dB (channel 0 = Mid, 1 = Side), for meters. */
    double getGainDb (int channel) const noexcept { return gainDb[(size_t) (channel & 1)]; }

private:
    /** Onset: fast_dB - slow_dB (> 0 on a rise). Tail: long_dB - fast_dB (> 0 on a fall). */
    struct Difference { double onset = 0.0, tail = 0.0; };

    /** Maximum over the last `window` samples (monotonic queue in fixed rings). */
    class SlidingMax
    {
    public:
        void allocate (size_t capacity)
        {
            values.assign (capacity, 0.0);
            stamps.assign (capacity, 0);
            reset();
        }

        void reset() noexcept { head = count = 0; now = 0; }

        double push (double v, int window) noexcept
        {
            const auto cap = values.size();
            window = std::clamp (window, 1, static_cast<int> (cap) - 1);
            auto wrap = [cap] (size_t i) { return i >= cap ? i - cap : i; };   // i < 2 cap
            // Drop smaller values from the back: they can never be the maximum again.
            while (count > 0 && values[wrap (head + count - 1)] <= v)
                --count;
            const auto back = wrap (head + count);
            values[back] = v;
            stamps[back] = now;
            ++count;
            // Drop what has left the window from the front.
            while (stamps[head] <= now - window)
            {
                head = wrap (head + 1);
                --count;
            }
            ++now;
            return values[head];
        }

    private:
        std::vector<double> values;
        std::vector<long long> stamps;
        size_t head = 0, count = 0;
        long long now = 0;
    };

    struct Detector
    {
        double fast = 0.0, slow = 0.0, longer = 0.0;
        SlidingMax window;

        void reset() noexcept
        {
            fast = slow = longer = 0.0;
            window.reset();
        }

        void update (double level, const TransientShaper& s) noexcept
        {
            const auto peak = window.push (level, s.windowSamples);
            fast = follow (fast, peak, s.fastAttack, s.fastRelease);
            slow = follow (slow, peak, s.slowAttack, s.slowRelease);
            longer = follow (longer, peak, s.longAttack, s.longRelease);
        }

        /** In dB; only the parts asked for (one log each). */
        Difference difference (bool onset, bool tail) const noexcept
        {
            // -120 dBFS floor: silence reads as "no change", never as a transient.
            constexpr double floor = 1.0e-6, toDb = 20.0 / 2.302585092994046;
            const auto f = fast + floor;
            Difference d;
            if (onset)
                d.onset = toDb * std::log (f / (slow + floor));
            if (tail)
                d.tail = toDb * std::log ((longer + floor) / f);
            return d;
        }

        static double follow (double state, double level, double attack, double release) noexcept
        {
            return level + (level > state ? attack : release) * (state - level);
        }
    };

    static double target (const Difference& d, double attack, double sustain) noexcept
    {
        return std::clamp (attack * std::max (0.0, d.onset), -maxGainDb, maxGainDb)
             + std::clamp (sustain * std::max (0.0, d.tail), -maxGainDb, maxGainDb);
    }

    double smoothAndGain (int channel, double target) noexcept
    {
        auto& g = gainDb[(size_t) channel];
        g = std::abs (target - g) < 1.0e-9 ? target : target + smoothing * (g - target);
        // Exactly 1 at 0 dB, so a neutral band is bit transparent.
        constexpr double fromDb = 2.302585092994046 / 20.0;
        return isZero (g) ? 1.0 : std::exp (g * fromDb);
    }

    double coefficient (double ms) const noexcept { return std::exp (-1.0 / (ms * 0.001 * rate)); }

    void applySpeed() noexcept
    {
        const auto k = std::clamp (settings.speed, 0.5, 2.0);
        fastAttack = coefficient (fastAttackMs * k);
        fastRelease = coefficient (fastReleaseMs * k);
        slowAttack = coefficient (slowAttackMs * k);
        slowRelease = coefficient (slowReleaseMs * k);
        longAttack = coefficient (longAttackMs * k);
        longRelease = coefficient (longReleaseMs * k);
    }

    double rate = 48000.0, smoothing = 0.0;
    double fastAttack = 0.0, fastRelease = 0.0, slowAttack = 0.0, slowRelease = 0.0, longAttack = 0.0, longRelease = 0.0;
    int windowSamples = 1, audioDelay = 0, detectorDelay = 0, writePos = 0;
    float detectMid = 0.0f, detectSide = 0.0f;
    Settings settings;
    std::array<Detector, 2> detectors {};
    std::array<double, 2> gainDb { 0.0, 0.0 };
    std::array<std::vector<float>, 2> delayLines;
};

} // namespace tmq::dsp
