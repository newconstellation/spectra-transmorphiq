#include "PluginEditor.h"
#include "PluginProcessor.h"
#include "ui/LayoutData.h"

#include <gtest/gtest.h>

#include <functional>
#include <map>
#include <vector>

#include <cmath>
#include <cstdio>
#include <numbers>

using tmq::TransmorphiqProcessor;

namespace
{
    struct JuceScope
    {
        juce::ScopedJuceInitialiser_GUI init;
    };

    constexpr double fs = 48000.0;
    constexpr int blockSize = 512;

    void setParam (TransmorphiqProcessor& p, const juce::String& id, float value)
    {
        auto* param = p.apvts.getParameter (id);
        ASSERT_NE (param, nullptr) << id;
        param->setValueNotifyingHost (param->convertTo0to1 (value));
    }

    /** Sat Mix at 0 on every band: the saturators pass the band clean (with
        their latency), so only the crossover and the shaper are measured. */
    void cleanSaturation (TransmorphiqProcessor& p)
    {
        for (int b = 0; b < tmq::numBands; ++b)
            setParam (p, tmq::bandParamId (b, "satmix"), 0.0f);
    }

    float valueOf (TransmorphiqProcessor& p, const juce::String& id)
    {
        return p.apvts.getRawParameterValue (id)->load();
    }

    /** Feeds a sine (left = a, right = b times the sine) for 1 s and returns
        the steady-state gain in dB of the output Mid and Side relative to the input. */
    std::pair<double, double> measureMidSide (TransmorphiqProcessor& p, double freq, float leftAmp, float rightAmp)
    {
        p.prepareToPlay (fs, blockSize);
        juce::AudioBuffer<float> buffer (2, blockSize);
        juce::MidiBuffer midi;

        double inM = 0, inS = 0, outM = 0, outS = 0;
        const int total = static_cast<int> (fs);
        for (int start = 0; start < total; start += blockSize)
        {
            for (int i = 0; i < blockSize; ++i)
            {
                const auto x = static_cast<float> (0.25 * std::sin (2.0 * std::numbers::pi * freq * (start + i) / fs));
                buffer.setSample (0, i, leftAmp * x);
                buffer.setSample (1, i, rightAmp * x);
            }
            juce::AudioBuffer<float> input (buffer);
            p.processBlock (buffer, midi);

            if (start < total / 2)
                continue;
            for (int i = 0; i < blockSize; ++i)
            {
                auto sq = [] (double v) { return v * v; };
                inM  += sq (0.5 * (input.getSample (0, i) + input.getSample (1, i)));
                inS  += sq (0.5 * (input.getSample (0, i) - input.getSample (1, i)));
                outM += sq (0.5 * (buffer.getSample (0, i) + buffer.getSample (1, i)));
                outS += sq (0.5 * (buffer.getSample (0, i) - buffer.getSample (1, i)));
            }
        }
        auto db = [] (double o, double i) { return i > 0 ? 10.0 * std::log10 (o / i) : 0.0; };
        return { db (outM, inM), db (outS, inS) };
    }
}

class ProcessorTest : public ::testing::Test
{
protected:
    JuceScope juce;
    TransmorphiqProcessor processor;
};

// ---- Parameters ----

TEST_F (ProcessorTest, HasTheFullParameterSet)
{
    for (int b = 0; b < tmq::numBands; ++b)
        for (auto* suffix : { "on", "mode", "atk", "sus", "satk", "ssus", "speed", "drive", "char", "asym", "blend", "satmix", "trim" })
            EXPECT_NE (processor.apvts.getParameter (tmq::bandParamId (b, suffix)), nullptr) << b << " " << suffix;

    for (auto* id : { "in_gain", "xo1", "xo2", "xo3", "order", "link", "lookahead", "autogain",
                      "drive_all", "mix", "out_gain", "width", "os", "aa", "bypass" })
        EXPECT_NE (processor.apvts.getParameter (id), nullptr) << id;

    EXPECT_EQ (processor.apvts.getParameter ("b1_drive")->getParameterID(), "b1_drive");
    EXPECT_EQ (processor.getParameters().size(), 4 * 13 + 15);
}

TEST_F (ProcessorTest, DefaultsMatchThePlan)
{
    EXPECT_NEAR (valueOf (processor, "xo1"), 120.0f, 0.01f);
    EXPECT_NEAR (valueOf (processor, "xo2"), 1000.0f, 0.01f);
    EXPECT_NEAR (valueOf (processor, "xo3"), 6000.0f, 0.01f);
    EXPECT_FLOAT_EQ (valueOf (processor, "order"), 0.0f);          // Transient > Saturation
    EXPECT_FLOAT_EQ (valueOf (processor, "os"), 1.0f);             // 2x
    EXPECT_FLOAT_EQ (valueOf (processor, "aa"), 2.0f);             // second-order ADAA
    EXPECT_FLOAT_EQ (valueOf (processor, "autogain"), 1.0f);
    EXPECT_FLOAT_EQ (valueOf (processor, "link"), 1.0f);
    for (int b = 0; b < tmq::numBands; ++b)
    {
        EXPECT_FLOAT_EQ (valueOf (processor, tmq::bandParamId (b, "char")), 0.0f);    // Tape
        EXPECT_FLOAT_EQ (valueOf (processor, tmq::bandParamId (b, "satmix")), 100.0f);
        EXPECT_FLOAT_EQ (valueOf (processor, tmq::bandParamId (b, "asym")), 0.0f);
        EXPECT_FLOAT_EQ (valueOf (processor, tmq::bandParamId (b, "speed")), 1.0f);
    }
}

TEST_F (ProcessorTest, DriveKnobsStartInTheirCleanRange)
{
    // The default is the middle of the travel, and 0 dB sits past it.
    for (int b = 0; b < tmq::numBands; ++b)
    {
        const auto id = tmq::bandParamId (b, "drive");
        auto* p = processor.apvts.getParameter (id);
        EXPECT_FLOAT_EQ (valueOf (processor, id), -6.0f);
        EXPECT_NEAR (p->convertFrom0to1 (0.5f), -6.0f, 0.02f);
        EXPECT_GT (p->convertTo0to1 (0.0f), 0.55f);
    }
    auto* speed = processor.apvts.getParameter ("b1_speed");
    EXPECT_NEAR (speed->convertFrom0to1 (0.5f), 1.0f, 0.01f);
}

TEST_F (ProcessorTest, BipolarAmountsAreExactlyZeroAtTheirDefault)
{
    // A neutral shaper or asymmetry must see exactly 0, also after a trip
    // through the normalised value a host or preset sends.
    for (int b = 0; b < tmq::numBands; ++b)
        for (auto* suffix : { "atk", "sus", "satk", "ssus", "asym" })
        {
            const auto id = tmq::bandParamId (b, suffix);
            auto* p = processor.apvts.getParameter (id);
            EXPECT_EQ (valueOf (processor, id), 0.0f) << id;
            EXPECT_EQ (p->convertFrom0to1 (p->getDefaultValue()), 0.0f) << id;
            setParam (processor, id, 37.0f);
            p->setValueNotifyingHost (p->getDefaultValue());
            EXPECT_EQ (valueOf (processor, id), 0.0f) << id;
        }
}

TEST_F (ProcessorTest, OversamplingIsNotAutomatable)
{
    EXPECT_FALSE (processor.apvts.getParameter ("os")->isAutomatable());
    EXPECT_FALSE (processor.apvts.getParameter ("aa")->isAutomatable());
    EXPECT_TRUE (processor.apvts.getParameter ("b1_atk")->isAutomatable());
}

// ---- Signal frame ----

TEST_F (ProcessorTest, NeutralIsFlatAtOneTimesWithOnlyTheSaturatorsLatency)
{
    // With every band neutral the crossover sums to an allpass: flat
    // magnitude, a phase shift around the crossovers. At 1x the only
    // latency is the saturators' anti-aliasing pad: 2 samples.
    setParam (processor, "os", 0.0f);
    cleanSaturation (processor);
    processor.prepareToPlay (fs, blockSize);
    EXPECT_EQ (processor.getLatencySamples(), 2);
    for (double f : { 30.0, 120.0, 400.0, 1000.0, 3000.0, 6000.0, 12000.0, 20000.0 })
    {
        const auto [m, s] = measureMidSide (processor, f, 1.0f, 0.3f);
        EXPECT_NEAR (m, 0.0, 0.01) << f;
        EXPECT_NEAR (s, 0.0, 0.01) << f;
    }
}

TEST_F (ProcessorTest, AntiAliasModesKeepTheLatency)
{
    for (auto os : { 0.0f, 1.0f, 2.0f })
    {
        setParam (processor, "os", os);
        setParam (processor, "aa", 1.0f);
        processor.prepareToPlay (fs, blockSize);
        const auto latency = processor.getLatencySamples();
        for (auto aa : { 0.0f, 2.0f })
        {
            setParam (processor, "aa", aa);
            processor.prepareToPlay (fs, blockSize);
            EXPECT_EQ (processor.getLatencySamples(), latency) << "os " << os << " aa " << aa;
        }
    }
}

TEST_F (ProcessorTest, OversamplingReportsItsLatencyAndStaysFlat)
{
    for (auto design : { 0, 1 })
        for (auto os : { 1.0f, 2.0f })
        {
            TransmorphiqProcessor p;
            p.setOversamplingFilter (design);
            setParam (p, "os", os);
            p.prepareToPlay (fs, blockSize);
            const auto latency = p.getLatencySamples();
            EXPECT_GT (latency, 0) << "design " << design << " os " << os;
            std::printf ("design %d, %dx: latency %d samples\n", design, 1 << (int) os, latency);
            for (double f : { 100.0, 1000.0, 10000.0, 18000.0 })
                EXPECT_NEAR (measureMidSide (p, f, 1.0f, 0.5f).first, 0.0, 0.1) << design << " " << os << " " << f;
        }
}

TEST_F (ProcessorTest, MixStaysTimeAlignedWithTheDryPath)
{
    // Half wet, half dry: out of time, the two would comb at high frequencies.
    setParam (processor, "mix", 50.0f);
    for (auto aa : { 0.0f, 1.0f, 2.0f })
    for (auto os : { 0.0f, 1.0f, 2.0f })
    {
        setParam (processor, "aa", aa);
        setParam (processor, "os", os);
        for (double f : { 300.0, 5000.0, 15000.0 })
            EXPECT_NEAR (measureMidSide (processor, f, 1.0f, 0.5f).first, 0.0, 0.25) << "os " << os << " f " << f;
    }
}

TEST_F (ProcessorTest, MixAtZeroIsTheDryInput)
{
    // The dry path is taken before the input gain and the bands' processing.
    setParam (processor, "mix", 0.0f);
    setParam (processor, "in_gain", 12.0f);
    setParam (processor, "b2_trim", -12.0f);
    for (double f : { 100.0, 500.0, 5000.0 })
        EXPECT_NEAR (measureMidSide (processor, f, 1.0f, 0.5f).first, 0.0, 0.05) << f;
}

TEST_F (ProcessorTest, MixBlendsInPhaseAtTheCrossovers)
{
    // Wet with a band trimmed, half and half with dry: at the crossover
    // frequencies the two must not cancel. With dry out of phase (the
    // crossover's allpass is -180 degrees at each crossover) this would null.
    setParam (processor, "mix", 50.0f);
    for (auto aa : { 0.0f, 1.0f, 2.0f })
    for (auto os : { 0.0f, 1.0f, 2.0f })
    {
        setParam (processor, "aa", aa);
        setParam (processor, "os", os);
        for (double f : { 120.0, 1000.0, 6000.0 })
            EXPECT_NEAR (measureMidSide (processor, f, 1.0f, 0.5f).first, 0.0, 0.25) << "os " << os << " f " << f;
    }
}

TEST_F (ProcessorTest, BandTrimFollowsTheBandsMode)
{
    setParam (processor, "os", 0.0f);
    setParam (processor, "b2_trim", -6.0f);   // Low Mid, 120 Hz..1 kHz
    setParam (processor, "b2_mode", 1.0f);    // Mid only
    const auto [m, s] = measureMidSide (processor, 350.0, 1.0f, 0.4f);
    EXPECT_NEAR (m, -6.0, 0.3);
    EXPECT_NEAR (s, 0.0, 0.3);

    setParam (processor, "b2_mode", 2.0f);    // Side only
    const auto [m2, s2] = measureMidSide (processor, 350.0, 1.0f, 0.4f);
    EXPECT_NEAR (m2, 0.0, 0.3);
    EXPECT_NEAR (s2, -6.0, 0.3);

    setParam (processor, "b2_on", 0.0f);      // off: the trim no longer applies
    EXPECT_NEAR (measureMidSide (processor, 350.0, 1.0f, 0.4f).second, 0.0, 0.05);
}

TEST_F (ProcessorTest, SoloPlaysOnlyTheBandsRegion)
{
    processor.setSoloBand (3);   // High, above 6 kHz
    EXPECT_NEAR (measureMidSide (processor, 12000.0, 1.0f, 1.0f).first, 0.0, 0.5);
    EXPECT_LT (measureMidSide (processor, 1000.0, 1.0f, 1.0f).first, -30.0);

    // The crossover parameters reach the engine: move the top split to 2 kHz.
    setParam (processor, "xo3", 2000.0f);
    EXPECT_NEAR (measureMidSide (processor, 6000.0, 1.0f, 1.0f).first, 0.0, 0.5);

    processor.setSoloBand (-1);
    EXPECT_NEAR (measureMidSide (processor, 1000.0, 1.0f, 1.0f).first, 0.0, 0.05);
}

TEST_F (ProcessorTest, GainsAndWidth)
{
    setParam (processor, "os", 0.0f);
    setParam (processor, "in_gain", 6.0f);
    setParam (processor, "out_gain", -12.0f);
    EXPECT_NEAR (measureMidSide (processor, 1000.0, 1.0f, 1.0f).first, -6.0, 0.05);

    setParam (processor, "in_gain", 0.0f);
    setParam (processor, "out_gain", 0.0f);
    setParam (processor, "width", 0.0f);
    EXPECT_LT (measureMidSide (processor, 1000.0, 1.0f, -1.0f).second, -60.0);   // pure Side is removed
    EXPECT_NEAR (measureMidSide (processor, 1000.0, 1.0f, 1.0f).first, 0.0, 0.01);  // Mid untouched
    setParam (processor, "width", 200.0f);
    EXPECT_NEAR (measureMidSide (processor, 1000.0, 1.0f, -1.0f).second, 6.02, 0.05);
}

TEST_F (ProcessorTest, LookaheadAddsAFixedLatency)
{
    setParam (processor, "os", 0.0f);
    processor.prepareToPlay (fs, blockSize);
    EXPECT_EQ (processor.getLatencySamples(), 2);   // the saturators' pad

    juce::AudioBuffer<float> buffer (2, blockSize);
    juce::MidiBuffer midi;
    buffer.clear();
    for (auto ms : { 1.0f, 2.5f, 5.0f })
    {
        setParam (processor, "lookahead", ms);
        processor.processBlock (buffer, midi);
        EXPECT_EQ (processor.getLatencySamples(), 2 + 240) << ms;   // 5 ms at 48 kHz, whatever the time
    }
    setParam (processor, "lookahead", 0.0f);
    processor.processBlock (buffer, midi);
    EXPECT_EQ (processor.getLatencySamples(), 2);

    // With oversampling it adds to the filters' latency.
    setParam (processor, "os", 1.0f);
    setParam (processor, "lookahead", 2.0f);
    processor.prepareToPlay (fs, blockSize);
    EXPECT_EQ (processor.getLatencySamples(), 49 + 1 + 240);   // filters, saturators, lookahead
}

TEST_F (ProcessorTest, MixStaysAlignedWithLookahead)
{
    setParam (processor, "lookahead", 3.0f);
    setParam (processor, "mix", 50.0f);
    for (auto os : { 0.0f, 2.0f })
    {
        setParam (processor, "os", os);
        for (double f : { 300.0, 5000.0, 15000.0 })
            EXPECT_NEAR (measureMidSide (processor, f, 1.0f, 0.5f).first, 0.0, 0.25) << "os " << os << " f " << f;
    }
}

TEST_F (ProcessorTest, AttackLiftsHitsAndShowsOnTheMeters)
{
    setParam (processor, "os", 0.0f);
    for (int b = 0; b < tmq::numBands; ++b)
        setParam (processor, tmq::bandParamId (b, "atk"), 100.0f);
    processor.prepareToPlay (fs, blockSize);

    // A burst of noise after silence, the same on both sides.
    juce::Random rng (5);
    juce::AudioBuffer<float> buffer (2, blockSize);
    juce::MidiBuffer midi;
    buffer.clear();
    processor.processBlock (buffer, midi);
    for (int i = 0; i < blockSize; ++i)
    {
        const auto x = (i >= 64 ? 0.3f : 0.0f) * (rng.nextFloat() * 2.0f - 1.0f);
        buffer.setSample (0, i, x);
        buffer.setSample (1, i, x);
    }
    juce::AudioBuffer<float> input (buffer);
    processor.processBlock (buffer, midi);
    const auto lift = juce::Decibels::gainToDecibels (buffer.getRMSLevel (0, 64, 240) / input.getRMSLevel (0, 64, 240));
    EXPECT_GT (lift, 6.0f);
    for (int b = 0; b < tmq::numBands; ++b)
    {
        EXPECT_GT (processor.getTransientGainDb (b, 0), 0.0f) << b;
        EXPECT_GT (processor.getTransientGainDb (b, 1), 0.0f) << b;   // linked: the Side moves with the Mid
    }
}

TEST_F (ProcessorTest, SideAmountsApplyOnlyInSplitMode)
{
    setParam (processor, "os", 0.0f);
    cleanSaturation (processor);
    setParam (processor, "b3_satk", 100.0f);
    // Stereo: the Side follows the (zero) Mid amounts, so nothing moves.
    setParam (processor, "b3_mode", 0.0f);
    EXPECT_NEAR (measureMidSide (processor, 2500.0, 1.0f, 0.5f).second, 0.0, 0.01);
}

// ---- Saturation ----

namespace
{
    /** Feeds a sine (the same on both channels) for `seconds`; returns the
        output's left channel. */
    std::vector<double> captureLeft (TransmorphiqProcessor& p, double freq, double amp, double seconds = 1.0,
                                     const std::function<void (int)>& atBlock = {})
    {
        p.prepareToPlay (fs, blockSize);
        juce::AudioBuffer<float> buffer (2, blockSize);
        juce::MidiBuffer midi;
        std::vector<double> out;
        const auto total = static_cast<int> (seconds * fs);
        for (int start = 0; start < total; start += blockSize)
        {
            if (atBlock)
                atBlock (start);
            for (int i = 0; i < blockSize; ++i)
            {
                const auto x = static_cast<float> (amp * std::sin (2.0 * std::numbers::pi * freq * (start + i) / fs));
                buffer.setSample (0, i, x);
                buffer.setSample (1, i, x);
            }
            p.processBlock (buffer, midi);
            for (int i = 0; i < blockSize; ++i)
                out.push_back (buffer.getSample (0, i));
        }
        return out;
    }

    /** Amplitude of one frequency over the second half of x (Hann window, so
        a stretch that is not a whole number of periods does not leak). */
    double toneAmplitude (const std::vector<double>& x, double freq)
    {
        double re = 0.0, im = 0.0, weight = 0.0;
        const auto start = x.size() / 2;
        const auto n = static_cast<double> (x.size() - start);
        for (auto i = start; i < x.size(); ++i)
        {
            const auto hann = 0.5 - 0.5 * std::cos (2.0 * std::numbers::pi * static_cast<double> (i - start) / n);
            const auto w = 2.0 * std::numbers::pi * freq * static_cast<double> (i) / fs;
            re += hann * x[i] * std::cos (w);
            im += hann * x[i] * std::sin (w);
            weight += hann;
        }
        return 2.0 * std::hypot (re, im) / weight;
    }

    double thdPercent (const std::vector<double>& x, double freq)
    {
        double h = 0.0;
        for (int k = 2; k * freq < 20000.0; ++k)
            h += std::pow (toneAmplitude (x, k * freq), 2.0);
        return 100.0 * std::sqrt (h) / toneAmplitude (x, freq);
    }

    double rmsOfSecondHalf (const std::vector<double>& x)
    {
        double sum = 0.0;
        for (auto i = x.size() / 2; i < x.size(); ++i)
            sum += x[i] * x[i];
        return std::sqrt (sum / static_cast<double> (x.size() - x.size() / 2));
    }
}

TEST_F (ProcessorTest, DefaultDriveStaysUnderOnePercentThd)
{
    // Half travel (-6 dB) on a -12 dBFS sine, every character: gentle colour.
    const auto level = std::pow (10.0, -12.0 / 20.0);
    for (auto c : { 0.0f, 1.0f, 2.0f, 3.0f })
    {
        for (int b = 0; b < tmq::numBands; ++b)
            setParam (processor, tmq::bandParamId (b, "char"), c);
        const auto thd = thdPercent (captureLeft (processor, 1000.0, level), 1000.0);
        std::printf ("  character %d: %.2f%% THD at the default drive\n", (int) c, thd);
        EXPECT_LT (thd, 1.0) << c;
    }
}

TEST_F (ProcessorTest, DriveAllPushesEveryBandWhileAutoGainHoldsTheLevel)
{
    const auto level = std::pow (10.0, -12.0 / 20.0);
    setParam (processor, "drive_all", 12.0f);
    for (double f : { 80.0, 400.0, 2500.0 })   // one band each
    {
        const auto y = captureLeft (processor, f, level, 1.5);
        EXPECT_GT (thdPercent (y, f), 1.0) << f;
        EXPECT_NEAR (juce::Decibels::gainToDecibels (rmsOfSecondHalf (y) / (level / std::sqrt (2.0))), 0.0, 1.0) << f;
    }
    // Without auto-gain the drive is gain too: -6 + 12 dB on a quiet tone.
    setParam (processor, "autogain", 0.0f);
    const auto quiet = captureLeft (processor, 400.0, 0.001);
    EXPECT_NEAR (juce::Decibels::gainToDecibels (toneAmplitude (quiet, 400.0) / 0.001), 6.0, 0.2);
}

TEST_F (ProcessorTest, MixStaysInPhaseWithTheSaturatorsAtEveryFactor)
{
    // Quiet (the saturators are linear there), half wet: saturating the
    // bands must not move the Mix's response anywhere up to the top. At 1x
    // the dry side carries the saturators' allpass pad, so it stays flat.
    // (Oversampled, the base-rate crossover allpass on the dry side already
    // differs a little from the bands' near 20 kHz: that is the crossover's.)
    setParam (processor, "mix", 50.0f);
    for (auto aa : { 0.0f, 1.0f, 2.0f })
    for (auto os : { 0.0f, 1.0f, 2.0f })
    {
        setParam (processor, "aa", aa);
        setParam (processor, "os", os);
        for (double f : { 1000.0, 10000.0, 15000.0, 18000.0 })
        {
            auto withSatMix = [&] (float amount)
            {
                for (int b = 0; b < tmq::numBands; ++b)
                    setParam (processor, tmq::bandParamId (b, "satmix"), amount);
                return measureMidSide (processor, f, 0.01f, 0.005f).first;
            };
            const auto clean = withSatMix (0.0f), saturated = withSatMix (100.0f);
            EXPECT_NEAR (saturated, clean, 0.02) << "aa " << aa << " os " << os << " f " << f;
            if (os < 0.5f)
            {
                EXPECT_NEAR (saturated, 0.0, 0.02) << "aa " << aa << " f " << f;
            }
        }
    }
}

TEST_F (ProcessorTest, HarmonicsBlendKeepsTheBandsLevel)
{
    // Heavy drive on a loud tone: Harmonics leaves the fundamental where it
    // was and adds the products on top.
    for (int b = 0; b < tmq::numBands; ++b)
    {
        setParam (processor, tmq::bandParamId (b, "blend"), 1.0f);
        setParam (processor, tmq::bandParamId (b, "drive"), 18.0f);
        setParam (processor, tmq::bandParamId (b, "char"), 3.0f);   // Clip
    }
    const auto y = captureLeft (processor, 400.0, 0.25);
    EXPECT_NEAR (juce::Decibels::gainToDecibels (toneAmplitude (y, 400.0) / 0.25), 0.0, 0.5);
    EXPECT_GT (thdPercent (y, 400.0), 3.0);
}

TEST_F (ProcessorTest, OrderSwitchDipsWithoutClicks)
{
    // Switching the order mid-tone fades the bands out and back in: no step
    // bigger than the tone's own.
    setParam (processor, "b2_atk", 80.0f);
    setParam (processor, "b2_drive", 12.0f);
    const auto y = captureLeft (processor, 300.0, 0.3, 1.0, [this] (int start)
    {
        if (start == 24 * blockSize)
            setParam (processor, "order", 1.0f);
    });
    double steady = 0.0, around = 0.0;
    for (size_t i = 1; i < y.size(); ++i)
    {
        const auto step = std::abs (y[i] - y[i - 1]);
        if (i > 10 * blockSize && i < 24 * blockSize)
            steady = std::max (steady, step);
        else if (i >= 24 * blockSize && i < 40 * blockSize)
            around = std::max (around, step);
    }
    EXPECT_LT (around, steady * 1.2);
    EXPECT_GT (rmsOfSecondHalf (y), 0.1);   // back after the dip
}

TEST_F (ProcessorTest, MonoWorks)
{
    juce::AudioProcessor::BusesLayout mono;
    mono.inputBuses.add (juce::AudioChannelSet::mono());
    mono.outputBuses.add (juce::AudioChannelSet::mono());
    ASSERT_TRUE (processor.setBusesLayout (mono));
    processor.prepareToPlay (fs, blockSize);
    juce::AudioBuffer<float> buffer (1, blockSize);
    juce::MidiBuffer midi;
    for (int b = 0; b < 20; ++b)
    {
        for (int i = 0; i < blockSize; ++i)
            buffer.setSample (0, i, 0.5f * (float) std::sin (0.05 * (b * blockSize + i)));
        processor.processBlock (buffer, midi);
    }
    EXPECT_GT (buffer.getMagnitude (0, 0, blockSize), 0.4f);
}

// ---- State and presets ----

TEST_F (ProcessorTest, StateRoundTrips)
{
    setParam (processor, "b4_atk", 42.0f);
    setParam (processor, "b2_mode", 3.0f);
    setParam (processor, "xo2", 1500.0f);
    juce::MemoryBlock state;
    processor.getStateInformation (state);

    auto xml = juce::AudioProcessor::getXmlFromBinary (state.getData(), (int) state.getSize());
    ASSERT_NE (xml, nullptr);
    EXPECT_EQ (xml->getIntAttribute ("stateVersion"), 1);

    TransmorphiqProcessor other;
    other.setStateInformation (state.getData(), static_cast<int> (state.getSize()));
    EXPECT_NEAR (valueOf (other, "b4_atk"), 42.0f, 1e-3f);
    EXPECT_NEAR (valueOf (other, "b2_mode"), 3.0f, 1e-4f);
    EXPECT_NEAR (valueOf (other, "xo2"), 1500.0f, 0.5f);
}

TEST_F (ProcessorTest, InitPresetLoadsAndTracksEdits)
{
    auto& presets = processor.presets;
    setParam (processor, "b1_atk", 50.0f);
    for (const auto& p : presets.getPresets())
        if (p.name == "Init")
            presets.load (p);
    EXPECT_EQ (presets.getCurrentName(), "Init");
    EXPECT_FALSE (presets.isModified());
    EXPECT_FLOAT_EQ (valueOf (processor, "b1_atk"), 0.0f);
    setParam (processor, "b1_atk", 30.0f);
    EXPECT_TRUE (presets.isModified());
}

TEST_F (ProcessorTest, UserPresetsLiveInTheirOwnFolder)
{
    const auto dir = tmq::PresetManager::getUserDirectory();
    EXPECT_EQ (dir.getFileName(), "Presets");
    EXPECT_EQ (dir.getParentDirectory().getFileName(), "SPECTRA TRANSMORPHIQ");
}

TEST_F (ProcessorTest, ABKeepsTwoSettings)
{
    auto& presets = processor.presets;
    setParam (processor, "b2_sus", 20.0f);
    presets.switchToSlot (1);                       // B starts as a copy of A
    EXPECT_NEAR (valueOf (processor, "b2_sus"), 20.0f, 1e-3f);
    setParam (processor, "b2_sus", -40.0f);
    presets.switchToSlot (0);
    EXPECT_NEAR (valueOf (processor, "b2_sus"), 20.0f, 1e-3f);
    presets.switchToSlot (1);
    EXPECT_NEAR (valueOf (processor, "b2_sus"), -40.0f, 1e-3f);

    // Session settings are not part of a preset or an A/B slot.
    setParam (processor, "os", 2.0f);
    presets.switchToSlot (0);
    EXPECT_NEAR (valueOf (processor, "os"), 2.0f, 1e-3f);
}

TEST_F (ProcessorTest, EditorOpensAndRenders)
{
    for (const auto& preset : processor.presets.getPresets())
        if (preset.name == "Punch & Glue")
            processor.presets.load (preset);
    processor.prepareToPlay (fs, blockSize);
    std::unique_ptr<juce::AudioProcessorEditor> editor (processor.createEditor());
    ASSERT_NE (editor, nullptr);
    editor->setSize (1280, 866);

    // A drum-like loop through the processor, with the editor's timer ticking,
    // so the snapshot shows live traces, meters, analyzer and scope.
    tmq::ui::Panel* panel = nullptr;
    for (auto* c : editor->getChildren())
        if (auto* p = dynamic_cast<tmq::ui::Panel*> (c))
            panel = p;
    ASSERT_NE (panel, nullptr);
    juce::AudioBuffer<float> buffer (2, blockSize);
    juce::MidiBuffer midi;
    juce::Random random (1);
    const int perTick = (int) (fs / 30.0);
    int sinceTick = 0;
    for (int b = 0; b < (int) (1.6 * fs) / blockSize; ++b)
    {
        for (int i = 0; i < blockSize; ++i)
        {
            const auto n = b * blockSize + i;
            const auto beat = n % (int) (0.25 * fs);
            const auto kick = std::exp (-beat / (0.06 * fs)) * std::sin (2.0 * std::numbers::pi * (55.0 + 80.0 * std::exp (-beat / (0.01 * fs))) * beat / fs);
            const auto hat = std::exp (-(n % (int) (0.125 * fs)) / (0.01 * fs)) * (random.nextFloat() * 2.0 - 1.0);
            const auto snare = (n / (int) (0.25 * fs)) % 2 == 1 ? std::exp (-beat / (0.05 * fs)) * (0.6 * (random.nextFloat() * 2.0 - 1.0) + 0.5 * std::sin (2.0 * std::numbers::pi * 190.0 * beat / fs)) : 0.0;
            const auto x = (float) (0.5 * kick + 0.12 * hat + 0.3 * snare);
            buffer.setSample (0, i, x);
            buffer.setSample (1, i, (float) (x * 0.9 + 0.02 * (random.nextFloat() - 0.5)));
        }
        processor.processBlock (buffer, midi);
        sinceTick += blockSize;
        if (sinceTick >= perTick)
        {
            sinceTick -= perTick;
            panel->tick();
        }
    }

    auto image = editor->createComponentSnapshot (editor->getLocalBounds(), true, 1.0f);
    EXPECT_EQ (image.getWidth(), 1280);

    // Set SH_SNAPSHOT=/path/to/file.png to look at the result.
    if (auto path = juce::SystemStats::getEnvironmentVariable ("SH_SNAPSHOT", {}); path.isNotEmpty())
    {
        juce::File file (path);
        file.deleteFile();
        juce::FileOutputStream out (file);
        juce::PNGImageFormat().writeImageToStream (image, out);
    }
}

TEST_F (ProcessorTest, EditorShowsTheSessionSettings)
{
    // Oversampling is a switch in the header; the anti-aliasing mode shows
    // beside it (and is set from its menu).
    std::unique_ptr<juce::AudioProcessorEditor> editor (processor.createEditor());
    tmq::ui::Switch* os = nullptr;
    tmq::ui::MenuTag* aa = nullptr;
    tmq::ui::Panel* panel = nullptr;
    std::function<void (juce::Component&)> walk = [&] (juce::Component& c)
    {
        for (auto* child : c.getChildren())
        {
            if (auto* s = dynamic_cast<tmq::ui::Switch*> (child); s != nullptr && s->getTitle() == "1x/2x/4x")
                os = s;
            if (auto* t = dynamic_cast<tmq::ui::MenuTag*> (child))
                aa = t;
            if (auto* p = dynamic_cast<tmq::ui::Panel*> (child))
                panel = p;
            walk (*child);
        }
    };
    walk (*editor);
    ASSERT_NE (os, nullptr);
    ASSERT_NE (aa, nullptr);
    ASSERT_NE (panel, nullptr);
    EXPECT_EQ (aa->getText(), "ADAA2");
    setParam (processor, "aa", 1.0f);
    panel->tick();
    EXPECT_EQ (aa->getText(), "ADAA");
}

TEST_F (ProcessorTest, PlateButtonsStayInsideThePlates)
{
    std::unique_ptr<juce::AudioProcessorEditor> editor (processor.createEditor());
    int checked = 0;
    std::function<void (juce::Component&)> walk = [&] (juce::Component& c)
    {
        for (auto* child : c.getChildren())
        {
            if (auto* s = dynamic_cast<tmq::ui::Switch*> (child))
                if (s->getTitle() == "Tape/Tube/Iron/Clip" || s->getTitle() == "Par/Harm")
                {
                    bool inside = false;
                    for (int b = 1; b <= 4; ++b)
                        inside = inside || tmq::ui::layout::find ("plate:" + juce::String (b)).contains (s->getBounds().toFloat());
                    EXPECT_TRUE (inside) << s->getTitle() << " at " << s->getBounds().toString();
                    ++checked;
                }
            walk (*child);
        }
    };
    walk (*editor);
    EXPECT_EQ (checked, 8);
}

TEST_F (ProcessorTest, FactoryPresetsLoad)
{
    auto& presets = processor.presets;
    juce::StringArray names;
    for (const auto& p : presets.getPresets())
        if (! p.user)
            names.add (p.name);
    EXPECT_EQ (names, juce::StringArray ({ "Punch & Glue", "Kick Snap", "Fat Snare", "Room Tamer", "Gentle Colour", "Open Transients", "Init" }));
    for (const auto& p : presets.getPresets())
        if (p.name == "Punch & Glue")
            presets.load (p);
    EXPECT_NEAR (valueOf (processor, "b3_mode"), 3.0f, 1e-3f);
    EXPECT_NEAR (valueOf (processor, "b2_asym"), 40.0f, 1e-3f);
    EXPECT_NEAR (valueOf (processor, "b4_speed"), 0.6f, 1e-3f);
    EXPECT_FALSE (presets.isModified());

    // The anti-aliasing mode is a session setting: a preset leaves it alone.
    setParam (processor, "aa", 0.0f);
    for (const auto& p : presets.getPresets())
        if (p.name == "Init")
            presets.load (p);
    EXPECT_FLOAT_EQ (valueOf (processor, "aa"), 0.0f);
}

TEST_F (ProcessorTest, EditorShowsLiveTelemetry)
{
    // A hit on the low band: the trace records a transient lift, the
    // saturator input peak and the analyzer both see signal.
    setParam (processor, "b1_atk", 80.0f);
    processor.prepareToPlay (fs, blockSize);
    juce::AudioBuffer<float> buffer (2, blockSize);
    juce::MidiBuffer midi;
    const auto start = processor.traceWritePosition();
    float maxGain = 0.0f, peak = 0.0f;
    std::vector<float> analyzer (16384);
    int analysed = 0;
    for (int b = 0; b < 40; ++b)
    {
        for (int i = 0; i < blockSize; ++i)
        {
            const auto n = b * blockSize + i;
            const auto env = n % 12000 < 4000 ? std::exp (-(n % 12000) / 800.0) : 0.0;
            const auto x = (float) (0.5 * env * std::sin (2.0 * std::numbers::pi * 60.0 * n / fs));
            buffer.setSample (0, i, x);
            buffer.setSample (1, i, x);
        }
        processor.processBlock (buffer, midi);
        peak = std::max (peak, processor.takeSaturatorInputPeak (0));
        analysed += processor.readAnalyzer (analyzer.data(), (int) analyzer.size());
    }
    const auto end = processor.traceWritePosition();
    EXPECT_NEAR (end - start, 40 * blockSize / (fs * 0.002), 2.0);
    for (int p = std::max (start, end - tmq::TransmorphiqProcessor::traceLength); p < end; ++p)
        maxGain = std::max (maxGain, processor.traceValue (0, 0, p));
    EXPECT_GT (maxGain, 3.0f);
    EXPECT_GT (peak, 0.2f);
    EXPECT_EQ (analysed, 40 * blockSize);
}

TEST_F (ProcessorTest, CharacterScopeShowsTheRealCurve)
{
    using Scope = tmq::ui::CharacterScope;
    // Quiet: no harmonics to speak of. Driven Tube: a strong 2nd, more with
    // level; Clip symmetric: odd only.
    const auto quiet = Scope::simulate (1, -6.0, 0.0, 300.0, 0.01);
    EXPECT_LT (quiet.harmonicsDb[1], -60.0f);
    const auto tubeLow = Scope::simulate (1, 6.0, 0.0, 300.0, 0.3);
    const auto tubeHigh = Scope::simulate (1, 6.0, 0.0, 300.0, 0.9);
    EXPECT_GT (tubeHigh.harmonicsDb[1], tubeLow.harmonicsDb[1]);
    EXPECT_GT (tubeHigh.harmonicsDb[1], -40.0f);
    const auto clip = Scope::simulate (3, 12.0, 0.0, 300.0, 0.9);
    EXPECT_GT (clip.harmonicsDb[2], -40.0f);
    EXPECT_LT (clip.harmonicsDb[1], clip.harmonicsDb[2] - 30.0f);
    // Asymmetry toward even brings the 2nd up on Clip.
    const auto clipEven = Scope::simulate (3, 12.0, 80.0, 300.0, 0.9);
    EXPECT_GT (clipEven.harmonicsDb[1], clip.harmonicsDb[1] + 20.0f);
}

// ---- Bypass ----

namespace
{
    /** Renders a 110 Hz sine (plus a 2.5 kHz tone) through a non-neutral
        setting, toggling bypass, and returns the worst click: the largest
        second difference of the output, relative to the steady state. */
    double worstBypassClick (TransmorphiqProcessor& p)
    {
        setParam (p, "out_gain", -3.0f);
        setParam (p, "width", 140.0f);
        setParam (p, "mix", 80.0f);
        p.prepareToPlay (fs, blockSize);

        juce::AudioBuffer<float> buffer (2, blockSize);
        juce::MidiBuffer midi;
        double prev[2] = { 0, 0 }, steady = 0, worst = 0;
        const int blocks = static_cast<int> (4 * fs) / blockSize;
        for (int b = 0; b < blocks; ++b)
        {
            if (b == blocks / 4) setParam (p, "bypass", 1.0f);
            if (b == blocks / 2) setParam (p, "bypass", 0.0f);
            for (int i = 0; i < blockSize; ++i)
            {
                const auto t = (b * blockSize + i) / fs;
                const auto x = 0.4 * std::sin (2.0 * std::numbers::pi * 110.0 * t) + 0.05 * std::sin (2.0 * std::numbers::pi * 2500.0 * t);
                buffer.setSample (0, i, (float) x);
                buffer.setSample (1, i, (float) (0.7 * x));
            }
            p.processBlock (buffer, midi);
            for (int i = 0; i < blockSize; ++i)
            {
                const double y = buffer.getSample (0, i);
                const auto d2 = std::abs (y - 2.0 * prev[0] + prev[1]);
                prev[1] = prev[0];
                prev[0] = y;
                if (b * blockSize + i < static_cast<int> (0.1 * fs))
                    continue;
                if (b < blocks / 4 || b >= blocks * 7 / 8)
                    steady = std::max (steady, d2);
                else
                    worst = std::max (worst, d2);
            }
        }
        return worst / steady;
    }
}

TEST_F (ProcessorTest, BypassSwitchesWithoutClicks)
{
    for (const auto os : { 0.0f, 1.0f, 2.0f })
    {
        TransmorphiqProcessor p;
        setParam (p, "os", os);
        EXPECT_LT (worstBypassClick (p), 1.5) << "os " << os;
    }
}

TEST_F (ProcessorTest, UnbypassStaysMutedWhileTheProcessingSettles)
{
    processor.prepareToPlay (fs, blockSize);
    const auto latency = processor.getLatencySamples();
    juce::AudioBuffer<float> buffer (2, 64);
    juce::MidiBuffer midi;
    auto feed = [&] (int start)
    {
        for (int ch = 0; ch < 2; ++ch)
            for (int i = 0; i < 64; ++i)
                buffer.setSample (ch, i, 0.3f + 0.1f * (float) std::sin (2.0 * std::numbers::pi * 440.0 * (start + i) / fs));  // never crosses zero
        processor.processBlock (buffer, midi);
    };
    setParam (processor, "bypass", 1.0f);
    for (int done = 0; done < static_cast<int> (0.2 * fs); done += 64)
        feed (done);
    setParam (processor, "bypass", 0.0f);
    // The dry signal fades out in 5 ms, then nothing until the processing
    // has run for the latency plus 30 ms.
    int silentFrom = -1, soundFrom = -1;
    for (int done = 0; done < static_cast<int> (0.1 * fs); done += 64)
    {
        feed (done);
        for (int i = 0; i < 64; ++i)
        {
            const auto loud = std::abs (buffer.getSample (0, i)) > 1.0e-6f;
            if (! loud && silentFrom < 0) silentFrom = done + i;
            if (loud && silentFrom >= 0 && soundFrom < 0) soundFrom = done + i;
        }
    }
    EXPECT_LE (silentFrom, static_cast<int> (0.0055 * fs));
    EXPECT_GE (soundFrom, latency + static_cast<int> (0.030 * fs) - 1);
    EXPECT_LE (soundFrom, latency + static_cast<int> (0.032 * fs));
}
