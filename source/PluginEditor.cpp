#include "PluginEditor.h"
#include "ui/LayoutData.h"
#include "ui/Theme.h"

#include <numeric>

namespace tmq
{

namespace ui
{

namespace
{
    namespace L = layout;

    const juce::String minus (juce::CharPointer_UTF8 ("\xe2\x88\x92"));
    const juce::String middleDot (juce::CharPointer_UTF8 (" \xc2\xb7 "));

    struct Formats
    {
        static juce::String db (float v)    { return formatDb (v) + " dB"; }
        static juce::String pct (float v)   { return juce::String (juce::roundToInt (v)) + "%"; }
        static juce::String signedPct (float v)
        {
            const auto r = juce::roundToInt (v);
            return (r > 0 ? "+" : r < 0 ? minus : juce::String()) + juce::String (std::abs (r)) + "%";
        }
        static juce::String speed (float v) { return juce::String (juce::CharPointer_UTF8 ("\xc3\x97")) + juce::String (v, 2); }
        static juce::String ms (float v)    { return v < 0.05f ? juce::String ("Off") : juce::String (v, 1) + " ms"; }
        static juce::String asym (float v)
        {
            const auto r = juce::roundToInt (v);
            return r == 0 ? juce::String ("Sym") : juce::String (std::abs (r)) + "% " + (r > 0 ? "even" : "odd");
        }
    };

    int bandIndex (const juce::String& prefix)
    {
        for (int i = 0; i < numBands; ++i)
            if (prefix == bands[(size_t) i].prefix)
                return i;
        return -1;
    }

    juce::String prefixOf (const juce::String& id) { return id.upToFirstOccurrenceOf ("_", false, false); }
    juce::String suffixOf (const juce::String& id) { return id.fromFirstOccurrenceOf ("_", false, false); }

    const juce::Colour drawerLabel { 0xb3ffecd6 };
    const juce::Colour drawerTitle { 0xfffff1e2 };
    const juce::Colour copperLine { 0xffe5a06a };

    const char* antiAliasShort[] { "AA OFF", "ADAA", "ADAA2" };
}

// ---------------------------------------------------------------- PresetDisplay

PresetDisplay::PresetDisplay (PresetManager& p) : presets (p)
{
    setMouseCursor (juce::MouseCursor::PointingHandCursor);
    setTitle ("Presets");
    setTooltip ("Browse, save and recall presets");
    refresh();
}

void PresetDisplay::refresh()
{
    const auto t = presets.getCurrentGroup() + juce::String (juce::CharPointer_UTF8 (" \xc2\xb7 ")) + presets.getCurrentName();
    const auto m = presets.isModified();
    if (flash.isNotEmpty() && juce::Time::getMillisecondCounter() > flashUntil)
        flash.clear();
    if (t != text || m != modified)
    {
        text = t;
        modified = m;
    }
    repaint();
}

void PresetDisplay::paint (juce::Graphics& g)
{
    auto r = getLocalBounds().toFloat();
    g.setColour (juce::Colour (0xff07090b));
    g.fillRoundedRectangle (r, 3.0f);
    g.setColour (isMouseOver() ? juce::Colour (0xff2a3442) : juce::Colours::black);
    g.drawRoundedRectangle (r.reduced (0.5f), 3.0f, 1.0f);

    auto inner = r.reduced (10.0f, 0.0f);
    auto caret = inner.removeFromRight (10.0f);
    juce::Path tri;
    tri.addTriangle (caret.getCentreX() - 3.5f, caret.getCentreY() - 2.0f, caret.getCentreX() + 3.5f, caret.getCentreY() - 2.0f,
                     caret.getCentreX(), caret.getCentreY() + 2.5f);
    g.setColour (colours::inkFaint);
    g.fillPath (tri);

    if (modified && flash.isEmpty())
    {
        auto dot = inner.removeFromRight (14.0f);
        g.setColour (colours::copperHi);
        g.fillEllipse (juce::Rectangle<float> (6.0f, 6.0f).withCentre (dot.getCentre()));
        setTooltip ("Edited since loaded");
    }

    g.setColour (colours::mid);
    g.setFont (fonts::mono (12.0f));
    g.drawText (flash.isNotEmpty() ? flash : text, inner, juce::Justification::centredLeft, true);
}

void PresetDisplay::mouseUp (const juce::MouseEvent& e)
{
    if (e.mouseWasClicked())
        showMenu();
}

void PresetDisplay::showMenu()
{
    juce::PopupMenu menu;
    const auto list = presets.getPresets();
    juce::String group;
    int id = 1;
    bool anyUser = false;
    for (const auto& p : list)
    {
        if (p.group != group)
        {
            group = p.group;
            menu.addSectionHeader (group.toUpperCase());
        }
        anyUser = anyUser || p.user;
        const auto current = p.name == presets.getCurrentName() && p.group == presets.getCurrentGroup();
        menu.addItem (id++, p.name, true, current);
    }
    if (! anyUser)
    {
        menu.addSectionHeader ("USER");
        menu.addItem (-1, "No saved presets yet", false);
    }

    menu.addSeparator();
    constexpr int saveId = 10000, deleteId = 10001;
    menu.addItem (saveId, presets.isCurrentUser() ? "Save \"" + presets.getCurrentName() + "\" / Save as..." : "Save as...");
    if (presets.isCurrentUser())
        menu.addItem (deleteId, "Delete \"" + presets.getCurrentName() + "\"");

    juce::Component::SafePointer<PresetDisplay> safe (this);
    menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (this).withMinimumWidth (getWidth()),
                        [safe, list] (int result)
    {
        if (safe == nullptr || result == 0)
            return;
        if (result == saveId)
            safe->showSaveBox();
        else if (result == deleteId)
        {
            for (const auto& p : list)
                if (p.user && p.name == safe->presets.getCurrentName())
                    safe->presets.deleteUser (p);
        }
        else if (result > 0 && result <= (int) list.size())
            safe->presets.load (list[(size_t) result - 1]);
        safe->refresh();
    });
}

void PresetDisplay::showSaveBox()
{
    // A small call-out with a name field and a Save button (no modal dialogs).
    struct SaveBox final : public juce::Component
    {
        SaveBox (PresetDisplay& o) : owner (o)
        {
            name.setText (owner.presets.isCurrentUser() ? owner.presets.getCurrentName() : juce::String(), false);
            name.setTextToShowWhenEmpty ("Name this setting", colours::inkFaint);
            name.setFont (fonts::mono (12.0f));
            name.setColour (juce::TextEditor::backgroundColourId, juce::Colour (0xff05070a));
            name.setColour (juce::TextEditor::textColourId, juce::Colour (0xffe7eaee));
            name.setColour (juce::TextEditor::outlineColourId, juce::Colour (0xff222a35));
            name.setColour (juce::TextEditor::focusedOutlineColourId, colours::mid);
            name.onReturnKey = [this] { save(); };
            addAndMakeVisible (name);
            addAndMakeVisible (saveButton);
            setSize (280, 40);
        }
        void resized() override
        {
            auto r = getLocalBounds().reduced (6);
            saveButton.setBounds (r.removeFromRight (56));
            r.removeFromRight (6);
            name.setBounds (r);
        }
        void visibilityChanged() override { if (isVisible()) name.grabKeyboardFocus(); }
        void save()
        {
            const auto n = name.getText().trim();
            if (n.isEmpty())
                return;
            if (owner.presets.saveUser (n))
            {
                owner.flash = juce::String (juce::CharPointer_UTF8 ("Saved \xe2\x80\x9c")) + n + juce::String (juce::CharPointer_UTF8 ("\xe2\x80\x9d"));
                owner.flashUntil = juce::Time::getMillisecondCounter() + 1400;
            }
            owner.refresh();
            if (auto* box = findParentComponentOfClass<juce::CallOutBox>())
                box->dismiss();
        }
        PresetDisplay& owner;
        juce::TextEditor name;
        HeaderButton saveButton { "Save", [this] { save(); } };
    };

    auto box = std::make_unique<SaveBox> (*this);
    juce::CallOutBox::launchAsynchronously (std::move (box), getScreenBounds(), nullptr);
}

// ---------------------------------------------------------------- MenuTag

MenuTag::MenuTag (std::function<void()> f) : onClick (std::move (f))
{
    setMouseCursor (juce::MouseCursor::PointingHandCursor);
}

void MenuTag::setText (const juce::String& t)
{
    if (t != text)
    {
        text = t;
        repaint();
    }
}

void MenuTag::paint (juce::Graphics& g)
{
    g.setColour (isMouseOver() ? colours::ink : colours::inkFaint);
    g.setFont (fonts::mono (9.0f));
    g.drawText (text, getLocalBounds().toFloat(), juce::Justification::centredLeft, false);
}

void MenuTag::mouseUp (const juce::MouseEvent& e)
{
    if (e.mouseWasClicked() && onClick)
        onClick();
}

// ---------------------------------------------------------------- Panel

Panel::Panel (TransmorphiqProcessor& p)
    : processor (p),
      display (p, focusBand),
      inMeter ("IN", [&p] (int ch) { return p.takeInputPeak (ch); }),
      outMeter ("OUT", [&p] (int ch) { return p.takeOutputPeak (ch); }),
      presetDisplay (p.presets),
      prevPreset ("prev", [&p] { p.presets.step (-1); }),
      nextPreset ("next", [&p] { p.presets.step (1); }),
      abCopy (juce::String (juce::CharPointer_UTF8 ("A\xe2\x86\x92" "B")), [this] { processor.presets.copyActiveToOther(); }),
      abSwitch ({ "A", "B" }, { 22.0f, 23.8f }),
      sessionTag ([this] { showSessionMenu (sessionTag); })
{
    setSize (L::width, L::height);
    focusBand = 1;
    for (auto& v : bandEdit)
        v = 0;

    for (const auto& k : L::knobs)
        addKnob (k.id, k.bounds, k.knob);
    for (const auto& s : L::segs)
        addSwitch (s.id, s.bounds, s.count, s.widths);

    {
        auto* bypass = switches.add (new Switch ({ "Bypass" }, { L::find ("bypassBtn").getWidth() }, Switch::Style::bypass));
        addAndMakeVisible (bypass);
        bypass->setBounds (L::find ("bypassBtn").toNearestInt());
        bypass->bindToggle (param (ids::bypass));
        switchById[ids::bypass] = bypass;
    }

    addAndMakeVisible (display);
    display.setBounds (L::find ("screen").toNearestInt());
    addAndMakeVisible (inMeter);
    inMeter.setBounds (L::find ("meter:in").toNearestInt());
    addAndMakeVisible (outMeter);
    outMeter.setBounds (L::find ("meter:out").toNearestInt());

    for (int b = 0; b < numBands; ++b)
    {
        auto* m = gainMeters.add (new GainChangeMeter (p, b));
        addAndMakeVisible (m);
        m->setBounds (L::find ("grm:" + juce::String (b + 1)).toNearestInt());
    }

    scope = std::make_unique<CharacterScope> (p, focusBand, L::find ("scope:0"), L::find ("scope:1"), L::find ("charnote:1"));
    addAndMakeVisible (*scope);

    addAndMakeVisible (presetDisplay);
    presetDisplay.setBounds (L::find ("presetLcd").toNearestInt());
    addAndMakeVisible (prevPreset);
    prevPreset.setBounds (L::find ("prevPreset").toNearestInt());
    addAndMakeVisible (nextPreset);
    nextPreset.setBounds (L::find ("nextPreset").toNearestInt());
    addAndMakeVisible (abSwitch);
    abSwitch.setBounds (L::find ("abSeg").toNearestInt());
    abSwitch.bindCustom ([this] { return processor.presets.getActiveSlot(); },
                         [this] (int i) { processor.presets.switchToSlot (i); });
    abSwitch.setTooltip ("Compare two complete settings");
    addAndMakeVisible (abCopy);
    abCopy.setBounds (L::find ("abCopy").toNearestInt());
    abCopy.setTooltip ("Copy the active setting into the other slot");
    prevPreset.setTooltip ("Previous preset");
    nextPreset.setTooltip ("Next preset");

    addAndMakeVisible (sessionTag);
    sessionTag.setTitle ("Anti-alias");
    sessionTag.setTooltip ("Anti-aliasing of the saturators and the oversampling filter (click to change)");
    {
        const auto f = L::find ("osFilter");
        sessionTag.setBounds (juce::Rectangle<float> (f.getX() - 2.0f, f.getY() - 4.0f, L::find ("bypassBtn").getX() - f.getX() - 2.0f, f.getHeight() + 8.0f).toNearestInt());
    }

    // Any click in a band strip (on a knob, switch or the strip itself) focuses that band.
    addMouseListener (this, true);

    tick();   // so the first frame already shows the right switches and dimming
}

Panel::~Panel()
{
    removeMouseListener (this);
}

juce::RangedAudioParameter& Panel::param (const juce::String& id) const
{
    auto* p = processor.apvts.getParameter (id);
    jassert (p != nullptr);
    return *p;
}

float Panel::value (const juce::String& id) const
{
    auto* v = processor.apvts.getRawParameterValue (id);
    return v != nullptr ? v->load() : 0.0f;
}

Knob& Panel::addKnob (const char* rawId, juce::Rectangle<float> bounds, juce::Rectangle<float> knobRect)
{
    const juce::String id (rawId);
    const auto prefix = prefixOf (id), suffix = suffixOf (id);
    const auto band = bandIndex (prefix);

    Knob::Style s;
    s.format = Formats::db;
    juce::String sideId;
    const bool onCopper = bounds.getY() > L::find ("plate:1").getY() - 2.0f;
    s.onCopper = onCopper;

    if (band >= 0)
    {
        const auto amountScale = [] (float v) { return v < 0.0f ? minus : v > 0.0f ? juce::String ("+") : juce::String ("0"); };
        if (suffix == ids::attack)         { s.label = "Attack"; s.ring = Knob::Ring::bipolar; s.format = Formats::signedPct; s.scale = { -100, 0, 100 }; s.scaleFormat = amountScale; sideId = prefix + "_" + ids::sideAttack; }
        else if (suffix == ids::sustain)   { s.label = "Sustain"; s.ring = Knob::Ring::bipolar; s.format = Formats::signedPct; s.scale = { -100, 0, 100 }; s.scaleFormat = amountScale; sideId = prefix + "_" + ids::sideSustain; }
        else if (suffix == ids::speed)     { s.label = "Speed"; s.ring = Knob::Ring::unipolar; s.format = Formats::speed; }
        else if (suffix == ids::trim)      { s.label = "Trim"; s.ring = Knob::Ring::bipolar; }
        else if (suffix == ids::drive)     { s.label = "Drive"; s.ring = Knob::Ring::copper; }
        else if (suffix == ids::asymmetry) { s.label = "Asym"; s.ring = Knob::Ring::copperBi; s.format = Formats::asym; s.scale = { -100, 100 };
                                             s.scaleFormat = [] (float v) { return v < 0.0f ? juce::String ("odd") : juce::String ("even"); }; }
        else if (suffix == ids::satMix)    { s.label = "Mix"; s.ring = Knob::Ring::copper; s.format = Formats::pct; }
    }
    else
    {
        struct Global { const char* id; const char* label; Knob::Ring ring; juce::String (*format) (float); };
        static const Global globals[] {
            { ids::inputGain, "Gain", Knob::Ring::bipolar, Formats::db }, { ids::lookahead, "Look", Knob::Ring::unipolar, Formats::ms },
            { ids::outputGain, "Trim", Knob::Ring::bipolar, Formats::db }, { ids::width, "Width", Knob::Ring::unipolar, Formats::pct },
            { ids::mix, "Mix", Knob::Ring::unipolar, Formats::pct }, { ids::driveAll, "Drive all", Knob::Ring::copperBi, Formats::db },
        };
        for (const auto& g : globals)
            if (id == g.id)
            {
                s.label = g.label;
                s.ring = g.ring;
                s.format = g.format;
            }
        if (id == ids::driveAll)
        {
            s.scale = { -12, 0, 12 };
            s.scaleFormat = [] (float v) { return v < 0.0f ? minus + "12" : v > 0.0f ? juce::String ("+12") : juce::String ("0"); };
        }
    }

    auto* k = knobs.add (new Knob (param (id), s, knobRect - bounds.getPosition()));
    addAndMakeVisible (k);
    k->setBounds (bounds.toNearestInt());
    knobById[id] = k;

    if (id == ids::lookahead)
        k->setTooltip ("Lookahead: the detectors see transients early (adds latency while on)");
    if (suffix == ids::asymmetry)
        k->setTooltip ("Asymmetry: odd to even harmonics");
    if (suffix == ids::satMix)
        k->setTooltip ("Saturation mix");

    if (sideId.isNotEmpty())
        k->setSplit (param (sideId), param (prefix + "_" + ids::mode), bandEdit[(size_t) band]);
    return *k;
}

void Panel::addSwitch (const char* rawId, juce::Rectangle<float> bounds, int count, const float* widthsIn)
{
    const juce::String id (rawId);
    const auto prefix = prefixOf (id), suffix = suffixOf (id);
    const auto band = bandIndex (prefix);
    std::vector<float> widths (widthsIn, widthsIn + count);
    const bool copperArea = bounds.getY() > L::find ("plate:1").getY();

    juce::StringArray labels;
    auto style = copperArea ? Switch::Style::copper : Switch::Style::normal;
    enum class Bind { choice, toggle, edit, solo, focus } bind = Bind::choice;

    if (suffix == ids::mode && band >= 0)    { labels = { "St", "M", "S", "M|S" }; style = Switch::Style::mode; }
    else if (suffix == "edit")               { labels = { "Mid", "Side" }; style = Switch::Style::edit; bind = Bind::edit; }
    else if (suffix == "solo")               { labels = { "Solo" }; style = Switch::Style::solo; bind = Bind::solo; }
    else if (suffix == ids::on && band >= 0) { labels = { "On" }; bind = Bind::toggle; }
    else if (suffix == ids::character)       labels = { "Tape", "Tube", "Iron", "Clip" };
    else if (suffix == ids::blend)           labels = { "Par", "Harm" };
    else if (id == ids::oversampling)        labels = { "1x", "2x", "4x" };
    else if (id == ids::link)                { labels = { "Link" }; bind = Bind::toggle; }
    else if (id == ids::order)               labels = { juce::String (juce::CharPointer_UTF8 ("Trans \xe2\x86\x92 Sat")), juce::String (juce::CharPointer_UTF8 ("Sat \xe2\x86\x92 Trans")) };
    else if (id == ids::autoGain)            { labels = { "Auto-gain" }; bind = Bind::toggle; }
    else if (id == "focus")                  { labels = { "LO", "LM", "HM", "HI" }; bind = Bind::focus; }
    else { jassertfalse; return; }

    // The mockup's Character + Blend row is a few pixels wider than the
    // plate: narrow the buttons so the row sits inside it (8 px margins).
    if (band >= 0 && (suffix == ids::character || suffix == ids::blend))
    {
        const auto inner = L::find ("plate:" + juce::String (band + 1)).reduced (8.0f, 0.0f);
        const bool isChar = suffix == ids::character;
        widths = isChar ? std::vector<float> { 40.0f, 40.0f, 40.0f, 38.0f } : std::vector<float> { 37.0f, 38.0f };
        const auto w = std::accumulate (widths.begin(), widths.end(), 0.0f) - (float) (widths.size() - 1);
        bounds = bounds.withWidth (w).withX (isChar ? inner.getX() : inner.getRight() - w);
    }

    if (id == "focus")
        bounds = bounds.translated (8.0f, 0.0f);   // room after the Character Scope title

    auto* s = switches.add (new Switch (labels, widths, style));
    addAndMakeVisible (s);
    s->setBounds (bounds.toNearestInt());
    switchById[id] = s;

    switch (bind)
    {
        case Bind::choice: s->bindChoice (param (id)); break;
        case Bind::toggle: s->bindToggle (param (id)); break;
        case Bind::edit:   s->bindValue (bandEdit[(size_t) band]); break;
        case Bind::focus:  s->bindValue (focusBand); break;
        case Bind::solo:
            s->bindCustom ([this, band] { return processor.getSoloBand() == band ? 0 : -1; },
                           [this, band] (int) { processor.setSoloBand (processor.getSoloBand() == band ? -1 : band); });
            s->setTooltip ("Hear only this band (monitoring, not saved)");
            break;
    }

    if (id == ids::link)
        s->setTooltip ("Link the transient detectors across L/R (or M/S)");
    else if (id == "focus")
        s->setTooltip ("The band the Character Scope shows");
    else if (id == ids::oversampling)
    {
        s->setTooltip ("Right-click: oversampling filter and anti-aliasing");
        s->onRightClick = [this, s] { showSessionMenu (*s); };
    }
}

void Panel::showSessionMenu (juce::Component& target)
{
    const auto filter = processor.getOversamplingFilter();
    auto& aa = param (ids::antiAlias);
    const auto aaIndex = juce::roundToInt (aa.convertFrom0to1 (aa.getValue()));

    juce::PopupMenu menu;
    menu.addSectionHeader ("Anti-alias (saturators)");
    const char* aaNames[] { "Off", "ADAA", "ADAA 2 (default)" };
    for (int i = 0; i < 3; ++i)
        menu.addItem (10 + i, aaNames[i], true, aaIndex == i);
    menu.addSectionHeader ("Oversampling filter (listening test)");
    menu.addItem (1, "Max quality FIR (default)", true, filter == 0);
    menu.addItem (2, "Standard FIR (lighter, less latency)", true, filter == 1);
    menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (&target),
                        [safe = juce::Component::SafePointer<Panel> (this)] (int result)
                        {
                            if (safe == nullptr || result <= 0)
                                return;
                            if (result >= 10)
                            {
                                auto& p = safe->param (ids::antiAlias);
                                p.beginChangeGesture();
                                p.setValueNotifyingHost (p.convertTo0to1 ((float) (result - 10)));
                                p.endChangeGesture();
                            }
                            else
                                safe->processor.setOversamplingFilter (result - 1);
                            safe->tick();
                        });
}

void Panel::mouseDown (const juce::MouseEvent& e)
{
    const auto pos = e.getEventRelativeTo (this).position;
    for (int b = 0; b < numBands; ++b)
        if (L::find ("strip:" + juce::String (b + 1)).contains (pos) && (int) focusBand.getValue() != b)
            focusBand = b;
}

void Panel::tick()
{
    display.update();
    inMeter.update();
    outMeter.update();
    for (auto* m : gainMeters)
        m->update();
    scope->update();

    const auto solo = processor.getSoloBand();
    juce::String deckState;
    for (int b = 0; b < numBands; ++b)
    {
        const auto prefix = juce::String (bands[(size_t) b].prefix);
        const auto mode = juce::roundToInt (value (prefix + "_" + ids::mode));
        const bool on = value (prefix + "_" + ids::on) > 0.5f;
        const bool heard = on && (solo < 0 || solo == b);

        if (auto* e = switchById[prefix + "_edit"])
            e->setVisibleKeepingSpace (mode == 3);

        // Off: knobs, readouts and the meter at 35 %; muted by another band's solo: 55 %.
        const auto alpha = ! on ? 0.35f : (heard ? 1.0f : 0.55f);
        for (const char* s : { ids::attack, ids::sustain, ids::speed, ids::trim, ids::drive, ids::asymmetry, ids::satMix })
            if (auto* k = knobById[prefix + "_" + s])
                k->setAlpha (alpha);
        gainMeters[b]->setAlpha (on ? 1.0f : 0.35f);

        if (auto* blend = switchById[prefix + "_" + ids::blend])
            blend->setDimmed (value (prefix + "_" + ids::satMix) < 0.5f, "Blend applies when Mix is above 0%");

        deckState << (on ? 1 : 0) << mode;
    }
    const auto os = juce::roundToInt (value (ids::oversampling));
    const auto aa = juce::jlimit (0, 2, juce::roundToInt (value (ids::antiAlias)));
    sessionTag.setText (antiAliasShort[aa]);
    deckState << solo << "|" << (int) focusBand.getValue() << "|" << value (ids::crossover1) << value (ids::crossover2) << value (ids::crossover3)
              << "|" << os << processor.getOversamplingFilter();
    if (deckState != lastDeckState)
    {
        lastDeckState = deckState;
        repaint (L::find ("deck").expanded (2.0f).toNearestInt());   // titles, ranges, focus line, solo tint
        repaint (L::find ("head").toNearestInt());
    }

    const juce::String drawerState = juce::String (value (ids::order)) + juce::String (value (ids::autoGain)) + "|" + juce::String (value (ids::bypass));
    if (drawerState != lastDrawerState)
    {
        const bool bypassChanged = lastDrawerState.fromFirstOccurrenceOf ("|", false, false) != drawerState.fromFirstOccurrenceOf ("|", false, false);
        lastDrawerState = drawerState;
        if (bypassChanged)
            repaint();
        else
            repaint (L::find ("drawer").toNearestInt());
    }

    for (auto* s : switches)
        s->refresh();
    abSwitch.refresh();
    abCopy.setText (processor.presets.getActiveSlot() == 0 ? juce::String (juce::CharPointer_UTF8 ("A\xe2\x86\x92" "B"))
                                                           : juce::String (juce::CharPointer_UTF8 ("B\xe2\x86\x92" "A")));
    if (++ticks % 6 == 0)
        presetDisplay.refresh();
}

void Panel::paintBrand (juce::Graphics& g)
{
    const auto r = L::find ("brand");
    auto x = r.getX();
    auto piece = [&] (const juce::String& text, juce::Font font, float tracking, juce::Colour colour, float baselineNudge)
    {
        font.setExtraKerningFactor (tracking);
        g.setFont (font);
        g.setColour (colour);
        const auto w = juce::GlyphArrangement::getStringWidth (font, text);
        g.drawText (text, juce::Rectangle<float> (x, r.getY() + baselineNudge, w + 4.0f, r.getHeight()), juce::Justification::centredLeft, false);
        x += w;
    };
    piece ("SPECTRA", fonts::display (15.0f), 0.16f, juce::Colour (0xffe7eaee), 0.0f);
    x += 6.0f;
    piece ("|", fonts::display (15.0f), 0.0f, colours::copperHi, 0.0f);
    x += 6.0f;
    piece ("TRANSMORPHIQ", fonts::display (15.0f), 0.16f, juce::Colour (0xffe7eaee), 0.0f);
    x += 12.0f;
    piece ("TRANSIENT COLOUR", fonts::legend (11.0f), 0.22f, colours::inkDim, 1.5f);

    g.setColour (colours::inkDim);
    g.setFont (fonts::legendBold (10.0f));
    drawSpaced (g, "OVERSAMPLE", L::find ("osLabel"), juce::Justification::centredLeft, 0.14f);

    // The oversampling filter in use (hidden at 1x): MAX or STD.
    if (juce::roundToInt (value (ids::oversampling)) > 0)
    {
        g.setColour (colours::inkFaint);
        g.setFont (fonts::mono (9.0f));
        const auto os = L::find ("osLabel");
        g.drawText (processor.getOversamplingFilter() == 1 ? "STD" : "MAX", juce::Rectangle<float> (os.getX(), os.getBottom() + 1.0f, os.getWidth(), 9.0f),
                    juce::Justification::centredLeft, false);
    }
}

void Panel::paintDeck (juce::Graphics& g)
{
    const auto deck = L::find ("deck");
    g.setColour (colours::groove);
    g.fillRect (deck.getX(), deck.getY(), deck.getWidth(), 1.0f);
    g.setColour (juce::Colours::white.withAlpha (0.03f));
    g.fillRect (deck.getX(), deck.getY() + 1.0f, deck.getWidth(), 1.0f);

    const auto solo = processor.getSoloBand();
    const auto focus = (int) focusBand.getValue();
    const double edges[] { 20.0, value (ids::crossover1), value (ids::crossover2), value (ids::crossover3), 20000.0 };

    for (int i = 0; i < 6; ++i)
    {
        const auto r = L::find ("strip:" + juce::String (i));
        const auto band = i - 1;
        const bool isBand = band >= 0 && band < numBands;

        if (isBand && solo == band)
        {
            g.setGradientFill (juce::ColourGradient (colours::amber.withAlpha (0.06f), 0, r.getY(), juce::Colours::transparentBlack, 0, r.getY() + r.getHeight() * 0.6f, false));
            g.fillRect (r);
        }
        if (i < 5)
        {
            g.setColour (colours::groove);
            g.fillRect (r.getRight() - 1.0f, r.getY(), 1.0f, r.getHeight());
            g.setColour (juce::Colours::white.withAlpha (0.025f));
            g.fillRect (r.getRight(), r.getY(), 1.0f, r.getHeight());
        }
        if (isBand && focus == band)
        {
            const auto line = juce::Rectangle<float> (r.getX(), r.getY() - 2.0f, r.getWidth() - 1.0f, 2.0f);
            g.setColour (copperLine.withAlpha (0.25f));
            g.fillRect (line.expanded (0.0f, 3.0f).withTrimmedTop (3.0f));
            g.setColour (copperLine);
            g.fillRect (line);
        }

        const auto title = L::find ("strip:" + juce::String (i) + ":title");
        auto font = fonts::legendBold (13.0f);
        font.setExtraKerningFactor (0.16f);
        if (! isBand)
        {
            g.setColour (colours::title);
            g.setFont (font);
            g.drawText (i == 0 ? "INPUT" : "OUTPUT", title.expanded (8.0f, 0.0f), juce::Justification::centred, false);
            continue;
        }

        const auto num = L::find ("stripNum:" + juce::String (i));
        const auto range = L::find ("stripRange:" + juce::String (i));
        g.setColour (colours::inkFaint);
        g.setFont (fonts::get (fonts::Face::monoMedium, 10.0f));
        g.drawText (juce::String (i), num.expanded (2.0f, 0.0f), juce::Justification::centredLeft, false);
        g.setColour (colours::title);
        g.setFont (font);
        g.drawText (juce::String (bands[(size_t) band].name).toUpperCase(),
                    juce::Rectangle<float> (num.getRight() + 7.0f, title.getY(), range.getX() - num.getRight() - 7.0f + 4.0f, title.getHeight()),
                    juce::Justification::centredLeft, false);
        g.setColour (colours::inkDim);
        g.setFont (fonts::mono (10.0f));
        g.drawText (formatHz (edges[band]).toUpperCase() + juce::String (juce::CharPointer_UTF8 ("\xe2\x80\x93")) + formatHz (edges[band + 1]).toUpperCase() + " HZ",
                    range.withWidth (range.getWidth() + 20.0f), juce::Justification::centredLeft, false);

        // GAIN caption under the meter
        g.setColour (colours::inkFaint);
        g.setFont (fonts::mono (9.0f));
        g.drawText ("GAIN", L::find ("grcap:" + juce::String (i)).expanded (6.0f, 0.0f), juce::Justification::centred, false);

        // The copper plate: everything that adds harmonics is copper.
        const auto plate = L::find ("plate:" + juce::String (i));
        juce::ColourGradient grad (juce::Colour (0x6b8a5330), 0, plate.getY(), juce::Colour (0x475a321b), 0, plate.getBottom(), false);
        g.setGradientFill (grad);
        g.fillRoundedRectangle (plate, 5.0f);
        {
            juce::Graphics::ScopedSaveState save (g);
            juce::Path clip;
            clip.addRoundedRectangle (plate, 5.0f);
            g.reduceClipRegion (clip);
            g.setColour (juce::Colours::white.withAlpha (0.025f));
            for (auto x = plate.getX(); x < plate.getRight(); x += 4.0f)
                g.fillRect (x, plate.getY(), 1.0f, plate.getHeight());
            g.setColour (juce::Colour (0x29ffdcb4));
            g.fillRect (plate.getX(), plate.getY(), plate.getWidth(), 1.0f);
            g.setGradientFill (juce::ColourGradient (juce::Colours::transparentBlack, 0, plate.getBottom() - 3.0f, juce::Colours::black.withAlpha (0.35f), 0, plate.getBottom(), false));
            g.fillRect (plate.withTop (plate.getBottom() - 3.0f));
        }
    }
}

void Panel::paintDrawer (juce::Graphics& g)
{
    const auto d = L::find ("drawer");
    juce::ColourGradient grad (juce::Colour (0xff8a5330), 0, d.getY(), juce::Colour (0xff5a321b), 0, d.getBottom(), false);
    grad.addColour (0.55, juce::Colour (0xff6d3f22));
    g.setColour (juce::Colours::black.withAlpha (0.5f));
    g.fillRoundedRectangle (d.translated (0, 2.0f).expanded (1.0f), 7.0f);
    g.setGradientFill (grad);
    g.fillRoundedRectangle (d, 6.0f);
    {
        juce::Graphics::ScopedSaveState save (g);
        g.reduceClipRegion (d.toNearestInt());
        g.setColour (juce::Colours::white.withAlpha (0.035f));
        for (auto x = d.getX(); x < d.getRight(); x += 4.0f)
            g.fillRect (x, d.getY(), 1.0f, d.getHeight());
    }
    g.setColour (juce::Colour (0x40ffdcb4));
    g.fillRect (d.getX() + 4.0f, d.getY(), d.getWidth() - 8.0f, 1.0f);

    const char* titles[] { "ORDER", "COLOUR", "CHARACTER SCOPE" };
    for (int i = 0; i < 3; ++i)
    {
        const auto grp = L::find ("grp:" + juce::String (i));
        if (i < 2)
        {
            g.setColour (juce::Colours::black.withAlpha (0.35f));
            g.fillRect (grp.getRight() - 1.0f, grp.getY(), 1.0f, grp.getHeight());
            g.setColour (juce::Colour (0x1fffdcb4));
            g.fillRect (grp.getRight(), grp.getY(), 1.0f, grp.getHeight());
        }
        g.setColour (drawerTitle);
        g.setFont (fonts::legendBold (12.0f));
        drawSpaced (g, titles[i], L::find ("grpTitle:" + juce::String (i)), juce::Justification::centredLeft, 0.18f);
    }

    // Signal path, per band: the chain follows the Order switch; Saturate is copper.
    g.setColour (drawerLabel);
    g.setFont (fonts::legendBold (10.0f));
    drawSpaced (g, "SIGNAL PATH, PER BAND", L::find ("chainLabel"), juce::Justification::centredLeft, 0.14f);
    {
        const bool satFirst = juce::roundToInt (value (ids::order)) == 1;
        const juce::StringArray steps { "Split", satFirst ? "Saturate" : "Transient", satFirst ? "Transient" : "Saturate", "Mix", "Sum" };
        const auto chain = L::find ("chain");
        const auto font = fonts::mono (10.0f);
        g.setFont (font);
        auto x = chain.getX();
        for (int i = 0; i < steps.size(); ++i)
        {
            const auto w = juce::GlyphArrangement::getStringWidth (font, steps[i]) + 12.0f;
            const juce::Rectangle<float> box { x, chain.getY(), w, chain.getHeight() };
            const bool hot = steps[i] == "Saturate";
            if (hot)
                g.setGradientFill (juce::ColourGradient (juce::Colour (0xffffe2c4), 0, box.getY(), juce::Colour (0xfff0b17c), 0, box.getBottom(), false));
            else
                g.setColour (juce::Colours::black.withAlpha (0.28f));
            g.fillRoundedRectangle (box, 3.0f);
            g.setColour (hot ? juce::Colour (0xff1a0d05) : juce::Colour (0xbfffecd6));
            g.drawText (steps[i], box, juce::Justification::centred, false);
            x = box.getRight() + 4.0f;
            if (i < steps.size() - 1)
            {
                g.setColour (juce::Colour (0x73ffecd6));
                g.drawText (juce::String (juce::CharPointer_UTF8 ("\xe2\x96\xb8")), juce::Rectangle<float> (x, box.getY(), 8.0f, box.getHeight()), juce::Justification::centred, false);
                x += 12.0f;
            }
        }
    }

    // Auto-gain note
    {
        const auto r = L::find ("charnote:0");
        juce::AttributedString s;
        s.setWordWrap (juce::AttributedString::byWord);
        auto title = fonts::legendBold (11.0f);
        title.setExtraKerningFactor (0.14f);
        s.append ("AUTO-GAIN\n", title, drawerTitle);
        s.append (value (ids::autoGain) > 0.5f ? "Drive changes colour, not loudness." : "Off: Drive also raises level.", fonts::legend (12.0f), juce::Colour (0xfff6e6d4));
        juce::TextLayout layout;
        layout.createLayout (s, r.getWidth());
        layout.draw (g, r.withSizeKeepingCentre (r.getWidth(), layout.getHeight()));
    }
}

void Panel::paint (juce::Graphics& g)
{
    const auto b = getLocalBounds().toFloat();
    juce::ColourGradient bg (colours::chassisHi, b.getCentreX(), 0.0f, colours::chassisLo, b.getCentreX(), b.getHeight() * 1.1f, true);
    bg.addColour (0.55, colours::chassis);
    g.setGradientFill (bg);
    g.fillAll();

    g.setColour (juce::Colours::white.withAlpha (0.012f));
    for (float x = 0.0f; x < b.getWidth(); x += 3.0f)
        g.fillRect (x, 0.0f, 1.0f, b.getHeight());

    for (auto p : { juce::Point<float> { 13, 13 }, { b.getRight() - 13, 13 }, { 13, b.getBottom() - 13 }, { b.getRight() - 13, b.getBottom() - 13 } })
    {
        const auto r = juce::Rectangle<float> (10.0f, 10.0f).withCentre (p);
        g.setGradientFill (juce::ColourGradient (juce::Colour (0xff565b63), r.getX() + 3.5f, r.getY() + 3.5f, juce::Colour (0xff1d2025), r.getRight(), r.getBottom(), true));
        g.fillEllipse (r);
        g.setColour (juce::Colour (0xff0c0d10));
        juce::Path slot;
        slot.addLineSegment ({ p.x - 3.0f, p.y + 2.0f, p.x + 3.0f, p.y - 2.0f }, 1.0f);
        g.fillPath (slot);
    }

    const auto head = L::find ("head");
    g.setColour (colours::groove);
    g.fillRect (0.0f, head.getBottom() - 1.0f, b.getWidth(), 1.0f);
    g.setColour (juce::Colours::white.withAlpha (0.03f));
    g.fillRect (0.0f, head.getBottom(), b.getWidth(), 1.0f);

    // The display, meters and scope repaint 30 times a second and the panel
    // paints behind them each time: skip the sections they don't touch.
    auto needs = [&g] (const char* area) { return g.clipRegionIntersects (L::find (area).expanded (4.0f).getSmallestIntegerContainer()); };
    if (needs ("head"))
        paintBrand (g);
    if (needs ("deck"))
        paintDeck (g);
    if (needs ("drawer"))
        paintDrawer (g);

    // Bypassed: the whole panel greys a little, as on the mockup.
    if (value (ids::bypass) > 0.5f)
    {
        g.setColour (juce::Colours::black.withAlpha (0.12f));
        g.fillAll();
    }
}

} // namespace ui

// ---------------------------------------------------------------- Editor

TransmorphiqEditor::TransmorphiqEditor (TransmorphiqProcessor& p)
    : AudioProcessorEditor (p), panel (p)
{
    addAndMakeVisible (panel);
    setResizable (true, true);
    if (auto* c = getConstrainer())
        c->setFixedAspectRatio ((double) designWidth / designHeight);
    setResizeLimits (designWidth / 2, designHeight / 2, designWidth * 3 / 2, designHeight * 3 / 2);
    setSize (designWidth * 9 / 10, designHeight * 9 / 10);
    startTimerHz (30);
}

TransmorphiqEditor::~TransmorphiqEditor()
{
    stopTimer();
}

void TransmorphiqEditor::paint (juce::Graphics& g)
{
    g.fillAll (ui::colours::room);
}

void TransmorphiqEditor::resized()
{
    const auto scale = (float) getWidth() / (float) designWidth;
    panel.setTransform (juce::AffineTransform::scale (scale));
}

} // namespace tmq
