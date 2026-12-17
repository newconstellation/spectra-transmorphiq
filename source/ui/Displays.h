#pragma once

#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_dsp/juce_dsp.h>

#include <array>
#include <functional>
#include <optional>
#include <vector>

namespace tmq
{
class TransmorphiqProcessor;
}

namespace tmq::ui
{

/** Vertical stereo peak meter with a peak-hold line. update() runs on the editor's timer. */
class LevelMeter final : public juce::Component
{
public:
    LevelMeter (juce::String caption, std::function<float (int)> takePeak);
    void update();
    void paint (juce::Graphics&) override;

private:
    juce::String caption;
    std::function<float (int)> takePeak;
    std::array<float, 2> level { -60.0f, -60.0f }, peak { -60.0f, -60.0f };
    std::array<int, 2> hold { 0, 0 };
};

/** A band's transient gain-change meter, between Attack and Sustain: centre
    line, blue up for a lift, red down for a cut, +-15 dB. One column, or
    Mid and Side side by side (outlined in their colours) in M|S split. Shows
    the largest gain over the last 60 ms so short attacks stay visible. */
class GainChangeMeter final : public juce::Component, public juce::SettableTooltipClient
{
public:
    GainChangeMeter (TransmorphiqProcessor&, int band);
    void update();
    void paint (juce::Graphics&) override;

private:
    TransmorphiqProcessor& processor;
    int band;
    int mode = 0;
    std::array<float, 2> shown {};
};

/** The hero display: the output spectrum split into the four band regions
    by three draggable crossover lines; in each region a scrolling 1.25 s
    trace of the band's live transient gain (white Stereo, blue Mid, orange
    Side; blue fill for lift, red for cut) and a copper glow that grows with
    the band's drive. Drag a line to move one crossover, or a region to move
    the band (both its edges); Shift for fine; double-click a line to reset
    it. Clicking a region focuses that band. */
class BandDisplay final : public juce::Component, public juce::SettableTooltipClient
{
public:
    BandDisplay (TransmorphiqProcessor&, juce::Value& focusBand);

    void update();   // timer: analyzer + repaint
    void paint (juce::Graphics&) override;
    void mouseMove (const juce::MouseEvent&) override;
    void mouseExit (const juce::MouseEvent&) override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;
    void mouseUp (const juce::MouseEvent&) override;
    void mouseDoubleClick (const juce::MouseEvent&) override;

    static constexpr double fMin = 20.0, fMax = 20000.0;
    static constexpr double dragMinHz = 30.0, dragMaxHz = 16000.0, minRatio = 1.4;
    static constexpr double traceSeconds = 1.25;

private:
    struct Hit { enum Kind { none, crossover, region } kind = none; int index = 0; };
    struct Drag { std::vector<int> edges; float x0 = 0.0f; std::array<double, 5> base {}; };

    float xOf (double hz) const;
    std::array<double, 5> edges() const;
    Hit hitAt (float x) const;
    float value (const juce::String& id) const;
    juce::RangedAudioParameter& param (const juce::String& id) const;
    bool audible (int band) const;
    void analyse();
    void paintRegion (juce::Graphics&, int band, float x0, float x1, float top, float bottom, float cy, float scaleY);

    TransmorphiqProcessor& processor;
    juce::AudioProcessorValueTreeState& apvts;
    juce::Value focus;

    static constexpr int fftOrder = 12, fftSize = 1 << fftOrder, numPoints = 200;
    juce::dsp::FFT fft { fftOrder };
    juce::dsp::WindowingFunction<float> window { fftSize, juce::dsp::WindowingFunction<float>::hann };
    std::vector<float> ring = std::vector<float> (fftSize, 0.0f), work = std::vector<float> (fftSize * 2, 0.0f), incoming = std::vector<float> (8192, 0.0f);
    int ringPos = 0;
    std::array<float, numPoints> spectrum {};

    Hit hover;
    std::optional<Drag> drag;
};

/** The drawer's Character Scope for the focused band: the transfer curve
    with the part the band's live signal is using lit, its level in dBFS,
    and the harmonics H2..H9 (light bars even, dark odd), plus a note on the
    band's character. Both come from running the band's real saturator
    (character, drive + Drive All, asymmetry) on a sine at the band's centre
    frequency and live level, so Tube's level-dependent bias, Tape's
    hysteresis loop and Iron's lows-first core show as they sound. */
class CharacterScope final : public juce::Component
{
public:
    CharacterScope (TransmorphiqProcessor&, juce::Value& focusBand,
                    juce::Rectangle<float> curveArea, juce::Rectangle<float> harmonicsArea, juce::Rectangle<float> noteArea);
    void update();
    void paint (juce::Graphics&) override;

    /** One steady-state cycle of the saturator on a sine (exposed for tests). */
    struct Cycle
    {
        std::vector<float> in, out;   // out with its DC removed
        std::array<float, 9> harmonicsDb {};   // H1..H9 relative to H1 (H1 = 0)
    };
    static Cycle simulate (int character, double driveDb, double asymmetry, double hz, double amplitude);

private:
    struct Key
    {
        int band = -1, character = 0;
        float driveDb = 0.0f, asymmetry = 0.0f, hz = 0.0f;
        bool operator== (const Key&) const = default;
    };
    Key currentKey() const;
    float value (const juce::String& id) const;

    TransmorphiqProcessor& processor;
    juce::Value focus;
    juce::Rectangle<float> curveArea, harmonicsArea, noteArea;

    Key key, fullKey;
    float level = 0.0f, simulatedLevel = -1.0f;
    Cycle full, live;
    std::array<float, 8> bars {};   // H2..H9 as drawn (they fall back slowly)
    bool barsValid = false;
};

} // namespace tmq::ui
