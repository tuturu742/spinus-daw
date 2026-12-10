#include "AgentCommandLine.h"

#include "MixMeasure.h"

#include "commands/CommandRegistry.h"
#include "dsp/drums/DrumMachineProcessor.h"
#include "dsp/drums/StarterPack.h"
#include "dsp/loudness/LoudnessEngine.h"
#include "dsp/sampler/SamplerProcessor.h"
#include "dsp/ParameterText.h"
#include "dsp/threeosc/ThreeOscPresets.h"
#include "engine/EngineAdapter.h"
#include "engine/Exporter.h"
#include "engine/ParameterIds.h"
#include "model/ModelJson.h"
#include "model/Tempo.h"
#include "model/StockDevices.h"
#include "plugins/sandbox/SandboxPluginFormat.h"
#include "session/InstrumentBanks.h"
#include "session/InstrumentPresets.h"
#include "session/EffectProfiles.h"
#include "session/InstrumentProfiles.h"
#include "session/PluginPresets.h"
#include "session/Session.h"
#include "session/SongChecks.h"
#include "session/SoundPitch.h"
#include "session/SoundIndex.h"

#include <tracktion_engine/tracktion_engine.h>

#include <map>
#include <optional>
#include <set>

namespace spinus::cli
{

namespace
{
namespace te = tracktion;

juce::var object (std::initializer_list<std::pair<const char*, juce::var>> properties)
{
    auto* o = new juce::DynamicObject();
    for (auto& [name, value] : properties)
        o->setProperty (name, value);
    return juce::var (o);
}

juce::String line (const juce::var& v) { return juce::JSON::toString (v, true); }

void settle (int ms) { juce::MessageManager::getInstance()->runDispatchLoopUntil (ms); }

const char* const noteNames[] = { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B" };

/** FL's note names, as the Piano Roll shows them: MIDI 60 is C5. */
juce::String noteName (int pitch) { return juce::String (noteNames[pitch % 12]) + juce::String (pitch / 12); }

/** A relative file in the script's folder, if it is there; otherwise the text as given. */
juce::String resolvePath (const juce::String& path, const juce::File& folder)
{
    if (path.isEmpty() || juce::File::isAbsolutePath (path) || folder == juce::File())
        return path;
    const auto file = folder.getChildFile (path);
    return file.exists() ? file.getFullPathName() : path;
}

/** The parameters that name files: an audio clip's (commands), and the actions' kits and samples. */
juce::var resolvePaths (const juce::var& params, const juce::File& folder)
{
    auto* o = params.getDynamicObject();
    if (o == nullptr)
        return params;
    for (const auto* key : { "file", "kit" })
        if (o->hasProperty (key) && o->getProperty (key).isString())
        {
            const auto given = o->getProperty (key).toString();
            if (juce::String (key) == "kit" && ! given.endsWithIgnoreCase (dsp::DrumMachineProcessor::kitExtension))
                continue; // a factory kit, by name
            o->setProperty (key, resolvePath (given, folder));
        }
    if (auto* files = o->getProperty ("files").getArray())
    {
        juce::Array<juce::var> resolved;
        for (auto& f : *files)
            resolved.add (resolvePath (f.toString(), folder));
        o->setProperty ("files", resolved);
    }
    return params;
}

/** The instance a device plays through, once the engine has made it (a moment after its command); without `wait`,
    only if it is made already. */
juce::AudioPluginInstance* instanceOf (Session& session, model::DeviceId device, bool wait = true)
{
    for (int i = 0; i < (wait ? 100 : 1); ++i)
    {
        session.getEdit().dispatchPendingUpdatesSynchronously();
        if (auto* external = dynamic_cast<te::ExternalPlugin*> (session.getAdapter().getDevicePlugin (device)))
            if (auto* instance = external->getAudioPluginInstance())
                return instance;
        if (wait)
            settle (20);
    }
    return nullptr;
}

juce::Result loadKit (Session& session, const juce::var& params, bool wait)
{
    const auto device = model::DeviceId { (uint32_t)(int)params["device"] };
    const auto kit = params["kit"].toString();
    auto* drums = dynamic_cast<dsp::DrumMachineProcessor*> (instanceOf (session, device, wait));
    if (drums == nullptr)
        return juce::Result::fail ("device " + params["device"].toString() + " is not a Drum Machine");
    if (kit.equalsIgnoreCase ("Spinus Synth Kit"))
    {
        drums->loadSynthKit();
        return juce::Result::ok();
    }
    if (kit.endsWithIgnoreCase (dsp::DrumMachineProcessor::kitExtension))
        return drums->loadKit (juce::File (kit));
    const auto pack = dsp::starter::findPack();
    juce::StringArray names { "Spinus Synth Kit" };
    for (auto& k : dsp::starter::readKits (pack))
    {
        if (k.name.equalsIgnoreCase (kit))
            return drums->loadFactoryKit (k, pack);
        names.add (k.name);
    }
    return juce::Result::fail ("no kit \"" + kit + "\"; the kits are " + names.joinIntoString (", ") +
                               ", or a .spinuskit file");
}

juce::Result loadSamples (Session& session, const juce::var& params, bool wait)
{
    const auto device = model::DeviceId { (uint32_t)(int)params["device"] };
    juce::Array<juce::File> files;
    if (auto* list = params["files"].getArray())
        for (auto& f : *list)
            files.add (juce::File (f.toString()));
    else if (params["file"].isString())
        files.add (juce::File (params["file"].toString()));
    if (files.isEmpty())
        return juce::Result::fail ("'files' must list audio files");
    for (auto& f : files)
        if (! f.existsAsFile())
            return juce::Result::fail ("no file " + f.getFullPathName());

    auto* instance = instanceOf (session, device, wait);
    if (auto* sampler = dynamic_cast<dsp::SamplerProcessor*> (instance))
        return sampler->loadFiles (files, ! params.hasProperty ("replace") || (bool)params["replace"]);
    if (auto* drums = dynamic_cast<dsp::DrumMachineProcessor*> (instance))
    {
        const int pad = params.hasProperty ("pad") ? (int)params["pad"] : 1;
        if (pad < 1 || pad + files.size() - 1 > dsp::DrumMachineProcessor::numPads)
            return juce::Result::fail ("'pad' must be 1 to 16 (one file per pad from there)");
        for (int i = 0; i < files.size(); ++i)
            if (auto r = drums->loadPadFile (pad - 1 + i, files[i]); r.failed())
                return r;
        return juce::Result::ok();
    }
    return juce::Result::fail ("device " + params["device"].toString() + " is not a Sampler or a Drum Machine");
}

juce::String keyName (const model::Key& key)
{
    return juce::String (noteNames[((key.tonic % 12) + 12) % 12]) + " " + key.scale;
}

/** Automation points given as `text` ("-6 dB", "30% L", "1.2 kHz") instead of `value`, read for the clip's
    target as the control shows it (Session::parseTargetValue). The params as they were when nothing needs it. */
juce::var readPointTexts (Session& session, const juce::String& command, const juce::var& params, juce::String& error)
{
    if (command != "clip.addAutomation" && command != "clip.setPoints" && command != "pattern.setAutomation")
        return params;
    const auto* points = params["points"].getArray();
    if (points == nullptr)
        return params;
    bool any = false;
    for (auto& point : *points)
        any = any || point.hasProperty ("text");
    if (! any)
        return params;

    model::ParameterTarget target;
    if (command == "clip.addAutomation" || command == "pattern.setAutomation")
    {
        if (auto e = model::targetFromJson (params["target"], target); e.isNotEmpty())
            return params; // the command says what is wrong with it
    }
    else
    {
        const auto* clip = session.getProject().findClip (model::ClipId { (uint32_t)(int)params["clip"] });
        const auto* automation = clip != nullptr ? std::get_if<model::AutomationClip> (&clip->content) : nullptr;
        if (automation == nullptr)
            return params;
        target = automation->target;
    }

    // A pan as "30% L", "20% R", "C" (or "-30" to "30", left negative): 0 is left, 0.5 the middle, 1 right.
    const auto readPan = [] (const juce::String& text) -> std::optional<float>
    {
        const auto t = text.trim().toUpperCase();
        if (t == "C" || t == "CENTER" || t == "CENTRE" || t == "0" || t == "0%")
            return 0.5f;
        if (! t.containsAnyOf ("0123456789"))
            return std::nullopt;
        auto amount = t.retainCharacters ("0123456789.").getFloatValue();
        if (t.endsWith ("L") || t.startsWith ("-"))
            amount = -amount;
        else if (! t.endsWith ("R") && ! t.startsWith ("+"))
            return std::nullopt; // "30%": which side?
        return juce::jlimit (0.0f, 1.0f, 0.5f + amount / 200.0f);
    };
    const bool pan = target.kind == model::ParameterTarget::Kind::channelPan ||
                     target.kind == model::ParameterTarget::Kind::insertPan;

    auto copy = juce::JSON::parse (juce::JSON::toString (params));
    for (auto& point : *copy["points"].getArray())
        if (auto* o = point.getDynamicObject(); o != nullptr && o->hasProperty ("text"))
        {
            const auto text = o->getProperty ("text").toString();
            const auto value = pan ? readPan (text) : session.parseTargetValue (target, text);
            if (! value)
            {
                juce::StringArray shown;
                for (auto v : { 0.0f, 0.5f, 1.0f })
                    shown.add ("\"" + session.describeTargetValue (target, v) + "\" at " + juce::String (v));
                error = "cannot read point text \"" + text + "\" for " + session.describeTarget (target) +
                        " (it shows " + shown.joinIntoString (", ") + "; or give 'value' from 0 to 1)";
                return params;
            }
            o->removeProperty ("text");
            o->setProperty ("value", *value);
        }
    return copy;
}

} // namespace

juce::var readStepTexts (Session& session, const juce::var& steps, juce::String& error)
{
    const auto* list = steps.getArray();
    if (list == nullptr)
        return steps;
    juce::Array<juce::var> out;
    for (auto& step : *list)
    {
        const auto key = step.hasProperty ("params") ? "params" : "parameters";
        const auto read = readPointTexts (session, step["command"].toString(), step[key], error);
        if (read == step[key])
        {
            out.add (step);
            continue;
        }
        auto copy = step.clone();
        if (auto* o = copy.getDynamicObject())
            o->setProperty (key, read);
        out.add (copy);
    }
    return out;
}

namespace
{
juce::var deviceSummary (const model::Device& d)
{
    return object ({ { "device", (int)d.id.value },
                     { "type", d.kind == model::Device::Kind::stock ? d.stockType : "plugin" },
                     { "name", model::getDeviceDisplayName (d) },
                     { "bypassed", d.bypassed } });
}
} // namespace

//==============================================================================
juce::var resolveReferences (const juce::var& value, const std::map<juce::String, juce::var>& results,
                             juce::String& error)
{
    if (value.isString())
    {
        // Only "$name" or "$name.field" (letters, digits, '_' and '-') is a reference; other text stays as it is.
        const auto text = value.toString();
        const auto label = text.substring (1).upToFirstOccurrenceOf (".", false, false);
        const auto field = text.fromFirstOccurrenceOf (".", false, false);
        const auto plain = [] (const juce::String& s, bool mayBeEmpty)
        {
            return (mayBeEmpty || s.isNotEmpty()) &&
                   s.containsOnly ("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-");
        };
        if (! text.startsWithChar ('$') || ! plain (label, false) || ! plain (field, ! text.containsChar ('.')))
            return value;
        const auto found = results.find (label);
        if (found == results.end() || (field.isNotEmpty() && ! found->second.hasProperty (field)))
        {
            if (error.isEmpty())
                error = "the reference " + text + " names no earlier result";
            return value;
        }
        return field.isEmpty() ? found->second : found->second[juce::Identifier (field)];
    }
    if (auto* array = value.getArray())
    {
        juce::Array<juce::var> copy;
        for (auto& item : *array)
            copy.add (resolveReferences (item, results, error));
        return copy;
    }
    if (auto* o = value.getDynamicObject())
    {
        auto* copy = new juce::DynamicObject();
        for (auto& property : o->getProperties())
            copy->setProperty (property.name, resolveReferences (property.value, results, error));
        return juce::var (copy);
    }
    return value;
}

juce::StringArray DeviceProblemNews::take (const Session& session)
{
    juce::StringArray news;
    std::set<juce::String> now;
    for (const auto& [id, problem] : session.getDeviceProblems())
    {
        const auto line = "device " + juce::String (id.value) + ": " + problem;
        now.insert (line);
        if (! told.contains (line))
            news.add (line);
    }
    told = std::move (now); // one that went away and comes back is news again
    return news;
}

int runSteps (Session& session, const juce::var& steps, const RunOptions& options, const Say& say)
{
    // A script runs: nobody is taken to be at the screen to answer a plugin's own window.
    const plugins::sandbox::ScopedUnattended unattended;
    DeviceProblemNews problems;
    problems.take (session); // what the project came with is not this script's
    // A plugin that stopped answering (or could not be loaded) in this step: said with the step, also when the
    // step itself went through (a channel is added with its instrument missing).
    const auto withProblems = [&] (juce::var& report)
    {
        if (const auto news = problems.take (session); ! news.isEmpty())
            report.getDynamicObject()->setProperty ("problems", juce::var (news));
    };
    const auto* list = steps.getArray();
    if (list == nullptr)
    {
        say (line (object ({ { "ok", false }, { "error", "the script must be a JSON list of steps" } })));
        return 1;
    }
    std::map<juce::String, juce::var> results;
    bool failed = false;
    for (int i = 0; i < list->size(); ++i)
    {
        const auto& step = list->getReference (i);
        const auto command = step["command"].toString(), action = step["action"].toString();
        auto report = object ({ { "step", i + 1 } });
        report.getDynamicObject()->setProperty (action.isNotEmpty() ? "action" : "command",
                                                action.isNotEmpty() ? action : command);
        const auto fail = [&] (const juce::String& error)
        {
            report.getDynamicObject()->setProperty ("ok", false);
            report.getDynamicObject()->setProperty ("error", error);
            withProblems (report);
            say (line (report));
            failed = true;
        };

        juce::String error;
        auto params =
            resolveReferences (step.hasProperty ("params") ? step["params"] : step["parameters"], results, error);
        if (error.isNotEmpty())
        {
            fail (error);
            if (! options.keepGoing)
                break;
            continue;
        }
        if (params.isVoid())
            params = juce::var (new juce::DynamicObject());
        params = resolvePaths (juce::JSON::parse (juce::JSON::toString (params)), options.scriptFolder);

        juce::var result;
        if (action.isNotEmpty())
        {
            const auto done = loadSounds (session, action, params, true);
            if (done.failed())
                error = done.getErrorMessage();
            result = object ({ { "device", params["device"] } });
        }
        else if (command.isEmpty())
            error = "a step needs \"command\" (or \"action\")";
        else if (params = readPointTexts (session, command, params, error); error.isNotEmpty())
        {
        }
        else if (auto made = commands::CommandRegistry::get().create (command, params, error))
        {
            auto* raw = made.get();
            if (const auto done = session.getHistory().perform (std::move (made)); done.failed())
                error = done.getErrorMessage();
            else
                result = raw->getResult();
        }
        if (error.isNotEmpty())
        {
            fail (error);
            if (! options.keepGoing)
                break;
            continue;
        }

        results[juce::String (i + 1)] = result;
        if (const auto label = step["as"].toString(); label.isNotEmpty())
            results[label] = result;
        report.getDynamicObject()->setProperty ("ok", true);
        report.getDynamicObject()->setProperty ("result", result);
        // A preset can make an instrument play away from its keys: said with the step, so the part is written
        // where it will sound.
        if (command == "device.loadPreset")
            if (const auto sound = soundAfterPreset (session, (int)params["device"]); ! sound.isVoid())
                report.getDynamicObject()->setProperty ("sound", sound);
        withProblems (report);
        say (line (report));
        if ((i + 1) % 50 == 0)
            settle (1);
    }
    session.getEdit().dispatchPendingUpdatesSynchronously();
    settle (50);
    return failed ? 2 : 0;
}

juce::Result loadSounds (Session& session, const juce::String& action, const juce::var& params, bool wait)
{
    if (action == "loadKit")
        return loadKit (session, params, wait);
    if (action == "loadSamples")
        return loadSamples (session, params, wait);
    return juce::Result::fail ("unknown action \"" + action + "\" (loadKit or loadSamples)");
}

juce::StringArray kitNames()
{
    juce::StringArray names { "Spinus Synth Kit" };
    for (auto& k : dsp::starter::readKits (dsp::starter::findPack()))
        names.add (k.name);
    return names;
}

//==============================================================================
std::set<juce::String> stemsChannelsPlay (const model::Project& project)
{
    std::set<juce::String> stems;
    for (const auto& channel : project.channels)
        for (const auto& insert : project.mixer.inserts)
            if (insert.id == channel.targetInsert)
                stems.insert (juce::File::createLegalFileName (insert.name));
    return stems;
}

juce::var soundAfterPreset (Session& session, int device, const juce::File& profilesFolder)
{
    for (const auto& channel : session.getProject().channels)
        if (channel.instrument && (int)channel.instrument->id.value == device)
        {
            InstrumentProfiles profiles (profilesFolder != juce::File() ? profilesFolder
                                                                        : SoundIndex::getDefaultFolder());
            profiles.load();
            // The engine puts the preset in place first: the sound heard is the one the song now plays.
            session.getEdit().dispatchPendingUpdatesSynchronously();
            return soundpitch::forChannel (session, profiles, channel, true);
        }
    return {};
}

juce::var summarize (Session& session, const juce::File& projectFolder, const juce::File& profilesFolder,
                     bool playSounds)
{
    const auto& p = session.getProject();
    const auto barTicks = p.settings.timeSignature.barTicks();
    model::Ticks end = 0;
    juce::Array<juce::var> problems;

    // The channels something plays: a pattern clip (Playlist or launcher) with notes for it, or an audio clip.
    std::set<model::ChannelId> used;
    const auto playedBy = [&] (const auto& content)
    {
        if (const auto* clip = std::get_if<model::PatternClip> (&content))
        {
            if (const auto* pattern = p.findPattern (clip->pattern))
                for (auto& [channel, notes] : pattern->notes)
                    if (! notes.empty())
                        used.insert (channel);
        }
        else if (const auto* audio = std::get_if<model::AudioClip> (&content))
            used.insert (audio->channel);
    };
    for (auto& clip : p.playlist.clips)
        playedBy (clip.content);
    for (auto& clip : p.launcher.clips)
        playedBy (clip.content);

    InstrumentProfiles profiles (profilesFolder != juce::File() ? profilesFolder : SoundIndex::getDefaultFolder());
    profiles.load();
    EffectProfiles effectProfiles (profilesFolder != juce::File() ? profilesFolder : SoundIndex::getDefaultFolder());
    effectProfiles.load();
    juce::Array<juce::var> channels, unused;
    for (auto& c : p.channels)
    {
        auto instrument = c.instrument ? deviceSummary (*c.instrument) : juce::var();
        if (c.instrument)
        {
            auto* plugin = dynamic_cast<te::ExternalPlugin*> (session.getAdapter().getDevicePlugin (c.instrument->id));
            auto* instance = plugin != nullptr ? plugin->getAudioPluginInstance() : nullptr;
            if (auto* drums = dynamic_cast<dsp::DrumMachineProcessor*> (instance))
                instrument.getDynamicObject()->setProperty ("kit", drums->getKitDisplayName());
            if (auto* sampler = dynamic_cast<dsp::SamplerProcessor*> (instance))
                instrument.getDynamicObject()->setProperty ("samples", (int)sampler->getZones().size());
        }
        channels.add (object ({ { "channel", (int)c.id.value },
                                { "name", c.name },
                                { "group", c.group },
                                { "instrument", instrument },
                                { "audioTrack", c.audioTrack },
                                { "insert", (int)c.targetInsert.value },
                                { "volumeDb", c.volumeDb },
                                { "pan", c.pan },
                                { "used", used.count (c.id) > 0 } }));
        if (c.muted)
            channels.getReference (channels.size() - 1).getDynamicObject()->setProperty ("muted", true);
        if (c.solo)
            channels.getReference (channels.size() - 1).getDynamicObject()->setProperty ("solo", true);
        if (c.instrument)
            if (auto keys = instrumentbanks::keysForAgents (profiles, session, c); ! keys.isVoid())
                channels.getReference (channels.size() - 1).getDynamicObject()->setProperty ("keys", keys);
        if (used.count (c.id) == 0)
            unused.add (c.name);
    }
    // Where an instrument may not play what is written; hearing the sounds first, so each channel can say its own.
    juce::Array<juce::var> lookAt;
    for (const auto& finding : songchecks::find (session, profiles, playSounds))
        lookAt.add (finding.text);
    for (int i = 0; i < channels.size(); ++i)
        if (const auto sound = soundpitch::forChannel (session, profiles, p.channels[(size_t)i], false);
            ! sound.isVoid())
            channels.getReference (i).getDynamicObject()->setProperty ("sound", sound);

    juce::Array<juce::var> inserts;
    const auto insertSummary = [&] (const model::Insert& in)
    {
        juce::Array<juce::var> effects, sends, sidechains;
        for (auto& e : in.effects)
        {
            effects.add (deviceSummary (e.device));
            // What a learned effect is good for and what its settings do (Learn this effect).
            if (const auto profile = effectProfiles.get (InstrumentPresets::libraryOf (e.device)))
                if (auto learned = EffectProfiles::describeForAgents (profile.value()); ! learned.isVoid())
                    effects.getReference (effects.size() - 1).getDynamicObject()->setProperty ("learned", learned);
        }
        for (auto& s : in.sends)
            sends.add (object ({ { "to", (int)s.target.value }, { "levelDb", s.levelDb } }));
        for (auto& s : in.sidechainSources)
            sidechains.add ((int)s.value);
        auto summary = object ({ { "insert", (int)in.id.value },
                                 { "name", in.name },
                                 { "volumeDb", in.volumeDb },
                                 { "pan", in.pan },
                                 { "output", (int)in.output.value },
                                 { "effects", effects },
                                 { "sends", sends },
                                 { "sidechainFrom", sidechains } });
        auto* o = summary.getDynamicObject();
        if (in.muted)
            o->setProperty ("muted", true);
        if (in.solo)
            o->setProperty ("solo", true);
        if (! juce::exactlyEqual (in.stereoWidth, 1.0f))
            o->setProperty ("stereoWidth", in.stereoWidth);
        if (in.notesFrom.isValid()) // its effects get this channel's notes (Spinus Tune's Notes from channel)
            o->setProperty ("notesFrom", (int)in.notesFrom.value);
        return summary;
    };
    inserts.add (insertSummary (p.mixer.master));
    for (auto& in : p.mixer.inserts)
        inserts.add (insertSummary (in));

    juce::Array<juce::var> patterns;
    for (auto& pat : p.patterns)
    {
        int notes = 0;
        for (auto& [channel, list] : pat.notes)
            notes += (int)list.size();
        auto summary = object ({ { "pattern", (int)pat.id.value },
                                 { "name", pat.name },
                                 { "bars", (double)pat.length / (double)barTicks },
                                 { "notes", notes } });
        if (pat.swing > 0.0f)
            summary.getDynamicObject()->setProperty ("swing", (double)pat.swing);
        if (pat.timeSignature)
        {
            const auto signature = pat.timeSignature.value_or (model::TimeSignature {});
            summary.getDynamicObject()->setProperty ("timeSignature", juce::String (signature.numerator) + "/" +
                                                                          juce::String (signature.denominator));
        }
        if (! pat.automation.empty())
        {
            // What the pattern automates itself (pattern.setAutomation), wherever it is placed.
            juce::Array<juce::var> automated;
            for (auto& lane : pat.automation)
                automated.add (model::targetToJson (lane.target));
            summary.getDynamicObject()->setProperty ("automation", automated);
        }
        patterns.add (summary);
    }

    // Each lane with its clips, in order (where they are and what they play), so an agent can move them (clip.set).
    std::map<model::LaneId, juce::Array<juce::var>> clipsOn;
    auto sorted = p.playlist.clips;
    std::stable_sort (sorted.begin(), sorted.end(), [] (auto& a, auto& b) { return a.start < b.start; });
    for (auto& clip : sorted)
    {
        auto summary = object ({ { "clip", (int)clip.id.value },
                                 { "bar", 1.0 + (double)clip.start / (double)barTicks },
                                 { "bars", (double)clip.length / (double)barTicks } });
        auto* o = summary.getDynamicObject();
        if (const auto* pattern = std::get_if<model::PatternClip> (&clip.content))
        {
            o->setProperty ("pattern", (int)pattern->pattern.value);
            if (const auto* found = p.findPattern (pattern->pattern))
                o->setProperty ("name", found->name);
        }
        else if (const auto* audio = std::get_if<model::AudioClip> (&clip.content))
        {
            o->setProperty ("audio", audio->file);
            o->setProperty ("channel", (int)audio->channel.value);
        }
        else if (const auto* automation = std::get_if<model::AutomationClip> (&clip.content))
            o->setProperty ("automation", model::targetToJson (automation->target));
        clipsOn[clip.lane].add (summary);
    }

    juce::Array<juce::var> lanes;
    for (auto& lane : p.playlist.lanes)
    {
        lanes.add (object ({ { "lane", (int)lane.id.value },
                             { "name", lane.name },
                             { "muted", lane.muted },
                             { "clips", clipsOn[lane.id] } }));
        if (lane.solo)
            lanes.getReference (lanes.size() - 1).getDynamicObject()->setProperty ("solo", true);
    }

    // The clip launcher's tracks, scenes and clips (read_clip gives a clip's settings).
    juce::var launcher;
    if (! p.launcher.isEmpty())
    {
        juce::Array<juce::var> tracks, scenes, launched;
        for (auto& t : p.launcher.tracks)
            tracks.add (object ({ { "track", (int)t.id.value }, { "name", t.name } }));
        for (auto& scene : p.launcher.scenes)
            scenes.add (object ({ { "scene", (int)scene.id.value }, { "name", scene.name } }));
        for (auto& clip : p.launcher.clips)
        {
            auto summary = object ({ { "clip", (int)clip.id.value },
                                     { "track", (int)clip.track.value },
                                     { "scene", (int)clip.scene.value },
                                     { "bars", (double)clip.length / (double)barTicks },
                                     { "loop", clip.loop } });
            if (const auto* pattern = std::get_if<model::PatternClip> (&clip.content))
                summary.getDynamicObject()->setProperty ("pattern", (int)pattern->pattern.value);
            else if (const auto* audio = std::get_if<model::AudioClip> (&clip.content))
                summary.getDynamicObject()->setProperty ("audio", audio->file);
            launched.add (summary);
        }
        const auto quantize = p.launcher.quantize == model::LaunchQuantize::none   ? "none"
                              : p.launcher.quantize == model::LaunchQuantize::beat ? "beat"
                                                                                   : "bar";
        launcher =
            object ({ { "tracks", tracks }, { "scenes", scenes }, { "clips", launched }, { "quantize", quantize } });
    }

    int patternClips = 0, audioClips = 0, automationClips = 0;
    const auto audioFolder = projectFolder == juce::File() ? juce::File() : projectFolder.getChildFile ("audio");
    for (auto& clip : p.playlist.clips)
    {
        end = std::max (end, clip.start + clip.length);
        if (std::holds_alternative<model::PatternClip> (clip.content))
            ++patternClips;
        else if (const auto* audio = std::get_if<model::AudioClip> (&clip.content))
        {
            ++audioClips;
            const auto file = juce::File::isAbsolutePath (audio->file) ? juce::File (audio->file)
                              : audioFolder != juce::File()            ? audioFolder.getChildFile (audio->file)
                                                                       : juce::File();
            if (! file.existsAsFile())
                problems.add ("audio file missing: " + audio->file + " (clip " + juce::String (clip.id.value) + ")");
        }
        else
            ++automationClips;
    }

    juce::Array<juce::var> markers;
    for (auto& m : p.playlist.markers)
        markers.add (object ({ { "name", m.name }, { "bar", 1.0 + (double)m.at / (double)barTicks } }));

    // A device that stopped answering or working in its own process, waits in a window of its own, or did not
    // answer while it loaded: what happened. Any other missing one: its plugin is not here.
    std::set<model::DeviceId> said;
    for (const auto& [device, problem] : session.getDeviceProblems())
    {
        problems.add ("device " + juce::String (device.value) + ": " + problem);
        said.insert (device);
    }
    for (auto& missing : session.getAdapter().getMissingDevices())
        if (! said.contains (missing))
            problems.add ("device " + juce::String (missing.value) + " does not load here (its plugin is missing)");

    juce::Array<juce::var> tempoChanges;
    for (auto& change : p.settings.tempoChanges)
        tempoChanges.add (object ({ { "bar", 1.0 + (double)change.at / (double)barTicks }, { "bpm", change.bpm } }));

    return object (
        { { "tempoBpm", p.settings.tempoBpm },
          { "tempoChanges", tempoChanges },
          { "timeSignature", juce::String (p.settings.timeSignature.numerator) + "/" +
                                 juce::String (p.settings.timeSignature.denominator) },
          { "key", p.settings.key ? juce::var (keyName (*p.settings.key)) : juce::var() },
          { "bars", (double)end / (double)barTicks },
          { "seconds", model::TempoMap (p.settings).seconds ((double)end) },
          { "channels", channels },
          { "inserts", inserts },
          { "patterns", patterns },
          { "lanes", lanes },
          { "clips",
            object ({ { "pattern", patternClips }, { "audio", audioClips }, { "automation", automationClips } }) },
          { "markers", markers },
          { "launcher", launcher },
          { "unusedChannels", unused }, // channels no clip plays: not a problem, but often a mistake
          // The instruments the user taught Spinus, to choose from first (learned_instruments tells more).
          { "learnedInstruments", instrumentbanks::learnedInShort (profiles, session) },
          // Where an instrument may not be playing what is written: to look at, not errors.
          { "lookAt", lookAt },
          { "problems", problems } });
}

//==============================================================================
juce::StringArray describableTypes (Session& session)
{
    juce::StringArray types;
    for (auto& e : session.getDeviceList().getEntries())
        if (e.origin != plugins::DeviceList::Origin::installed && e.available && e.device.stockType.isNotEmpty())
            types.addIfNotAlreadyThere (e.device.stockType);
    return types;
}

juce::var notInstalled (Session& session)
{
    juce::Array<juce::var> missing;
    juce::StringArray seen;
    for (auto& e : session.getDeviceList().getEntries())
        if (e.origin != plugins::DeviceList::Origin::installed && ! e.available && e.device.stockType.isNotEmpty() &&
            ! seen.contains (e.device.stockType))
        {
            seen.add (e.device.stockType);
            missing.add (
                object ({ { "type", e.device.stockType }, { "name", e.name }, { "instrument", e.instrument } }));
        }
    return object ({ { "notInstalled", missing },
                     { "hint", "Free plugins Spinus can download: in Spinus, Options > Get free plugins. Spinus's own "
                               "effects have no reverb (its delay is spinus.delay); the Dragonfly reverbs and Surge XT "
                               "Effects (chorus, more delays) are among these." } });
}

juce::var describe (Session& session, const juce::String& stockType)
{
    const plugins::DeviceList::Entry* entry = nullptr;
    for (auto& e : session.getDeviceList().getEntries())
        if (e.device.stockType == stockType && e.origin != plugins::DeviceList::Origin::installed)
            entry = &e;
    if (entry == nullptr)
        return object ({ { "type", stockType },
                         { "error", "no such device; --describe all lists them: " +
                                        describableTypes (session).joinIntoString (", ") } });
    if (! entry->available)
        return object ({ { "type", stockType },
                         { "error", entry->name + " is not installed here (Options > Get free plugins)" } });

    // Made for a moment, so its parameters can be read, then undone.
    auto device = object ({ { "kind", "stock" }, { "stockType", stockType } });
    juce::String error;
    auto command = entry->instrument
                       ? commands::CommandRegistry::get().create (
                             "channel.add", object ({ { "name", "Describe" }, { "instrument", device } }), error)
                       : commands::CommandRegistry::get().create (
                             "insert.addEffect", object ({ { "insert", 1 }, { "device", device } }), error);
    if (command == nullptr)
        return object ({ { "type", stockType }, { "error", error } });
    auto* raw = command.get();
    if (const auto done = session.getHistory().perform (std::move (command)); done.failed())
        return object ({ { "type", stockType }, { "error", done.getErrorMessage() } });
    const auto id = model::DeviceId { (uint32_t)(int)raw->getResult()["device"] };
    auto* instance = instanceOf (session, id);

    juce::Array<juce::var> parameters;
    std::optional<engine::ParameterFinder> finder;
    if (instance != nullptr)
    {
        engine::letChangesTakeEffect (*instance); // so a plugin shows its settings as it starts (named, with values)
        finder.emplace (*instance);
    }
    for (auto& [pid, name] : session.getDeviceParameters (id))
    {
        model::ParameterTarget target;
        target.kind = model::ParameterTarget::Kind::deviceParameter;
        target.device = id;
        target.parameterId = pid;
        auto* values = new juce::DynamicObject();
        for (const auto at : { 0.0f, 0.25f, 0.5f, 0.75f, 1.0f })
            values->setProperty (juce::String (at, 2), session.describeTargetValue (target, at));
        auto parameter = object ({ { "id", pid }, { "name", name }, { "at", juce::var (values) } });
        // A choice or switch: every value by name, as device.setParameters' text takes it.
        if (auto* p = finder ? finder->find (pid) : nullptr)
            if (const auto choices = dsp::param::choicesOf (*p); ! choices.isEmpty())
            {
                juce::Array<juce::var> names;
                for (auto& c : choices)
                    names.add (c);
                parameter.getDynamicObject()->setProperty ("choices", names);
            }
        parameters.add (parameter);
    }

    auto result = object ({ { "type", stockType },
                            { "name", entry->name },
                            { "maker", entry->maker },
                            { "instrument", entry->instrument },
                            { "parameters", parameters } });
    auto* out = result.getDynamicObject();

    if (stockType == "spinus.3x-osc")
    {
        juce::Array<juce::var> presets;
        for (auto& preset : dsp::threeOscPresets::all())
            presets.add (object (
                { { "name", preset.name }, { "category", preset.category }, { "description", preset.description } }));
        out->setProperty ("presets", presets);
        out->setProperty ("loadPreset", "{\"command\": \"device.loadPreset\", \"params\": {\"device\": <id>, "
                                        "\"preset\": \"Reese Bass\"}}");
    }
    if (auto* drums = dynamic_cast<dsp::DrumMachineProcessor*> (instance))
    {
        juce::Array<juce::var> pads;
        int number = 1;
        for (auto& pad : drums->getPads())
            pads.add (object ({ { "pad", number++ },
                                { "note", pad.note },
                                { "noteName", noteName (pad.note) },
                                { "name", pad.name },
                                { "chokeGroup", pad.chokeGroup } }));
        out->setProperty ("pads", pads);
        juce::Array<juce::var> kits;
        kits.add (object ({ { "name", "Spinus Synth Kit" }, { "description", "Built-in electronic drums" } }));
        for (auto& kit : dsp::starter::readKits (dsp::starter::findPack()))
            kits.add (object ({ { "name", kit.name }, { "description", kit.description } }));
        out->setProperty ("kits", kits);
        out->setProperty ("loadKit", "{\"action\": \"loadKit\", \"params\": {\"device\": <id>, \"kit\": \"Magpie\"}}");
    }
    if (dynamic_cast<dsp::SamplerProcessor*> (instance) != nullptr)
        out->setProperty ("loadSamples", "{\"action\": \"loadSamples\", \"params\": {\"device\": <id>, "
                                         "\"files\": [\"Piano C4.wav\"]}}");
    session.getHistory().undo();
    session.getEdit().dispatchPendingUpdatesSynchronously();
    return result;
}

//==============================================================================
juce::var presets (Session& session, int device, const juce::String& find)
{
    std::vector<model::Device> devices;
    const auto& project = session.getProject();
    for (const auto& c : project.channels)
        if (c.instrument)
            devices.push_back (*c.instrument);
    for (const auto* insert : { &project.mixer.master })
        for (const auto& slot : insert->effects)
            devices.push_back (slot.device);
    for (const auto& insert : project.mixer.inserts)
        for (const auto& slot : insert.effects)
            devices.push_back (slot.device);

    const auto words = juce::StringArray::fromTokens (find.toLowerCase(), true);
    const auto wanted = [&words] (const juce::String& name, const juce::String& category)
    {
        const auto text = (name + " " + category).toLowerCase();
        for (const auto& w : words)
            if (! text.contains (w))
                return false;
        return true;
    };
    juce::Array<juce::var> out;
    for (const auto& d : devices)
    {
        if (device > 0 && (int)d.id.value != device)
            continue;
        // Spinus's own devices have none, but 3x Osc (its built-in presets); the others are plugins.
        const bool threeOsc = d.kind == model::Device::Kind::stock && d.stockType == "spinus.3x-osc";
        if (d.kind == model::Device::Kind::stock && d.stockType.startsWith ("spinus.") && ! threeOsc)
        {
            // Asked for by its id: say why there are none, rather than nothing (which reads as no such device).
            if (device > 0)
            {
                auto note = model::getDeviceDisplayName (d) +
                            " is one of Spinus's own devices: it has no presets device.loadPreset loads. Change its "
                            "settings with device.setParameters (spinus --describe " +
                            d.stockType + " lists them).";
                if (d.stockType == "spinus.drum-machine")
                    note << " Its kits (" << kitNames().joinIntoString (", ")
                         << ", or a .spinuskit file) load in its window, with the live interface's load_sounds or "
                            "spinus --run's loadKit action.";
                if (d.stockType == "spinus.sampler")
                    note << " Its samples load in its window, with the live interface's load_sounds or spinus "
                            "--run's loadSamples action.";
                out.add (object ({ { "device", (int)d.id.value },
                                   { "name", model::getDeviceDisplayName (d) },
                                   { "presets", juce::Array<juce::var>() },
                                   { "note", note } }));
            }
            continue;
        }
        juce::Array<juce::var> list;
        juce::String problem;
        if (threeOsc)
        {
            for (auto& p : dsp::threeOscPresets::all())
                if (wanted (p.name, {}))
                    list.add (object ({ { "name", p.name } }));
        }
        else
            for (const auto& p : pluginPresets::find (session, d, problem))
                if (wanted (p.name, p.category))
                    list.add (p.category.isNotEmpty() ? object ({ { "name", p.name }, { "category", p.category } })
                                                      : object ({ { "name", p.name } }));
        if (list.isEmpty() && problem.isEmpty() && device <= 0)
            continue;
        auto entry = object (
            { { "device", (int)d.id.value }, { "name", model::getDeviceDisplayName (d) }, { "presets", list } });
        if (problem.isNotEmpty())
            entry.getDynamicObject()->setProperty ("problem", problem);
        out.add (entry);
    }
    return out;
}

//==============================================================================
juce::var measureFile (const juce::File& file)
{
    const auto measured = mixmeasure::measure ({ file });
    if (! measured.ok)
        return object ({ { "file", file.getFullPathName() } });
    // The file first, as it always was; then its loudness, how long it sounds, its range, width and tone.
    auto out = object ({ { "file", file.getFullPathName() } });
    const auto told = mixmeasure::toVar (measured);
    for (const auto& p : told.getDynamicObject()->getProperties())
        out.getDynamicObject()->setProperty (p.name, p.value);
    return out;
}

int render (Session& session, const juce::File& audioFolder, const juce::File& out, const juce::File& stems,
            double tailSeconds, const Say& say, bool loop)
{
    const auto extension = out.getFileExtension().toLowerCase();
    engine::ExportSettings settings;
    settings.format = extension == ".flac"   ? engine::ExportSettings::Format::flac
                      : extension == ".opus" ? engine::ExportSettings::Format::opus
                      : extension == ".mp3"  ? engine::ExportSettings::Format::mp3
                                             : engine::ExportSettings::Format::wav24;
    const bool encoded = engine::ExportJob::isEncodedFormat (settings.format);
    const auto failed = [&] (const juce::String& error)
    {
        say (line (object ({ { "ok", false }, { "error", error } })));
        return 1;
    };

    // One render for the mix and its stems, as WAV into a scratch folder; then each file is encoded (or
    // moved) to where it goes: the mix to `out`, the stems straight into `stems` as "NN <insert>.<ext>".
    const auto scratch = juce::File::getSpecialLocation (juce::File::tempDirectory)
                             .getChildFile ("spinus-render-" + juce::Uuid().toString());
    struct Cleanup
    {
        juce::File folder;
        ~Cleanup() { folder.deleteRecursively(); }
    } cleanup { scratch };
    scratch.createDirectory();
    const auto mixWav = scratch.getChildFile ("Mix.wav");

    auto wavSettings = settings;
    wavSettings.format = engine::ExportSettings::Format::wav24;
    wavSettings.stems = stems != juce::File();
    wavSettings.tailSeconds = tailSeconds;
    if (loop) // as long as the song, the ring-out mixed into the start
        wavSettings.ending = engine::ExportSettings::Ending::loop;
    wavSettings.audioFolder = audioFolder;
    std::optional<engine::ExportJob::Result> result;
    auto job = session.createExportJob (mixWav, wavSettings, [&] (const engine::ExportJob::Result& r) { result = r; });
    if (job == nullptr)
        return failed ("nothing to export");
    job->start();
    while (! result)
        settle (20);
    job = nullptr;
    if (! result->ok)
        return failed (result->error);

    const auto place = [&] (const juce::File& wav, const juce::File& target) -> juce::String
    {
        target.getParentDirectory().createDirectory();
        if (! encoded && settings.format == engine::ExportSettings::Format::wav24)
            return target.deleteFile() && wav.moveFileTo (target) ? juce::String()
                                                                  : "could not write " + target.getFullPathName();
        return engine::ExportJob::encodeFile (wav, target, settings, session.getProject().settings);
    };

    // An encoded file's peaks can be about 1 dB above the render's: both are reported.
    const auto unencodedPeak = encoded ? measureFile (mixWav)["truePeakDb"] : juce::var();
    if (const auto e = place (mixWav, out); e.isNotEmpty())
        return failed (e);
    auto mixReport = measureFile (out);
    if (encoded)
        mixReport.getDynamicObject()->setProperty ("unencodedTruePeakDb", unencodedPeak);
    auto report = object ({ { "ok", true }, { "mix", mixReport } });
    if (result->warning.isNotEmpty()) // made, but a plugin crashed and is missing from it
        report.getDynamicObject()->setProperty ("warning", result->warning);

    if (stems != juce::File())
    {
        juce::Array<juce::var> files;
        const auto played = stemsChannelsPlay (session.getProject());
        std::vector<mixmeasure::TunedPart> tuned;
        for (size_t i = 1; i < result->files.size(); ++i) // the mix first, then the stems
        {
            const auto& wav = result->files[i];
            // Its tuning from the render itself, before it is encoded.
            const auto tuning = mixmeasure::tuning (wav);
            const auto name = wav.getFileNameWithoutExtension().fromFirstOccurrenceOf (" ", false, false);
            tuned.push_back ({ name, tuning, played.contains (name) });
            const auto target = stems.getChildFile (wav.getFileNameWithoutExtension() + extension);
            if (const auto e = place (wav, target); e.isNotEmpty())
                return failed (e);
            auto measured = measureFile (target);
            if (tuning.measured)
                measured.getDynamicObject()->setProperty ("tuningCents", std::round (tuning.cents * 10.0) / 10.0);
            files.add (measured);
        }
        report.getDynamicObject()->setProperty ("stems", files);
        if (const auto apart = mixmeasure::tuningProblems (tuned); ! apart.isEmpty())
            report.getDynamicObject()->setProperty ("tuning", juce::var (apart));
    }
    say (line (report));
    return 0;
}

//==============================================================================
namespace
{
/** Spinus's options, and whether each takes a value after it. */
const std::map<juce::String, bool>& knownOptions()
{
    static const std::map<juce::String, bool> options {
        { "--help", false },         { "-h", false },
        { "--version", false },      { "--run", true },
        { "--open", true },          { "--save", true },
        { "--keep-going", false },   { "--check", true },
        { "--render", true },        { "--out", true },
        { "--stems", true },         { "--tail", true },
        { "--loop", false },         { "--describe", true },
        { "--commands", false },     { "--self-test", false },
        { "--scan-plugins", false }, { "--no-audio", false },
        { "--snapshot", true },      { "--choose-file", true },
        { "--presets", true },       { "--device", true },
        { "--find", true },          { "--learn", true },
        { "--analyze", true },       { "--download-models", false },
        { "--songs", false },        { "--folder", true },
        { "--song", true },          { "--part", true },
        { "--from", true },          { "--to", true },
        { "--agent-port", true },
    };
    return options;
}
} // namespace

juce::String usage()
{
    return "Spinus DAW, from the command line (no window, no sound card):\n"
           "  spinus [<project.spn or folder>]           Open Spinus (with that project)\n"
           "  spinus --agent-port <1024-65535>           Open Spinus with its live interface for agents on at this\n"
           "                                              port, for this run only (a second Spinus beside yours)\n"
           "  spinus --run <script.json> [--open <project>] [--save <folder>] [--keep-going]\n"
           "                                              Run a script of commands; without --save, a dry run\n"
           "  spinus --check <project>                   What a project holds, and what is missing here\n"
           "  spinus --render <project> --out <file.wav|.flac|.opus|.mp3> [--stems <folder>]\n"
           "                  [--tail <seconds>] [--loop]\n"
           "                                              Render the song (and one file per mixer insert); --loop\n"
           "                                              mixes the ring-out into the start, for music that repeats\n"
           "  spinus --describe <device>|all             A device's settings, choices, presets, pads and kits\n"
           "  spinus --presets <project> [--device <id>] [--find <words>]\n"
           "                                              The presets device.loadPreset can load on its devices\n"
           "  spinus --learn <project> --device <id>     Learn an instrument's keys by ear, and keep what it learns\n"
           "  spinus --analyze <song or folder>... [--download-models]\n"
           "                                              Analyze songs as references (needs AI on), and keep it\n"
           "  spinus --songs [--folder <folder>]         The songs analyzed so far (each with its folder), or\n"
           "                                              those in one of your folders (\"Unsorted\": in none)\n"
           "  spinus --song <name> [--part <part> [--from <seconds>] [--to <seconds>]]\n"
           "                                              What was measured of an analyzed song\n"
           "  spinus --commands                          Every command and its parameters (JSON Schema)\n"
           "  spinus --self-test [<folder>]              Check that Spinus works on this computer\n"
           "  spinus --version                           The version\n"
           "  spinus --help                              This\n"
           "Each option prints JSON lines. The manual's page \"Spinus from the command line\" (command-line.md)\n"
           "explains scripts, with an example song.\n";
}

int agentPortAtStart (const juce::StringArray& args, const juce::String& environment, juce::String& error)
{
    juce::String said, from;
    if (const auto at = args.indexOf ("--agent-port"); at >= 0)
    {
        said = at + 1 < args.size() ? args[at + 1].unquoted().trim() : juce::String();
        from = "--agent-port";
    }
    else if (environment.trim().isNotEmpty())
    {
        said = environment.trim();
        from = "SPINUS_AGENT_PORT";
    }
    if (from.isEmpty())
        return 0;
    const auto port = said.containsOnly ("0123456789") && said.length() <= 5 ? said.getIntValue() : 0;
    if (port < 1024 || port > 65535)
    {
        error =
            from + " needs a port from 1024 to 65535" + (said.isEmpty() ? juce::String() : ", not \"" + said + "\"");
        return 0;
    }
    return port;
}

juce::String unknownOption (const juce::StringArray& args)
{
    const auto& options = knownOptions();
    for (int i = 0; i < args.size(); ++i)
    {
        const auto arg = args[i].unquoted();
        if (arg == "--" || ! (arg.startsWith ("--") || arg == "-h"))
            continue; // a project, or the value of the option before it
        const auto found = options.find (arg);
        if (found == options.end())
            return arg;
        if (found->second)
            ++i; // its value, whatever it looks like
    }
    return {};
}

} // namespace spinus::cli
