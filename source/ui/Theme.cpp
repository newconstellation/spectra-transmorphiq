#include "Theme.h"

#include "BinaryData.h"

namespace tmq::ui
{

juce::Font fonts::get (Face face, float height)
{
    struct Faces
    {
        juce::Typeface::Ptr display = load (BinaryData::MichromaRegular_ttf, BinaryData::MichromaRegular_ttfSize);
        juce::Typeface::Ptr legend = load (BinaryData::BarlowSemiCondensedSemiBold_ttf, BinaryData::BarlowSemiCondensedSemiBold_ttfSize);
        juce::Typeface::Ptr legendBold = load (BinaryData::BarlowSemiCondensedBold_ttf, BinaryData::BarlowSemiCondensedBold_ttfSize);
        juce::Typeface::Ptr mono = load (BinaryData::IBMPlexMonoRegular_ttf, BinaryData::IBMPlexMonoRegular_ttfSize);
        juce::Typeface::Ptr monoMedium = load (BinaryData::IBMPlexMonoMedium_ttf, BinaryData::IBMPlexMonoMedium_ttfSize);

        static juce::Typeface::Ptr load (const char* data, int size)
        {
            return juce::Typeface::createSystemTypefaceFor (data, static_cast<size_t> (size));
        }
    };
    static const Faces faces;  // shared by every editor in the process; read-only after creation

    juce::Typeface::Ptr tf;
    switch (face)
    {
        case Face::display:    tf = faces.display; break;
        case Face::legend:     tf = faces.legend; break;
        case Face::legendBold: tf = faces.legendBold; break;
        case Face::mono:       tf = faces.mono; break;
        case Face::monoMedium: tf = faces.monoMedium; break;
    }
    // CSS px sizes are the em size, which is what JUCE's point height sets.
    juce::Font f { juce::FontOptions (tf) };
    return f.withPointHeight (height);
}

void drawSpaced (juce::Graphics& g, const juce::String& text, juce::Rectangle<float> area,
                 juce::Justification just, float trackingEm)
{
    auto font = g.getCurrentFont();
    font.setExtraKerningFactor (trackingEm);
    g.setFont (font);
    // Give the text room to spill past the box so tracking never clips it.
    if (just.testFlags (juce::Justification::left))        area = area.withWidth (area.getWidth() + 40.0f);
    else if (just.testFlags (juce::Justification::right))  area = area.withLeft (area.getX() - 40.0f);
    else                                                   area = area.expanded (20.0f, 0.0f);
    g.drawText (text, area, just, false);
}

juce::String formatHz (double v)
{
    v = std::round (v);   // 999.99 reads "1k", not "1000"
    if (v >= 1000.0)
    {
        auto s = juce::String (v / 1000.0, v >= 10000.0 ? 1 : 2);
        while (s.containsChar ('.') && (s.endsWithChar ('0') || s.endsWithChar ('.')))
            s = s.dropLastCharacters (1);
        return s + "k";
    }
    return juce::String (juce::roundToInt (v));
}

juce::String formatDb (double v)
{
    const auto sign = v > 0.04 ? "+" : (v < -0.04 ? juce::String (juce::CharPointer_UTF8 ("\xe2\x88\x92")) : juce::String());
    return sign + juce::String (std::abs (v), 1);
}

} // namespace tmq::ui
