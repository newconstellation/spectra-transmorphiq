#pragma once

#include "Parameters.h"
#include "PresetManager.h"
#include "dsp/BypassSwitch.h"
#include "dsp/LatencyDelay.h"

#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_dsp/juce_dsp.h>

namespace tmq
{

/** SPECTRA | TRANSMORPHIQ.

    Skeleton: the full signal frame (input gain, Mid/Side, one oversampling
    stage, width, global mix against a latency-matched dry path, output trim,
    bypass dip) with the complete parameter set. The band engine (crossover,
    transient shaper, saturation) plugs in between the up- and downsampler in
    the next milestones; until then the oversampled signal passes untouched.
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

    /** Solo one band (0..3) to hear only its region, or -1 for none. A
        monitoring aid: not a parameter, not saved, not automatable. Takes
        effect once the crossover is in. */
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
    void updateLatency();
    void processWet (float* mid, float* side, int numSamples) noexcept;
    void processBypassed (juce::AudioBuffer<float>&, int numChannels) noexcept;
    void resetProcessingPath() noexcept;

    std::atomic<float>* inputGain = nullptr;
    std::atomic<float>* outputGain = nullptr;
    std::atomic<float>* width = nullptr;
    std::atomic<float>* mix = nullptr;
    std::atomic<float>* oversampling = nullptr;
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
    int activeFilter = 0;       // the design in use (audio thread)
    std::atomic<int> oversamplingFilter { 0 };   // the design asked for (any thread)
    juce::dsp::Oversampling<float>& oversampler() noexcept { return *oversamplers[(size_t) activeFilter][(size_t) oversamplingIndex - 1]; }

    // The dry path waits for the wet one (global Mix and bypass).
    dsp::LatencyDelay dryDelay;
    // Pads the oversampler's fractional latency, at the oversampled rate.
    dsp::LatencyDelay oversampledPad;
    bool suspended = false;

    std::array<std::atomic<float>, 2> inputPeaks {}, outputPeaks {};
    std::atomic<int> soloBand { -1 };
    double currentSampleRate = 48000.0;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (TransmorphiqProcessor)
};

} // namespace tmq
