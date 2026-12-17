#pragma once

#include "PluginProcessor.h"
#include "ui/Controls.h"
#include "ui/Displays.h"

#include <juce_audio_processors/juce_audio_processors.h>

#include <map>

namespace tmq
{

namespace ui
{
/** The preset LCD: shows "Group · Name" with a dot when edited; click for the
    preset menu (load, save, delete). */
class PresetDisplay final : public juce::Component, public juce::SettableTooltipClient
{
public:
    explicit PresetDisplay (PresetManager&);
    void refresh();
    void paint (juce::Graphics&) override;
    void mouseUp (const juce::MouseEvent&) override;
    void showMenu();
    void showSaveBox();

private:
    PresetManager& presets;
    juce::String text;
    bool modified = false;
    juce::String flash;
    juce::uint32 flashUntil = 0;
};

/** Small mono text in the header that opens a menu when clicked (the
    oversampling filter and the anti-aliasing mode). */
class MenuTag final : public juce::Component, public juce::SettableTooltipClient
{
public:
    explicit MenuTag (std::function<void()> onClick);
    void setText (const juce::String&);
    juce::String getText() const { return text; }
    void paint (juce::Graphics&) override;
    void mouseUp (const juce::MouseEvent&) override;
    void mouseEnter (const juce::MouseEvent&) override { repaint(); }
    void mouseExit (const juce::MouseEvent&) override { repaint(); }

private:
    juce::String text;
    std::function<void()> onClick;
};

/** The 1280 x 866 panel, drawn at design size and scaled by the editor. */
class Panel final : public juce::Component
{
public:
    explicit Panel (TransmorphiqProcessor&);
    ~Panel() override;
    void paint (juce::Graphics&) override;
    void mouseDown (const juce::MouseEvent&) override;   // any click in a band strip focuses that band
    void tick();   // ~30 Hz from the editor's timer

    juce::Value focusBand;   // the band the Character Scope shows (UI state, not saved)

private:
    Knob& addKnob (const char* id, juce::Rectangle<float> bounds, juce::Rectangle<float> knob);
    void addSwitch (const char* id, juce::Rectangle<float> bounds, int count, const float* widths);
    juce::RangedAudioParameter& param (const juce::String& id) const;
    float value (const juce::String& id) const;
    void showSessionMenu (juce::Component& target);
    void paintBrand (juce::Graphics&);
    void paintDeck (juce::Graphics&);
    void paintDrawer (juce::Graphics&);

    TransmorphiqProcessor& processor;
    std::array<juce::Value, numBands> bandEdit;   // Mid/Side edit switch per band (UI state)

    juce::OwnedArray<Knob> knobs;
    juce::OwnedArray<Switch> switches;
    std::map<juce::String, Knob*> knobById;
    std::map<juce::String, Switch*> switchById;

    BandDisplay display;
    LevelMeter inMeter, outMeter;
    juce::OwnedArray<GainChangeMeter> gainMeters;
    std::unique_ptr<CharacterScope> scope;
    PresetDisplay presetDisplay;
    HeaderButton prevPreset, nextPreset, abCopy;
    Switch abSwitch;
    MenuTag sessionTag;
    int ticks = 0;
    juce::String lastDeckState, lastDrawerState;
};
} // namespace ui

class TransmorphiqEditor final : public juce::AudioProcessorEditor, private juce::Timer
{
public:
    explicit TransmorphiqEditor (TransmorphiqProcessor&);
    ~TransmorphiqEditor() override;

    void paint (juce::Graphics&) override;
    void resized() override;

    static constexpr int designWidth = 1280, designHeight = 866;

private:
    void timerCallback() override { panel.tick(); }

    ui::Panel panel;
    juce::TooltipWindow tooltips { this, 600 };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (TransmorphiqEditor)
};

} // namespace tmq
