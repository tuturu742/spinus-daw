#include "PartSounds.h"

#include "PresetPreviews.h"
#include "ProgramFolder.h"
#include "engine/EngineAdapter.h"
#include "model/Model.h"

#include <algorithm>
#include <map>

namespace spinus::parts
{

namespace
{
juce::var object (std::initializer_list<std::pair<const char*, juce::var>> items)
{
    auto* o = new juce::DynamicObject();
    for (auto& [key, value] : items)
        o->setProperty (key, value);
    return juce::var (o);
}
} // namespace

//==============================================================================
const juce::StringArray& songRoles()
{
    static const juce::StringArray roles { "drums",           "percussion",   "bass",        "sub",    "rhythm-guitar",
                                           "acoustic-guitar", "clean-guitar", "lead-guitar", "chords", "piano",
                                           "organ",           "pad",          "strings",     "choir",  "brass",
                                           "woodwinds",       "arp",          "vocals",      "lead",   "counter",
                                           "riser",           "impact" };
    return roles;
}

juce::String roleName (const juce::String& role)
{
    static const std::map<juce::String, juce::String> names {
        { "drums", "Drums" },
        { "percussion", "Percussion" },
        { "bass", "Bass" },
        { "sub", "Sub bass" },
        { "rhythm-guitar", "Rhythm guitar" },
        { "acoustic-guitar", "Acoustic guitar" },
        { "clean-guitar", "Clean guitar (picked)" },
        { "lead-guitar", "Lead guitar" },
        { "chords", "Synth chords" },
        { "piano", "Piano / keys" },
        { "organ", "Organ" },
        { "pad", "Pad" },
        { "strings", "Strings" },
        { "choir", "Choir / vocal pad" },
        { "brass", "Brass" },
        { "woodwinds", "Woodwinds" },
        { "arp", "Arpeggio" },
        { "vocals", "Vocals (an instrument for the voice)" },
        { "lead", "Lead melody" },
        { "counter", "Counter-melody" },
        { "riser", "Riser (effect)" },
        { "impact", "Impacts (effect)" },
    };
    const auto found = names.find (role);
    return found != names.end() ? found->second : role;
}

juce::var deviceJsonOf (const SoundSource& source)
{
    if (source.stockType.isNotEmpty())
        return object ({ { "kind", "stock" }, { "stockType", source.stockType } });
    return object ({ { "kind", "plugin" },
                     { "plugin", object ({ { "format", source.format },
                                           { "name", source.pluginName.isNotEmpty() ? source.pluginName : source.name },
                                           { "fileOrIdentifier", toPortablePluginPath (source.file) },
                                           { "uniqueId", source.uniqueId } }) } });
}

//==============================================================================
juce::var instrumentRequest (const SoundSource& source)
{
    return object ({ { "format", source.format },
                     { "file", source.file },
                     { "name", source.pluginName.isNotEmpty() ? source.pluginName : source.name },
                     { "uniqueId", source.uniqueId },
                     { "stockType", source.stockType } });
}

namespace
{
juce::String helperProblem (const SoundIndexer::Run& run, const juce::String& what)
{
    return run.exitCode == -1 ? juce::String ("Spinus's helper program is missing.")
           : run.hung         ? "It stopped answering while " + what + "; it was stopped."
                              : "It crashed while " + what + " (in Spinus's helper: Spinus carries on).";
}
} // namespace

juce::Array<juce::var> renderInHelper (const SoundIndexer::Options& options, const SoundSource& source,
                                       const juce::Array<juce::var>& items, const std::function<bool()>& shouldStop,
                                       juce::String& problem)
{
    juce::Array<juce::var> rendered;
    auto request = instrumentRequest (source);
    request.getDynamicObject()->setProperty ("mode", "render");
    request.getDynamicObject()->setProperty ("items", items);
    const auto run = SoundIndexer::runHelper (
        options, request, source.hostLibraries,
        [&] (const juce::var& line)
        {
            if (line["rendered"].isObject())
                rendered.add (line["rendered"]);
            if (line.hasProperty ("error"))
                problem = line["error"].toString();
        },
        shouldStop);
    if (! run.finished && problem.isEmpty())
        problem = shouldStop && shouldStop() ? juce::String ("Stopped.") : helperProblem (run, "playing");
    return rendered;
}

std::optional<std::array<InstrumentProfiles::Key, 128>>
probeInHelper (const SoundIndexer::Options& options, const SoundSource& source, const juce::String& preset,
               const juce::File& presetState, int enterKey, const std::function<bool()>& shouldStop,
               const std::function<void (int, int)>& progress, juce::String& problem, int* octaves)
{
    auto request = instrumentRequest (source);
    auto* o = request.getDynamicObject();
    o->setProperty ("mode", "probe");
    o->setProperty ("preset", preset);
    if (presetState != juce::File())
        o->setProperty ("state", presetState.getFullPathName());
    o->setProperty ("enterKey", enterKey);
    std::optional<std::array<InstrumentProfiles::Key, 128>> found;
    const auto run = SoundIndexer::runHelper (
        options, request, source.hostLibraries,
        [&] (const juce::var& line)
        {
            if (const auto& p = line["probing"]; p.isObject() && progress)
                progress ((int)p["done"], (int)p["total"]);
            if (line.hasProperty ("error"))
                problem = line["error"].toString();
            if (const auto& r = line["probed"]; r.isObject())
            {
                if (octaves != nullptr)
                    *octaves = juce::jlimit (-3, 3, (int)r["octaves"]);
                if (r.hasProperty ("problem"))
                    problem = r["problem"].toString();
                else if (const auto heard = InstrumentProfiles::fromVar (
                             object ({ { "modes", juce::Array<juce::var> { object ({ { "keys", r["keys"] } }) } } })))
                    found = heard->modes.front().keys;
            }
        },
        shouldStop);
    if (! run.finished && problem.isEmpty())
        problem = shouldStop && shouldStop() ? juce::String ("Stopped.") : helperProblem (run, "listening to its keys");
    if (! run.finished)
        found.reset();
    return found;
}

std::optional<std::array<InstrumentProfiles::Key, 128>>
keyNamesInHelper (const SoundIndexer::Options& options, const SoundSource& source, const juce::String& preset,
                  const juce::File& presetState, const std::function<bool()>& shouldStop, juce::String& problem)
{
    auto request = instrumentRequest (source);
    auto* o = request.getDynamicObject();
    o->setProperty ("mode", "keynames");
    o->setProperty ("preset", preset);
    if (presetState != juce::File())
        o->setProperty ("state", presetState.getFullPathName());
    std::optional<std::array<InstrumentProfiles::Key, 128>> found;
    const auto run = SoundIndexer::runHelper (
        options, request, source.hostLibraries,
        [&] (const juce::var& line)
        {
            if (line.hasProperty ("error"))
                problem = line["error"].toString();
            if (const auto& r = line["keyNames"]; r.isObject())
            {
                found.emplace();
                if (const auto reported = InstrumentProfiles::fromVar (
                        object ({ { "modes", juce::Array<juce::var> { object ({ { "keys", r["keys"] } }) } } })))
                    found = reported->modes.front().keys;
            }
        },
        shouldStop);
    if (! run.finished && problem.isEmpty())
        problem =
            shouldStop && shouldStop() ? juce::String ("Stopped.") : helperProblem (run, "being asked for its keys");
    if (! run.finished)
        found.reset();
    return found;
}

juce::Result loadChoice (Session& session, model::ChannelId channel, const Choice& c)
{
    if (c.state != juce::File())
    {
        // A sound the user saved: the plugin's state as they set it up, put in place as a state preset.
        InstrumentPreset saved;
        saved.kind = InstrumentPreset::Kind::state;
        saved.file = c.state;
        saved.id = c.preset;
        saved.name = c.name;
        return ! c.state.loadFileAsData (saved.state) || saved.state.isEmpty()
                   ? juce::Result::fail ("your saved sound " + c.name + " is gone.")
                   : loadInstrumentPreset (session, channel, saved);
    }
    if (c.preset.isEmpty() || (c.source.stockType == "spinus.3x-osc" && c.preset.startsWith ("program:")))
        return juce::Result::ok();
    // As closest preset loads one: through the plugin's own way of loading presets.
    const auto* project = session.getProject().findChannel (channel);
    const auto device = project != nullptr ? project->instrument : std::nullopt;
    auto* plugin =
        device ? dynamic_cast<tracktion::ExternalPlugin*> (session.getAdapter().getDevicePlugin (device->id)) : nullptr;
    auto* instance = plugin != nullptr ? plugin->getAudioPluginInstance() : nullptr;
    if (instance == nullptr || ! device)
        return juce::Result::fail (c.source.name + " is not loaded.");
    const auto presets = InstrumentPresets::find (*instance, *device);
    const auto found =
        std::find_if (presets.begin(), presets.end(), [&] (const InstrumentPreset& p) { return p.id == c.preset; });
    return found == presets.end() ? juce::Result::fail (c.source.name + " no longer has " + c.name + ".")
                                  : loadInstrumentPreset (session, channel, *found);
}

} // namespace spinus::parts
