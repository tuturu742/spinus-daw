#include "Wingfret.h"

#include <mutex>

namespace spinus::wingfret
{
namespace
{
// Index scans and the message thread can encounter a plugin at the same time.
struct Libraries
{
    std::mutex mutex;
    std::map<juce::String, juce::String> names;
};
Libraries& libraries()
{
    static Libraries data;
    return data;
}
} // namespace

void rememberLibrary (const model::Device::PluginRef& plugin, const juce::String& library)
{
    if (plugin.manufacturer != "Wingfret" || (plugin.format != "CLAP" && plugin.format != "VST3"))
        return;
    if (plugin.name != "Wingfret Guitars" && plugin.name != "Wingfret Bass")
        return;
    auto& data = libraries();
    const std::lock_guard lock (data.mutex);
    data.names.emplace (library, plugin.name == "Wingfret Guitars" ? "wingfret-guitars" : "wingfret-bass");
}

juce::String profileKey (const juce::String& library)
{
    if (! library.startsWith ("plugin-"))
        return {};
    auto& data = libraries();
    const std::lock_guard lock (data.mutex);
    const auto found = data.names.find (library);
    return found == data.names.end() ? juce::String() : found->second;
}

Settings readSettings (juce::AudioPluginInstance& instance)
{
    // Instrument, input mode and switch settings are non-automatable. Read the actual
    // plugin parameters, including those absent from the automation menu.
    Settings settings;
    for (auto* parameter : instance.getParameters())
    {
        const auto name = parameter->getName (64);
        if (name == "Instrument")
            settings.instrument = parameter->getCurrentValueAsText().trim();
        else if (name == "Input Mode")
            settings.input = parameter->getCurrentValueAsText().trim();
        else if (name == "Capo")
            settings.capo = juce::roundToInt (parameter->getValue() * 12.0f);
        else if (name == "Keyswitches")
            settings.switches = parameter->getValue() >= 0.5f;
        else if (name == "Keyswitch Base Key")
            settings.base = juce::roundToInt (parameter->getValue() * 114.0f);
        else if (name == "Strummer")
            settings.strumming = parameter->getValue() > 0.0f;
    }
    return settings;
}

void select (InstrumentProfiles::Profile& profile, const Settings& settings)
{
    using Job = InstrumentProfiles::Job;
    const auto find = [&] (const juce::String& name)
    {
        return std::find_if (profile.modes.begin(), profile.modes.end(),
                             [&] (const auto& m) { return m.name == name; });
    };
    const auto model = find (settings.instrument);
    const auto strummer = find ("Strummer");
    if (model == profile.modes.end() || strummer == profile.modes.end() || model == strummer)
        return;

    // The exported maps use base zero and no capo. A real switch takes precedence even
    // inside the neck (notably older Noctule projects saved with base 24).
    auto active = *model;
    const auto range = active.playable();
    if (! range)
        return;
    active.keys.fill ({ Job::unused, {}, InstrumentProfiles::Source::bundled });
    const auto low = range->lowest() + juce::jlimit (0, 12, settings.capo);
    active.setKeys (low, range->highest(), { Job::plays, {}, InstrumentProfiles::Source::bundled });
    const bool strum = settings.input == "Keyboard" && settings.strumming;
    const bool switches = settings.switches && settings.input != "MIDI Guitar";
    if (switches)
    {
        const auto base = (size_t)juce::jlimit (0, 114, settings.base);
        for (size_t i = 0; i < (strum ? 14u : 10u); ++i)
            active.keys[base + i] = strummer->keys[i];
    }
    active.enter = {};
    if (strum)
    {
        active.name += " Strummer";
        active.howToPlay += "\n" + strummer->howToPlay;
    }
    const auto controls =
        switches ? "switches start at MIDI " + juce::String (settings.base) : juce::String ("switches off");
    active.howToPlay =
        settings.input + ", capo " + juce::String (settings.capo) + ", " + controls + ". " + active.howToPlay;
    profile.modes.clear();
    profile.modes.push_back (std::move (active));
}
} // namespace spinus::wingfret
