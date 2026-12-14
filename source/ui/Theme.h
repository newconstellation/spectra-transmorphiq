#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

namespace tmq::ui
{

/** Colours and type from the approved mockup: navy-graphite chassis, blue/red
    LEDs, a copper colour drawer. One dark theme (hardware look). */
namespace colours
{
    inline const juce::Colour room      { 0xff090b10 };
    inline const juce::Colour chassis   { 0xff141a25 };
    inline const juce::Colour chassisHi { 0xff1d2535 };
    inline const juce::Colour chassisLo { 0xff0f141d };
    inline const juce::Colour groove    { 0xff0b0f16 };
    inline const juce::Colour ink       { 0xffc9cdd4 };
    inline const juce::Colour inkDim    { 0xff7d838d };
    inline const juce::Colour inkFaint  { 0xff4a4f57 };
    inline const juce::Colour title     { 0xffe2e5ea };
    inline const juce::Colour boost     { 0xff4fa9ff };
    inline const juce::Colour cut       { 0xffff4a3d };
    inline const juce::Colour mid       { 0xff9fe3ff };
    inline const juce::Colour side      { 0xffe39a5c };
    inline const juce::Colour copper    { 0xffb8723f };
    inline const juce::Colour copperHi  { 0xffe5a06a };
    inline const juce::Colour ledOff    { 0xff262e3b };
    inline const juce::Colour ledCentre { 0xff56606c };
    inline const juce::Colour amber     { 0xffffb648 };
    inline const juce::Colour screen    { 0xff07080a };
    inline const juce::Colour drawerInk { 0xfff3e2d0 };
}

/** Short band tags shared by the display and the strip titles. */
inline const char* bandTag (int band)
{
    static const char* tags[] { "LO", "LM", "HM", "HI" };
    return band >= 0 && band < 4 ? tags[band] : "";
}

/** Embedded fonts (SIL Open Font License, see resources/fonts). */
namespace fonts
{
    enum class Face { display, legend, legendBold, mono, monoMedium };
    juce::Font get (Face face, float height);

    inline juce::Font display (float h)    { return get (Face::display, h); }
    inline juce::Font legend (float h)     { return get (Face::legend, h); }
    inline juce::Font legendBold (float h) { return get (Face::legendBold, h); }
    inline juce::Font mono (float h)       { return get (Face::mono, h); }
}

/** Draws text with letter spacing (CSS letter-spacing, in ems). */
void drawSpaced (juce::Graphics&, const juce::String& text, juce::Rectangle<float> area,
                 juce::Justification, float trackingEm);

/** "1.2k", "480" style frequency text, as on the mockup. */
juce::String formatHz (double hz);
juce::String formatDb (double db);   // "+1.5", "−0.8", "0.0"

} // namespace tmq::ui
