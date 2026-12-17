#pragma once

#include "Parameters.h"
#include "PresetManager.h"
#include "dsp/BandEngine.h"
#include "dsp/BypassSwitch.h"
#include "dsp/LatencyDelay.h"

#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_dsp/juce_dsp.h>

namespace tmq
{

/** SPECTRA | TRANSMORPHIQ.

    Input gain, Mid/Side, one oversampling stage around the band engine
    (crossover, per-band routing, transient shaper and trim; the saturator
    joins it next), width, global Mix against a
    latency- and phase-matched dry path, output trim, bypass dip.
*/
class TransmorphiqProcessor final : public juce::AudioProcessor
{
public:
    TransmorphiqProcessor();

    void prepareToPlay (double sampleRate, int samplesPerBlock) override;
    void releaseResources() override {}
    void reset() override;
    bool isBusesLayoutSupported (const BusesLayout& layouts) const override;
    void processBlock (juce::AudioBuffer<float>&, juce::MidiBuffer&) override;
    using AudioProcessor::processBlock;

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }

    const juce::String getName() const override { return JucePlugin_Name; }
    bool acceptsMidi() const override { return false; }
    bool producesMidi() const override { return false; }
    bool isMidiEffect() const override { return false; }
    double getTailLengthSeconds() const override { return 0.0; }

    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram (int) override {}
    const juce::String getProgramName (int) override { return "Default"; }
    void changeProgramName (int, const juce::String&) override {}

    void getStateInformation (juce::MemoryBlock& destData) override;
    void setStateInformation (const void* data, int sizeInBytes) override;

    juce::AudioProcessorParameter* getBypassParameter() const override { return bypassParam; }

    juce::AudioProcessorValueTreeState apvts;

    // ---- For the editor (message thread reads, audio thread writes; lock free) ----

    /** Peak since the last call, linear, for channel 0/1 of the input or output. */
    float takeInputPeak (int channel) noexcept  { return inputPeaks[static_cast<size_t> (channel & 1)].exchange (0.0f); }
    float takeOutputPeak (int channel) noexcept { return outputPeaks[static_cast<size_t> (channel & 1)].exchange (0.0f); }

    /** Each band's current transient gain change in dB (channel 0 = Mid,
        1 = Side), for the gain-change meters and the display's trace. */
    float getTransientGainDb (int band, int channel) const noexcept
    {
        return transientGainDb[static_cast<size_t> (band * 2 + (channel & 1))].load (std::memory_order_relaxed);
    }

    /** Output samples (mono sum) for the spectrum analyzer. Returns how many were read. */
    int readAnalyzer (float* dest, int maxSamples) noexcept;

    /** The transient gain trace: one value every 2 ms per band and channel
        (0 = Mid, 1 = Side), the gain in dB furthest from 0 over those 2 ms.
        traceWritePosition() counts every step written; traceValue (band,
        channel, position) reads the step at an earlier position (keep within
        traceLength of the write position). */
    static constexpr int traceLength = 1024;
    static constexpr double traceStepSeconds = dsp::BandEngine::traceSeconds;
    int traceWritePosition() const noexcept { return traceWrite.load (std::memory_order_acquire); }
    float traceValue (int band, int channel, int position) const noexcept
    {
        return trace[(size_t) (((band * 2 + (channel & 1)) * traceLength) + (position & (traceLength - 1)))].load (std::memory_order_relaxed);
    }

    /** Peak level (linear, before the drive) of a band's signal where it
        enters the saturator, since the last call: the Character Scope. */
    float takeSaturatorInputPeak (int band) noexcept { return saturatorPeaks[(size_t) band].exchange (0.0f); }

    /** Solo one band (0..3) to hear only its region, or -1 for none. A
        monitoring aid: not a parameter, not saved, not automatable. */
    void setSoloBand (int band) noexcept { soloBand.store (band); }
    int getSoloBand() const noexcept { return soloBand.load(); }

    /** Oversampling filter design, until the listening test decides:
        0 = JUCE's maximum quality FIR (the default), 1 = its standard quality
        FIR (shorter, lighter, lower latency). Both are linear phase. Not a
        parameter and not saved: every new instance starts at 0. */
    void setOversamplingFilter (int design) noexcept { oversamplingFilter.store (design == 1 ? 1 : 0); }
    int getOversamplingFilter() const noexcept { return oversamplingFilter.load(); }

    PresetManager presets { apvts };

private:
    void updateFromParameters() noexcept;
    void resetMixDry() noexcept;
    dsp::CrossoverFrequencies currentCrossovers() const noexcept;
    void updateLatency();
    int lookaheadLatency() const noexcept;   // base-rate samples while lookahead is on
    void processWet (float* mid, float* side, int numSamples) noexcept;
    void processBypassed (juce::AudioBuffer<float>&, int numChannels) noexcept;
    void resetProcessingPath() noexcept;
    void pushAnalyzer (const float* left, const float* right, int numSamples) noexcept;
    void collectTelemetry() noexcept;

    std::atomic<float>* inputGain = nullptr;
    std::atomic<float>* outputGain = nullptr;
    std::atomic<float>* width = nullptr;
    std::atomic<float>* mix = nullptr;
    std::atomic<float>* oversampling = nullptr;
    std::atomic<float>* antiAliasParam = nullptr;
    std::array<std::atomic<float>*, 3> crossoverParams {};
    std::atomic<float>* link = nullptr;
    std::atomic<float>* lookahead = nullptr;
    std::atomic<float>* order = nullptr;
    std::atomic<float>* autoGain = nullptr;
    std::atomic<float>* driveAll = nullptr;
    struct BandParams
    {
        std::atomic<float>* on = nullptr;
        std::atomic<float>* mode = nullptr;
        std::atomic<float>* trim = nullptr;
        std::atomic<float>* attack = nullptr;
        std::atomic<float>* sustain = nullptr;
        std::atomic<float>* sideAttack = nullptr;
        std::atomic<float>* sideSustain = nullptr;
        std::atomic<float>* speed = nullptr;
        std::atomic<float>* drive = nullptr;
        std::atomic<float>* character = nullptr;
        std::atomic<float>* asymmetry = nullptr;
        std::atomic<float>* blend = nullptr;
        std::atomic<float>* satMix = nullptr;
    };
    std::array<BandParams, numBands> bandParams {};
    juce::AudioParameterBool* bypassParam = nullptr;

    juce::SmoothedValue<float, juce::ValueSmoothingTypes::Multiplicative> inputGainSmoothed, outputGainSmoothed;
    juce::SmoothedValue<float> widthSmoothed, mixSmoothed;
    dsp::BypassSwitch bypassSwitch;
    juce::AudioBuffer<float> dryBuffer;

    // One oversampler for the whole wet path: 2x or 4x (index 0 = 2x,
    // 1 = 4x), in two filter designs ([0] max quality, [1] standard).
    using OversamplerSet = std::array<std::unique_ptr<juce::dsp::Oversampling<float>>, 2>;
    std::array<OversamplerSet, 2> oversamplers;
    int oversamplingIndex = 0;  // 0 = 1x, 1 = 2x, 2 = 4x
    int antiAliasIndex = 2;     // 0 = off, 1 = ADAA, 2 = ADAA 2
    int activeFilter = 0;       // the design in use (audio thread)
    bool lookaheadOn = false;
    std::atomic<int> oversamplingFilter { 0 };   // the design asked for (any thread)
    juce::dsp::Oversampling<float>& oversampler() noexcept { return *oversamplers[(size_t) activeFilter][(size_t) oversamplingIndex - 1]; }

    // The dry path waits for the wet one (global Mix and bypass).
    dsp::LatencyDelay dryDelay;
    // Pads the oversampler's fractional latency, at the oversampled rate.
    dsp::LatencyDelay oversampledPad;

    // The band engine runs at the oversampled rate. The Mix's dry path gets
    // the crossover's allpass (at the base rate) so the two blend in phase.
    dsp::BandEngine engine;
    dsp::CrossoverSmoother drySmoother;
    std::array<dsp::SvfCoefficients, 3> dryCoefficients {};
    std::array<dsp::CrossoverAllpass, 2> dryAllpass;
    // At 1x the bands' saturator pads are Thiran allpasses (2 samples in
    // all), not exact delays: the Mix's dry side gets the same chain in
    // place of its last 2 samples of delay, so the two stay in phase at the
    // top. Oversampled, the chain's phase error is under 2 degrees.
    dsp::LatencyDelay mixDryDelay;
    juce::AudioBuffer<float> mixDryBuffer;
    std::array<dsp::AnalogSaturator::HalfSampleDelay, 2> mixDryHalf;
    std::array<dsp::AnalogSaturator::LatencyPad, 2> mixDryPad;
    bool mixDryThiran = false;
    bool suspended = false;

    std::array<std::atomic<float>, 2> inputPeaks {}, outputPeaks {};
    std::array<std::atomic<float>, numBands * 2> transientGainDb {};
    std::atomic<int> soloBand { -1 };

    static constexpr int analyzerSize = 16384;
    juce::AbstractFifo analyzerFifo { analyzerSize };
    std::array<float, analyzerSize> analyzerData {};
    std::array<std::atomic<float>, numBands * 2 * traceLength> trace {};
    std::atomic<int> traceWrite { 0 };
    int bypassTraceSamples = 0;
    std::array<std::atomic<float>, numBands> saturatorPeaks {};
    double currentSampleRate = 48000.0;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (TransmorphiqProcessor)
};

} // namespace tmq
