#include "PluginEditor.h"
#include "ui/Theme.h"

namespace tmq
{

TransmorphiqEditor::TransmorphiqEditor (TransmorphiqProcessor& p)
    : AudioProcessorEditor (p), processor (p), generic (p)
{
    addAndMakeVisible (generic);
    setResizable (true, true);
    setResizeLimits (480, 360, 1600, 1200);
    setSize (640, 720);
}

void TransmorphiqEditor::paint (juce::Graphics& g)
{
    using namespace ui;
    g.fillAll (colours::chassis);

    auto header = getLocalBounds().removeFromTop (headerHeight).toFloat();
    g.setColour (colours::chassisHi);
    g.fillRect (header);

    auto text = header.reduced (22.0f, 0.0f);
    g.setColour (colours::title);
    g.setFont (fonts::display (15.0f));
    drawSpaced (g, "SPECTRA | TRANSMORPHIQ", text, juce::Justification::centredLeft, 0.16f);
    g.setColour (colours::inkDim);
    g.setFont (fonts::legend (13.0f));
    g.drawText ("Skeleton build: " + processor.presets.getCurrentName(), text, juce::Justification::centredRight);
}

void TransmorphiqEditor::resized()
{
    generic.setBounds (getLocalBounds().withTrimmedTop (headerHeight));
}

} // namespace tmq
