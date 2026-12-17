#include "Parameters.h"

namespace tmq
{

namespace
{
    using namespace juce;

    constexpr int version = 1;

    ParameterID pid (const String& id) { return ParameterID { id, version }; }

    NormalisableRange<float> freqRange (float min, float max)
    {
        NormalisableRange<float> range (min, max);
        range.setSkewForCentre (std::sqrt (min * max));  // log-like feel
        return range;
    }

    /** Skewed so the middle of the knob's travel sits at `centre`. */
    NormalisableRange<float> centredRange (float min, float max, float centre, float interval = 0.01f)
    {
        NormalisableRange<float> range (min, max, interval);
        range.setSkewForCentre (centre);
        return range;
    }

    /** -100..+100 %, continuous. No step size: snapping to one computes
        -100 + n * step in float, which on some CPUs lands a hair off zero,
        and these amounts must be exactly 0 at their default (neutral). */
    NormalisableRange<float> bipolarRange() { return { -100.0f, 100.0f }; }

    AudioParameterFloatAttributes hz()
    {
        return AudioParameterFloatAttributes()
            .withLabel ("Hz")
            .withStringFromValueFunction ([] (float v, int)
            {
                return v >= 1000.0f ? String (v / 1000.0f, 2) + "k" : String (v, v < 100.0f ? 1 : 0);
            });
    }

    AudioParameterFloatAttributes db()
    {
        return AudioParameterFloatAttributes()
            .withLabel ("dB")
            .withStringFromValueFunction ([] (float v, int) { return String (v, 1); });
    }

    AudioParameterFloatAttributes percent (int decimals = 0)
    {
        return AudioParameterFloatAttributes()
            .withLabel ("%")
            .withStringFromValueFunction ([decimals] (float v, int) { return String (v, decimals); });
    }

    AudioParameterFloatAttributes bipolarPercent()
    {
        return AudioParameterFloatAttributes()
            .withLabel ("%")
            .withStringFromValueFunction ([] (float v, int)
            {
                const auto r = roundToInt (v);
                return (r > 0 ? "+" : "") + String (r);
            });
    }

    AudioParameterFloatAttributes times()
    {
        return AudioParameterFloatAttributes()
            .withLabel ("x")
            .withStringFromValueFunction ([] (float v, int) { return String (v, 2); });
    }

    const StringArray modeNames { "Stereo", "Mid", "Side", "M/S Split" };
    const StringArray characterNames { "Tape", "Tube", "Iron", "Clip" };
    const StringArray blendNames { "Parallel", "Harmonics Only" };
}

AudioProcessorValueTreeState::ParameterLayout createParameterLayout()
{
    AudioProcessorValueTreeState::ParameterLayout layout;

    // ---- Per band ----
    for (const auto& band : bands)
    {
        const String name (band.name);
        auto group = std::make_unique<AudioProcessorParameterGroup> (band.prefix, name, " | ");
        auto id = [&band] (const char* suffix) { return pid (bandParamId (band, suffix)); };

        group->addChild (std::make_unique<AudioParameterBool> (id (ids::on), name + " On", true));
        group->addChild (std::make_unique<AudioParameterChoice> (id (ids::mode), name + " Mode", modeNames, 0));

        // -100..+100 %: 100 % is the full +-15 dB the shaper can apply.
        const auto amount = bipolarRange();
        group->addChild (std::make_unique<AudioParameterFloat> (id (ids::attack), name + " Attack", amount, 0.0f, bipolarPercent()));
        group->addChild (std::make_unique<AudioParameterFloat> (id (ids::sustain), name + " Sustain", amount, 0.0f, bipolarPercent()));
        group->addChild (std::make_unique<AudioParameterFloat> (id (ids::sideAttack), name + " Side Attack", amount, 0.0f, bipolarPercent()));
        group->addChild (std::make_unique<AudioParameterFloat> (id (ids::sideSustain), name + " Side Sustain", amount, 0.0f, bipolarPercent()));

        // Detector speed: scales the followers' time constants, x1 in the middle.
        group->addChild (std::make_unique<AudioParameterFloat> (id (ids::speed), name + " Speed",
            centredRange (0.5f, 2.0f, 1.0f), 1.0f, times()));

        // Drive reaches well below the curves' knee, with the middle of the
        // travel at -6 dB, so most of the knob adds gentle colour and heavy
        // drive sits in the top third (SPECTRA | HARMONIQ PR 14).
        group->addChild (std::make_unique<AudioParameterFloat> (id (ids::drive), name + " Drive",
            centredRange (-30.0f, 24.0f, -6.0f), -6.0f, db()));
        group->addChild (std::make_unique<AudioParameterChoice> (id (ids::character), name + " Character", characterNames, 0));
        // Biases whichever character is selected toward even (2nd, +) or odd
        // (3rd, -) harmonics; 0 leaves the character as it is.
        group->addChild (std::make_unique<AudioParameterFloat> (id (ids::asymmetry), name + " Asymmetry",
            bipolarRange(), 0.0f, bipolarPercent()));
        group->addChild (std::make_unique<AudioParameterChoice> (id (ids::blend), name + " Blend", blendNames, 0));
        group->addChild (std::make_unique<AudioParameterFloat> (id (ids::satMix), name + " Sat Mix",
            NormalisableRange<float> (0.0f, 100.0f, 0.1f), 100.0f, percent()));
        group->addChild (std::make_unique<AudioParameterFloat> (id (ids::trim), name + " Trim",
            NormalisableRange<float> (-12.0f, 12.0f, 0.01f), 0.0f, db()));

        layout.add (std::move (group));
    }

    // ---- Global ----
    layout.add (std::make_unique<AudioParameterFloat> (pid (ids::inputGain), "Input",
        NormalisableRange<float> (-24.0f, 24.0f, 0.01f), 0.0f, db()));

    {
        auto group = std::make_unique<AudioProcessorParameterGroup> ("xo", "Crossovers", " | ");
        const char* xoIds[] { ids::crossover1, ids::crossover2, ids::crossover3 };
        for (size_t i = 0; i < 3; ++i)
            group->addChild (std::make_unique<AudioParameterFloat> (pid (xoIds[i]), "Crossover " + String ((int) i + 1),
                freqRange (crossoverMin, crossoverMax), crossoverDefaults[i], hz()));
        layout.add (std::move (group));
    }

    layout.add (std::make_unique<AudioParameterChoice> (pid (ids::order), "Order",
        StringArray { "Transient > Saturation", "Saturation > Transient" }, 0));
    layout.add (std::make_unique<AudioParameterBool> (pid (ids::link), "Detector Link", true));
    layout.add (std::make_unique<AudioParameterFloat> (pid (ids::lookahead), "Lookahead",
        NormalisableRange<float> (0.0f, 5.0f, 0.01f), 0.0f,
        AudioParameterFloatAttributes().withLabel ("ms").withStringFromValueFunction ([] (float v, int) { return String (v, 2); })));
    layout.add (std::make_unique<AudioParameterBool> (pid (ids::autoGain), "Auto Gain", true));
    layout.add (std::make_unique<AudioParameterFloat> (pid (ids::driveAll), "Drive All",
        NormalisableRange<float> (-12.0f, 12.0f, 0.01f), 0.0f, db()));
    layout.add (std::make_unique<AudioParameterFloat> (pid (ids::mix), "Mix",
        NormalisableRange<float> (0.0f, 100.0f, 0.1f), 100.0f, percent()));
    layout.add (std::make_unique<AudioParameterFloat> (pid (ids::outputGain), "Output",
        NormalisableRange<float> (-24.0f, 24.0f, 0.01f), 0.0f, db()));
    layout.add (std::make_unique<AudioParameterFloat> (pid (ids::width), "Width",
        NormalisableRange<float> (0.0f, 200.0f, 0.1f), 100.0f, percent()));

    layout.add (std::make_unique<AudioParameterChoice> (pid (ids::oversampling), "Oversampling",
        StringArray { "1x", "2x", "4x" }, 1,
        // Changing it changes the plugin's latency, which hosts only handle
        // well while stopped: a session setting, not something to automate.
        AudioParameterChoiceAttributes().withAutomatable (false)));
    // The saturators' anti-aliasing (Off / first- / second-order ADAA).
    // Default ADAA 2 (J's listening test, 2026-12-17). The latency is the
    // same in every mode; a session setting like Oversampling.
    layout.add (std::make_unique<AudioParameterChoice> (pid (ids::antiAlias), "Anti-alias",
        StringArray { "Off", "ADAA", "ADAA 2" }, 2,
        AudioParameterChoiceAttributes().withAutomatable (false)));
    layout.add (std::make_unique<AudioParameterBool> (pid (ids::bypass), "Bypass", false));

    return layout;
}

} // namespace tmq
