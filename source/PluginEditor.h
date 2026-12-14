#pragma once

#include "PluginProcessor.h"

#include <juce_audio_processors/juce_audio_processors.h>

namespace tmq
{

/** Skeleton editor: a SPECTRA header over JUCE's generic parameter editor,
    so every parameter can be reached before the designed editor exists.
    The real editor follows the approved HTML mockup (Editor milestone). */
class TransmorphiqEditor final : public juce::AudioProcessorEditor
{
public:
    explicit TransmorphiqEditor (TransmorphiqProcessor&);

    void paint (juce::Graphics&) override;
    void resized() override;

private:
    static constexpr int headerHeight = 46;

    TransmorphiqProcessor& processor;
    juce::GenericAudioProcessorEditor generic;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (TransmorphiqEditor)
};

} // namespace tmq
