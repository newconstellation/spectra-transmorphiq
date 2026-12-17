#include "Controls.h"
#include "Theme.h"

namespace tmq::ui
{

namespace
{
    constexpr int numDots = 21;
    constexpr float startAngle = -135.0f, sweep = 270.0f;
    constexpr float dragPixels = 180.0f, fineDragPixels = 900.0f;

    float angleFor (float t) { return juce::degreesToRadians (startAngle + sweep * t); }

    juce::Point<float> onCircle (juce::Point<float> c, float r, float angle)
    {
        return { c.x + r * std::sin (angle), c.y - r * std::cos (angle) };
    }

    void lit (juce::Graphics& g, juce::Point<float> p, float r, juce::Colour colour)
    {
        g.setColour (colour.withAlpha (0.35f));
        g.fillEllipse (juce::Rectangle<float> (r * 4.4f, r * 4.4f).withCentre (p));
        g.setColour (colour);
        g.fillEllipse (juce::Rectangle<float> (r * 2.0f, r * 2.0f).withCentre (p));
    }
}

// ---------------------------------------------------------------- Knob

struct Knob::Binding
{
    Binding (juce::RangedAudioParameter& p, Knob& owner)
        : param (p), attachment (p, [&owner] (float) { owner.repaint(); }, nullptr)
    {
        attachment.sendInitialUpdate();
    }

    float value() const { return param.convertFrom0to1 (param.getValue()); }
    float normalised() const { return param.getValue(); }

    juce::RangedAudioParameter& param;
    juce::ParameterAttachment attachment;
};

Knob::Knob (juce::RangedAudioParameter& param, Style s, juce::Rectangle<float> area)
    : style (std::move (s)), knobArea (area)
{
    main = std::make_unique<Binding> (param, *this);
    setWantsKeyboardFocus (true);
    setMouseCursor (juce::MouseCursor::UpDownResizeCursor);
    setTitle (style.label);
    setHelpText (param.getName (64));
}

Knob::~Knob()
{
    editValue.removeListener (this);
}

void Knob::setSplit (juce::RangedAudioParameter& sideParam, juce::RangedAudioParameter& mode, juce::Value& edit)
{
    side = std::make_unique<Binding> (sideParam, *this);
    modeParam = &mode;
    modeWatch = std::make_unique<juce::ParameterAttachment> (mode, [this] (float) { repaint(); }, nullptr);
    editValue.referTo (edit);
    editValue.addListener (this);
}

void Knob::setDimmedWhen (juce::RangedAudioParameter& watch, std::function<bool()> when, juce::String why)
{
    dimmedWhen = std::move (when);
    dimWatch = std::make_unique<juce::ParameterAttachment> (watch, [this, why] (float)
    {
        const auto dim = dimmedWhen != nullptr && dimmedWhen();
        setEnabled (! dim);
        setTooltip (dim ? why : juce::String());
        repaint();
    }, nullptr);
    dimWatch->sendInitialUpdate();
}

bool Knob::isSplit() const
{
    return side != nullptr && modeParam != nullptr && juce::roundToInt (modeParam->convertFrom0to1 (modeParam->getValue())) == 3;
}

bool Knob::editingSide() const
{
    return isSplit() && static_cast<int> (editValue.getValue()) == 1;
}

Knob::Binding& Knob::target()
{
    return editingSide() ? *side : *main;
}

void Knob::paint (juce::Graphics& g)
{
    const auto alpha = isEnabled() ? 1.0f : 0.35f;
    auto& t = editingSide() ? *side : *main;
    const auto split = isSplit();

    // Label
    {
        auto label = style.label.toUpperCase();
        auto colour = style.onCopper ? juce::Colour (0xb3ffecd6) : colours::inkDim;
        if (split)
        {
            label << (editingSide() ? juce::String (juce::CharPointer_UTF8 (" \xc2\xb7 S")) : juce::String (juce::CharPointer_UTF8 (" \xc2\xb7 M")));
            colour = editingSide() ? colours::side : colours::mid;
        }
        g.setColour (colour.withMultipliedAlpha (alpha));
        g.setFont (fonts::legend (10.0f));
        drawSpaced (g, label, { 0.0f, 0.0f, (float) getWidth(), 12.0f }, juce::Justification::centred, 0.14f);
    }

    {
        juce::Graphics::ScopedSaveState save (g);
        g.setOpacity (alpha);
        paintRing (g, knobArea, t.normalised());
        paintBody (g, knobArea, t.normalised());
    }

    // Readout
    const juce::Rectangle<float> readout { 0.0f, knobArea.getBottom() + 1.0f, (float) getWidth(), 13.0f };
    g.setFont (fonts::mono (10.5f));
    if (split && style.ring == Ring::bipolar)
    {
        juce::AttributedString s;
        s.setJustification (juce::Justification::centred);
        const auto font = fonts::mono (10.5f);
        auto text = [this] (float v) { return style.format ? style.format (v) : formatDb (v); };
        s.append (text (main->value()), font, colours::mid.withAlpha (editingSide() ? 0.45f : 1.0f));
        s.append (" / ", font, colours::inkDim);
        s.append (text (side->value()), font, colours::side.withAlpha (editingSide() ? 1.0f : 0.45f));
        s.draw (g, readout.expanded (12.0f, 0.0f));
    }
    else
    {
        g.setColour ((style.onCopper ? juce::Colour (0xfffff4e8) : colours::ink).withMultipliedAlpha (alpha));
        g.drawText (style.format ? style.format (t.value()) : juce::String (t.value(), 2), readout.expanded (12.0f, 0.0f),
                    juce::Justification::centred, false);
    }

    if (hasKeyboardFocus (false))
    {
        g.setColour (colours::mid);
        g.drawEllipse (knobArea.expanded (2.0f), 1.0f);
    }
}

void Knob::paintRing (juce::Graphics& g, juce::Rectangle<float> k, float t) const
{
    const auto s = k.getWidth();
    const auto c = k.getCentre();
    const auto R = s * 0.45f, dotR = juce::jmax (1.4f, s * 0.03f);
    const auto litIndex = juce::roundToInt (t * (numDots - 1));
    const auto centre = (numDots - 1) / 2;
    const auto split = isSplit() && style.ring == Ring::bipolar;

    for (int i = 0; i < numDots; ++i)
    {
        const auto p = onCircle (c, R, angleFor ((float) i / (numDots - 1)));
        std::optional<juce::Colour> on;
        bool centreMark = false;

        if (style.ring == Ring::bipolar)
        {
            const auto range = juce::jmax (std::abs (main->param.getNormalisableRange().start), main->param.getNormalisableRange().end);
            if (split)
            {
                if (i == centre)
                    centreMark = true;
                else
                {
                    const bool isMid = i < centre;
                    const auto gain = isMid ? main->value() : side->value();
                    const auto n = juce::roundToInt (std::abs (gain) / range * centre);
                    const auto pos = isMid ? i : numDots - 1 - i;
                    if (pos < n)
                        on = gain >= 0.0f ? colours::boost : colours::cut;
                }
            }
            else
            {
                const auto& b = editingSide() ? *side : *main;
                const auto v = b.value();
                const auto zero = b.param.convertTo0to1 (0.0f) * (numDots - 1);
                if ((i >= zero && i <= litIndex && v > 0.04f) || (i <= zero && i >= litIndex && v < -0.04f))
                    on = v > 0.0f ? colours::boost : colours::cut;
                if (std::abs (i - zero) < 0.5f && ! on.has_value())
                    centreMark = true;
            }
        }
        else if (style.ring == Ring::copperBi)
        {
            const auto v = main->value();
            const auto& range = main->param.getNormalisableRange();
            const auto zero = main->param.convertTo0to1 (0.0f) * (numDots - 1);
            const auto eps = (range.end - range.start) * 0.002f;
            if ((i >= zero && i <= litIndex && v > eps) || (i <= zero && i >= litIndex && v < -eps))
                on = colours::copperHi;
            if (std::abs (i - zero) < 0.5f && ! on.has_value())
                centreMark = true;
        }
        else if (style.ring == Ring::copper)
        {
            if (i <= litIndex && t > 1.0e-6f)
                on = colours::copperHi;
        }
        else if (i <= litIndex)
        {
            on = juce::Colour (0xffdfe6ee);
        }

        if (on.has_value())
            lit (g, p, dotR, *on);
        else
        {
            g.setColour (centreMark ? colours::ledCentre : colours::ledOff);
            g.fillEllipse (juce::Rectangle<float> (dotR * 2.0f, dotR * 2.0f).withCentre (p));
        }
    }

    // Printed scale
    if (! style.scale.empty())
    {
        g.setFont (fonts::mono (7.5f));
        g.setColour (style.onCopper || style.ring == Ring::copper || style.ring == Ring::copperBi ? juce::Colour (0x99ffecd6) : colours::inkDim);
        for (auto v : style.scale)
        {
            const auto t = main->param.convertTo0to1 (v);
            auto p = onCircle (c, R + 9.0f, angleFor (t));
            if (t < 0.02f || t > 0.98f)
                p.y -= 3.0f;   // the end marks sit clear of the readout below
            const auto text = style.scaleFormat ? style.scaleFormat (v) : juce::String (v);
            g.drawText (text, juce::Rectangle<float> (30.0f, 10.0f).withCentre (p), juce::Justification::centred, false);
        }
    }
}

void Knob::paintBody (juce::Graphics& g, juce::Rectangle<float> k, float t) const
{
    const auto s = k.getWidth();
    const auto c = k.getCentre();
    const auto r = s * 0.31f;
    const bool copper = style.ring == Ring::copper || style.ring == Ring::copperBi;

    auto knurl = [&] (float radius)
    {
        juce::ColourGradient grad (copper ? juce::Colour (0xff4a3427) : juce::Colour (0xff3b4048),
                                   c.x - radius * 0.2f, c.y - radius * 0.36f,
                                   copper ? juce::Colour (0xff120b07) : juce::Colour (0xff0b0c0f),
                                   c.x - radius * 0.2f + radius * 1.5f, c.y - radius * 0.36f, true);
        grad.addColour (0.6, copper ? juce::Colour (0xff22160f) : juce::Colour (0xff1a1d22));
        return grad;
    };

    // Drop shadow, knurled skirt, teeth
    g.setColour (juce::Colours::black.withAlpha (0.55f));
    g.fillEllipse (juce::Rectangle<float> (r * 2, r * 2).withCentre (c.translated (0, 1.5f)));
    g.setGradientFill (knurl (r));
    g.fillEllipse (juce::Rectangle<float> (r * 2, r * 2).withCentre (c));
    g.setColour (juce::Colour (0xff050607));
    g.drawEllipse (juce::Rectangle<float> (r * 2, r * 2).withCentre (c), 1.0f);

    g.setColour (juce::Colours::white.withAlpha (0.07f));
    const auto teeth = juce::roundToInt (s * 0.7f);
    for (int i = 0; i < teeth; ++i)
    {
        const auto a = juce::MathConstants<float>::twoPi * (float) i / (float) teeth;
        g.drawLine ({ onCircle (c, r * 0.93f, a), onCircle (c, r, a) }, 1.0f);
    }

    // Chrome (or copper) bevel ring, then the cap
    const auto mr = r * 0.74f;
    juce::ColourGradient metal (copper ? juce::Colour (0xfff4d2b0) : juce::Colour (0xfff2f5f9), c.x - mr, c.y - mr,
                                copper ? juce::Colour (0xffd9a77c) : juce::Colour (0xffc9d1db), c.x + mr, c.y + mr, false);
    metal.addColour (0.45, copper ? juce::Colour (0xff8a5a3a) : juce::Colour (0xff8d96a3));
    metal.addColour (0.55, copper ? juce::Colour (0xff5b3922) : juce::Colour (0xff4c5462));
    g.setGradientFill (metal);
    g.fillEllipse (juce::Rectangle<float> (mr * 2, mr * 2).withCentre (c));

    const auto cr = r * 0.62f;
    g.setGradientFill (knurl (cr));
    g.fillEllipse (juce::Rectangle<float> (cr * 2, cr * 2).withCentre (c));
    g.setColour (juce::Colours::black.withAlpha (0.6f));
    g.drawEllipse (juce::Rectangle<float> (cr * 2, cr * 2).withCentre (c), 1.0f);

    // Pointer
    const auto a = angleFor (t);
    g.setColour (juce::Colours::white);
    juce::Path ptr;
    ptr.startNewSubPath (onCircle (c, r * 0.25f, a));
    ptr.lineTo (onCircle (c, r * 0.9f, a));
    g.strokePath (ptr, juce::PathStrokeType (juce::jmax (1.6f, s * 0.035f), juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
}

void Knob::mouseDown (const juce::MouseEvent& e)
{
    if (e.mods.isPopupMenu())
        return;
    if (onGrab)
        onGrab();
    dragging = true;
    dragStart = target().normalised();
    target().attachment.beginGesture();
}

void Knob::mouseDrag (const juce::MouseEvent& e)
{
    if (! dragging)
        return;
    const auto pixels = (e.mods.isShiftDown() || e.mods.isAltDown()) ? fineDragPixels : dragPixels;
    auto& b = target();
    const auto t = juce::jlimit (0.0f, 1.0f, dragStart - (float) e.getDistanceFromDragStartY() / pixels);
    b.attachment.setValueAsPartOfGesture (b.param.convertFrom0to1 (t));
}

void Knob::mouseUp (const juce::MouseEvent&)
{
    if (dragging)
        target().attachment.endGesture();
    dragging = false;
}

void Knob::mouseDoubleClick (const juce::MouseEvent&)
{
    auto& b = target();
    b.attachment.setValueAsCompleteGesture (b.param.convertFrom0to1 (b.param.getDefaultValue()));
}

void Knob::nudge (float delta)
{
    auto& b = target();
    b.attachment.setValueAsCompleteGesture (b.param.convertFrom0to1 (juce::jlimit (0.0f, 1.0f, b.normalised() + delta)));
}

void Knob::mouseWheelMove (const juce::MouseEvent& e, const juce::MouseWheelDetails& w)
{
    if (onGrab)
        onGrab();
    const auto step = e.mods.isShiftDown() ? 0.002f : 0.01f;
    const auto dir = (w.deltaY != 0.0f ? w.deltaY : w.deltaX) * (w.isReversed ? -1.0f : 1.0f);
    if (dir != 0.0f)
        nudge (dir > 0 ? step : -step);
}

bool Knob::keyPressed (const juce::KeyPress& key)
{
    const auto step = key.getModifiers().isShiftDown() ? 0.005f : 0.02f;
    if (key.isKeyCode (juce::KeyPress::upKey) || key.isKeyCode (juce::KeyPress::rightKey)) { nudge (step); return true; }
    if (key.isKeyCode (juce::KeyPress::downKey) || key.isKeyCode (juce::KeyPress::leftKey)) { nudge (-step); return true; }
    return false;
}

// ---------------------------------------------------------------- Switch

void paintButtonFace (juce::Graphics& g, juce::Rectangle<float> r, bool on, bool hover, int index, int count,
                      Switch::Style style, const juce::String& text, float textSize)
{
    const bool first = index == 0, last = index == count - 1;
    juce::Path shape;
    shape.addRoundedRectangle (r.getX(), r.getY(), r.getWidth(), r.getHeight(), 3.0f, 3.0f, first, last, first, last);

    const bool copper = style == Switch::Style::copper;
    juce::Colour top (copper ? 0xff3b2416 : 0xff2a2e34), bottom (copper ? 0xff2a190f : 0xff1f2227);
    juce::Colour ink = copper ? juce::Colour (0xffe9cdb1) : (hover ? colours::ink : colours::inkDim);
    juce::Colour glow = juce::Colours::transparentBlack;

    if (on)
    {
        ink = juce::Colour (copper ? 0xff1a0d05 : 0xff0b0d10);
        top = juce::Colour (0xffe9eef4);
        bottom = juce::Colour (0xffb9c3cd);
        glow = juce::Colour (0x40a0c8ff);
        if (copper) { top = juce::Colour (0xffffe2c4); bottom = juce::Colour (0xfff0b17c); glow = juce::Colour (0x66ffbe82); }
        if (style == Switch::Style::solo) { top = juce::Colour (0xffffd89a); bottom = colours::amber; glow = colours::amber.withAlpha (0.35f); }
        if (style == Switch::Style::bypass) { top = juce::Colour (0xffff8a7f); bottom = colours::cut; glow = colours::cut.withAlpha (0.4f); }
        if (style == Switch::Style::mode && index == 1) { top = juce::Colour (0xffc7f1ff); bottom = colours::mid; }
        if (style == Switch::Style::mode && index == 2) { top = juce::Colour (0xffffd0a8); bottom = colours::side; }
        if (style == Switch::Style::edit) { top = index == 0 ? juce::Colour (0xffc7f1ff) : juce::Colour (0xffffd0a8); bottom = index == 0 ? colours::mid : colours::side; }
    }

    if (on && glow.getAlpha() > 0)
    {
        g.setColour (glow.withMultipliedAlpha (0.6f));
        g.fillRoundedRectangle (r.expanded (2.0f), 4.0f);
    }

    if (on && style == Switch::Style::mode && index == 3)
    {
        juce::Graphics::ScopedSaveState save (g);
        g.reduceClipRegion (shape);
        g.setColour (colours::mid);
        g.fillRect (r.withWidth (r.getWidth() * 0.5f));
        g.setColour (colours::side);
        g.fillRect (r.withTrimmedLeft (r.getWidth() * 0.5f));
    }
    else
    {
        g.setGradientFill (juce::ColourGradient (top, r.getX(), r.getY(), bottom, r.getX(), r.getBottom(), false));
        g.fillPath (shape);
    }

    g.setColour (juce::Colours::white.withAlpha (on ? 0.0f : 0.06f));
    g.drawHorizontalLine (juce::roundToInt (r.getY() + 1.0f), r.getX() + 2.0f, r.getRight() - 2.0f);
    g.setColour (juce::Colour (copper ? 0xff1c0f07 : 0xff0a0b0d));
    g.strokePath (shape, juce::PathStrokeType (1.0f));

    g.setColour (ink);
    g.setFont (fonts::legend (textSize));
    drawSpaced (g, text.toUpperCase(), r, juce::Justification::centred, 0.08f);
}

Switch::Switch (juce::StringArray l, std::vector<float> w, Style s)
    : labels (std::move (l)), widths (std::move (w)), style (s)
{
    setMouseCursor (juce::MouseCursor::PointingHandCursor);
    setTitle (labels.joinIntoString ("/"));
}

Switch::~Switch()
{
    value.removeListener (this);
}

void Switch::bindChoice (juce::RangedAudioParameter& p)
{
    param = &p;
    attachment = std::make_unique<juce::ParameterAttachment> (p, [this] (float) { repaint(); }, nullptr);
    attachment->sendInitialUpdate();
}

void Switch::bindToggle (juce::RangedAudioParameter& p)
{
    toggle = true;
    bindChoice (p);
}

void Switch::bindValue (juce::Value& v)
{
    usesValue = true;
    value.referTo (v);
    value.addListener (this);
}

void Switch::bindCustom (std::function<int()> sel, std::function<void (int)> clicked)
{
    customSelected = std::move (sel);
    customClicked = std::move (clicked);
}

void Switch::setDimmed (bool d, const juce::String& why)
{
    if (d == dimmed)
        return;
    dimmed = d;
    setInterceptsMouseClicks (! d, false);
    setTooltip (d ? why : juce::String());
    repaint();
}

void Switch::setVisibleKeepingSpace (bool shouldShow)
{
    hidden = ! shouldShow;
    setInterceptsMouseClicks (shouldShow && ! dimmed, false);
    repaint();
}

int Switch::selected() const
{
    if (customSelected)
        return customSelected();
    if (usesValue)
        return static_cast<int> (value.getValue());
    if (param == nullptr)
        return -1;
    const auto v = juce::roundToInt (param->convertFrom0to1 (param->getValue()));
    return toggle ? (v != 0 ? 0 : -1) : v;
}

juce::Rectangle<float> Switch::buttonBounds (int index) const
{
    float x = 0.0f;
    for (int i = 0; i < index; ++i)
        x += widths[(size_t) i] - 1.0f;   // buttons overlap by their 1 px border
    return { x, 0.0f, widths[(size_t) index], (float) getHeight() };
}

int Switch::buttonAt (juce::Point<float> p) const
{
    for (int i = 0; i < labels.size(); ++i)
        if (buttonBounds (i).contains (p))
            return i;
    return -1;
}

void Switch::paint (juce::Graphics& g)
{
    if (hidden)
        return;
    juce::Graphics::ScopedSaveState save (g);
    if (dimmed)
        g.setOpacity (0.35f);
    const auto sel = selected();
    const auto textSize = style == Style::edit ? 10.0f : 11.0f;
    for (int i = 0; i < labels.size(); ++i)
        paintButtonFace (g, buttonBounds (i), i == sel, i == hover, i, labels.size(), style, labels[i], textSize);
}

void Switch::click (int index)
{
    if (index < 0)
        return;
    if (customClicked)
        customClicked (index);
    else if (usesValue)
        value = index;
    else if (attachment != nullptr)
        attachment->setValueAsCompleteGesture (toggle ? (selected() == 0 ? 0.0f : 1.0f) : (float) index);
    repaint();
}

void Switch::mouseUp (const juce::MouseEvent& e)
{
    if (hidden || ! e.mouseWasClicked())
        return;
    if (e.mods.isPopupMenu() && onRightClick != nullptr)
        onRightClick();
    else if (! dimmed)
        click (buttonAt (e.position));
}

void Switch::mouseMove (const juce::MouseEvent& e)
{
    const auto h = buttonAt (e.position);
    if (h != hover) { hover = h; repaint(); }
}

void Switch::mouseExit (const juce::MouseEvent&)
{
    hover = -1;
    repaint();
}

// ---------------------------------------------------------------- HeaderButton

HeaderButton::HeaderButton (juce::String t, std::function<void()> f)
    : text (std::move (t)), onClick (std::move (f))
{
    setMouseCursor (juce::MouseCursor::PointingHandCursor);
    setTitle (text);
}

void HeaderButton::paint (juce::Graphics& g)
{
    const bool arrow = text == "prev" || text == "next";
    paintButtonFace (g, getLocalBounds().toFloat(), false, isMouseOver(), 0, 1, Switch::Style::normal, arrow ? juce::String() : text, 11.0f);
    if (arrow)
    {
        const auto c = getLocalBounds().toFloat().getCentre();
        juce::Path tri;
        if (text == "prev")
            tri.addTriangle (c.x - 4.5f, c.y, c.x + 3.5f, c.y - 5.0f, c.x + 3.5f, c.y + 5.0f);
        else
            tri.addTriangle (c.x + 4.5f, c.y, c.x - 3.5f, c.y - 5.0f, c.x - 3.5f, c.y + 5.0f);
        g.setColour (isMouseOver() ? colours::ink : colours::inkDim);
        g.fillPath (tri);
    }
}

void HeaderButton::mouseUp (const juce::MouseEvent& e)
{
    if (e.mouseWasClicked() && onClick)
        onClick();
}

} // namespace tmq::ui
