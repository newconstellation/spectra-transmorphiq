#include "PluginEditor.h"
#include "ui/Theme.h"

namespace tmq
{

TransmorphiqEditor::HeaderChoice::HeaderChoice (juce::AudioProcessorValueTreeState& state, const juce::String& id, const juce::String& title)
{
    // Items first: the attachment selects the current value from them.
    box.addItemList (state.getParameter (id)->getAllValueStrings(), 1);
    attachment = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment> (state, id, box);
    label.setText (title, juce::dontSendNotification);
    label.setJustificationType (juce::Justification::centredRight);
    label.setColour (juce::Label::textColourId, ui::colours::inkDim);
    label.setFont (ui::fonts::legend (13.0f));
}

TransmorphiqEditor::TransmorphiqEditor (TransmorphiqProcessor& p)
    : AudioProcessorEditor (p), processor (p), generic (p),
      oversampling (p.apvts, ids::oversampling, "Oversampling"),
      antiAlias (p.apvts, ids::antiAlias, "Anti-alias")
{
    addAndMakeVisible (generic);
    for (auto* c : { &oversampling, &antiAlias })
    {
        addAndMakeVisible (c->label);
        addAndMakeVisible (c->box);
    }
    setResizable (true, true);
    setResizeLimits (720, 360, 1600, 1200);
    setSize (760, 720);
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
}

void TransmorphiqEditor::resized()
{
    generic.setBounds (getLocalBounds().withTrimmedTop (headerHeight));
    auto header = getLocalBounds().removeFromTop (headerHeight).reduced (12, 10);
    for (auto* c : { &antiAlias, &oversampling })
    {
        c->box.setBounds (header.removeFromRight (84));
        c->label.setBounds (header.removeFromRight (c == &antiAlias ? 70 : 96));
        header.removeFromRight (8);
    }
}

} // namespace tmq
