#include "Displays.h"
#include "Theme.h"
#include "../PluginProcessor.h"
#include "../dsp/AnalogSaturator.h"

namespace tmq::ui
{

namespace
{
    constexpr float meterFloorDb = -60.0f, traceRangeDb = 15.0f;

    const juce::Colour stereoLine { 0xffe9eef4 };
    const juce::Colour copperGlow { 0xffe5a06a };
    const juce::Colour scopeLine { 0xfff0b17c };
    const juce::Colour scopeInk { 0xffffecd6 };

    int modeOf (juce::AudioProcessorValueTreeState& apvts, int band)
    {
        return juce::roundToInt (apvts.getRawParameterValue (bandParamId (band, ids::mode))->load());
    }

    bool isOn (juce::AudioProcessorValueTreeState& apvts, int band)
    {
        return apvts.getRawParameterValue (bandParamId (band, ids::on))->load() > 0.5f;
    }

    /** A line with a soft glow under it (canvas shadowBlur in the mockup). */
    void strokeGlow (juce::Graphics& g, const juce::Path& path, juce::Colour colour, float width, float glow)
    {
        g.setColour (colour.withMultipliedAlpha (0.18f));
        g.strokePath (path, juce::PathStrokeType (width + glow * 1.4f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
        g.setColour (colour.withMultipliedAlpha (0.3f));
        g.strokePath (path, juce::PathStrokeType (width + glow * 0.6f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
        g.setColour (colour);
        g.strokePath (path, juce::PathStrokeType (width, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
    }
}

// ---------------------------------------------------------------- LevelMeter

LevelMeter::LevelMeter (juce::String c, std::function<float (int)> take)
    : caption (std::move (c)), takePeak (std::move (take))
{
    setInterceptsMouseClicks (false, false);
}

void LevelMeter::update()
{
    for (int ch = 0; ch < 2; ++ch)
    {
        const auto db = juce::Decibels::gainToDecibels (takePeak (ch), meterFloorDb);
        auto& l = level[(size_t) ch];
        l += (db - l) * (db > l ? 0.7f : 0.12f);
        auto& p = peak[(size_t) ch];
        if (l > p) { p = l; hold[(size_t) ch] = 40; }
        else if (--hold[(size_t) ch] < 0) p = juce::jmax (meterFloorDb, p - 0.6f);
    }
    repaint();
}

void LevelMeter::paint (juce::Graphics& g)
{
    auto r = getLocalBounds().toFloat();
    g.setColour (colours::screen);
    g.fillRoundedRectangle (r, 3.0f);
    g.setColour (juce::Colours::black);
    g.drawRoundedRectangle (r.reduced (0.5f), 3.0f, 1.0f);

    auto inner = r.reduced (4.0f).withTrimmedBottom (14.0f);
    const auto barW = (inner.getWidth() - 3.0f) / 2.0f;
    for (int ch = 0; ch < 2; ++ch)
    {
        const juce::Rectangle<float> bar { inner.getX() + (float) ch * (barW + 3.0f), inner.getY(), barW, inner.getHeight() };
        g.setColour (juce::Colour (0xff0f1114));
        g.fillRect (bar);

        const auto norm = [] (float db) { return juce::jlimit (0.0f, 1.0f, (db - meterFloorDb) / -meterFloorDb); };
        juce::ColourGradient grad (juce::Colour (0xff3a8f6a), 0, bar.getBottom(), colours::cut, 0, bar.getY(), false);
        grad.addColour (0.65, juce::Colour (0xff7fd08f));
        grad.addColour (0.85, colours::amber);
        g.setGradientFill (grad);
        const auto h = bar.getHeight() * norm (level[(size_t) ch]);
        g.fillRect (bar.withTop (bar.getBottom() - h));

        g.setColour (stereoLine);
        const auto py = bar.getBottom() - bar.getHeight() * norm (peak[(size_t) ch]);
        g.fillRect (bar.getX(), juce::jmin (py, bar.getBottom() - 2.0f), bar.getWidth(), 2.0f);
    }

    g.setColour (colours::inkDim);
    g.setFont (fonts::legend (9.0f));
    drawSpaced (g, caption, r.removeFromBottom (15.0f), juce::Justification::centred, 0.14f);
}

// ---------------------------------------------------------------- GainChangeMeter

GainChangeMeter::GainChangeMeter (TransmorphiqProcessor& p, int b)
    : processor (p), band (b)
{
    setTooltip ("Transient gain change");
}

void GainChangeMeter::update()
{
    auto& apvts = processor.apvts;
    const auto m = modeOf (apvts, band);
    const auto on = isOn (apvts, band);

    // The largest gain over the last 60 ms, so short attacks stay visible.
    const auto steps = juce::roundToInt (0.06 / TransmorphiqProcessor::traceStepSeconds);
    const auto pos = processor.traceWritePosition();
    std::array<float, 2> g {};
    for (int ch = 0; ch < 2; ++ch)
        for (int k = 1; on && k <= steps; ++k)
        {
            const auto v = processor.traceValue (band, ch, pos - k);
            if (std::abs (v) > std::abs (g[(size_t) ch]))
                g[(size_t) ch] = v;
        }

    if (m != mode || std::abs (g[0] - shown[0]) > 0.01f || std::abs (g[1] - shown[1]) > 0.01f)
    {
        mode = m;
        shown = g;
        repaint();
    }
}

void GainChangeMeter::paint (juce::Graphics& g)
{
    auto r = getLocalBounds().toFloat();
    g.setColour (colours::screen);
    g.fillRoundedRectangle (r, 2.0f);
    g.setColour (juce::Colours::black);
    g.drawRoundedRectangle (r.reduced (0.5f), 2.0f, 1.0f);

    const auto inner = r.reduced (1.0f);
    const auto mid = inner.getCentreY();
    const bool split = mode == 3;
    const int columns = split ? 2 : 1;
    const auto colW = (inner.getWidth() - (float) (columns - 1)) / (float) columns;
    for (int c = 0; c < columns; ++c)
    {
        const auto channel = split ? c : (mode == 2 ? 1 : 0);
        const auto db = shown[(size_t) channel];
        const auto col = juce::Rectangle<float> (inner.getX() + (float) c * (colW + 1.0f), inner.getY(), colW, inner.getHeight());
        const auto h = juce::jmin (1.0f, std::abs (db) / traceRangeDb) * inner.getHeight() * 0.5f;
        const auto bar = col.withY (db >= 0.0f ? mid - h : mid).withHeight (h);
        g.setColour (db >= 0.0f ? colours::boost : colours::cut);
        g.fillRect (bar);
        if (split && h > 0.5f)
        {
            g.setColour (channel == 0 ? colours::mid : colours::side);
            g.drawRect (bar, 1.0f);
        }
    }
    g.setColour (colours::inkFaint);
    g.fillRect (inner.getX(), mid, inner.getWidth(), 1.0f);
}

// ---------------------------------------------------------------- BandDisplay

BandDisplay::BandDisplay (TransmorphiqProcessor& p, juce::Value& focusBand)
    : processor (p), apvts (p.apvts)
{
    focus.referTo (focusBand);
    spectrum.fill (-90.0f);
    setTitle ("Band display");
    setTooltip ("Drag a line to move a crossover, or a band to move both its edges. Shift: fine. Double-click a line to reset it.");
}

float BandDisplay::value (const juce::String& id) const
{
    auto* v = apvts.getRawParameterValue (id);
    return v != nullptr ? v->load() : 0.0f;
}

juce::RangedAudioParameter& BandDisplay::param (const juce::String& id) const
{
    auto* p = apvts.getParameter (id);
    jassert (p != nullptr);
    return *p;
}

float BandDisplay::xOf (double hz) const
{
    return (float) (std::log (hz / fMin) / std::log (fMax / fMin) * getWidth());
}

std::array<double, 5> BandDisplay::edges() const
{
    return { fMin, value (ids::crossover1), value (ids::crossover2), value (ids::crossover3), fMax };
}

bool BandDisplay::audible (int band) const
{
    const auto solo = processor.getSoloBand();
    return isOn (apvts, band) && (solo < 0 || solo == band);
}

BandDisplay::Hit BandDisplay::hitAt (float x) const
{
    const auto e = edges();
    for (int n = 1; n <= 3; ++n)
        if (std::abs (xOf (e[(size_t) n]) - x) < 7.0f)
            return { Hit::crossover, n };
    for (int i = 0; i < 4; ++i)
        if (x >= xOf (e[(size_t) i]) && x < xOf (e[(size_t) i + 1]))
            return { Hit::region, i };
    return {};
}

void BandDisplay::analyse()
{
    const auto n = processor.readAnalyzer (incoming.data(), (int) incoming.size());
    for (int i = 0; i < n; ++i)
    {
        ring[(size_t) ringPos] = incoming[(size_t) i];
        ringPos = (ringPos + 1) % fftSize;
    }

    std::fill (work.begin(), work.end(), 0.0f);
    for (int i = 0; i < fftSize; ++i)
        work[(size_t) i] = ring[(size_t) ((ringPos + i) % fftSize)];
    window.multiplyWithWindowingTable (work.data(), fftSize);
    fft.performFrequencyOnlyForwardTransform (work.data(), true);

    const auto sr = processor.getSampleRate() > 0.0 ? processor.getSampleRate() : 48000.0;
    for (int p = 0; p < numPoints; ++p)
    {
        const auto f = fMin * std::pow (fMax / fMin, (double) p / (numPoints - 1));
        const auto bin = f / sr * fftSize;
        const auto lo = juce::jlimit (1, fftSize / 2 - 1, (int) bin);
        const auto frac = (float) juce::jlimit (0.0, 1.0, bin - lo);
        const auto m = work[(size_t) lo] * (1.0f - frac) + work[(size_t) lo + 1] * frac;
        // Hann gain is 0.5; scale so a full-scale sine reads about 0 dBFS, then tilt +3 dB/oct (pink reads flat).
        const auto db = juce::Decibels::gainToDecibels (m * 4.0f / fftSize, -120.0f) + 3.0f * (float) std::log2 (f / 1000.0);
        auto& s = spectrum[(size_t) p];
        s += (db - s) * (db > s ? 0.6f : 0.18f);
    }
}

void BandDisplay::update()
{
    analyse();
    repaint();
}

void BandDisplay::paintRegion (juce::Graphics& g, int i, float x0, float x1, float top, float bottom, float cy, float scaleY)
{
    const auto w = (float) getWidth(), h = (float) getHeight();
    const auto on = audible (i);
    const auto alpha = on ? 1.0f : 0.3f;
    const auto mode = modeOf (apvts, i);

    juce::Graphics::ScopedSaveState save (g);
    g.reduceClipRegion (juce::Rectangle<float> (x0, 0.0f, x1 - x0, h).getSmallestIntegerContainer());

    if ((int) focus.getValue() == i)
    {
        g.setColour (copperGlow.withAlpha (0.04f * alpha));
        g.fillRect (x0, 0.0f, x1 - x0, h);
    }
    if (hover.kind == Hit::region && hover.index == i && ! drag.has_value())
    {
        g.setColour (colours::ink.withAlpha (0.035f * alpha));
        g.fillRect (x0, 0.0f, x1 - x0, h);
    }

    // Copper drive glow: taller and brighter with more drive in the mix.
    const auto drive = value (bandParamId (i, ids::drive)) + value (ids::driveAll);
    const auto dn = juce::jlimit (0.0f, 1.0f, (drive + 30.0f) / 54.0f) * value (bandParamId (i, ids::satMix)) / 100.0f;
    const auto gh = (bottom - top) * (0.1f + 0.45f * dn);
    g.setGradientFill (juce::ColourGradient (copperGlow.withAlpha ((0.12f + 0.4f * dn) * alpha), 0.0f, h,
                                             copperGlow.withAlpha (0.0f), 0.0f, h - gh, false));
    g.fillRect (x0, h - gh, x1 - x0, gh);

    // Analyzer
    {
        juce::Path spec;
        spec.startNewSubPath (x0, h);
        for (int k = 0; k < numPoints; ++k)
        {
            const auto x = (float) k / (numPoints - 1) * w;
            if (x < x0 - 8.0f || x > x1 + 8.0f)
                continue;
            spec.lineTo (x, juce::jlimit (top, h, h - (spectrum[(size_t) k] + 72.0f) / 72.0f * (h - top) * 0.9f));
        }
        spec.lineTo (x1, h);
        spec.closeSubPath();
        g.setGradientFill (juce::ColourGradient (colours::ink.withAlpha (0.16f * alpha), 0.0f, top, colours::ink.withAlpha (0.02f * alpha), 0.0f, h, false));
        g.fillPath (spec);
    }

    // Centre line
    {
        juce::Path line, dashed;
        line.startNewSubPath (x0, cy + 0.5f);
        line.lineTo (x1, cy + 0.5f);
        const float dashes[] { 2.0f, 4.0f };
        juce::PathStrokeType (1.0f).createDashedStroke (dashed, line, dashes, 2);
        g.setColour (colours::ink.withAlpha (0.16f * alpha));
        g.fillPath (dashed);
    }

    // Transient trace(s): the last 1.25 s, scrolling right to left.
    struct Trace { int channel; juce::Colour colour; };
    std::vector<Trace> traces;
    if (mode == 0)      traces = { { 0, stereoLine } };
    else if (mode == 1) traces = { { 0, colours::mid } };
    else if (mode == 2) traces = { { 1, colours::side } };
    else                traces = { { 1, colours::side }, { 0, colours::mid } };

    const auto span = juce::jmax (1.0f, x1 - x0);
    const auto steps = traceSeconds / TransmorphiqProcessor::traceStepSeconds;
    const auto pos = processor.traceWritePosition();
    const bool live = isOn (apvts, i);
    for (const auto& t : traces)
    {
        std::vector<juce::Point<float>> pts;
        for (auto x = x0; x <= x1 + 1.0f; x += 1.0f)
        {
            // Steps covered by this pixel: keep the one furthest from 0.
            const auto ageA = (1.0 - (x - x0) / span) * steps;
            const auto ageB = juce::jmax (0.0, (1.0 - (x + 1.0f - x0) / span) * steps);
            float v = 0.0f;
            for (auto k = (int) ageB; live && k <= (int) ageA; ++k)
            {
                const auto s = processor.traceValue (i, t.channel, pos - 1 - k);
                if (std::abs (s) > std::abs (v))
                    v = s;
            }
            v = juce::jlimit (-traceRangeDb, traceRangeDb, v);
            pts.push_back ({ x, cy - v * scaleY });
        }

        if (traces.size() == 1 || t.channel == 0)
        {
            for (int sign : { 1, -1 })
            {
                juce::Path fill;
                fill.startNewSubPath (x0, cy);
                for (auto p : pts)
                    fill.lineTo (p.x, sign > 0 ? juce::jmin (cy, p.y) : juce::jmax (cy, p.y));
                fill.lineTo (x1, cy);
                fill.closeSubPath();
                g.setColour ((sign > 0 ? colours::boost : colours::cut).withAlpha (0.28f * alpha));
                g.fillPath (fill);
            }
        }
        juce::Path line;
        for (size_t k = 0; k < pts.size(); ++k)
            k == 0 ? line.startNewSubPath (pts[k]) : line.lineTo (pts[k]);
        strokeGlow (g, line, t.colour.withMultipliedAlpha (alpha), 1.6f, 3.0f);
    }
}

void BandDisplay::paint (juce::Graphics& g)
{
    const auto w = (float) getWidth(), h = (float) getHeight();
    const auto bounds = getLocalBounds().toFloat();

    g.setColour (colours::screen);
    g.fillRoundedRectangle (bounds, 6.0f);

    juce::Graphics::ScopedSaveState save (g);
    {
        juce::Path clip;
        clip.addRoundedRectangle (bounds, 6.0f);
        g.reduceClipRegion (clip);
    }

    const auto top = 26.0f, bottom = h - 22.0f;
    const auto cy = (top + bottom) * 0.5f - 8.0f, scaleY = (bottom - top) * 0.44f / traceRangeDb;

    // Grid
    g.setFont (fonts::mono (10.0f));
    for (int f : { 30, 40, 50, 60, 80, 100, 200, 300, 400, 500, 600, 800, 1000, 2000, 3000, 4000, 5000, 6000, 8000, 10000 })
    {
        const auto x = std::round (xOf (f)) + 0.5f;
        const bool major = f == 100 || f == 1000 || f == 10000;
        g.setColour (colours::ink.withAlpha (major ? 0.12f : 0.05f));
        g.fillRect (x - 0.5f, top, 1.0f, h - top);
        if (f == 30 || f == 100 || f == 300 || f == 1000 || f == 3000 || f == 10000)
        {
            g.setColour (colours::ink.withAlpha (0.4f));
            g.drawText (formatHz (f), juce::Rectangle<float> (x + 4.0f, h - 15.0f, 40.0f, 12.0f), juce::Justification::centredLeft, false);
        }
    }

    const auto e = edges();
    for (int i = 0; i < 4; ++i)
        paintRegion (g, i, xOf (e[(size_t) i]), xOf (e[(size_t) i + 1]), top, bottom, cy, scaleY);

    // Band tags: "1 LO", M S in split, SOLO when soloed.
    for (int i = 0; i < 4; ++i)
    {
        const auto on = isOn (apvts, i), heard = audible (i);
        const auto mode = modeOf (apvts, i);
        const auto alpha = on ? (heard ? 1.0f : 0.5f) : 0.3f;
        const auto tagColour = (! on ? colours::inkFaint : mode == 1 ? colours::mid : mode == 2 ? colours::side : stereoLine).withMultipliedAlpha (alpha);
        const auto font = fonts::get (fonts::Face::monoMedium, 10.0f);
        g.setFont (font);
        const auto label = juce::String (i + 1) + " " + bands[(size_t) i].tag;
        const auto tw = juce::GlyphArrangement::getStringWidth (font, label) + 12.0f;
        const auto tx = xOf (e[(size_t) i]) + 10.0f;
        const juce::Rectangle<float> box { tx, 8.0f, tw, 17.0f };
        g.setColour (juce::Colour (0xd907080a).withMultipliedAlpha (alpha));
        g.fillRoundedRectangle (box, 3.0f);
        g.setColour (tagColour);
        g.drawRoundedRectangle (box, 3.0f, 1.2f);
        g.drawText (label, box.withTrimmedLeft (6.0f), juce::Justification::centredLeft, false);
        auto x = box.getRight() + 6.0f;
        if (mode == 3)
        {
            g.setColour (colours::mid.withMultipliedAlpha (alpha));
            g.drawText ("M", juce::Rectangle<float> (x, 8.0f, 10.0f, 17.0f), juce::Justification::centredLeft, false);
            g.setColour (colours::side.withMultipliedAlpha (alpha));
            g.drawText ("S", juce::Rectangle<float> (x + 10.0f, 8.0f, 10.0f, 17.0f), juce::Justification::centredLeft, false);
            x += 24.0f;
        }
        if (processor.getSoloBand() == i)
        {
            g.setColour (colours::amber.withMultipliedAlpha (alpha));
            g.drawText ("SOLO", juce::Rectangle<float> (x, 8.0f, 40.0f, 17.0f), juce::Justification::centredLeft, false);
        }
    }

    // Crossover handles
    for (int n = 1; n <= 3; ++n)
    {
        const auto x = std::round (xOf (e[(size_t) n])) + 0.5f;
        const bool active = (drag.has_value() && std::find (drag->edges.begin(), drag->edges.end(), n) != drag->edges.end())
                         || (hover.kind == Hit::crossover && hover.index == n);
        g.setColour (stereoLine.withAlpha (active ? 0.85f : 0.35f));
        g.fillRect (x - (active ? 0.75f : 0.5f), 4.0f, active ? 1.5f : 1.0f, h - 4.0f);

        const auto font = fonts::get (fonts::Face::monoMedium, 10.0f);
        const auto label = formatHz (e[(size_t) n]) + " Hz";
        const auto lw = juce::GlyphArrangement::getStringWidth (font, label) + 10.0f;
        const juce::Rectangle<float> box { juce::jlimit (2.0f, w - lw - 2.0f, x - lw * 0.5f), h - 44.0f, lw, 15.0f };
        g.setColour (active ? stereoLine : juce::Colour (0xff1a2130));
        g.fillRoundedRectangle (box, 3.0f);
        g.setColour (juce::Colours::black);
        g.drawRoundedRectangle (box, 3.0f, 1.0f);
        g.setColour (active ? juce::Colour (0xff0b0d10) : colours::ink);
        g.setFont (font);
        g.drawText (label, box, juce::Justification::centred, false);

        g.setColour (active ? stereoLine : stereoLine.withAlpha (0.55f));
        for (float dy : { -4.0f, 0.0f, 4.0f })
            g.fillRect (x - 3.0f, cy + dy, 6.0f, 1.5f);
    }

    // dB scale for the traces
    g.setColour (colours::ink.withAlpha (0.35f));
    g.setFont (fonts::mono (9.0f));
    g.drawText ("+15", juce::Rectangle<float> (w - 40.0f, cy - traceRangeDb * scaleY - 6.0f, 34.0f, 12.0f), juce::Justification::centredRight, false);
    g.drawText ("0", juce::Rectangle<float> (w - 40.0f, cy - 12.0f, 34.0f, 12.0f), juce::Justification::centredRight, false);
    g.drawText (juce::String (juce::CharPointer_UTF8 ("\xe2\x88\x92" "15")), juce::Rectangle<float> (w - 40.0f, cy + traceRangeDb * scaleY - 6.0f, 34.0f, 12.0f),
                juce::Justification::centredRight, false);

    // Legend
    {
        const juce::Rectangle<float> box { 10.0f, h - 24.0f - 19.0f, 261.0f, 19.0f };
        g.setColour (juce::Colour (0xbf07080a));
        g.fillRoundedRectangle (box, 3.0f);
        struct Item { const char* text; juce::Colour colour; float height; };
        const Item items[] { { "STEREO", stereoLine, 2.0f }, { "MID", colours::mid, 2.0f }, { "SIDE", colours::side, 2.0f },
                             { "DRIVE", copperGlow.withAlpha (0.6f), 6.0f } };
        auto font = fonts::legend (11.0f);
        font.setExtraKerningFactor (0.1f);
        g.setFont (font);
        auto x = box.getX() + 8.0f;
        for (const auto& it : items)
        {
            g.setColour (it.colour);
            g.fillRect (x, box.getCentreY() - it.height * 0.5f, 16.0f, it.height);
            x += 22.0f;
            const auto tw = juce::GlyphArrangement::getStringWidth (font, it.text);
            g.setColour (colours::inkDim);
            g.drawText (it.text, juce::Rectangle<float> (x, box.getY(), tw + 4.0f, box.getHeight()), juce::Justification::centredLeft, false);
            x += tw + 14.0f;
        }
    }

    // Inner shadow along the top edge
    g.setGradientFill (juce::ColourGradient (juce::Colours::black.withAlpha (0.6f), 0.0f, 0.0f, juce::Colours::transparentBlack, 0.0f, 10.0f, false));
    g.fillRect (0.0f, 0.0f, w, 10.0f);
    g.setColour (juce::Colours::black);
    g.drawRoundedRectangle (bounds.reduced (0.5f), 6.0f, 1.0f);
}

void BandDisplay::mouseMove (const juce::MouseEvent& e)
{
    const auto h = hitAt (e.position.x);
    if (h.kind != hover.kind || h.index != hover.index)
    {
        hover = h;
        repaint();
    }
    setMouseCursor (h.kind == Hit::crossover ? juce::MouseCursor::LeftRightResizeCursor
                  : h.kind == Hit::region ? juce::MouseCursor::DraggingHandCursor : juce::MouseCursor::NormalCursor);
}

void BandDisplay::mouseExit (const juce::MouseEvent&)
{
    if (! drag.has_value())
        hover = {};
}

void BandDisplay::mouseDown (const juce::MouseEvent& e)
{
    const auto h = hitAt (e.position.x);
    if (h.kind == Hit::none)
        return;
    Drag d;
    d.x0 = e.position.x;
    d.base = edges();
    if (h.kind == Hit::crossover)
        d.edges = { h.index };
    else
    {
        focus = h.index;
        d.edges = h.index == 0 ? std::vector<int> { 1 } : h.index == 3 ? std::vector<int> { 3 } : std::vector<int> { h.index, h.index + 1 };
    }
    const char* xoIds[] { ids::crossover1, ids::crossover2, ids::crossover3 };
    for (auto n : d.edges)
        param (xoIds[n - 1]).beginChangeGesture();
    drag = d;
    repaint();
}

void BandDisplay::mouseDrag (const juce::MouseEvent& e)
{
    if (! drag.has_value())
        return;
    const auto fine = e.mods.isShiftDown() || e.mods.isAltDown();
    auto ratio = std::pow (fMax / fMin, (double) (e.position.x - drag->x0) / getWidth() * (fine ? 0.2 : 1.0));

    // Keep the crossovers apart (and inside the draggable range).
    const auto& base = drag->base;
    const auto lo = *std::min_element (drag->edges.begin(), drag->edges.end());
    const auto hi = *std::max_element (drag->edges.begin(), drag->edges.end());
    const auto below = lo > 1 ? base[(size_t) lo - 1] * minRatio : dragMinHz;
    const auto above = hi < 3 ? base[(size_t) hi + 1] / minRatio : dragMaxHz;
    ratio = juce::jmax (ratio, below / base[(size_t) lo]);
    ratio = juce::jmin (ratio, above / base[(size_t) hi]);

    const char* xoIds[] { ids::crossover1, ids::crossover2, ids::crossover3 };
    for (auto n : drag->edges)
    {
        auto& p = param (xoIds[n - 1]);
        p.setValueNotifyingHost (p.convertTo0to1 ((float) (base[(size_t) n] * ratio)));
    }
    repaint();
}

void BandDisplay::mouseUp (const juce::MouseEvent&)
{
    if (! drag.has_value())
        return;
    const char* xoIds[] { ids::crossover1, ids::crossover2, ids::crossover3 };
    for (auto n : drag->edges)
        param (xoIds[n - 1]).endChangeGesture();
    drag.reset();
    repaint();
}

void BandDisplay::mouseDoubleClick (const juce::MouseEvent& e)
{
    const auto h = hitAt (e.position.x);
    if (h.kind != Hit::crossover)
        return;
    const char* xoIds[] { ids::crossover1, ids::crossover2, ids::crossover3 };
    auto set = [this, &xoIds] (int n, float hz)
    {
        auto& p = param (xoIds[n - 1]);
        p.beginChangeGesture();
        p.setValueNotifyingHost (p.convertTo0to1 (hz));
        p.endChangeGesture();
    };
    set (h.index, crossoverDefaults[(size_t) h.index - 1]);
    // Keep the others apart from the one that moved.
    const auto e2 = edges();
    if (e2[1] > e2[2] / minRatio) set (1, (float) (e2[2] / minRatio));
    if (e2[3] < e2[2] * minRatio) set (3, (float) (e2[2] * minRatio));
    repaint();
}

// ---------------------------------------------------------------- CharacterScope

namespace
{
    const char* characterNames[] { "Tape", "Tube", "Iron", "Clip" };
    const char* characterNotes[] {
        "Hysteresis that widens with level, and soft high-frequency self-erasure.",
        "Bias shift: the 2nd harmonic grows with level, plus gentle supply sag.",
        "Transformer core: lows saturate first, a dense, rounded low mid.",
        "Clean below a soft knee, then rounds into a hard ceiling. Odd harmonics.",
    };
}

CharacterScope::CharacterScope (TransmorphiqProcessor& p, juce::Value& focusBand,
                                juce::Rectangle<float> c, juce::Rectangle<float> h, juce::Rectangle<float> n)
    : processor (p)
{
    focus.referTo (focusBand);
    const auto all = c.getUnion (h).getUnion (n);
    setBounds (all.getSmallestIntegerContainer());
    const auto origin = getBounds().getPosition().toFloat();
    curveArea = c - origin;
    harmonicsArea = h - origin;
    noteArea = n - origin;
    setInterceptsMouseClicks (false, false);
}

float CharacterScope::value (const juce::String& id) const
{
    auto* v = processor.apvts.getRawParameterValue (id);
    return v != nullptr ? v->load() : 0.0f;
}

CharacterScope::Key CharacterScope::currentKey() const
{
    Key k;
    k.band = juce::jlimit (0, numBands - 1, (int) focus.getValue());
    k.character = juce::jlimit (0, 3, juce::roundToInt (value (bandParamId (k.band, ids::character))));
    k.driveDb = std::round ((value (bandParamId (k.band, ids::drive)) + value (ids::driveAll)) * 10.0f) / 10.0f;
    k.asymmetry = std::round (value (bandParamId (k.band, ids::asymmetry)));
    // The band's centre (geometric) frequency: Iron's core and Tape's
    // self-erasure depend on it.
    const double e[] { 30.0, value (ids::crossover1), value (ids::crossover2), value (ids::crossover3), 16000.0 };
    k.hz = (float) juce::jlimit (40.0, 12000.0, std::sqrt (e[k.band] * e[k.band + 1]));
    k.hz = std::round (k.hz / 5.0f) * 5.0f;
    return k;
}

CharacterScope::Cycle CharacterScope::simulate (int character, double driveDb, double asymmetry, double hz, double amplitude)
{
    // The saturator, prepared at 128 samples per cycle of the test sine: run
    // long enough for its level followers to settle, then take one cycle.
    constexpr int perCycle = 128;
    const auto rate = hz * perCycle;
    dsp::AnalogSaturator sat;
    sat.prepare (rate, dsp::AnalogSaturator::AntiAlias::off);
    sat.setAsymmetry (asymmetry / 100.0);
    const auto drive = std::pow (10.0, driveDb / 20.0);
    const auto c = static_cast<dsp::AnalogSaturator::Character> (character);
    const auto settle = juce::jlimit (4 * perCycle, 64 * perCycle, (int) (0.15 * rate) / perCycle * perCycle);

    for (int n = 0; n < settle; ++n)
        sat.process (drive * amplitude * std::sin (juce::MathConstants<double>::twoPi * n / perCycle), c);

    Cycle cycle;
    cycle.in.resize (perCycle);
    cycle.out.resize (perCycle);
    std::vector<double> y (perCycle);
    double mean = 0.0;
    for (int n = 0; n < perCycle; ++n)
    {
        const auto x = amplitude * std::sin (juce::MathConstants<double>::twoPi * n / perCycle);
        y[(size_t) n] = sat.process (drive * x, c) / drive;
        cycle.in[(size_t) n] = (float) x;
        mean += y[(size_t) n] / perCycle;
    }
    std::array<double, 9> mag {};
    for (int k = 1; k <= 9; ++k)
    {
        double re = 0.0, im = 0.0;
        for (int n = 0; n < perCycle; ++n)
        {
            const auto a = juce::MathConstants<double>::twoPi * k * n / perCycle;
            re += y[(size_t) n] * std::cos (a);
            im += y[(size_t) n] * std::sin (a);
        }
        mag[(size_t) k - 1] = std::hypot (re, im) * 2.0 / perCycle;
    }
    for (int n = 0; n < perCycle; ++n)
        cycle.out[(size_t) n] = (float) (y[(size_t) n] - mean);
    for (size_t k = 0; k < 9; ++k)
        cycle.harmonicsDb[k] = mag[0] > 1.0e-9 ? (float) (20.0 * std::log10 (std::max (mag[k] / mag[0], 1.0e-6))) : -120.0f;
    return cycle;
}

void CharacterScope::update()
{
    const auto k = currentKey();
    const bool bandChanged = k.band != key.band;

    // The band's live level where it enters the saturator, released slowly
    // so the scope breathes with the hits.
    float peak = 0.0f;
    for (int b = 0; b < numBands; ++b)
    {
        const auto p = processor.takeSaturatorInputPeak (b);
        if (b == k.band)
            peak = p;
    }
    const bool heard = value (bandParamId (k.band, ids::on)) > 0.5f && value (ids::bypass) < 0.5f;
    if (! heard)
        peak = 0.0f;
    if (bandChanged)
    {
        level = peak;
        barsValid = false;
    }
    level = peak > level ? peak : level * 0.93f + peak * 0.07f;

    if (! (k == fullKey))
    {
        full = simulate (k.character, k.driveDb, k.asymmetry, k.hz, 1.0);
        fullKey = k;
        simulatedLevel = -1.0f;
    }
    key = k;

    const auto shownLevel = juce::jmin (1.0f, level);
    if (shownLevel > 0.002f)
    {
        const auto ratioDb = simulatedLevel > 0.0f ? std::abs (20.0f * std::log10 (shownLevel / simulatedLevel)) : 100.0f;
        if (ratioDb > 0.25f)
        {
            live = simulate (k.character, k.driveDb, k.asymmetry, k.hz, shownLevel);
            simulatedLevel = shownLevel;
        }
    }
    else
    {
        live = {};
        simulatedLevel = -1.0f;
    }

    // Bars: H2..H9 of the live level; they jump up and fall back 1.5 dB a frame.
    for (size_t i = 0; i < bars.size(); ++i)
    {
        const auto v = live.in.empty() ? -120.0f : live.harmonicsDb[i + 1];
        bars[i] = ! barsValid || v > bars[i] ? v : juce::jmax (v, bars[i] - 1.5f);
    }
    barsValid = true;
    repaint();
}

void CharacterScope::paint (juce::Graphics& g)
{
    auto frame = [&g] (juce::Rectangle<float> r)
    {
        g.setColour (juce::Colour (0x1fffdcb4));
        g.drawRoundedRectangle (r.translated (0.0f, 1.0f), 4.0f, 1.0f);
        g.setColour (juce::Colour (0xff0c0805));
        g.fillRoundedRectangle (r, 4.0f);
        g.setGradientFill (juce::ColourGradient (juce::Colours::black.withAlpha (0.7f), 0.0f, r.getY(), juce::Colours::transparentBlack, 0.0f, r.getY() + 8.0f, false));
        g.fillRect (r.reduced (1.0f).withHeight (8.0f));
        g.setColour (juce::Colour (0xff1c0f07));
        g.drawRoundedRectangle (r.reduced (0.5f), 4.0f, 1.0f);
    };
    auto caption = [&g] (juce::Rectangle<float> r, const juce::String& text)
    {
        g.setColour (scopeInk.withAlpha (0.55f));
        g.setFont (fonts::legendBold (9.0f));
        drawSpaced (g, text.toUpperCase(), { r.getX() + 6.0f, r.getY() + 3.0f, r.getWidth(), 11.0f }, juce::Justification::centredLeft, 0.14f);
    };

    // ---- Transfer curve ----
    {
        const auto r = curveArea;
        frame (r);
        juce::Graphics::ScopedSaveState save (g);
        g.reduceClipRegion (r.reduced (1.0f).toNearestInt());
        const auto W = r.getWidth(), H = r.getHeight();
        g.setColour (scopeInk.withAlpha (0.12f));
        g.fillRect (r.getX() + W * 0.5f, r.getY(), 0.5f, H);
        g.fillRect (r.getX(), r.getY() + H * 0.5f, W, 0.5f);
        {
            juce::Path diag, dashed;
            diag.startNewSubPath (r.getX(), r.getBottom());
            diag.lineTo (r.getRight(), r.getY());
            const float dashes[] { 1.5f, 1.5f };
            juce::PathStrokeType (0.5f).createDashedStroke (dashed, diag, dashes, 2);
            g.fillPath (dashed);
        }

        float pk = 1.0e-6f;
        for (auto v : full.out)
            pk = juce::jmax (pk, std::abs (v));
        auto pointOf = [&] (float in, float out)
        {
            return juce::Point<float> (r.getX() + (in + 1.0f) * 0.5f * W, r.getCentreY() - out / pk * H * 0.5f * 0.8f);
        };
        auto pathOf = [&] (const Cycle& c)
        {
            juce::Path p;
            for (size_t n = 0; n <= c.in.size(); ++n)
            {
                const auto i = n % c.in.size();
                const auto pt = pointOf (c.in[i], c.out[i]);
                n == 0 ? p.startNewSubPath (pt) : p.lineTo (pt);
            }
            return p;
        };
        if (! full.in.empty())
        {
            g.setColour (scopeLine.withAlpha (0.3f));
            g.strokePath (pathOf (full), juce::PathStrokeType (1.0f));
        }
        const auto ul = juce::jmin (1.0f, level);
        if (ul > 0.002f && ! live.in.empty())
        {
            g.setColour (scopeLine.withAlpha (0.08f));
            g.fillRect (r.getX() + (1.0f - ul) * 0.5f * W, r.getY(), ul * W, H);
            strokeGlow (g, pathOf (live), scopeLine, 1.75f, 4.0f);
        }
    }
    {
        const auto db = level > 1.0e-4f ? 20.0f * std::log10 (level) : -1000.0f;
        juce::String text = "Curve";
        text << juce::String (juce::CharPointer_UTF8 (" \xc2\xb7 "));
        if (db > -999.0f)
            text << (db > -0.05f ? "+" : juce::String (juce::CharPointer_UTF8 ("\xe2\x88\x92"))) << juce::String (std::abs (juce::roundToInt (db))) << " dBFS";
        else
            text << "no signal";
        caption (curveArea, text);
    }

    // ---- Harmonics H2..H9 ----
    {
        const auto r = harmonicsArea;
        frame (r);
        const auto W = r.getWidth(), H = r.getHeight();
        const auto bw = W / (float) bars.size();
        g.setFont (fonts::get (fonts::Face::monoMedium, 8.0f));
        for (size_t i = 0; i < bars.size(); ++i)
        {
            const auto n = (int) i + 2;
            const bool even = n % 2 == 0;
            const auto hgt = juce::jmax (0.0f, (bars[i] + 80.0f) / 80.0f) * (H - 25.0f);
            g.setColour (even ? juce::Colour (0xffffd2a8) : juce::Colour (0xffc0703a));
            g.fillRect (r.getX() + (float) i * bw + bw * 0.22f, r.getBottom() - 11.0f - hgt, bw * 0.56f, hgt);
            g.setColour (scopeInk.withAlpha (0.5f));
            g.drawText ("H" + juce::String (n), juce::Rectangle<float> (r.getX() + (float) i * bw, r.getBottom() - 10.0f, bw, 9.0f), juce::Justification::centred, false);
        }
        if (*std::max_element (bars.begin(), bars.end()) < -79.0f)
        {
            g.setColour (scopeInk.withAlpha (0.75f));
            g.setFont (fonts::legendBold (9.0f));
            g.drawText (level > 0.002f ? "Clean: signal stays below the knee" : "No signal", r, juce::Justification::centred, false);
        }
        caption (r, "Harmonics");
    }

    // ---- Note ----
    {
        const auto band = juce::jlimit (0, numBands - 1, key.band);
        const auto character = juce::jlimit (0, 3, key.character);
        juce::AttributedString s;
        s.setWordWrap (juce::AttributedString::byWord);
        s.setLineSpacing (1.5f);
        auto title = fonts::legendBold (11.0f);
        title.setExtraKerningFactor (0.14f);
        s.append ((juce::String (band + 1) + " " + bands[(size_t) band].name + juce::String (juce::CharPointer_UTF8 (" \xc2\xb7 ")) + characterNames[character]).toUpperCase() + "\n",
                  title, juce::Colour (0xfffff1e2));
        s.append (juce::String (characterNotes[character]) + " Shows this band's live signal. Light bars are even harmonics, dark are odd.",
                  fonts::legend (12.0f), juce::Colour (0xfff6e6d4));
        juce::TextLayout layout;
        layout.createLayout (s, noteArea.getWidth());
        layout.draw (g, noteArea.withSizeKeepingCentre (noteArea.getWidth(), juce::jmin (noteArea.getHeight() + 6.0f, layout.getHeight())));
    }
}

} // namespace tmq::ui
