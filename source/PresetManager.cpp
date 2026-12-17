#include "PresetManager.h"

#include <deque>
#include <string>
#include "Parameters.h"

namespace tmq
{

namespace
{
    const juce::Identifier presetNameProp { "presetName" }, presetGroupProp { "presetGroup" }, presetUserProp { "presetUser" };
    constexpr auto fileExtension = ".tmpreset";

    bool isSessionSetting (const juce::String& id)
    {
        // Like oversampling, the anti-aliasing mode is a session setting.
        return id == ids::bypass || id == ids::oversampling || id == ids::antiAlias;
    }

    using Overrides = std::vector<std::pair<const char*, float>>;

    // Factory presets are changes from the parameter defaults ("Init"), as
    // drawn on the approved mockup.
    Overrides band (const char* prefix, std::initializer_list<std::pair<const char*, float>> values)
    {
        static std::deque<std::string> names;   // keeps the joined IDs alive (a deque never moves them)
        Overrides o;
        for (const auto& [suffix, v] : values)
        {
            names.push_back (std::string (prefix) + "_" + suffix);
            o.push_back ({ nullptr, v });
            o.back().first = names.back().c_str();
        }
        return o;
    }

    Overrides join (std::initializer_list<Overrides> parts)
    {
        Overrides o;
        for (const auto& p : parts)
            o.insert (o.end(), p.begin(), p.end());
        return o;
    }
}

PresetManager::PresetManager (juce::AudioProcessorValueTreeState& state)
    : apvts (state)
{
    for (auto* p : apvts.processor.getParameters())
        if (auto* ranged = dynamic_cast<juce::RangedAudioParameter*> (p))
            if (! isSessionSetting (ranged->getParameterID()))
                params.push_back (ranged);

    const Overrides punchAndGlue = join ({
        band ("b1", { { "atk", 35 }, { "sus", -20 }, { "satk", 35 }, { "ssus", -20 }, { "drive", -2 }, { "char", 0 }, { "asym", 20 } }),
        band ("b2", { { "atk", 20 }, { "sus", -10 }, { "satk", 20 }, { "ssus", -10 }, { "drive", -6 }, { "char", 1 }, { "satmix", 70 }, { "asym", 40 } }),
        band ("b3", { { "mode", 3 }, { "atk", 30 }, { "sus", 0 }, { "satk", 10 }, { "ssus", 25 }, { "speed", 0.8f }, { "drive", -10 }, { "char", 2 }, { "satmix", 60 } }),
        band ("b4", { { "atk", 15 }, { "sus", -30 }, { "satk", 15 }, { "ssus", -30 }, { "speed", 0.6f }, { "trim", 0.5f }, { "drive", -14 }, { "char", 3 }, { "blend", 1 }, { "satmix", 40 } }),
    });
    const Overrides kickSnap = join ({
        Overrides { { ids::crossover1, 90 }, { ids::crossover2, 700 } },
        band ("b1", { { "atk", 55 }, { "sus", -35 }, { "speed", 1.3f }, { "drive", 0 }, { "char", 2 }, { "asym", 30 } }),
        band ("b2", { { "atk", 40 }, { "sus", -25 }, { "drive", -8 } }),
        band ("b3", { { "atk", 20 } }),
    });
    const Overrides fatSnare = join ({
        Overrides { { ids::crossover2, 900 }, { ids::crossover3, 5000 } },
        band ("b2", { { "atk", 30 }, { "sus", 45 }, { "drive", 2 }, { "char", 1 }, { "asym", 50 } }),
        band ("b3", { { "atk", 45 }, { "sus", 20 }, { "drive", -4 }, { "char", 0 } }),
    });
    const Overrides roomTamer = join ({
        band ("b1", { { "sus", -40 } }),
        band ("b2", { { "sus", -50 }, { "drive", -10 } }),
        band ("b3", { { "sus", -45 }, { "mode", 2 } }),
        band ("b4", { { "sus", -35 }, { "mode", 2 } }),
    });
    const Overrides gentleColour = join ({
        band ("b1", { { "drive", -4 }, { "char", 0 }, { "asym", 15 }, { "atk", 10 } }),
        band ("b2", { { "drive", -6 }, { "char", 1 }, { "asym", 35 } }),
        band ("b3", { { "drive", -8 }, { "char", 0 }, { "atk", 10 } }),
        band ("b4", { { "drive", -12 }, { "char", 3 }, { "blend", 1 }, { "satmix", 35 } }),
    });
    const Overrides openTransients = join ({
        Overrides { { ids::mix, 70 }, { ids::lookahead, 1.5f } },
        band ("b1", { { "atk", 12 } }),
        band ("b2", { { "atk", 8 } }),
        band ("b3", { { "atk", 15 }, { "mode", 1 } }),
        band ("b4", { { "atk", 12 }, { "sus", -8 }, { "drive", -14 }, { "char", 3 }, { "satmix", 25 } }),
    });

    factory = {
        { "Punch & Glue", "Drums", fromOverrides (punchAndGlue) },
        { "Kick Snap", "Drums", fromOverrides (kickSnap) },
        { "Fat Snare", "Drums", fromOverrides (fatSnare) },
        { "Room Tamer", "Drums", fromOverrides (roomTamer) },
        { "Gentle Colour", "Mix Bus", fromOverrides (gentleColour) },
        { "Open Transients", "Master", fromOverrides (openTransients) },
        { "Init", "Utility", fromOverrides ({}) },
    };

    base = capture();
    if (! apvts.state.hasProperty (presetNameProp))
        setCurrent ("Init", "Utility", false, base);
}

PresetManager::Snapshot PresetManager::capture() const
{
    Snapshot s;
    s.reserve (params.size());
    for (auto* p : params)
        s.push_back (p->convertFrom0to1 (p->getValue()));
    return s;
}

void PresetManager::apply (const Snapshot& values)
{
    jassert (values.size() == params.size());
    for (size_t i = 0; i < params.size() && i < values.size(); ++i)
    {
        auto* p = params[i];
        const auto normalised = p->convertTo0to1 (values[i]);
        if (std::abs (normalised - p->getValue()) < 1.0e-6f)
            continue;
        p->beginChangeGesture();
        p->setValueNotifyingHost (normalised);
        p->endChangeGesture();
    }
}

PresetManager::Snapshot PresetManager::fromOverrides (const Overrides& overrides) const
{
    Snapshot s;
    s.reserve (params.size());
    for (auto* p : params)
        s.push_back (p->convertFrom0to1 (p->getDefaultValue()));

    for (const auto& [id, value] : overrides)
    {
        bool found = false;
        for (size_t i = 0; i < params.size(); ++i)
            if (params[i]->getParameterID() == id)
            {
                s[i] = value;
                found = true;
            }
        juce::ignoreUnused (found);
        jassert (found || juce::String (id) == "drv_character");  // a typo in a factory preset
    }
    return s;
}

std::vector<PresetManager::Preset> PresetManager::getPresets() const
{
    std::vector<Preset> list;
    for (const auto& f : factory)
        list.push_back ({ f.name, f.group, false, {} });

    auto files = getUserDirectory().findChildFiles (juce::File::findFiles, false, juce::String ("*") + fileExtension);
    std::sort (files.begin(), files.end(), [] (const juce::File& a, const juce::File& b)
               { return a.getFileNameWithoutExtension().compareNatural (b.getFileNameWithoutExtension()) < 0; });
    for (const auto& file : files)
        list.push_back ({ file.getFileNameWithoutExtension(), "User", true, file });
    return list;
}

void PresetManager::load (const Preset& preset)
{
    if (preset.user)
    {
        if (auto values = readFile (preset.file))
        {
            apply (*values);
            setCurrent (preset.name, "User", true, *values);
        }
        return;
    }

    for (const auto& f : factory)
        if (f.name == preset.name)
        {
            apply (f.values);
            setCurrent (f.name, f.group, false, f.values);
            return;
        }
}

void PresetManager::step (int delta)
{
    const auto list = getPresets();
    if (list.empty())
        return;

    int index = 0;
    for (size_t i = 0; i < list.size(); ++i)
        if (list[i].name == getCurrentName() && list[i].group == getCurrentGroup())
            index = static_cast<int> (i);

    const auto size = static_cast<int> (list.size());
    load (list[static_cast<size_t> (((index + delta) % size + size) % size)]);
}

bool PresetManager::saveUser (const juce::String& rawName)
{
    const auto name = juce::File::createLegalFileName (rawName.trim());
    if (name.isEmpty())
        return false;

    auto dir = getUserDirectory();
    if (! dir.createDirectory())
        return false;

    juce::XmlElement xml ("SpectraTransmorphiqPreset");
    xml.setAttribute ("name", name);
    xml.setAttribute ("version", 1);
    const auto values = capture();
    for (size_t i = 0; i < params.size(); ++i)
    {
        auto* e = xml.createNewChildElement ("PARAM");
        e->setAttribute ("id", params[i]->getParameterID());
        e->setAttribute ("value", values[i]);
    }

    if (! xml.writeTo (dir.getChildFile (name + fileExtension)))
        return false;

    setCurrent (name, "User", true, values);
    return true;
}

bool PresetManager::deleteUser (const Preset& preset)
{
    if (! preset.user || ! preset.file.deleteFile())
        return false;
    if (currentUser && getCurrentName() == preset.name)
        setCurrent (preset.name, "User", false, base);  // keep the settings, drop the link to the file
    return true;
}

std::optional<PresetManager::Snapshot> PresetManager::readFile (const juce::File& file) const
{
    auto xml = juce::XmlDocument::parse (file);
    if (xml == nullptr || ! xml->hasTagName ("SpectraTransmorphiqPreset"))
        return std::nullopt;

    // Start from the defaults, so a preset saved before a parameter existed still loads.
    auto values = fromOverrides ({});
    for (auto* e : xml->getChildWithTagNameIterator ("PARAM"))
    {
        const auto id = e->getStringAttribute ("id");
        for (size_t i = 0; i < params.size(); ++i)
            if (params[i]->getParameterID() == id)
                values[i] = params[i]->getNormalisableRange().snapToLegalValue (static_cast<float> (e->getDoubleAttribute ("value")));
    }

    return values;
}

void PresetManager::setCurrent (const juce::String& name, const juce::String& group, bool user, const Snapshot& newBase)
{
    base = newBase;
    currentUser = user;
    apvts.state.setProperty (presetNameProp, name, nullptr);
    apvts.state.setProperty (presetGroupProp, group, nullptr);
    apvts.state.setProperty (presetUserProp, user, nullptr);
}

juce::String PresetManager::getCurrentName() const  { return apvts.state.getProperty (presetNameProp, "Init").toString(); }
juce::String PresetManager::getCurrentGroup() const { return apvts.state.getProperty (presetGroupProp, "Utility").toString(); }

bool PresetManager::isModified() const
{
    const auto now = capture();
    if (now.size() != base.size())
        return true;
    for (size_t i = 0; i < now.size(); ++i)
        if (std::abs (now[i] - base[i]) > 1.0e-4f * juce::jmax (1.0f, std::abs (base[i])))
            return true;
    return false;
}

void PresetManager::switchToSlot (int slot)
{
    slot = juce::jlimit (0, 1, slot);
    if (slot == activeSlot)
        return;

    const Slot current { capture(), base, getCurrentName(), getCurrentGroup(), currentUser };
    slots[static_cast<size_t> (activeSlot)] = current;
    auto& target = slots[static_cast<size_t> (slot)];
    if (! target.has_value())
        target = current;

    activeSlot = slot;
    apply (target->values);
    setCurrent (target->name, target->group, target->user, target->base);
}

void PresetManager::copyActiveToOther()
{
    slots[static_cast<size_t> (1 - activeSlot)] = Slot { capture(), base, getCurrentName(), getCurrentGroup(), currentUser };
}

juce::File PresetManager::getUserDirectory()
{
    return juce::File::getSpecialLocation (juce::File::userApplicationDataDirectory)
#if JUCE_MAC
        .getChildFile ("Application Support")
#endif
        .getChildFile ("SPECTRA").getChildFile ("SPECTRA TRANSMORPHIQ").getChildFile ("Presets");
}

} // namespace tmq
