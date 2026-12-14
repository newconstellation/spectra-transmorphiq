#pragma once

#include <juce_audio_processors/juce_audio_processors.h>

#include <array>
#include <optional>
#include <vector>

namespace tmq
{

/** Factory and user presets, plus A/B compare. Message thread only.

    A preset holds every sound parameter. Bypass and oversampling are session
    settings, so loading a preset or switching A/B leaves them alone.

    User presets are XML files in
        ~/Library/Application Support/SPECTRA/SPECTRA TRANSMORPHIQ/Presets  (macOS)
    The current preset's name is kept in the plugin state, so it comes back
    with the session.
*/
class PresetManager
{
public:
    struct Preset
    {
        juce::String name, group;
        bool user = false;
        juce::File file;   // user presets only
    };

    explicit PresetManager (juce::AudioProcessorValueTreeState& state);

    /** Factory presets (grouped) followed by the user's presets, A to Z. */
    std::vector<Preset> getPresets() const;

    void load (const Preset& preset);
    void step (int delta);

    /** Saves the current settings as a user preset; an existing one with the
        same name is replaced. Returns false if the file couldn't be written. */
    bool saveUser (const juce::String& name);
    bool deleteUser (const Preset& preset);

    juce::String getCurrentName() const;
    juce::String getCurrentGroup() const;
    bool isCurrentUser() const { return currentUser; }

    /** True when any sound parameter differs from what was last loaded or saved. */
    bool isModified() const;

    /** A/B: two complete settings. Switching stores the active one and recalls
        the other; B starts as a copy of A the first time it is used. */
    int getActiveSlot() const noexcept { return activeSlot; }
    void switchToSlot (int slot);
    void copyActiveToOther();

    static juce::File getUserDirectory();

private:
    using Snapshot = std::vector<float>;   // real (denormalised) values, one per tracked parameter

    struct Slot
    {
        Snapshot values, base;
        juce::String name, group;
        bool user = false;
    };

    Snapshot capture() const;
    void apply (const Snapshot&);
    Snapshot fromOverrides (const std::vector<std::pair<const char*, float>>& overrides) const;
    std::optional<Snapshot> readFile (const juce::File&) const;
    void setCurrent (const juce::String& name, const juce::String& group, bool user, const Snapshot& base);

    juce::AudioProcessorValueTreeState& apvts;
    std::vector<juce::RangedAudioParameter*> params;
    struct Factory { juce::String name, group; Snapshot values; };
    std::vector<Factory> factory;

    Snapshot base;
    bool currentUser = false;
    std::array<std::optional<Slot>, 2> slots;
    int activeSlot = 0;
};

} // namespace tmq
