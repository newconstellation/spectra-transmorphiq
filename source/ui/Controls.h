#pragma once

#include <juce_audio_processors/juce_audio_processors.h>

#include <functional>
#include <memory>
#include <vector>

namespace tmq::ui
{

/** A chrome-capped rotary with a ring of LEDs, a printed label above and a
    value readout below, drawn like the approved mockup.

    Drag vertically (Shift for fine), scroll, arrow keys; double-click resets.
    In M|S split mode (setSplit), a Mid/Side edit switch chooses which of the
    two parameters the knob edits; a bipolar ring then shows Mid on its left
    half and Side on its right half.
*/
class Knob final : public juce::Component, public juce::SettableTooltipClient, private juce::Value::Listener
{
public:
    enum class Ring { bipolar, unipolar, copper, copperBi };

    struct Style
    {
        juce::String label;
        Ring ring = Ring::unipolar;
        std::function<juce::String (float)> format;
        std::vector<float> scale;                         // printed values around the ring
        std::function<juce::String (float)> scaleFormat;
        bool onCopper = false;                            // printed on the copper drawer
    };

    /** knobArea is the rotary's square, in this component's coordinates. */
    Knob (juce::RangedAudioParameter& param, Style style, juce::Rectangle<float> knobArea);
    ~Knob() override;

    /** M|S split: `mode` is the band's mode parameter (3 = split) and `edit`
        holds 0 (Mid) or 1 (Side). */
    void setSplit (juce::RangedAudioParameter& sideParam, juce::RangedAudioParameter& mode, juce::Value& edit);

    /** Called when the knob is grabbed, scrolled or nudged (e.g. to focus its band). */
    std::function<void()> onGrab;

    /** Dim and disable the knob while `when` returns true; `watch` triggers a re-check. */
    void setDimmedWhen (juce::RangedAudioParameter& watch, std::function<bool()> when, juce::String why);

    void paint (juce::Graphics&) override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;
    void mouseUp (const juce::MouseEvent&) override;
    void mouseDoubleClick (const juce::MouseEvent&) override;
    void mouseWheelMove (const juce::MouseEvent&, const juce::MouseWheelDetails&) override;
    bool keyPressed (const juce::KeyPress&) override;

private:
    struct Binding;

    bool isSplit() const;
    bool editingSide() const;
    Binding& target();
    void nudge (float deltaNormalised);
    void valueChanged (juce::Value&) override { repaint(); }
    void paintRing (juce::Graphics&, juce::Rectangle<float> k, float t) const;
    void paintBody (juce::Graphics&, juce::Rectangle<float> k, float t) const;

    Style style;
    juce::Rectangle<float> knobArea;
    std::unique_ptr<Binding> main, side;
    std::unique_ptr<juce::ParameterAttachment> modeWatch, dimWatch;
    juce::RangedAudioParameter* modeParam = nullptr;
    juce::Value editValue;
    std::function<bool()> dimmedWhen;
    float dragStart = 0.0f;
    bool dragging = false;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (Knob)
};

/** A row of hardware-style push buttons: a choice (one lit), a single toggle,
    or a UI-only selector bound to a juce::Value. */
class Switch final : public juce::Component, public juce::SettableTooltipClient, private juce::Value::Listener
{
public:
    enum class Style { normal, mode, edit, copper, bypass, solo };

    Switch (juce::StringArray labels, std::vector<float> widths, Style style = Style::normal);
    ~Switch() override;

    void bindChoice (juce::RangedAudioParameter&);   // button i sets the choice to i
    void bindToggle (juce::RangedAudioParameter&);   // one button, flips a bool
    void bindValue (juce::Value&);                   // button i sets the value to i (UI state)
    void bindCustom (std::function<int()> selected, std::function<void (int)> clicked);

    void setDimmed (bool dimmed, const juce::String& why = {});

    /** Called on a right-click (or Ctrl-click) instead of selecting a button. */
    std::function<void()> onRightClick;
    void setVisibleKeepingSpace (bool shouldShow);
    void refresh() { repaint(); }

    void paint (juce::Graphics&) override;
    void mouseUp (const juce::MouseEvent&) override;
    void mouseMove (const juce::MouseEvent&) override;
    void mouseExit (const juce::MouseEvent&) override;

private:
    int selected() const;
    int buttonAt (juce::Point<float>) const;
    juce::Rectangle<float> buttonBounds (int index) const;
    void click (int index);
    void valueChanged (juce::Value&) override { repaint(); }

    juce::StringArray labels;
    std::vector<float> widths;
    Style style;
    juce::RangedAudioParameter* param = nullptr;
    std::unique_ptr<juce::ParameterAttachment> attachment;
    juce::Value value;
    bool toggle = false, usesValue = false, dimmed = false, hidden = false;
    std::function<int()> customSelected;
    std::function<void (int)> customClicked;
    int hover = -1;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (Switch)
};

/** Small push button for the header (preset arrows, copy A to B). */
class HeaderButton final : public juce::Component, public juce::SettableTooltipClient
{
public:
    /** text "prev" / "next" draws a triangle arrow. */
    HeaderButton (juce::String text, std::function<void()> onClick);
    void setText (const juce::String& t) { text = t; repaint(); }
    void paint (juce::Graphics&) override;
    void mouseUp (const juce::MouseEvent&) override;
    void mouseEnter (const juce::MouseEvent&) override { repaint(); }
    void mouseExit (const juce::MouseEvent&) override { repaint(); }

private:
    juce::String text;
    std::function<void()> onClick;
};

/** Paints the face of one button the way all switches look. */
void paintButtonFace (juce::Graphics&, juce::Rectangle<float>, bool on, bool hover, int index, int count,
                      Switch::Style, const juce::String& text, float textSize);

} // namespace tmq::ui
