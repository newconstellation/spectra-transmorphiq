#pragma once

#include <juce_audio_processors/juce_audio_processors.h>

#include <array>

namespace tmq
{

/** Parameter IDs are permanent once a build is out: saved sessions and
    automation refer to them. Add new ones; never rename or reuse. */
namespace ids
{
    // Global
    inline constexpr auto inputGain    = "in_gain";
    inline constexpr auto crossover1   = "xo1";
    inline constexpr auto crossover2   = "xo2";
    inline constexpr auto crossover3   = "xo3";
    inline constexpr auto order        = "order";
    inline constexpr auto link         = "link";
    inline constexpr auto lookahead    = "lookahead";
    inline constexpr auto autoGain     = "autogain";
    inline constexpr auto driveAll     = "drive_all";
    inline constexpr auto mix          = "mix";
    inline constexpr auto outputGain   = "out_gain";
    inline constexpr auto width        = "width";
    inline constexpr auto oversampling = "os";
    inline constexpr auto antiAlias    = "aa";
    inline constexpr auto bypass       = "bypass";

    // Per-band suffixes, joined to a band prefix as "<prefix>_<suffix>"
    inline constexpr auto on          = "on";
    inline constexpr auto mode        = "mode";
    inline constexpr auto attack      = "atk";
    inline constexpr auto sustain     = "sus";
    inline constexpr auto sideAttack  = "satk";    // Side half in M|S split
    inline constexpr auto sideSustain = "ssus";
    inline constexpr auto speed       = "speed";
    inline constexpr auto drive       = "drive";
    inline constexpr auto character   = "char";
    inline constexpr auto asymmetry   = "asym";    // even (+) / odd (-) bias of the character
    inline constexpr auto blend       = "blend";
    inline constexpr auto satMix      = "satmix";
    inline constexpr auto trim        = "trim";
}

/** Which part of the stereo image a band works on. */
enum class BandMode { stereo = 0, mid, side, split };

/** Saturation characters. Tape, Tube and Iron come from SPECTRA | HARMONIQ's
    AnalogSaturator; Clip is new. */
enum class Character { tape = 0, tube, iron, clip };

/** Parallel (the saturated band blended with the clean one) or
    Harmonics only (just the distortion products added). */
enum class Blend { parallel = 0, harmonics };

/** Processing order inside each band. */
enum class Order { transientThenSaturation = 0, saturationThenTransient };

struct BandDefinition
{
    const char* prefix;
    const char* name;
    const char* tag;   // short label on the display
};

inline constexpr std::array<BandDefinition, 4> bands {{
    { "b1", "Low",      "LO" },
    { "b2", "Low Mid",  "LM" },
    { "b3", "High Mid", "HM" },
    { "b4", "High",     "HI" },
}};

inline constexpr int numBands = static_cast<int> (bands.size());

/** Crossover range and defaults (Hz). */
inline constexpr float crossoverMin = 20.0f, crossoverMax = 20000.0f;
inline constexpr std::array<float, 3> crossoverDefaults { 120.0f, 1000.0f, 6000.0f };

inline juce::String bandParamId (const BandDefinition& band, const char* suffix)
{
    return juce::String (band.prefix) + "_" + suffix;
}

inline juce::String bandParamId (int band, const char* suffix)
{
    return bandParamId (bands[static_cast<size_t> (band)], suffix);
}

juce::AudioProcessorValueTreeState::ParameterLayout createParameterLayout();

} // namespace tmq
