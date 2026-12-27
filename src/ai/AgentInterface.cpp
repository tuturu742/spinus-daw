#include "AgentInterface.h"

#include "project/ProjectCompare.h"
#include "project/ProjectFiles.h"
#include "session/AudioImports.h"
#include "session/CheckpointAudio.h"
#include "session/ProjectDocument.h"
#include "session/MixMeasure.h"
#include "session/SongPreparation.h"
#include "session/AnalysisForAgents.h"

#include "ProjectContext.h"
#include "Proposal.h"
#include "commands/CommandRegistry.h"
#include "core/Log.h"
#include "dsp/loudness/LoudnessEngine.h"
#include "dsp/drums/DrumMachineProcessor.h"
#include "dsp/drums/StarterPack.h"
#include "model/ModelJson.h"
#include "model/StockDevices.h"
#include "plugins/PluginCatalog.h"
#include "plugins/sandbox/SandboxPluginFormat.h"
#include "session/AgentCommandLine.h"
#include "session/InstrumentBanks.h"
#include "session/InstrumentLearning.h"
#include "session/InstrumentProfiles.h"
#include "session/InstrumentTeaching.h"
#include "session/PartSounds.h"
#include "session/PluginPresets.h"
#include "session/PresetFolders.h"
#include "session/SongChecks.h"
#include "session/SoundDescriptors.h"
#include "session/SoundIndex.h"
#include "model/Tempo.h"
#include "session/MelodyMatch.h"
#include "session/Session.h"

#include <SpinusVersion.h>

#include <juce_audio_formats/juce_audio_formats.h>

#include <array>
#include <cstdio>
#include <map>
#include <random>

#if ! JUCE_WINDOWS
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace spinus::ai
{
namespace
{
juce::var object (std::initializer_list<std::pair<const char*, juce::var>> properties)
{
    auto* o = new juce::DynamicObject();
    for (auto& [name, value] : properties)
        o->setProperty (name, value);
    return juce::var (o);
}

juce::var schema (std::initializer_list<std::pair<const char*, juce::var>> properties,
                  const juce::StringArray& required = {})
{
    juce::Array<juce::var> names;
    for (auto& r : required)
        names.add (r);
    return object ({ { "type", "object" }, { "properties", object (properties) }, { "required", names } });
}

/** What a tool does to the project, for the agent's client (MCP's tool annotations): it may run one that only
    reads without asking, and ask before one that replaces or removes what is there. */
enum class Does
{
    reads,
    adds,
    replaces,
    plays // playback for the user: the song stays as it is
};

juce::var tool (const juce::String& name, const juce::String& description, const juce::var& inputSchema, Does does)
{
    auto hints = object ({ { "readOnlyHint", does == Does::reads }, { "openWorldHint", false } });
    if (does != Does::reads)
        hints.getDynamicObject()->setProperty ("destructiveHint", does == Does::replaces);
    if (does == Does::plays)
        hints.getDynamicObject()->setProperty ("idempotentHint", true);
    return object (
        { { "name", name }, { "description", description }, { "inputSchema", inputSchema }, { "annotations", hints } });
}

juce::var text (const juce::String& s, bool isError = false)
{
    juce::Array<juce::var> content;
    content.add (object ({ { "type", "text" }, { "text", s } }));
    return object ({ { "content", content }, { "isError", isError } });
}

juce::var rpcResult (const juce::var& id, const juce::var& result)
{
    return object ({ { "jsonrpc", "2.0" }, { "id", id }, { "result", result } });
}

juce::var rpcError (const juce::var& id, int code, const juce::String& message)
{
    return object (
        { { "jsonrpc", "2.0" }, { "id", id }, { "error", object ({ { "code", code }, { "message", message } }) } });
}

/** 128 random bits as 32 hex digits, from the system's secure random source: /dev/urandom, or on Windows
    std::random_device (MSVC's draws on the system's cryptographic generator, RtlGenRandom). */
juce::String newToken()
{
    std::array<unsigned char, 16> bytes {};
    bool got = false;
#if ! JUCE_WINDOWS
    if (auto* urandom = std::fopen ("/dev/urandom", "rb"))
    {
        got = std::fread (bytes.data(), 1, bytes.size(), urandom) == bytes.size();
        std::fclose (urandom);
    }
#endif
    if (! got)
    {
        std::random_device device;
        for (auto& b : bytes)
            b = (unsigned char)(device() & 0xffu);
    }
    return juce::String::toHexString (bytes.data(), (int)bytes.size(), 0);
}

const juce::String newestProtocolVersion = "2025-11-25";

constexpr size_t maxSessions = 8;

/** Ready-made requests the agent's client offers (MCP prompts): each starts the agent on a common job in
    Spinus, with the steps that work well. */
struct Prompt
{
    const char* name;
    const char* title;
    const char* description;
    std::vector<std::pair<const char*, const char*>> arguments; // name, description; the first is required
    const char* text;                                           // {name} is replaced by the argument's value
};

const std::vector<Prompt>& prompts()
{
    static const std::vector<Prompt> all {
        { "start_song",
          "Start a song",
          "Build a song in the project open in Spinus from a description.",
          { { "description", "The song: genre, mood, tempo, instruments, length" } },
          "Make a song in the project open in Spinus: {description}.\n"
          "1. Call song_overview to see what is there already, and learned_instruments for the instruments (and "
          "sample banks) I taught Spinus: use those where they fit the style.\n"
          "2. Set the tempo and key with run_commands (project.setTempo, project.setKey) if the description "
          "gives them.\n"
          "3. Mark the sections (intro, verse, chorus...) with markers (marker.add), in 4- or 8-bar phrases.\n"
          "4. Add the parts with add_part (drums, bass, chords, a lead...), then write each with write_part, "
          "using loop_bars for parts that repeat.\n"
          "5. Call check and fix what matters, then render and look at each section's loudness.\n"
          "6. Tell me what you made, section by section." },
        { "make_beat",
          "Make a beat",
          "Write a drum part for the song open in Spinus.",
          { { "style", "The groove: genre, feel, tempo" }, { "bars", "Where it plays: '1-8' or a section's name" } },
          "Write a drum beat in the song open in Spinus: {style}, in bars {bars}.\n"
          "1. Call song_overview. Use the drum part if there is one; otherwise add one with add_part (the Drum "
          "Machine).\n"
          "2. Write the beat with write_part, using the drums' names for pitch and loop_bars for the loop, with a "
          "fill in the last bar of each section.\n"
          "3. Call check, then tell me what you wrote." },
        { "add_section",
          "Add a section",
          "Add a section (a bridge, a break, a solo...) to the song open in Spinus.",
          { { "section", "What to add, such as 'an 8-bar bridge'" },
            { "where", "Where, such as 'after the second chorus'" } },
          "Add {section} to the song open in Spinus, {where}.\n"
          "1. Call song_overview to find the sections and their bars.\n"
          "2. Make room with insert_bars (it moves everything after it and adds a marker).\n"
          "3. Fill it: copy_bars from a section to vary, or write_part for new parts, and automate a build into "
          "what follows.\n"
          "4. Call check and render, play the new section for me, and tell me what it does." },
        { "check_mix",
          "Check and fix the mix",
          "Measure the mix of the song open in Spinus and fix what is wrong, in small steps.",
          { { "goal", "Optional: a target, such as 'louder', 'clearer bass' or '-10 LUFS'" } },
          "Check the mix of the song open in Spinus. Goal: {goal}.\n"
          "1. Render with stems and call check: note the mix's loudness and true peak, each section's loudness and "
          "each part's.\n"
          "2. Fix one problem at a time (levels, a muddy low end, masking, ducking the bass under the kick), each "
          "as its own change so I can undo it.\n"
          "3. Render again and compare.\n"
          "4. Tell me each change with the numbers before and after." },
        { "shape_a_sound",
          "Shape a sound",
          "Change how one part of the song open in Spinus sounds.",
          { { "part", "The part, by its name" }, { "how", "How it should sound, such as 'pluckier and darker'" } },
          "Make the part \"{part}\" in the song open in Spinus sound {how}.\n"
          "1. Call sound_settings for the part.\n"
          "2. Use shape_sound for the words it knows, or set_sound for a preset or settings by name.\n"
          "3. Add an effect with add_effect if the instrument alone can't do it.\n"
          "4. Tell me which settings changed." },
    };
    return all;
}

juce::var promptList()
{
    juce::Array<juce::var> list;
    for (auto& p : prompts())
    {
        juce::Array<juce::var> arguments;
        for (size_t i = 0; i < p.arguments.size(); ++i)
            arguments.add (object ({ { "name", p.arguments[i].first },
                                     { "description", p.arguments[i].second },
                                     { "required", i == 0 && juce::String (p.name) != "check_mix" } }));
        list.add (object ({ { "name", p.name },
                            { "title", p.title },
                            { "description", p.description },
                            { "arguments", arguments } }));
    }
    return list;
}

/** Said first in a ready-made request while AI is off: its steps name music tools the agent doesn't have. */
const char* const withoutMusicTools =
    "(Spinus's music tools, such as song_overview, write_part, add_part, insert_bars, check and shape_sound, are "
    "off because AI is off in Spinus. Do this with Spinus's own tools instead: song_summary to read the song, "
    "run_commands for changes (command_help gives each command's parameters; list_devices and list_presets find "
    "instruments, effects and presets), render to measure it and play to let me hear it. Or ask me to turn AI on "
    "in Options > AI: the music tools then join your tool list.)\n\n";

/** The prompt's message with the arguments filled in (void for an unknown prompt). */
juce::var promptMessages (const juce::String& name, const juce::var& arguments, bool musicTools)
{
    for (auto& p : prompts())
    {
        if (name != p.name)
            continue;
        juce::String said = juce::String (musicTools ? "" : withoutMusicTools) + p.text;
        for (auto& [argument, _] : p.arguments)
        {
            auto value = arguments[argument].toString().trim();
            if (value.isEmpty())
                value = juce::String (argument) == "goal" ? "a clean, balanced mix" : "as you think best";
            said = said.replace ("{" + juce::String (argument) + "}", value);
        }
        juce::Array<juce::var> messages;
        messages.add (
            object ({ { "role", "user" }, { "content", object ({ { "type", "text" }, { "text", said } }) } }));
        return messages;
    }
    return {};
}

const juce::String conventions =
    "Conventions. The music tools: bars count from 1 ('9-16', or a section's name from the Playlist's markers); "
    "notes are 'step pitch length [velocity]' with steps of a sixteenth from the first bar's start (16 a bar in "
    "4/4); pitches are MIDI numbers or names with C5 = 60 (FL Studio's octaves); velocity is 1-127. Spinus's "
    "commands: times are in ticks, 960 a quarter note, from the song's start at 0; channels, patterns, inserts "
    "and devices are named by the ids song_summary shows. Settings and automation take text in the units the "
    "device shows ('-6 dB', '220 ms', '1.2 kHz', '30% L', a choice by name); a plain number in "
    "device.setParameters' values is 0 to 1 over the setting's whole range. A part's volume is its fader in dB. "
    "run_commands: a step may be labelled with \"as\" (\"bass\") and later steps name its result as "
    "\"$bass.channel\", or by its number from 1 (\"$1.channel\"). load_sounds loads a Drum Machine's kit or a "
    "Sampler's samples. An answer may end with \"Plugin problem:\" lines: a plugin that stopped answering was "
    "switched off, and reload_device starts it again (with ownProcess it moves a plugin into a process of its own, "
    "where one that stops answering cannot freeze Spinus: worth doing for Windows plugins). "
    "To change some of a part's notes (a few bars as power chords, quiet hi-hats removed, an "
    "octave up, quantized, strummed), pattern.editNotes does it on the notes in a range of ticks, pitches or "
    "velocities, keeping the rest, rather than writing the whole part again.";

/** What the agent is told when it connects (MCP's instructions), for the tools it has: the music tools only
    while AI is on. */
juce::String instructionsFor (bool musicTools)
{
    const juce::String common =
        " Each change applies at once as one undo step the user can undo. The user may edit the song while you "
        "work, and open another project: what_changed tells you what they did, and a change of yours is refused "
        "once when they changed the song since you last looked. play lets the user hear a section (you don't hear "
        "it). save_project saves the project (and names an untitled one, in a folder of projects list_projects "
        "shows or a new folder in one); new_project starts an empty one and "
        "open_project opens one of the projects list_projects shows (the Browser's): both only when nothing is "
        "left unsaved. A sung vocal is tuned with Spinus Tune's tools: listen_to_vocal once, vocal_notes to read "
        "its notes (and a melody channel's), match_vocal_to_melody, or clip.setTune for any note by hand. ";
    const juce::String tools =
        musicTools ? "Start with song_overview (or song_summary). Edit with the music tools (write_part, add_part, "
                     "insert_bars, automate, add_effect, send, duck, set_sound, shape_sound) or with run_commands "
                     "(Spinus commands; command_help gives their parameters)." +
                         common +
                         "The overview's 'learnedInstruments' are the instruments the user taught Spinus (and the "
                         "sample banks learned for them): prefer them, and call learned_instruments for how to add "
                         "each and load a bank. search_manual answers how a device, command or feature works; "
                         "reference_style says what analyzed songs share (name them, as list_analyzed_songs does). "
                         "Check your work with check, and render to measure the loudness of the mix, each section "
                         "and each part."
                   : "Start with song_summary. Edit with run_commands (Spinus commands; command_help gives their "
                     "parameters, list_devices and list_presets find instruments, effects and presets; the summary's "
                     "'learnedInstruments' are the instruments the user taught Spinus and the sample banks learned "
                     "for them: prefer them, learned_instruments says how to add each and load a bank)." +
                         common +
                         "Render to measure the loudness of the mix, each section and each part. Spinus's music "
                         "tools (song_overview, write_part, add_part, insert_bars, check, shape_sound and more) are "
                         "off because AI is off in Spinus; when the user turns it on (Options > AI) they join your "
                         "tool list (if your client doesn't show them, it needs to reconnect).";
    return "You are working on the song open in Spinus, a digital audio workstation (FL Studio-like: Channel Rack, "
           "Piano Roll, Playlist of clips, Mixer). " +
           tools + " The user hears the song in Spinus: tell them what you changed.\n\n" + conventions;
}

/** A tool's input property: its type and what it is. */
juce::var property (const char* type, const juce::String& description)
{
    return object ({ { "type", type }, { "description", description } });
}

/** The sections between the Playlist's markers, as the project harness has them: a "Start" before the first
    marker when it isn't at the song's start, and the last one to the song's end in whole bars (at least a bar).
    Ticks; each name with its number among sections of that name ("Chorus" 2). */
struct Section
{
    juce::String name;
    int number = 1; // the second "Chorus" is 2
    model::Ticks start = 0, end = 0;
};

std::vector<Section> sectionsOf (const model::Project& project)
{
    const auto barTicks = juce::jmax ((model::Ticks)1, (model::Ticks)project.settings.timeSignature.barTicks());
    model::Ticks clipsEnd = 0;
    for (auto& clip : project.playlist.clips)
        clipsEnd = std::max (clipsEnd, clip.start + clip.length);
    const auto songEnd = (clipsEnd + barTicks - 1) / barTicks * barTicks;
    auto markers = project.playlist.markers;
    std::stable_sort (markers.begin(), markers.end(), [] (auto& a, auto& b) { return a.at < b.at; });
    std::vector<std::pair<juce::String, model::Ticks>> starts;
    if (! markers.empty() && markers.front().at > 0)
        starts.emplace_back ("Start", 0);
    for (auto& m : markers)
        starts.emplace_back (m.name, m.at);
    std::vector<Section> out;
    std::map<juce::String, int> seen;
    for (size_t i = 0; i < starts.size(); ++i)
    {
        const auto start = starts[i].second;
        const auto end = i + 1 < starts.size() ? starts[i + 1].second : std::max (songEnd, start + barTicks);
        if (end <= start)
            continue;
        const auto number = ++seen[starts[i].first.toLowerCase()];
        out.push_back ({ starts[i].first, number, start, end });
    }
    return out;
}

/** A rendered file's loudness from `from` to `to` seconds (integrated LUFS; -100 when silent). */
double loudnessOf (juce::AudioFormatReader& reader, double from, double to)
{
    dsp::LoudnessEngine meter;
    meter.prepare (reader.sampleRate);
    const int block = juce::jmax (1, (int)std::round (reader.sampleRate / 10.0));
    juce::AudioBuffer<float> buffer ((int)juce::jmin (2u, reader.numChannels), block);
    const auto start = (juce::int64)(from * reader.sampleRate);
    const auto end = juce::jmin (reader.lengthInSamples, (juce::int64)(to * reader.sampleRate));
    for (auto at = start; at < end; at += block)
    {
        const auto n = (int)juce::jmin ((juce::int64)block, end - at);
        buffer.setSize (buffer.getNumChannels(), n, false, false, true);
        reader.read (&buffer, 0, n, at, true, true);
        meter.process (buffer);
    }
    const auto v = meter.getIntegrated();
    return std::isfinite (v) ? std::round (v * 10.0) / 10.0 : -100.0;
}
} // namespace

//==============================================================================
AgentInterface::AgentInterface (Session& s, const juce::File& settingsFolder, Host h, int portForThisRun)
    : juce::Thread ("Spinus agent interface"), session (s),
      settingsFile (settingsFolder.getChildFile ("agent-interface.json")), host (std::move (h)),
      startPort (portForThisRun >= 1024 && portForThisRun <= 65535 ? portForThisRun : 0)
{
    load();
    // Another project opened, or a new one started (the history starts again): only then is everything changed.
    historyListener = session.getHistory().addListener (
        [this] (const commands::ChangeSet& c)
        {
            if (c.everything)
                projectReplaced();
        });
    if (enabled)
        start();
}

AgentInterface::~AgentInterface()
{
    *alive = false;
    stemCopies.clear(); // each stops its thread
    session.getHistory().removeListener (historyListener);
    stop();
}

juce::StringArray AgentInterface::supportedProtocolVersions() { return { newestProtocolVersion, "2025-06-18" }; }

bool AgentInterface::isLocalOrigin (const juce::String& origin)
{
    if (origin.isEmpty())
        return true;
    // scheme://host[:port], the host exactly this computer's own name or address.
    if (! origin.startsWith ("http://") && ! origin.startsWith ("https://"))
        return false;
    const auto rest = origin.fromFirstOccurrenceOf ("://", false, false);
    if (rest.containsAnyOf ("/?#@"))
        return false;
    auto host = rest;
    auto portText = juce::String();
    if (rest.startsWithChar ('['))
    {
        host = rest.upToFirstOccurrenceOf ("]", true, false);
        portText = rest.fromFirstOccurrenceOf ("]", false, false);
    }
    else if (rest.containsChar (':'))
    {
        host = rest.upToFirstOccurrenceOf (":", false, false);
        portText = rest.fromFirstOccurrenceOf (":", true, false);
    }
    if (portText.isNotEmpty() && (! portText.startsWithChar (':') || portText.length() < 2 ||
                                  ! portText.substring (1).containsOnly ("0123456789")))
        return false;
    return host.equalsIgnoreCase ("localhost") || host == "127.0.0.1" || host == "[::1]";
}

bool AgentInterface::decodeChunked (const juce::MemoryBlock& data, juce::MemoryBlock& body, bool& malformed)
{
    malformed = false;
    body.reset();
    const auto* bytes = static_cast<const char*> (data.getData());
    const auto size = data.getSize();
    size_t at = 0;
    for (;;)
    {
        // A chunk: its size in hex (maybe with ";extensions"), CRLF, the bytes, CRLF. Size 0 ends it.
        size_t lineEnd = at;
        while (lineEnd + 1 < size && ! (bytes[lineEnd] == '\r' && bytes[lineEnd + 1] == '\n'))
            ++lineEnd;
        if (lineEnd + 1 >= size)
            return false; // more to come
        const auto line = juce::String (bytes + at, lineEnd - at).upToFirstOccurrenceOf (";", false, false).trim();
        if (line.isEmpty() || ! line.containsOnly ("0123456789abcdefABCDEF") || line.length() > 8)
        {
            malformed = true;
            return false;
        }
        const auto chunk = (size_t)line.getHexValue64();
        at = lineEnd + 2;
        if (chunk == 0)
        {
            // Trailers (ignored), then an empty line.
            for (;;)
            {
                size_t end = at;
                while (end + 1 < size && ! (bytes[end] == '\r' && bytes[end + 1] == '\n'))
                    ++end;
                if (end + 1 >= size)
                    return false;
                const bool empty = end == at;
                at = end + 2;
                if (empty)
                    return true;
            }
        }
        if (size - at < chunk + 2)
            return false;
        if (bytes[at + chunk] != '\r' || bytes[at + chunk + 1] != '\n')
        {
            malformed = true;
            return false;
        }
        body.append (bytes + at, chunk);
        at += chunk + 2;
    }
}

void AgentInterface::load()
{
    const auto json = juce::JSON::parse (settingsFile.loadFileAsString());
    enabled = (bool)json["enabled"];
    port = juce::jlimit (1024, 65535, json.hasProperty ("port") ? (int)json["port"] : defaultPort);
    token = json["token"].toString();
    savedEnabled = enabled;
    savedPort = port;
    if (startPort != 0)
    {
        // For this run only: on, at the port given at start, with the saved token (made now if there is none
        // yet, and saved, so every Spinus on these settings shares it). The file keeps its own port and switch.
        enabled = true;
        port = startPort;
        if (token.isEmpty())
        {
            token = ai::newToken();
            save();
        }
    }
}

void AgentInterface::save() const
{
    settingsFile.getParentDirectory().createDirectory();
    // With a port given at start, what is on and where is this run's alone: the file keeps what it had.
    const auto json = juce::JSON::toString (object ({ { "enabled", startPort != 0 ? savedEnabled : enabled },
                                                      { "port", startPort != 0 ? savedPort : port },
                                                      { "token", token } }));
#if JUCE_WINDOWS
    settingsFile.replaceWithText (json); // the user's own settings folder: other users can't read it
#else
    const auto text = json.toStdString();
    // Only this user may read the token: the file is made readable by the user alone before the token is in it.
    const auto path = settingsFile.getFullPathName().toStdString();
    const int fd = ::open (path.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0600);
    if (fd < 0)
    {
        core::Logs::warning ("agents", "Could not save " + settingsFile.getFullPathName());
        return;
    }
    ::fchmod (fd, 0600); // it may have been there already, readable by others
    size_t written = 0;
    while (written < text.size())
    {
        const auto n = ::write (fd, text.data() + written, text.size() - written);
        if (n <= 0)
            break;
        written += (size_t)n;
    }
    ::close (fd);
#endif
}

void AgentInterface::changed()
{
    if (onChange)
        onChange();
}

void AgentInterface::setEnabled (bool on)
{
    if (on == enabled)
        return;
    enabled = on;
    if (enabled && token.isEmpty())
        token = ai::newToken();
    save();
    if (enabled)
        start();
    else
    {
        stop();
        disconnect();
    }
    changed();
}

void AgentInterface::setPort (int p)
{
    p = juce::jlimit (1024, 65535, p);
    if (p == port || startPort != 0)
        return;
    port = p;
    save();
    if (enabled)
    {
        stop();
        start();
    }
    changed();
}

void AgentInterface::newToken()
{
    token = ai::newToken();
    save();
    disconnect();
    changed();
}

juce::String AgentInterface::setupFor (const juce::String& agent) const
{
    const auto url = "http://127.0.0.1:" + juce::String (port) + "/mcp";
    if (agent == "codex")
        return "[mcp_servers.spinus]\nurl = \"" + url + "\"\nhttp_headers = { Authorization = \"Bearer " + token +
               "\" }";
    if (agent == "cursor")
        return "{\"mcpServers\": {\"spinus\": {\"url\": \"" + url + "\", \"headers\": {\"Authorization\": \"Bearer " +
               token + "\"}}}}";
    // --scope user: for every folder the user runs Claude Code in, not only this one.
    return "claude mcp add --scope user --transport http spinus " + url + " --header \"Authorization: Bearer " + token +
           "\"";
}

juce::String AgentInterface::getAgentName() const
{
    juce::StringArray names;
    for (auto& s : sessions)
        names.addIfNotAlreadyThere (s.name);
    if (names.size() <= 1)
        return names.joinIntoString ("");
    const auto last = names[names.size() - 1];
    names.remove (names.size() - 1);
    return names.joinIntoString (", ") + " and " + last;
}

int AgentInterface::getAgentCount() const
{
    juce::StringArray names;
    for (auto& s : sessions)
        names.addIfNotAlreadyThere (s.name);
    return names.size();
}

AgentInterface::AgentSession* AgentInterface::findSession (const juce::String& id)
{
    for (auto& s : sessions)
        if (id.isNotEmpty() && s.id == id)
            return &s;
    return nullptr;
}

void AgentInterface::endSession (const juce::String& id, const juce::String& why)
{
    std::erase_if (sessions, [&id] (const AgentSession& s) { return s.id == id; });
    ended.emplace_back (id, why);
    if (ended.size() > 32)
        ended.erase (ended.begin());
    if (sessions.empty())
        changes = 0;
}

bool AgentInterface::musicToolsOn() const
{
    return host.musicToolsOn ? host.musicToolsOn() : (bool)host.listHarnessTools;
}

void AgentInterface::disconnect()
{
    if (sessions.empty())
        return;
    std::vector<juce::String> ids;
    ids.reserve (sessions.size());
    for (auto& s : sessions)
        ids.push_back (s.id);
    for (auto& id : ids)
        endSession (id, "the user clicked Disconnect in Spinus");
    changes = 0;
    core::Logs::info ("agents", "The agents were disconnected");
    changed();
}

void AgentInterface::undoAgentChanges()
{
    auto& history = session.getHistory();
    int undone = 0;
    while (history.getUndoDescriptions().size() > undoMark && history.undo())
        ++undone;
    changes = 0;
    core::Logs::info ("agents", "Undid the agent's changes (" + juce::String (undone) + " undo steps)");
    changed();
}

void AgentInterface::projectReplaced()
{
    // Every connected agent is told before its next change; the undo point is the new project's start.
    undoMark = 0;
    changes = 0;
    lastRender = juce::var();
    for (auto& s : sessions)
        s.projectSwitched = true;
    if (sessions.empty())
        return;
    core::Logs::info ("agents", "Another project is open: the connected agents will be told");
    // Not while the project loads (this is called from within it): the top bar shows the count afterwards.
    juce::MessageManager::callAsync (
        [this, stillAlive = alive]
        {
            if (*stillAlive)
                changed();
        });
}

//==============================================================================
// The server: 127.0.0.1 only, one request at a time, each answered on the message thread.

void AgentInterface::start()
{
    std::scoped_lock lock (socketLock);
    listener = std::make_unique<juce::StreamingSocket>();
    if (! listener->createListener (port, "127.0.0.1"))
    {
        listener = nullptr;
        listening = false;
        problem = "Port " + juce::String (port) + " is in use; choose another.";
        core::Logs::warning ("agents", problem);
        return;
    }
    problem = {};
    listening = true;
    core::Logs::info ("agents", "The live interface for coding agents is on, at 127.0.0.1:" + juce::String (port));
    startThread();
}

void AgentInterface::stop()
{
    signalThreadShouldExit();
    {
        std::scoped_lock lock (socketLock);
        if (listener != nullptr)
            listener->close();
    }
    stopThread (5000);
    std::scoped_lock lock (socketLock);
    listener = nullptr;
    listening = false;
}

void AgentInterface::run()
{
    while (! threadShouldExit())
    {
        juce::StreamingSocket* next = nullptr;
        {
            std::scoped_lock lock (socketLock);
            if (listener == nullptr)
                return;
        }
        next = listener->waitForNextConnection();
        if (next == nullptr)
            continue;
        std::unique_ptr<juce::StreamingSocket> client (next);
        serve (*client);
    }
}

void AgentInterface::serve (juce::StreamingSocket& client)
{
    // The request: its line, headers (names lower-cased) and body.
    juce::MemoryBlock data;
    char buffer[8192];
    int headerEnd = -1;
    while (headerEnd < 0 && data.getSize() < 65536 && ! threadShouldExit())
    {
        if (client.waitUntilReady (true, 10000) != 1)
            return;
        const auto n = client.read (buffer, (int)sizeof (buffer), false);
        if (n <= 0)
            return;
        data.append (buffer, (size_t)n);
        headerEnd = data.toString().indexOf ("\r\n\r\n");
    }
    if (headerEnd < 0)
        return;
    const auto all = data.toString();
    auto lines = juce::StringArray::fromLines (all.substring (0, headerEnd));
    const auto method = lines[0].upToFirstOccurrenceOf (" ", false, false);
    const auto path = lines[0].fromFirstOccurrenceOf (" ", false, false).upToFirstOccurrenceOf (" ", false, false);
    juce::StringPairArray headers;
    for (int i = 1; i < lines.size(); ++i)
        headers.set (lines[i].upToFirstOccurrenceOf (":", false, false).trim().toLowerCase(),
                     lines[i].fromFirstOccurrenceOf (":", false, false).trim());
    constexpr int maxBody = 16 * 1024 * 1024;
    const bool chunked = headers["transfer-encoding"].containsIgnoreCase ("chunked");
    const bool hasLength = headers.containsKey ("content-length");
    const auto length = headers["content-length"].getIntValue();
    if (length < 0 || length > maxBody)
        return;
    const auto bodyStart = (size_t)headerEnd + 4;
    juce::MemoryBlock body (data.begin() + juce::jmin (bodyStart, data.getSize()),
                            data.getSize() > bodyStart ? data.getSize() - bodyStart : 0);
    HttpAnswer answer;
    if (chunked)
    {
        // Sent in chunks, without a length: read until the last chunk.
        juce::MemoryBlock raw (body), decoded;
        bool malformed = false;
        while (! decodeChunked (raw, decoded, malformed) && ! malformed && ! threadShouldExit())
        {
            if ((int)raw.getSize() > maxBody || client.waitUntilReady (true, 10000) != 1)
                return;
            const auto n = client.read (buffer, (int)sizeof (buffer), false);
            if (n <= 0)
                return;
            raw.append (buffer, (size_t)n);
        }
        if (malformed)
        {
            answer.status = 400;
            answer.body = juce::JSON::toString (rpcError ({}, -32700, "the chunked body is malformed"));
        }
        body = decoded;
    }
    else
        while ((int)body.getSize() < length && ! threadShouldExit())
        {
            if (client.waitUntilReady (true, 10000) != 1)
                return;
            const auto n =
                client.read (buffer, (int)juce::jmin ((size_t)sizeof (buffer), (size_t)length - body.getSize()), false);
            if (n <= 0)
                return;
            body.append (buffer, (size_t)n);
        }

    const bool readWell = answer.status == 200;
    if (readWell && method == "POST" && ! chunked && ! hasLength)
    {
        answer.status = 411;
        answer.body = juce::JSON::toString (
            rpcError ({}, -32600, "a POST needs a Content-Length header (or Transfer-Encoding: chunked)"));
    }
    else if (readWell && path.upToFirstOccurrenceOf ("?", false, false) != "/mcp")
    {
        answer.status = 404;
        answer.body = "Not found: the MCP endpoint is /mcp";
    }
    else if (readWell)
    {
        // Answered on the message thread (where the project lives); this thread waits.
        struct Pending
        {
            juce::WaitableEvent done;
            HttpAnswer answer;
        };
        auto pending = std::make_shared<Pending>();
        juce::MessageManager::callAsync (
            [this, pending, method, headers, text = body.toString(), stillAlive = alive]
            {
                if (! *stillAlive)
                {
                    pending->done.signal();
                    return;
                }
                handle (method, headers, text,
                        [pending] (const HttpAnswer& a)
                        {
                            pending->answer = a;
                            pending->done.signal();
                        });
            });
        // A render or a slow plugin may take minutes; give up after 15.
        for (int waited = 0; ! pending->done.wait (100); waited += 100)
            if (threadShouldExit() || waited > 15 * 60 * 1000)
                return;
        answer = pending->answer;
    }

    const juce::String reason = answer.status == 200   ? "OK"
                                : answer.status == 202 ? "Accepted"
                                : answer.status == 400 ? "Bad Request"
                                : answer.status == 401 ? "Unauthorized"
                                : answer.status == 403 ? "Forbidden"
                                : answer.status == 404 ? "Not Found"
                                : answer.status == 405 ? "Method Not Allowed"
                                : answer.status == 411 ? "Length Required"
                                                       : "Error";
    const auto bodyText = answer.body.toStdString();
    juce::String response = "HTTP/1.1 " + juce::String (answer.status) + " " + reason + "\r\n";
    if (! answer.headers.containsKey ("Content-Type"))
        answer.headers.set ("Content-Type", "application/json");
    for (auto& key : answer.headers.getAllKeys())
        response << key << ": " << answer.headers[key] << "\r\n";
    response << "Content-Length: " << (int)bodyText.size() << "\r\nConnection: close\r\n\r\n";
    const auto head = response.toStdString();
    client.write (head.data(), (int)head.size());
    if (! bodyText.empty())
        client.write (bodyText.data(), (int)bodyText.size());
}

//==============================================================================
void AgentInterface::handle (const juce::String& method, const juce::StringPairArray& headers, const juce::String& body,
                             const std::function<void (const HttpAnswer&)>& reply)
{
    HttpAnswer answer;
    const auto fail = [&] (int status, const juce::String& why)
    {
        answer.status = status;
        answer.body = juce::JSON::toString (rpcError ({}, -32000, why));
        reply (answer);
    };
    if (! enabled)
        return fail (403, "Spinus's live interface for coding agents is off");
    // A web page can't reach it: only requests from this computer's own programs, never a browser's.
    if (! isLocalOrigin (headers["origin"]))
        return fail (403, "requests from web pages are refused");
    if (headers["authorization"] != "Bearer " + token || token.isEmpty())
        return fail (401, "the token is missing or wrong (Options > AI > Coding agents shows it)");

    const auto& given = headers["mcp-session-id"];
    if (method == "DELETE")
    {
        if (findSession (given) != nullptr)
        {
            endSession (given, "the agent ended it");
            core::Logs::info ("agents", "An agent ended its session");
            changed();
        }
        answer.body = {};
        return reply (answer);
    }
    if (method != "POST")
    {
        answer.status = 405;
        answer.headers.set ("Allow", "POST, DELETE");
        answer.body = {};
        return reply (answer);
    }

    const auto request = juce::JSON::parse (body);
    if (! request.isObject())
    {
        answer.status = 400;
        answer.body =
            juce::JSON::toString (rpcError ({}, request.isArray() ? -32600 : -32700,
                                            request.isArray() ? "batches of requests are not supported" : "not JSON"));
        return reply (answer);
    }
    const auto rpcMethod = request["method"].toString();
    if (rpcMethod != "initialize")
    {
        if (given.isEmpty())
            return fail (400, "no Mcp-Session-Id: initialize first");
        if (auto* s = findSession (given))
            s->lastUsed = ++requests;
        else
        {
            juce::String why = "Spinus doesn't know this session (it may have restarted)";
            for (auto& [id, reason] : ended)
                if (id == given)
                    why = "this session ended: " + reason;
            return fail (404, why + ". Initialize again to go on.");
        }
    }
    if (! request.hasProperty ("id")) // a notification: nothing to answer
    {
        answer.status = 202;
        answer.body = {};
        return reply (answer);
    }

    juce::String newSession;
    if (rpcMethod == "initialize") // answered at once, with the new session's ID
    {
        juce::var result;
        rpc (request, {}, [&result] (const juce::var& r) { result = r; }, newSession);
        answer.body = juce::JSON::toString (result, true);
        if (newSession.isNotEmpty())
            answer.headers.set ("Mcp-Session-Id", newSession);
        return reply (answer);
    }

    // The music tools came or went (AI turned on or off) since the agent's tool list: its client is told first,
    // in an event stream that then carries the answer (when the client takes one: MCP clients do).
    bool toolsChanged = false;
    if (auto* s = findSession (given); s != nullptr && rpcMethod != "tools/list")
    {
        const auto music = musicToolsOn();
        if (s->toolsWithMusic.has_value() && *s->toolsWithMusic != music &&
            headers["accept"].containsIgnoreCase ("text/event-stream"))
        {
            toolsChanged = true;
            s->toolsWithMusic = music;
        }
    }
    rpc (
        request, given,
        [reply, answer, toolsChanged] (const juce::var& result) mutable
        {
            if (toolsChanged)
            {
                const auto notice = object ({ { "jsonrpc", "2.0" }, { "method", "notifications/tools/list_changed" } });
                answer.headers.set ("Content-Type", "text/event-stream");
                answer.headers.set ("Cache-Control", "no-cache");
                answer.body = "event: message\ndata: " + juce::JSON::toString (notice, true) +
                              "\n\nevent: message\ndata: " + juce::JSON::toString (result, true) + "\n\n";
            }
            else
                answer.body = juce::JSON::toString (result, true);
            reply (answer);
        },
        newSession);
}

void AgentInterface::rpc (const juce::var& request, const juce::String& sessionId, const ToolReply& reply,
                          juce::String& newSession)
{
    const auto& id = request["id"];
    const auto method = request["method"].toString();
    const auto& params = request["params"];

    if (method == "initialize")
    {
        // Each initialize is a session of its own (two agents, or one that restarted, don't end each other's);
        // the undo point is kept from when the first of them connected.
        if (sessions.empty())
        {
            undoMark = session.getHistory().getUndoDescriptions().size();
            changes = 0;
            harnessTools = juce::var();
        }
        AgentSession s;
        s.id = juce::Uuid().toString();
        s.name = params["clientInfo"]["name"].toString().trim();
        if (s.name.isEmpty())
            s.name = "An agent";
        s.lastUsed = ++requests;
        markSeen (s);
        sessions.push_back (s);
        newSession = s.id;
        // Clients that quit without ending their session leave it behind: the least used goes past a few.
        if (sessions.size() > maxSessions)
        {
            const auto oldest = std::min_element (sessions.begin(), sessions.end(),
                                                  [] (auto& a, auto& b) { return a.lastUsed < b.lastUsed; });
            endSession (oldest->id,
                        "newer sessions replaced it (Spinus keeps " + juce::String ((int)maxSessions) + ")");
        }
        core::Logs::info ("agents", s.name + " connected");
        changed();
        // The version asked for if Spinus speaks it, else Spinus's newest (the client decides whether it can).
        const auto asked = params["protocolVersion"].toString();
        const auto versions = supportedProtocolVersions();
        const auto music = musicToolsOn();
        reply (rpcResult (
            id, object ({ { "protocolVersion", versions.contains (asked) ? asked : versions[0] },
                          { "capabilities", object ({ { "tools", object ({ { "listChanged", true } }) },
                                                      { "prompts", object ({ { "listChanged", false } }) } }) },
                          { "serverInfo", object ({ { "name", "spinus" }, { "version", versionString } }) },
                          { "instructions", instructionsFor (music) } })));
        return;
    }
    if (method == "ping")
        return reply (rpcResult (id, juce::var (new juce::DynamicObject())));
    if (method == "tools/list")
    {
        auto tools = nativeTools();
        const auto music = musicToolsOn();
        if (auto* s = findSession (sessionId))
            s->toolsWithMusic = music;
        if (! host.listHarnessTools || ! music)
            return reply (rpcResult (id, object ({ { "tools", tools } })));
        auto stillAlive = alive;
        host.listHarnessTools (
            [this, reply, id, tools, stillAlive] (const juce::var& listed, const juce::String& error) mutable
            {
                if (! *stillAlive)
                    return;
                if (error.isEmpty() && listed.isArray())
                {
                    harnessTools = listed;
                    for (auto& t : *listed.getArray())
                        tools.getArray()->add (t);
                }
                reply (rpcResult (id, object ({ { "tools", tools } })));
            });
        return;
    }
    if (method == "prompts/list")
        return reply (rpcResult (id, object ({ { "prompts", promptList() } })));
    if (method == "prompts/get")
    {
        const auto messages = promptMessages (params["name"].toString(), params["arguments"], musicToolsOn());
        if (messages.isVoid())
            return reply (rpcError (id, -32602, "unknown prompt " + params["name"].toString()));
        return reply (rpcResult (id, object ({ { "messages", messages } })));
    }
    if (method == "tools/call")
    {
        const auto& arguments = params["arguments"];
        if (! arguments.isVoid() && ! arguments.isObject())
            return reply (rpcResult (id, text ("Not done: the tool's arguments must be an object", true)));
        callTool (sessionId, params["name"].toString(),
                  arguments.isObject() ? arguments : juce::var (new juce::DynamicObject()),
                  [reply, id] (const juce::var& result) { reply (rpcResult (id, result)); });
        return;
    }
    reply (rpcError (id, -32601, "unknown method " + method));
}

juce::var AgentInterface::nativeTools() const
{
    const auto noInput = schema ({});
    juce::Array<juce::var> deviceTypes { "instrument", "effect" };
    juce::Array<juce::var> tools;
    tools.add (
        tool ("song_summary",
              "The open project as Spinus sees it: tempo, key, length, channels (instruments, kits), mixer "
              "inserts (effects, sends, sidechains), patterns, Playlist lanes with their clips (each clip's id, bar, "
              "length and what it plays; clip.set moves one to another lane), markers, what is "
              "missing on this computer ('problems'), and 'lookAt': where an instrument may not be playing what is "
              "written, in plain words with bars (a sound that plays some semitones or an octave away from its keys "
              "or is tuned off the scale, notes on keys that do not play notes on a learned instrument, two parts a "
              "semitone apart for much of a section, the pitch wheel left bent or bent under a chord). A channel "
              "whose sound was listened to has 'sound' ({measured, semitones, cents, note}); sounds are listened to "
              "when a preset is loaded, by check, and here with 'sounds'.",
              schema ({ { "sounds", property ("boolean", "Also listen to each playing instrument's sound now (a few "
                                                         "keys on a copy nobody hears; a second or two each): "
                                                         "whether it plays away from its keys") } }),
              Does::reads));
    const auto step =
        object ({ { "type", "object" },
                  { "properties",
                    object ({ { "command", property ("string", "A Spinus command's name, such as \"channel.add\" "
                                                               "(command_help lists them)") },
                              { "parameters", property ("object", "The command's parameters (command_help gives them); "
                                                                  "'params' is taken too") },
                              { "as", property ("string", "A label for this step's result, which later steps name as "
                                                          "\"$<label>.<field>\" (\"$bass.channel\")") } }) },
                  { "required", juce::Array<juce::var> { "command" } } });
    tools.add (tool (
        "run_commands",
        "Change the project with Spinus commands, performed in order as one undo step. Each step "
        "{command, parameters}; a parameter can name an earlier step's result as \"$<step>.<field>\" "
        "(\"$1.channel\", steps from 1) or by the step's \"as\" label (\"$bass.channel\"). Automation points may "
        "give 'text' (\"-12 dB\") instead of 'value'. Use command_help for a command's parameters.",
        schema (
            { { "summary", property ("string", "A few words for the undo step (\"Agent: <summary>\")") },
              { "steps",
                object ({ { "type", "array" }, { "description", "The commands, in order" }, { "items", step } }) } },
            { "steps" }),
        Does::replaces));
    tools.add (tool ("list_analyzed_songs",
                     "The songs the user has analyzed in Spinus (the Analyzer, or analyze_song), by name, with what "
                     "was measured of each and the user's folder it is sorted into ('folder': \"Metal/Power\", "
                     "\"\" for Unsorted). Works without Spinus's AI. song_analysis tells what was found; "
                     "analysis_folders lists the folders.",
                     schema ({ { "folder", property ("string", "Only the songs in this folder and its folders "
                                                               "(\"Metal\" includes \"Metal/Power\"), or "
                                                               "\"Unsorted\" for the songs in none") } }),
                     Does::reads));
    tools.add (tool (
        "analysis_folders",
        "The user's folders of analyzed songs, as the Analyzer's Saved analyses shows them: each folder ('/' between "
        "a folder and the folders inside it, \"Metal/Power\") with how many songs are in it and with its folders, "
        "and how many are in none (Unsorted). With 'action' it also makes a folder, renames or moves one (with "
        "what is in it), deletes one (its songs and folders move up a level; no analysis is ever deleted), or "
        "moves songs into one. It never changes the project.",
        schema (
            { { "action", object ({ { "type", "string" },
                                    { "enum", juce::Array<juce::var> { "list", "create", "rename", "delete", "move" } },
                                    { "description", "What to do; leave it out to only list the folders" } }) },
              { "folder", property ("string", "The folder to make, rename or delete, or to move songs into "
                                              "(made when missing; \"Unsorted\" takes them out of folders)") },
              { "to", property ("string", "With rename: the folder's new path (\"Power\" moves "
                                          "\"Metal/Power\" to the top)") },
              { "songs", object ({ { "type", "array" },
                                   { "items", property ("string", "A song's name (or part of it) or its key") },
                                   { "description", "With move: the songs, as song_analysis takes them" } }) } }),
        Does::adds));
    tools.add (tool (
        "song_analysis",
        "What Spinus measured of an analyzed song, to work with it as a reference: tempo and where the bars start, "
        "key, loudness, and (when its style was measured) its sections, chords per bar, drum groove, each "
        "part's range and how busy it is. The exact notes and drum hits only when the user allows it in the "
        "Analyzer (Provide full data through MCP): then ask for one part with `part`.",
        schema (
            { { "song", property ("string", "The song's name (or part of it) or its key from list_analyzed_songs") },
              { "part", property ("string", "One part's exact notes, such as \"bass\", \"htdemucs/vocals\", or "
                                            "\"drums\" for the drum hits (only when the user allows it)") },
              { "from", property ("number", "With part: from this many seconds into the song") },
              { "to", property ("number", "With part: up to this many seconds") } },
            { "song" }),
        Does::reads));
    tools.add (tool (
        "song_stems",
        "The stems Spinus keeps of an analyzed song (its separate parts as audio: drums, bass, vocals...), so a saved "
        "analysis can be used without the song's file, as the user does with Open in Analyzer in Saved analyses: "
        "each way it was split ('separation') with its stems' names, and the song's tempo and first downbeat. With "
        "'copy', the stems of one separation are written into the project's audio folder as WAV files (the project "
        "must be saved; it takes a few seconds) and the answer gives each stem's 'file', to put on a Playlist track "
        "with clip.addAudio ('offset': the first downbeat in ticks at the project's tempo, so bar 1 is the song's "
        "first bar). Copying doesn't change the song. The notes found in the stems are song_analysis's `part`. "
        "Works without Spinus's AI.",
        schema (
            { { "song", property ("string", "The song's name (or part of it) or its key from list_analyzed_songs") },
              { "copy", property ("boolean", "Write the stems into the project's audio folder and give their files") },
              { "separation", property ("string", "With copy, when the song was split in more than one way: the "
                                                  "separation as listed, or how many stems it has (\"4\", \"6\")") } },
            { "song" }),
        Does::adds));
    tools.add (tool (
        "analyze_song",
        "Analyze a song (an audio file) as a reference, as the user does in the Analyzer: its "
        "tempo and bars, key, loudness, stems, notes, sections, chords per bar and drum groove, kept with the "
        "user's analyzed songs. It runs in the background on the user's computer and takes minutes (a song analyzed "
        "before is ready at once): this answers at once with the songs being analyzed. Ask analysis_progress until "
        "the song is done, then read it with song_analysis. Needs Spinus's AI on. The file must be in the project's "
        "folder or the user's sample folders. It doesn't change the project.",
        schema ({ { "file", property ("string", "The audio file: a full path, or one inside the project's folder") } },
                { "file" }),
        Does::adds));
    tools.add (tool ("analysis_progress",
                     "How the songs given to analyze_song are getting on: waiting, analyzing (with the step and how "
                     "far it is), done, or failed with the problem.",
                     noInput, Does::reads));
    tools.add (tool ("command_help", "A Spinus command's parameters (JSON Schema), or the list of commands.",
                     schema ({ { "command", property ("string", "The command's name; leave it out for the list") } }),
                     Does::reads));
    tools.add (tool (
        "list_devices",
        "Instruments and effects that can be added (Spinus's own, the free plugins, installed plugins), "
        "by words in their names, each with the device object channel.add and insert.addEffect take.",
        schema ({ { "query", property ("string", "Words in the device's name or maker (all of them); leave it out "
                                                 "for every device") },
                  { "type", object ({ { "type", "string" },
                                      { "enum", deviceTypes },
                                      { "description", "Only instruments or only effects" } }) } }),
        Does::reads));
    tools.add (tool (
        "problem_plugins",
        "The plugin files installed on this computer that Spinus could not load when it scanned for plugins, as the "
        "Browser's Problem plugins lists them: each with its name, format, file, why in plain words ('reason') and "
        "the full message ('details'). Scans skip them until their file changes (a plugin rebuilt or updated is "
        "tried again by itself). 'retry' tries one again now (its 'file' as listed) or \"all\", as the Browser's "
        "Try again does: it starts a plugin scan in the background and answers at once; ask again (without retry) "
        "until 'scanning' is false. A plugin that loads then has left this list and is in list_devices; one that "
        "fails again is listed with its new reason. It doesn't change the song.",
        schema ({ { "retry", property ("string", "A problem plugin's file, as listed, or \"all\"; leave it out to "
                                                 "only read the list") } }),
        Does::adds));
    tools.add (
        tool ("render",
              "Render the song offline and measure it, since you cannot hear it: the mix's loudness (LUFS), true "
              "peak, loudness range ('rangeLu': how far its loud passages are above its quiet ones), width (the "
              "share of its energy at the sides: 0 is mono) and tone (each band's level against the whole, in dB: "
              "sub under 60 Hz, bass to 200, lowMid to 500, mid to 2 kHz, presence to 6 kHz, air above), and each "
              "section's loudness (between the Playlist's markers, and before the first). With stems: the same "
              "for each mixer insert, its 'level' against the mix, 'clashes' (parts strong in the same band), each "
              "stem's 'tuningCents' (how far its pitches are from the scale's notes at A = 440 Hz; none for drums "
              "and noise) and 'tuning' (a part tuned 10 cents or more away from the others, with how to correct "
              "it). "
              "With a reference (an analyzed song): its mix and parts measured the same way, and "
              "'againstReference', where yours differs, in words, the largest differences first. Mix by these "
              "numbers: render, change, render again. Takes as long as the song does to render.",
              schema ({ { "stems", property ("boolean", "Also measure each mixer insert on its own (slower)") },
                        { "reference", property ("string", "An analyzed song to compare the mix with: its name (or "
                                                           "part of it) or its key from list_analyzed_songs") } }),
              Does::reads));
    tools.add (tool (
        "export_audio",
        "Export the song as File > Export does, to a file in the project's folder (the project must be saved): the "
        "whole song, or one pattern, with reverbs and echoes ringing out ('ending' says otherwise: 'loop' for music "
        "that repeats, as in a game); with stems, also a file per mixer insert beside it. Answers with the files "
        "made, when the export is done (it takes as long as rendering the song). "
        "An existing file is replaced only with 'replace'.",
        schema (
            { { "name", property ("string", "The file's name without folders (the song's title when left out); the "
                                            "format's extension is added") },
              { "format", object ({ { "type", "string" },
                                    { "enum", juce::Array<juce::var> { "wav16", "wav24", "wav32", "flac", "mp3", "opus",
                                                                       "aac" } },
                                    { "description", "wav24 when left out; mp3 is 320 kbit/s, aac needs ffmpeg" } }) },
              { "stems", property ("boolean", "Also a file per mixer insert") },
              { "pattern", property ("integer", "Export only this pattern (its id, as song_summary shows it)") },
              { "sampleRate", property ("integer", "44100 or 48000 (the project's when left out)") },
              { "ending",
                object ({ { "type", "string" },
                          { "enum", juce::Array<juce::var> { "ringOut", "cut", "loop" } },
                          { "description",
                            "What the file does where the song ends. ringOut (when left out): it goes on until "
                            "reverbs and echoes have died away, 2 to 15 seconds. cut: it stops exactly at the "
                            "song's end. loop: exactly as long as the song too, with what rings out after the "
                            "end mixed into the start, so the file repeats without a gap or a cut-off reverb "
                            "(wav and flac repeat exactly; mp3, opus and aac add a short silence of their own)" } }) },
              { "replace", property ("boolean", "Replace files already there (false when left out)") } }),
        Does::adds));
    tools.add (
        tool ("list_presets",
              "The presets device.loadPreset can load on a device of the song (an instrument or effect): "
              "3x Osc's, a plugin's own (its programs, the presets it lists, Surge XT's patches) and the "
              "sounds the user saved for it. 'find' keeps those whose name or category has all its words. Spinus's "
              "other devices have no presets: their settings change with device.setParameters.",
              schema ({ { "device", property ("integer", "The device's id, as song_summary shows it") },
                        { "find", property ("string", "Words the preset's name or category must have") } },
                      { "device" }),
              Does::reads));
    tools.add (
        tool ("preset_folders",
              "The folders of a plugin's own preset files that Spinus reads for it, as the Channel Rack's Preset "
              "files does. Many plugins keep their presets as files in a folder no host can list, so Spinus must "
              "be told the folder once; list_presets and device.loadPreset then offer every preset file in it. "
              "With 'device' alone: the folders chosen for that device's plugin. 'add' takes a folder's full path "
              "(the answer says how many preset files it holds; a plugin's own files are usually in a Presets "
              "folder under the user's Documents or beside the plugin); 'remove' stops using one. Kept for the "
              "plugin on this computer, not in the song: it doesn't change the song. Not for Spinus's own devices "
              "or VST2 plugins.",
              schema ({ { "device", property ("integer", "The device's id, as song_summary shows it") },
                        { "add", property ("string", "A folder of the plugin's preset files to use (full path)") },
                        { "remove", property ("string", "A folder to stop using (full path)") } },
                      { "device" }),
              Does::adds));
    tools.add (tool (
        "learned_instruments",
        "The instruments the user taught Spinus (Learn this instrument) that you can add: each with its name, the "
        "'device' to give channel.add (or its name to add_part), its playing modes with what each suits, the "
        "keys that play, how the mode is entered and its named switch keys (articulations such as palm mute: write "
        "one in write_part by its name, as a short note just before the notes it changes), and, for a sample player "
        "whose loaded bank decides its sound and keys (an .sfz player, a "
        "drum kit player), the banks learned for it. A bank with a 'preset' loads by that name: device.loadPreset "
        "on the instrument (or add_part's 'preset'), after which the channel's 'keys' are that bank's. These are "
        "the instruments Spinus knows best: look here before choosing sounds. 'keys': true adds every mode's and "
        "bank's keys in full (every switch key with its rule, chord and pattern keys, drum names); narrow it with "
        "'find' then, and the notes on how to play ('howToPlay', for the instrument and for a mode: techniques, "
        "what the wheels and controllers do, which settings to set), written by the user or by an agent with "
        "teach_instrument; read them before writing for the instrument. Works with Spinus's AI off.",
        schema ({ { "find", property ("string", "Words the instrument's or the bank's name must all have") },
                  { "keys", property ("boolean", "Every mode's and bank's keys in full too") } },
                {}),
        Does::reads));
    tools.add (tool (
        "learn_instrument",
        "Learn an instrument's keys by ear, as its channel's Learn this instrument does with Ask the instrument and "
        "Listen to every key: which keys play notes, which switch articulations or do something else, and the "
        "octave its keys sound in (some basses sound an octave under their keys). Spinus keeps what it learns for "
        "this instrument (the keys the user set stay theirs), and song_summary then shows it under the channel's "
        "'keys'. It takes a minute or two (every key is played in a helper program); it doesn't change the song.",
        schema ({ { "device", property ("integer", "The instrument's device id, as song_summary shows it") } },
                { "device" }),
        Does::adds));
    {
        const auto key = schema (
            { { "from", property ("integer", "The first key, a MIDI key number from 0 to 127") },
              { "to", property ("integer", "The last key (the same key when left out)") },
              { "job", object ({ { "type", "string" },
                                 { "enum", juce::Array<juce::var> { "plays", "switches", "special", "unused" } },
                                 { "description",
                                   "plays: sounds as a note. switches: changes the articulation or the mode instead "
                                   "of sounding. special: another job (a chord key, a strum or pattern key). unused: "
                                   "does nothing" } }) },
              { "what", property ("string", "What the keys do, in a few words (\"palm mute\", a drum's name)") },
              { "how", property ("string", "Their rule, when there is more to say (\"hold it while the notes "
                                           "play; a low velocity mutes more\")") } },
            { "from", "job" });
        const auto mode =
            schema ({ { "name", property ("string", "The mode's name: an existing mode's (whatever the case) to change "
                                                    "it, a new name to add a mode") },
                      { "enter", property ("string", "How to enter it, in words (a button or setting of the plugin)") },
                      { "enterKey", property ("integer", "The key that enters it, if one does (-1: none)") },
                      { "goodFor", property ("string", "Which parts and genres it suits") },
                      { "voices", object ({ { "type", "string" },
                                            { "enum", juce::Array<juce::var> { "chords", "one" } },
                                            { "description", "Whether it plays chords or one note at a time" } }) },
                      { "octaves", property ("integer", "How many octaves from their numbers its keys sound (-1: an "
                                                        "octave lower), -3 to 3") },
                      { "howToPlay", property ("string", "How to play in this mode, in your own words (an empty text "
                                                         "removes the notes)") },
                      { "keys", object ({ { "type", "array" },
                                          { "items", key },
                                          { "description", "What its keys do, as runs of keys; each run replaces what "
                                                           "those keys were" } }) } },
                    { "name" });
        tools.add (tool (
            "teach_instrument",
            "Write down what you worked out of an instrument (from its manual, the preset files it ships with, or "
            "trying it), so that you and other agents can play it well later: learned_instruments and the "
            "channel's 'keys' in song_summary then show it, and the user sees and can edit it in Learn this "
            "instrument. 'howToPlay' is free text over as many lines as it takes, in plain words of your own "
            "(never text copied from a manual): playing techniques, which switch keys to combine and when, what "
            "the pitch wheel, the mod wheel and other MIDI controllers do and their range, which of the plugin's "
            "settings to set (to turn a strummer on), what suits which genre. 'modes' adds playing modes or "
            "changes them, with what their keys do. It is a merge: what you give replaces what was there, what "
            "you leave out stays. The keys the user set stay as they set them (the answer says how many were left "
            "alone). For an instrument whose loaded bank decides its keys, it is the bank this channel plays that "
            "is taught. It doesn't change the song. Works with Spinus's AI off.",
            schema ({ { "device", property ("integer", "The instrument's device id, as song_summary shows it") },
                      { "howToPlay", property ("string", "How to play the instrument and what is possible, in "
                                                         "your own words (an empty text removes the notes)") },
                      { "modes", object ({ { "type", "array" },
                                           { "items", mode },
                                           { "description", "Playing modes to add or change" } }) } },
                    { "device" }),
            Does::adds));
    }
    tools.add (
        tool ("export_instrument_profile",
              "Save what Spinus knows of an instrument (its modes, keys and the notes on how to play it) as a file to "
              "share, as Export... in Learn this instrument does: a .json file another Spinus can import. For an "
              "instrument whose loaded bank decides its keys, it is the profile of the bank this channel plays. It "
              "doesn't change the song.",
              schema ({ { "device", property ("integer", "The instrument's device id, as song_summary shows it") },
                        { "file", property ("string", "Where to write it: a path in the project's folder (or a full "
                                                      "path in it or in the user's sample folders); .json is added "
                                                      "when it has no ending") } },
                      { "device", "file" }),
              Does::adds));
    tools.add (
        tool ("import_instrument_profile",
              "Read an instrument profile file someone exported (Export... in Learn this instrument, or "
              "export_instrument_profile) into what Spinus knows of an instrument, as Import... then Apply and Save "
              "do there: modes it lacks are added, what is empty is filled (how to enter a mode, what it suits, the "
              "notes on how to play), and the file's keys are taken except the keys the user set. For an instrument "
              "whose loaded bank decides its keys, it goes into the profile of the bank this channel plays. It "
              "doesn't change the song.",
              schema ({ { "device", property ("integer", "The instrument's device id, as song_summary shows it") },
                        { "file", property ("string", "The profile file: a path in the project's folder (or a full "
                                                      "path in it or in the user's sample folders)") } },
                      { "device", "file" }),
              Does::adds));
    tools.add (tool ("undo_last", "Undo your last change (only if it is still the newest undo step).", noInput,
                     Does::replaces));
    tools.add (tool ("what_changed",
                     "What the user changed in Spinus since you last looked (connected, song_summary, song_overview "
                     "or this): their undo steps, the steps they undid (yours too), another agent's changes, and "
                     "another project opened. A change of yours is refused once when the song changed since your "
                     "last look, with what changed.",
                     noInput, Does::reads));
    tools.add (
        tool ("play",
              "Play for the user to hear (they listen in Spinus; you don't hear it). The song, in song mode: with "
              "bars it sets the song's loop region to them (looped unless loop is false); without bars, from where "
              "the playhead is. Or one pattern on its own, looped (pattern mode, as the Channel Rack plays it). Or a "
              "scene of the clip launcher, launched (its clips play until stop). It changes nothing in the song.",
              schema ({ { "bars", property ("string", "Bars from 1, '9' or '9-16', or a section's name from the "
                                                      "Playlist's markers ('Chorus'; 'Chorus 2' for the second one)") },
                        { "loop", property ("boolean", "Loop the bars (true when left out)") },
                        { "pattern", property ("integer", "Play this pattern alone, looped (its id, as song_summary "
                                                          "shows it)") },
                        { "scene", property ("integer", "Launch this clip launcher scene (its id, as song_summary "
                                                        "shows it)") } }),
              Does::plays));
    tools.add (tool ("stop", "Stop playback (the playhead goes back to where it started).", noInput, Does::plays));

    // What song_summary only counts or names: a pattern's notes, a clip's settings and points, a device's settings.
    tools.add (tool (
        "read_pattern",
        "A pattern's notes, each as pattern.setNotes takes it (start and length in ticks from the pattern's start, "
        "pitch as a MIDI number, velocity 0 to 1...), per channel, with its length, swing, time signature and "
        "the automation it carries (pattern.setAutomation's points).",
        schema ({ { "pattern", property ("integer", "The pattern's id, as song_summary shows it") },
                  { "channel", property ("integer", "Optional: only this channel's notes") } },
                { "pattern" }),
        Does::reads));
    tools.add (tool (
        "read_clip",
        "A Playlist or clip launcher clip as the project saves it: an audio clip's settings (file, offset, gain, "
        "pitch, speed, fades, stretch mode, reversed...), an automation clip's target and points, a pattern clip's "
        "pattern and offset; a launcher clip's track, scene and loop. clip.set, clip.setAudio, clip.setPoints and "
        "launcher.setClip change them.",
        schema ({ { "clip", property ("integer", "The clip's id, as song_summary shows it") } }, { "clip" }),
        Does::reads));
    tools.add (tool ("device_settings",
                     "An instrument's or effect's settings with their values as the device shows them now (\"-6 "
                     "dB\", \"220 ms\", a choice by name) and the ends of each one's range: the ids "
                     "device.setParameters and automation take.",
                     schema ({ { "device", property ("integer", "The device's id, as song_summary shows it") },
                               { "find", property ("string", "Words the setting's name must have") } },
                             { "device" }),
                     Does::reads));
    tools.add (tool (
        "reload_device",
        "Start a device's plugin again with the settings the song has for it: after it stopped answering or "
        "working and Spinus switched it off, or when it did not answer while it loaded and was left out (the "
        "errors of other tools and song_summary's problems say so). Not an undo step: the song does not change. "
        "`ownProcess` also chooses where this plugin runs from now on, in every song: true in a process of its own "
        "(if it stops answering there, only the plugin is switched off; inside Spinus a Windows plugin that stops "
        "answering freezes Spinus for good), false inside Spinus. Its own process costs one block more delay when "
        "the user plays it live, and it gets no sidechain input and sends no MIDI out.",
        schema ({ { "device", property ("integer", "The device's id, as song_summary shows it") },
                  { "ownProcess", property ("boolean", "Run this plugin in a process of its own (true) or inside "
                                                       "Spinus (false) from now on; leave out to keep it as it is") } },
                { "device" }),
        Does::plays));
    tools.add (tool (
        "load_sounds",
        "Load a Drum Machine kit or samples, as the device's window does (not an undo step: load another kit to go "
        "back). `kit`: a kit by name (list_presets on the Drum Machine lists them) or a .spinuskit file. `files`: "
        "audio files from the user's sample folders or the project, into a Sampler (replacing its samples unless "
        "`replace` is false) or onto a Drum Machine's pads, one per pad from `pad`.",
        schema ({ { "device", property ("integer", "The Drum Machine's or Sampler's device id, as song_summary "
                                                   "shows it") },
                  { "kit", property ("string", "A kit's name or a .spinuskit file (Drum Machine)") },
                  { "files", object ({ { "type", "array" },
                                       { "items", object ({ { "type", "string" } }) },
                                       { "description", "Audio files: full paths in the user's sample folders, "
                                                        "or paths in the project's folder" } }) },
                  { "pad", property ("integer", "Drum Machine: the first pad the files go on, 1 to 16 (1 when "
                                                "left out)") },
                  { "replace", property ("boolean", "Sampler: replace its samples (true when left out) or add to "
                                                    "them") } },
                { "device" }),
        Does::replaces));
    tools.add (tool (
        "find_sounds",
        "Search the sound index (Options > Sound index: what Spinus measured of the presets of the user's "
        "instruments and of the audio files in their sample folders) for sounds to use. Each preset comes with the "
        "instrument to add for it (channel.add's 'instrument') and its name for device.loadPreset; each sample "
        "with its file for load_sounds, and its class, tempo and key when Spinus found them. Works with Spinus's AI "
        "off.",
        schema ({ { "find", property ("string", "Words the sound's name, instrument, category or role must all have "
                                                "(\"warm pad\", \"808\")") },
                  { "role", property ("string", "Only presets of this role (bass, lead, pad, pluck, keys, drums, fx) "
                                                "or samples of this class (kick, snare, clap, hat, cymbal, tom, perc, "
                                                "bass, drums, melodic...)") },
                  { "kind", property ("string", "\"preset\" or \"sample\" (both when left out)") },
                  { "limit", property ("integer", "At most this many (30 when left out, 100 at most)") } },
                {}),
        Does::reads));
    tools.add (tool (
        "import_audio",
        "Copy one audio file into the saved project's audio folder in the background, decoding to FLAC if needed. "
        "Returns file and duration for clip.addAudio or launcher.addAudio. Does not place a clip. "
        "Only the project, sample folders or starter pack.",
        schema ({ { "file", property ("string", "A full path, or a path in the project's folder") } }, { "file" }),
        Does::adds));
    tools.add (tool (
        "audio_file_info",
        "An audio file's length (in seconds, and in ticks at the song's tempo, as clip.addAudio's 'length' takes "
        "it), sample rate and channels; and for a file up to a minute long, what Spinus hears in it as the sound "
        "index does: one-shot or loop, its class (kick, snare, bass, drums...), a loop's tempo and bars, and its "
        "key (each saying whether the name or the sound told). Only files in the project's folder, the user's "
        "sample folders and Spinus's starter pack. Works with Spinus's AI off.",
        schema ({ { "file", property ("string", "A full path, or a path in the project's folder") } }, { "file" }),
        Does::reads));
    if (host.document)
    {
        tools.add (tool ("autosave_status", "The last successful autosave this session and any current failure.",
                         noInput, Does::reads));
        tools.add (tool ("retry_autosave",
                         "Retry the recovery copy now if the open project has changed. "
                         "Does not replace the saved project.",
                         noInput, Does::adds));
        const auto which = property ("string", "The checkpoint's name, as list_checkpoints shows it");
        tools.add (tool ("list_checkpoints",
                         "The open project's checkpoints (Edit > Checkpoints): named copies of the whole project "
                         "kept in its folder, for versions of a song (two mixes, another chorus). Each with its "
                         "name, when it was made and whether the project is at it; and whether the project has "
                         "changes that are in no checkpoint.",
                         noInput, Does::reads));
        tools.add (tool ("create_checkpoint",
                         "Keep the project as it is now as a new checkpoint (it need not be saved, but an untitled "
                         "project must be saved once first). Make one before a big change, or for each version "
                         "the user should compare. Not an undo step.",
                         schema ({ { "name", property ("string", "A short name no other checkpoint of the project "
                                                                 "has, such as 'Mix A' or 'Before the new bridge'") } },
                                 { "name" }),
                         Does::adds));
        tools.add (tool ("switch_checkpoint",
                         "Open a checkpoint in place of what is open. Playback carries on where it was. The "
                         "project then has unsaved changes: save_project makes this version the saved one. "
                         "Refused while the project has changes that are in no checkpoint: create_checkpoint "
                         "first, or pass discard to lose them (ask the user if those changes aren't yours). "
                         "Clears the undo history.",
                         schema ({ { "checkpoint", which },
                                   { "discard", property ("boolean", "True to lose the changes that are in no "
                                                                     "checkpoint") } },
                                 { "checkpoint" }),
                         Does::replaces));
        tools.add (tool ("compare_checkpoints",
                         "What differs between two checkpoints, or between a checkpoint and the project as it is "
                         "now, in plain words: tempo and key, channels, notes per pattern, Playlist clips, Mixer "
                         "levels, panning, sends, effects and their settings. With sound, also how the two "
                         "checkpoints sound, each measured as render measures a mix (loudness, peak, range, "
                         "width, tone) and what differs by ear: your way to hear one mix against another. Each "
                         "is rendered once and kept, so the first time takes as long as rendering both.",
                         schema ({ { "from", which },
                                   { "to", property ("string", "The other checkpoint's name; left out: the "
                                                               "project as it is now") },
                                   { "sound", property ("boolean", "Also measure how both sound (needs two "
                                                                   "checkpoints: 'to' can't be left out)") } },
                                 { "from" }),
                         Does::reads));
        tools.add (tool ("play_checkpoint",
                         "Play a checkpoint's sound for the user without opening it: the project stays as it is. "
                         "Its song is rendered the first time (as long as an export) and kept; after that it "
                         "plays at once, and play_checkpoint with another one switches at the same place in the "
                         "song, so the user hears two versions against each other (the Listen buttons of Edit > "
                         "Checkpoints > Compare checkpoints). stop stops it.",
                         schema ({ { "checkpoint", which } }, { "checkpoint" }), Does::plays));
        tools.add (tool ("rename_checkpoint", "Give a checkpoint another name.",
                         schema ({ { "checkpoint", which }, { "name", property ("string", "The new name") } },
                                 { "checkpoint", "name" }),
                         Does::adds));
        tools.add (tool ("remove_checkpoint",
                         "Delete a checkpoint for good (the open project stays as it is). Only your own, or when "
                         "the user asked: this can't be undone.",
                         schema ({ { "checkpoint", which } }, { "checkpoint" }), Does::replaces));
    }
    if (host.pluginManagers)
    {
        tools.add (tool ("list_plugin_managers",
                         "Windows plugin managers, their installation and graphics settings, supported actions and the "
                         "latest status.",
                         noInput, Does::reads));
        tools.add (tool (
            "plugin_manager",
            "Request a Windows plugin manager action. The user confirms in Spinus and chooses any installer. Use "
            "list_plugin_managers to check progress.",
            schema (
                { { "manager", property ("string", "Exact name from list_plugin_managers") },
                  { "action", property ("string", "install, launch, rescan, stop-watching, graphics-on, graphics-off, "
                                                  "install-service, query, start or stop") } },
                { "manager", "action" }),
            Does::replaces));
    }
    if (! host.projects || ! host.openProject || ! host.newProject || ! host.saveProject)
        return tools;
    tools.add (tool ("list_projects",
                     "The projects in Spinus's Browser (Browser > Projects: the folders of projects the user added), "
                     "each with its name, its folder and whether it is the one open, and those folders of projects "
                     "(where save_project can save). open_project opens a project.",
                     schema ({ { "find", property ("string", "Words the project's name must have") } }), Does::reads));
    tools.add (tool ("open_project",
                     "Open one of the projects list_projects shows, in place of the open one. Refused while the "
                     "open project has unsaved changes: save_project first (ask the user if those changes aren't "
                     "yours). Not an undo step.",
                     schema ({ { "project", property ("string", "The project's name or folder, as list_projects "
                                                                "shows it") } },
                             { "project" }),
                     Does::replaces));
    tools.add (tool ("new_project",
                     "Start a new, empty project (untitled) in place of the open one, as File > New does. Refused "
                     "while the open project has unsaved changes: save_project first. Not an undo step.",
                     noInput, Does::replaces));
    tools.add (tool ("save_project",
                     "Save the open project, as File > Save does. An untitled project needs a name: it is saved "
                     "as a new project of that name in a folder of projects list_projects shows (the first, or "
                     "folder), and the Browser lists it. For a project that is saved already, another name (or a "
                     "folder) saves it as a new project, as File > Save as does: a copy with its audio files "
                     "and checkpoints, beside the old one unless folder says where (in list_projects' first "
                     "folder when the old one is in none of them), which becomes the open project; the old one "
                     "stays as it was last saved. Use it to keep a finished version before "
                     "taking a song somewhere else (for small steps, create_checkpoint is lighter).",
                     schema ({ { "name", property ("string", "The name for an untitled project, or for the new "
                                                             "copy of a saved one (a folder of that name must "
                                                             "not be there yet)") },
                               { "folder", property ("string", "Where to put the new project: one of "
                                                               "list_projects' folders or a folder inside one, made "
                                                               "if it isn't there ('Album/Act 1' is inside the "
                                                               "first)") } }),
                     Does::adds));

    // Spinus Tune: a vocal clip's notes, edited with clip.setTune (each a run_commands step).
    tools.add (tool (
        "vocal_notes",
        "Spinus Tune's notes of a vocal audio clip: each sung note (seconds in the clip's file, its pitch as sung "
        "as a MIDI number) with how it is corrected (shift, drift, vibrato, gainDb, formant, move, stretch) and where "
        "and at what pitch it sounds. Change them with run_commands' clip.setTune, sending every note as listed "
        "with your changes. With `channel`, also that channel's notes while the clip plays (the melody, in the same "
        "seconds), as Spinus Tune shows them as ghosts. A vocal Spinus hasn't listened to yet has no notes: "
        "listen_to_vocal first.",
        schema ({ { "clip", property ("integer", "The audio clip's id, as song_summary shows it") },
                  { "channel", property ("integer", "Optional: a channel whose notes are the melody") } },
                { "clip" }),
        Does::reads));
    tools.add (tool (
        "listen_to_vocal",
        "Spinus Tune's first step for a vocal audio clip: Spinus listens to it and finds its sung notes "
        "and their pitch (a few seconds per minute of singing; needs Spinus's AI on). Then "
        "vocal_notes lists them. The song is not changed.",
        schema ({ { "clip", property ("integer", "The audio clip's id, as song_summary shows it") } }, { "clip" }),
        Does::reads));
    tools.add (
        tool ("match_vocal_to_melody",
              "Spinus Tune's Match melody: each sung note of a vocal clip goes to the melody note (a channel's notes "
              "while the clip plays) it overlaps most: to its pitch, in the octave sung, and with `timing` also to its "
              "start and length, when it is that melody note's only sung note. Notes with no melody note clearly "
              "theirs stay as they are, and are listed. One undo step.",
              schema ({ { "clip", property ("integer", "The audio clip's id, as song_summary shows it") },
                        { "channel", property ("integer", "The channel whose notes are the melody") },
                        { "timing", property ("boolean", "Also move and stretch notes onto the melody's timing (true "
                                                         "when left out); false matches the pitch only") },
                        { "notes", object ({ { "type", "array" },
                                             { "items", object ({ { "type", "integer" } }) },
                                             { "description", "Only these notes, by their index in vocal_notes (all "
                                                              "when left out)" } }) } },
                      { "clip", "channel" }),
              Does::replaces));
    return tools;
}

namespace
{
/** A tune note as agents see it: as saved, with its index and where and at what pitch it sounds. */
juce::var vocalNoteToJson (const model::TuneNote& n, int index)
{
    auto json = model::tuneNoteToJson (n);
    if (auto* o = json.getDynamicObject())
    {
        o->setProperty ("index", index);
        o->setProperty ("sounds", n.pitch + n.shift);
        o->setProperty ("soundsFrom", n.outputStart());
        o->setProperty ("soundsTo", n.outputEnd());
    }
    return json;
}

/** How long an audio file is, in seconds (0 when it can't be read). */
double fileLength (const juce::File& file)
{
    juce::AudioFormatManager formats;
    formats.registerBasicFormats();
    std::unique_ptr<juce::AudioFormatReader> reader (formats.createReaderFor (file));
    return reader != nullptr && reader->sampleRate > 0.0 ? (double)reader->lengthInSamples / reader->sampleRate : 0.0;
}

/** read_pattern's answer: the pattern's notes per channel (or one channel's), its settings and its automation. */
juce::var patternToJson (const model::Project& project, const model::Pattern& pattern, model::ChannelId only)
{
    juce::Array<juce::var> channels, automation;
    for (auto& [channel, notes] : pattern.notes)
    {
        if (only.isValid() && channel != only)
            continue;
        juce::Array<juce::var> list;
        for (auto& n : notes)
            list.add (model::noteToJson (n));
        const auto* c = project.findChannel (channel);
        channels.add (object ({ { "channel", (int)channel.value },
                                { "name", c != nullptr ? c->name : juce::String() },
                                { "notes", list } }));
    }
    for (auto& lane : pattern.automation)
    {
        juce::Array<juce::var> points;
        for (auto& point : lane.points)
            points.add (model::pointToJson (point));
        automation.add (object ({ { "target", model::targetToJson (lane.target) }, { "points", points } }));
    }
    const auto signature = project.getTimeSignature (pattern.id);
    return object (
        { { "pattern", (int)pattern.id.value },
          { "name", pattern.name },
          { "length", (juce::int64)pattern.length },
          { "timeSignature", juce::String (signature.numerator) + "/" + juce::String (signature.denominator) },
          { "swing", (double)pattern.swing },
          { "tripletSteps", pattern.tripletSteps },
          { "channels", channels },
          { "automation", automation } });
}

/** read_clip's answer: a Playlist or launcher clip as the project saves it, without a vocal's tune notes
    (vocal_notes lists those). Void when there is no such clip. */
juce::var clipDetails (const model::Project& project, model::ClipId id)
{
    juce::var json;
    if (const auto* clip = project.findClip (id))
        json = model::clipToJson (*clip);
    else if (const auto* launched = project.launcher.findClip (id))
    {
        model::Clip asPlaylistClip;
        asPlaylistClip.id = launched->id;
        asPlaylistClip.length = launched->length;
        std::visit ([&] (auto& content) { asPlaylistClip.content = content; }, launched->content);
        json = model::clipToJson (asPlaylistClip);
        auto* o = json.getDynamicObject();
        for (auto* key : { "lane", "start", "muted" })
            o->removeProperty (key);
        o->setProperty ("launcher", true);
        o->setProperty ("track", (int)launched->track.value);
        o->setProperty ("scene", (int)launched->scene.value);
        o->setProperty ("loop", launched->loop);
    }
    if (auto* o = json.getDynamicObject(); o != nullptr && o->hasProperty ("tune"))
        o->setProperty ("tune", "corrected in Spinus Tune (vocal_notes lists its notes)");
    return json;
}
} // namespace

juce::var AgentInterface::vocalNotes (const juce::var& arguments) const
{
    const model::ClipId clip { (uint32_t)(int)arguments["clip"] };
    const auto* c = session.getProject().findClip (clip);
    if (c == nullptr || ! std::holds_alternative<model::AudioClip> (c->content))
        return text ("There is no audio clip " + arguments["clip"].toString() + " (song_summary lists the clips).",
                     true);
    const auto& tuner = session.getTuner();
    const auto notes = tuner.getNotes (clip);
    if (notes.empty())
        return text ("Spinus hasn't listened to this vocal yet: call listen_to_vocal (it needs Spinus's AI on).");

    juce::Array<juce::var> list;
    for (int i = 0; i < (int)notes.size(); ++i)
        list.add (vocalNoteToJson (notes[(size_t)i], i));
    auto* answer = new juce::DynamicObject();
    answer->setProperty ("clip", (int)clip.value);
    answer->setProperty ("tuned", ! std::get<model::AudioClip> (c->content).tune.empty());
    answer->setProperty ("notes", list);
    if (arguments.hasProperty ("channel"))
    {
        juce::Array<juce::var> melody;
        for (auto& m : MelodyMatch::melodyFor (session.getProject(), clip,
                                               model::ChannelId { (uint32_t)(int)arguments["channel"] }))
            melody.add (object ({ { "start", m.start }, { "end", m.end }, { "pitch", m.pitch } }));
        answer->setProperty ("melody", melody);
    }
    return text (juce::JSON::toString (juce::var (answer)));
}

juce::var AgentInterface::matchVocal (const juce::String& sessionId, const juce::var& arguments)
{
    const model::ClipId clip { (uint32_t)(int)arguments["clip"] };
    const model::ChannelId channel { (uint32_t)(int)arguments["channel"] };
    const auto* c = session.getProject().findClip (clip);
    if (c == nullptr || ! std::holds_alternative<model::AudioClip> (c->content))
        return text ("Not done: there is no audio clip " + arguments["clip"].toString() +
                         " (song_summary lists the "
                         "clips).",
                     true);
    if (session.getProject().findChannel (channel) == nullptr)
        return text ("Not done: there is no channel " + arguments["channel"].toString() + ".", true);
    auto& tuner = session.getTuner();
    const auto notes = tuner.getNotes (clip);
    if (notes.empty())
        return text ("Not done: Spinus hasn't listened to this vocal yet: call listen_to_vocal first.", true);
    const auto melody = MelodyMatch::melodyFor (session.getProject(), clip, channel);
    if (melody.empty())
        return text ("Not done: channel " + arguments["channel"].toString() +
                         " plays no notes while this clip plays (vocal_notes with `channel` shows the melody).",
                     true);

    std::vector<int> indices;
    if (auto* chosen = arguments["notes"].getArray())
        for (auto& i : *chosen)
            indices.push_back ((int)i);
    const auto source = tuner.getSourceFile (clip);
    auto seconds = (double)tuner.getAnalysis (source)["duration"];
    if (seconds <= 0.0)
        seconds = fileLength (source);
    const auto timing = arguments.hasProperty ("timing") ? (bool)arguments["timing"] : true;
    const auto result = MelodyMatch::match (notes, melody, timing, indices, seconds);
    if (result.matched == 0)
        return text ("Not done: no sung note overlaps a melody note, or starts near one.", true);

    juce::Array<juce::var> list;
    for (auto& n : result.notes)
        list.add (model::tuneNoteToJson (n));
    juce::Array<juce::var> steps { object (
        { { "command", "clip.setTune" },
          { "parameters",
            object ({ { "clip", (int)clip.value }, { "notes", list }, { "description", "Match to melody" } }) } }) };
    if (const auto error = apply (sessionId, steps, "Match vocal to melody"); error.isNotEmpty())
        return text ("Not done: " + error, true);

    juce::StringArray left;
    for (auto i : result.unmatched)
        left.add (juce::String (i));
    return text ("Done, as one undo step: " + juce::String (result.matched) + " notes on the melody's pitch" +
                 (timing ? ", " + juce::String (result.timed) + " of them on its timing" : juce::String()) + "." +
                 (left.isEmpty()
                      ? juce::String()
                      : " Left as sung (no melody note clearly theirs): " + left.joinIntoString (", ") + "."));
}

namespace
{
bool isFolderName (const juce::String& name)
{
    return name.isNotEmpty() && juce::File::createLegalFileName (name) == name && ! name.startsWithChar ('.');
}

struct FolderToSaveIn
{
    juce::File folder;
    juce::String error;
};

/** `where` (a full path, or a path inside the first of `roots`) when it is one of `roots` or a folder in one, not
    too deep for the Browser's search and not inside a project. */
FolderToSaveIn folderToSaveIn (const juce::String& where, const juce::Array<juce::File>& roots)
{
    if (roots.isEmpty())
        return { {},
                 "the Browser has no folder of projects to save in. The user adds one in Browser > Projects (+ "
                 "Add a folder of projects)." };
    const auto folder = juce::File::isAbsolutePath (where) ? juce::File (where) : roots.getFirst().getChildFile (where);
    juce::StringArray names;
    for (auto& r : roots)
        names.add (r.getFullPathName());
    for (auto& root : roots)
    {
        if (folder != root && ! folder.isAChildOf (root))
            continue;
        // Each folder from the root down: a real name (no ".."), and not a project's (a project in a project).
        const auto parts = juce::StringArray::fromTokens (folder.getRelativePathFrom (root), "/\\", "");
        if (folder == root)
            return { folder, {} };
        if (parts.size() > 4)
            return { {}, where + " is too deep in " + root.getFullPathName() + ": 4 folders at most." };
        auto at = root;
        for (auto& part : parts)
        {
            if (! isFolderName (part))
                return { {}, "\"" + part + "\" can't be a folder's name (no / \\ : * ? \" < > |, no leading dot)." };
            at = at.getChildFile (part);
            if (at.existsAsFile() ||
                (at.isDirectory() && at.getNumberOfChildFiles (juce::File::findFiles, "*.spn") > 0))
                return { {}, at.getFullPathName() + " is a project, not a folder of projects." };
        }
        return { folder, {} };
    }
    return { {},
             where + " isn't in a folder of projects in the Browser (" + names.joinIntoString (", ") +
                 "). The user adds folders in Browser > Projects." };
}
} // namespace

juce::Array<juce::File> AgentInterface::projectFolders() const
{
    if (host.projectFolders)
        return host.projectFolders();
    return {};
}

juce::var AgentInterface::checkpointTool (AgentSession& agent, const juce::String& name, const juce::var& arguments)
{
    auto* document = host.document ? host.document() : nullptr;
    if (document == nullptr)
        return text ("Spinus has no checkpoints for agents here.", true);

    const auto all = document->getCheckpoints();
    const auto current = document->getCurrentCheckpoint();
    if (name == "list_checkpoints")
    {
        juce::Array<juce::var> list;
        for (auto& c : all)
            list.add (object ({ { "name", c.name },
                                { "created", c.created.toISO8601 (true) },
                                { "current", current.has_value() && *current == c },
                                { "rendered", CheckpointAudio::isRendered (c) } }));
        return text (juce::JSON::toString (
            object ({ { "checkpoints", list },
                      { "changesInNoCheckpoint", document->hasChangesSinceCheckpoint() },
                      { "note", document->isUntitled()
                                    ? "The project is untitled: save_project with a name first, then "
                                      "create_checkpoint."
                                    : (list.isEmpty() ? "None yet: create_checkpoint keeps the project as it is now."
                                                      : "switch_checkpoint opens one; compare_checkpoints says "
                                                        "what differs.") } })));
    }
    if (name == "create_checkpoint")
    {
        const auto wanted = arguments["name"].toString().trim();
        if (auto r = document->createCheckpoint (wanted); r.failed())
            return text ("No checkpoint made: " + r.getErrorMessage() + ".", true);
        return text ("Checkpoint " + wanted + " created: the project is at it. switch_checkpoint comes back to it.");
    }

    auto find = [&] (const juce::String& wanted) -> std::optional<project::Checkpoint>
    {
        for (auto& c : all)
            if (c.name.equalsIgnoreCase (wanted.trim()))
                return c;
        return std::nullopt;
    };
    auto missing = [&] (const juce::String& wanted)
    {
        juce::StringArray names;
        for (auto& c : all)
            names.add (c.name);
        return text ("Not done: no checkpoint \"" + wanted + "\". " +
                         (names.isEmpty() ? juce::String ("The project has none.")
                                          : "The project's checkpoints: " + names.joinIntoString (", ") + "."),
                     true);
    };

    if (name == "compare_checkpoints")
    {
        const auto fromName = arguments["from"].toString(), toName = arguments["to"].toString().trim();
        const auto from = find (fromName);
        if (! from)
            return missing (fromName);
        project::ProjectData a, b;
        if (auto r = ProjectDocument::loadCheckpoint (*from, a); r.failed())
            return text ("Could not read " + from->name + ": " + r.getErrorMessage(), true);
        if (toName.isEmpty())
            b = session.captureProjectData();
        else if (const auto to = find (toName))
        {
            if (auto r = ProjectDocument::loadCheckpoint (*to, b); r.failed())
                return text ("Could not read " + to->name + ": " + r.getErrorMessage(), true);
        }
        else
            return missing (toName);

        juce::Array<juce::var> lines;
        for (auto& d : project::describeDifferences (a, b))
            lines.add (d.toString());
        return text (juce::JSON::toString (
            object ({ { "from", from->name },
                      { "to", toName.isEmpty() ? juce::String ("the project as it is now") : toName },
                      { "differences", lines },
                      { "note", lines.isEmpty() ? "These two are the same."
                                                : "What changed from the first to the second." } })));
    }

    const auto wanted = arguments["checkpoint"].toString();
    const auto checkpoint = find (wanted);
    if (! checkpoint)
        return missing (wanted);

    if (name == "play_checkpoint")
    {
        auto& audio = document->getCheckpointAudio();
        const bool there = CheckpointAudio::isRendered (*checkpoint);
        audio.listen (*checkpoint);
        if (const auto said = audio.getStatus(); ! audio.isPlaying() && ! audio.getWaiting() && said.isNotEmpty())
            return text ("Not playing: " + said, true);
        return text (there ? "Playing the checkpoint " + checkpoint->name +
                                 " for the user, without opening it: the project is as it was. play_checkpoint "
                                 "with another one switches at the same place; stop stops it."
                           : "Rendering the checkpoint " + checkpoint->name +
                                 " first (as long as an export, once): it plays for the user when that is done. "
                                 "The project is as it was. stop stops it.");
    }
    if (name == "rename_checkpoint")
    {
        const auto newName = arguments["name"].toString().trim();
        if (auto r = document->renameCheckpoint (*checkpoint, newName); r.failed())
            return text ("Not renamed: " + r.getErrorMessage() + ".", true);
        return text ("The checkpoint " + checkpoint->name + " is now " + newName + ".");
    }
    if (name == "remove_checkpoint")
    {
        if (auto r = document->removeCheckpoint (*checkpoint); r.failed())
            return text ("Not removed: " + r.getErrorMessage() + ".", true);
        return text ("Removed the checkpoint " + checkpoint->name + ". The open project is as it was.");
    }

    // switch_checkpoint: never over work that is kept nowhere, unless told to.
    const bool unkept = document->hasChangesSinceCheckpoint();
    if (current && *current == *checkpoint && ! unkept)
        return text ("The project is at the checkpoint " + checkpoint->name + " already.");
    if (unkept && ! (bool)arguments["discard"])
        return text ("Not switched: the project has changes that are in no checkpoint. Keep them with "
                     "create_checkpoint first, or call again with discard: true to lose them (ask the user if those "
                     "changes aren't yours).",
                     true);
    if (auto r = document->switchToCheckpoint (*checkpoint); r.failed())
        return text ("Not switched: " + r.getErrorMessage() + ".", true);
    markSeen (agent);
    return text ("Now at the checkpoint " + checkpoint->name +
                 ". The saved project file is unchanged until save_project. The undo history is cleared.");
}

juce::var AgentInterface::projectTool (AgentSession& agent, const juce::String& name, const juce::var& arguments)
{
    const auto open = host.projectFolder ? host.projectFolder() : juce::File();
    const auto openName = open == juce::File() ? juce::String ("the untitled project") : open.getFileName();
    if (name == "list_projects")
    {
        const auto words = juce::StringArray::fromTokens (arguments["find"].toString().toLowerCase(), true);
        juce::Array<juce::var> found;
        for (auto& folder : host.projects())
        {
            bool all = true;
            for (auto& w : words)
                all = all && folder.getFileName().toLowerCase().contains (w);
            if (all)
                found.add (object ({ { "name", folder.getFileName() },
                                     { "folder", folder.getFullPathName() },
                                     { "open", folder == open } }));
        }
        juce::Array<juce::var> roots;
        for (auto& root : projectFolders())
            roots.add (root.getFullPathName());
        if (found.isEmpty() && roots.isEmpty())
            return text (words.isEmpty() ? "The Browser lists no projects: the user adds a folder of projects in "
                                           "Browser > Projects (+ Add a folder of projects)."
                                         : "No project in the Browser has those words in its name.");
        return text (juce::JSON::toString (object ({ { "projects", found }, { "folders", roots } })));
    }
    if (name == "save_project")
    {
        // A name or a folder says where: for an untitled project its first save, for a saved one a copy under
        // another name or in another folder (File > Save as), unless they name where it already is.
        auto folder = juce::File();
        auto wanted = arguments["name"].toString().trim();
        const auto where = arguments["folder"].toString().trim();
        if (open == juce::File() && wanted.isEmpty())
            return text ("Not saved: the project is untitled, so it needs a name (save_project with name).", true);
        if (wanted.isNotEmpty() || where.isNotEmpty())
        {
            if (wanted.isEmpty())
                wanted = open.getFileName();
            if (! isFolderName (wanted))
                return text ("Not saved: \"" + wanted + "\" can't be a folder's name (no / \\ : * ? \" < > |).", true);
            // In the folder for new projects, or beside the open project when that is in one of the Browser's
            // folders of projects (never anywhere else); or where `folder` says.
            auto parent = host.newProjectsFolder();
            if (open != juce::File())
                if (const auto beside = folderToSaveIn (open.getParentDirectory().getFullPathName(), projectFolders());
                    beside.error.isEmpty())
                    parent = beside.folder;
            if (where.isNotEmpty())
            {
                const auto found = folderToSaveIn (where, projectFolders());
                if (found.error.isNotEmpty())
                    return text ("Not saved: " + found.error, true);
                parent = found.folder;
            }
            folder = parent.getChildFile (wanted);
            if (folder == open)
                folder = juce::File(); // where it is: a plain save
            else if (folder.exists())
                return text ("Not saved: " + folder.getFullPathName() + " is there already. Choose another name.",
                             true);
        }
        if (const auto error = host.saveProject (folder); error.isNotEmpty())
            return text ("Not saved: " + error, true);
        const auto saved = host.projectFolder ? host.projectFolder() : folder;
        if (folder != juce::File() && open != juce::File())
            return text ("Saved as a new project, " + saved.getFullPathName() +
                         ", which is the open project now (with its checkpoints). " + open.getFullPathName() +
                         " stays as it was last saved.");
        return text ("Saved " + saved.getFullPathName() + ".");
    }
    // open_project and new_project: never over unsaved work.
    if (host.unsavedChanges && host.unsavedChanges())
        return text ("Not done: " + openName +
                         " has changes that aren't saved. Save them with save_project first "
                         "(ask the user if those changes aren't yours), then call again.",
                     true);
    if (name == "new_project")
    {
        if (const auto error = host.newProject(); error.isNotEmpty())
            return text ("Not done: " + error, true);
        markSeen (agent);
        return text ("Started a new, empty project (untitled). save_project with a name keeps it.");
    }
    const auto wanted = arguments["project"].toString().trim();
    juce::Array<juce::File> matches;
    for (auto& folder : host.projects())
        if (folder.getFullPathName() == wanted)
            matches = { folder };
    if (matches.isEmpty())
        for (auto& folder : host.projects())
            if (folder.getFileName().equalsIgnoreCase (wanted))
                matches.add (folder);
    if (matches.isEmpty())
        return text ("Not opened: no project \"" + wanted + "\" in the Browser (list_projects shows them).", true);
    if (matches.size() > 1)
    {
        juce::StringArray folders;
        for (auto& m : matches)
            folders.add (m.getFullPathName());
        return text ("Not opened: several projects are called \"" + wanted +
                         "\". Give its folder: " + folders.joinIntoString (", ") + ".",
                     true);
    }
    const auto folder = matches.getFirst();
    if (folder == open)
        return text (folder.getFileName() + " is open already.");
    if (const auto error = host.openProject (folder); error.isNotEmpty())
        return text ("Not opened: " + error, true);
    if ((host.projectFolder ? host.projectFolder() : folder) != folder)
        // Its last session ended with unsaved work: Spinus asks the user about the autosave first.
        return text ("Spinus is asking the user whether to recover unsaved work of " + folder.getFileName() +
                     " from its last session; it opens when they answer. Call what_changed or song_summary then.");
    markSeen (agent);
    return text ("Opened " + folder.getFileName() + ". Call song_summary (or song_overview) to see it.");
}

void AgentInterface::callTool (const juce::String& sessionId, const juce::String& name, const juce::var& arguments,
                               const ToolReply& reply)
{
    // An agent calls: nobody is taken to be at the screen to answer a plugin's own window, so a plugin that
    // shows one is waited for no longer than one that says nothing.
    const plugins::sandbox::ScopedUnattended unattended;
    callToolNow (sessionId, name, arguments,
                 [this, reply] (const juce::var& result) { reply (withDeviceProblems (result)); });
}

juce::var AgentInterface::withDeviceProblems (const juce::var& result)
{
    const auto news = deviceProblems.take (session);
    auto* content = result["content"].getArray();
    if (news.isEmpty() || content == nullptr || content->isEmpty())
        return result;
    // A copy: the result may be kept by its maker.
    auto copy = juce::JSON::parse (juce::JSON::toString (result, true));
    auto& first = copy["content"].getArray()->getReference (0);
    first.getDynamicObject()->setProperty (
        "text", first["text"].toString() + "\n\nPlugin problem: " + news.joinIntoString ("\nPlugin problem: ") +
                    "\n(reload_device starts a plugin again that Spinus switched off or left out; one that waits in "
                    "a window of its own needs the user to answer that window.)");
    return copy;
}

void AgentInterface::callToolNow (const juce::String& sessionId, const juce::String& name, const juce::var& arguments,
                                  const ToolReply& reply)
{
    auto* agent = findSession (sessionId);
    if (agent == nullptr)
        return reply (text ("Not done: this session ended. Initialize again to go on.", true));
    if (name == "song_summary")
    {
        markSeen (*agent);
        return reply (text (
            juce::JSON::toString (cli::summarize (session, host.projectFolder ? host.projectFolder() : juce::File(),
                                                  session.getSoundIndex().getFolder(), (bool)arguments["sounds"]))));
    }
    if (name == "list_analyzed_songs" || name == "song_analysis" || name == "analysis_folders" || name == "song_stems")
    {
        const auto aiFolder = settingsFile.getParentDirectory().getChildFile ("ai");
        const auto library = AnalysisLibrary::inAiFolder (aiFolder);
        if (name == "song_stems")
        {
            juce::String error;
            const auto kept = agents::listStems (library, arguments["song"].toString(), error);
            if (error.isNotEmpty())
                return reply (text ("Not done: " + error, true));
            if (! (bool)arguments["copy"])
                return reply (text (juce::JSON::toString (kept)));
            return copyStems (library, kept, arguments["separation"].toString(), reply);
        }
        if (name == "analysis_folders")
        {
            const auto action = arguments["action"].toString().trim();
            juce::String done, error;
            if (action.isNotEmpty() && ! action.equalsIgnoreCase ("list"))
            {
                done = agents::changeFolders (library, arguments, error);
                if (error.isNotEmpty())
                    return reply (text ("Not done: " + error, true));
                done += "\n";
            }
            return reply (text (done + juce::JSON::toString (agents::listFolders (library))));
        }
        if (name == "list_analyzed_songs")
        {
            juce::String error;
            const auto folder = arguments["folder"].toString();
            const auto songs = agents::listSongs (library, folder, error);
            if (error.isNotEmpty())
                return reply (text ("Not done: " + error, true));
            if (songs.getArray() != nullptr && ! songs.getArray()->isEmpty())
                return reply (text (juce::JSON::toString (songs)));
            return reply (text (folder.trim().isNotEmpty()
                                    ? "No analyzed songs are in \"" + folder.trim() + "\"."
                                    : "No songs are analyzed yet. analyze_song analyzes one, or the user does in "
                                      "Spinus's Analyzer (Track Analyzer)."));
        }
        juce::String error;
        const auto readSeconds = [&arguments] (const char* key)
        { return arguments.hasProperty (key) ? (double)arguments[key] : -1.0; };
        const auto found =
            agents::describeSong (library, arguments["song"].toString(), agents::fullDataAllowed (aiFolder),
                                  arguments["part"].toString(), readSeconds ("from"), readSeconds ("to"), error);
        return reply (error.isEmpty() ? text (juce::JSON::toString (found)) : text ("Not done: " + error, true));
    }
    if (name == "analyze_song" || name == "analysis_progress")
    {
        if (! host.analyzeSong || ! host.analysisProgress)
            return reply (text ("Analyzing songs isn't available here.", true));
        const auto describe = [] (const juce::var& songs)
        {
            return juce::JSON::toString (songs) + "\nAsk analysis_progress again while a song is waiting or "
                                                  "analyzing; read a done one with song_analysis (by its name).";
        };
        if (name == "analysis_progress")
        {
            const auto songs = host.analysisProgress();
            return reply (text (songs.size() > 0 ? describe (songs) : "No song was given to analyze_song yet."));
        }
        if (host.musicToolsOn && ! host.musicToolsOn())
            return reply (text ("Not done: analyzing a song needs Spinus's AI turned on (Options > AI).", true));
        if (auto e = checkPaths (arguments); e.isNotEmpty())
            return reply (text (e + ".", true));
        const auto given = arguments["file"].toString();
        const auto folder = host.projectFolder ? host.projectFolder() : juce::File();
        if (! juce::File::isAbsolutePath (given) && folder == juce::File())
            return reply (text ("Not done: the project isn't saved yet, so give the file's full path.", true));
        const auto file = juce::File::isAbsolutePath (given) ? juce::File (given) : folder.getChildFile (given);
        if (! file.existsAsFile() || ! isSongFile (file))
            return reply (text ("Not done: \"" + given + "\" isn't an audio file Spinus can analyze.", true));
        return reply (text (describe (host.analyzeSong (file))));
    }
    if (name == "what_changed")
    {
        const auto news = userChanges (*agent);
        markSeen (*agent);
        return reply (text (news.isNotEmpty() ? news : "Nothing: the song is as you last saw it."));
    }
    if (name == "play")
    {
        const auto& project = session.getProject();
        if ((int)arguments.hasProperty ("bars") + (int)arguments.hasProperty ("pattern") +
                (int)arguments.hasProperty ("scene") >
            1)
            return reply (text ("Give one of 'bars', 'pattern' or 'scene'.", true));
        if (arguments.hasProperty ("pattern"))
        {
            const model::PatternId pattern { (uint32_t)(int)arguments["pattern"] };
            if (! pattern.isValid() || project.findPattern (pattern) == nullptr)
                return reply (text ("There is no pattern " + arguments["pattern"].toString() +
                                        " (song_summary lists the patterns).",
                                    true));
            session.stop();
            session.setCurrentPattern (pattern);
            session.setMode (Session::Mode::pattern);
            session.setLoopRegion (Session::Mode::pattern, std::nullopt); // the whole pattern
            session.play();
            return reply (text ("Playing pattern \"" + project.findPattern (pattern)->name + "\", looped."));
        }
        if (arguments.hasProperty ("scene"))
        {
            const model::SceneId scene { (uint32_t)(int)arguments["scene"] };
            const auto& scenes = project.launcher.scenes;
            const auto found = std::find_if (scenes.begin(), scenes.end(), [&] (auto& s) { return s.id == scene; });
            if (! scene.isValid() || found == scenes.end())
                return reply (text ("There is no clip launcher scene " + arguments["scene"].toString() +
                                        " (song_summary lists the launcher's scenes).",
                                    true));
            session.launchScene (scene);
            return reply (text ("Launched scene \"" + found->name + "\"; it plays until stop."));
        }
        const auto error =
            play (arguments["bars"].toString(), arguments.hasProperty ("loop") ? (bool)arguments["loop"] : true);
        return reply (error.isEmpty() ? text ("Playing (" + session.getPositionText() + ").") : text (error, true));
    }
    if (name == "stop")
    {
        session.stop();
        if (auto* document = host.document ? host.document() : nullptr)
            document->getCheckpointAudio().stop(); // a checkpoint being listened to (play_checkpoint)
        return reply (text ("Stopped."));
    }
    if (name == "autosave_status" || name == "retry_autosave")
    {
        auto* document = host.document ? host.document() : nullptr;
        if (document == nullptr)
            return reply (text ("No project document is available.", true));
        if (name == "retry_autosave")
            if (auto result = document->autosave(); result.failed())
                return reply (text (result.getErrorMessage(), true));
        const auto last = document->getLastAutosave();
        return reply (text (juce::JSON::toString (
            object ({ { "lastAutosave", last == juce::Time() ? juce::String() : last.toISO8601 (true) },
                      { "error", document->getAutosaveError() } }))));
    }
    if (name == "compare_checkpoints" && (bool)arguments["sound"])
        return compareCheckpointSound (arguments, reply);
    if (name.endsWith ("_checkpoint") || name.endsWith ("_checkpoints"))
        return reply (checkpointTool (*agent, name, arguments));
    if (name == "list_plugin_managers" || name == "plugin_manager")
    {
        if (! host.pluginManagers)
            return reply (text ("Windows plugin managers are not available here.", true));
        if (name == "plugin_manager" &&
            (arguments["manager"].toString().isEmpty() || arguments["action"].toString().isEmpty()))
            return reply (text ("Give a manager and an action from list_plugin_managers.", true));
        const auto result = host.pluginManagers (name == "list_plugin_managers" ? juce::var() : arguments);
        return reply (text (result, result.startsWith ("Cannot ")));
    }
    if (name == "list_projects" || name == "open_project" || name == "new_project" || name == "save_project")
    {
        if (! host.projects || ! host.openProject || ! host.newProject || ! host.saveProject)
            return reply (text ("Spinus can't open or save projects for agents here.", true));
        return reply (projectTool (*agent, name, arguments));
    }
    // A change after the user changed the song: refused once, with what they changed (now seen).
    if (name != "undo_last" && changesProject (name))
        if (const auto news = userChanges (*agent); news.isNotEmpty())
        {
            markSeen (*agent);
            return reply (text ("Not done: the song changed since you last looked. " + news +
                                    " Check that your change still fits (song_summary or song_overview), then "
                                    "call again.",
                                true));
        }
    if (name == "command_help")
    {
        const auto wanted = arguments["command"].toString();
        if (const auto* info = commands::CommandRegistry::get().find (wanted))
            return reply (text (juce::JSON::toString (object ({ { "command", info->name },
                                                                { "summary", info->summary },
                                                                { "parameters", info->parameterSchema } }))));
        juce::StringArray names;
        for (auto& c : commands::CommandRegistry::get().getCommands())
            names.add (c.name + ": " + c.summary);
        return reply (text ((wanted.isEmpty() ? "" : "Unknown command \"" + wanted + "\". ") + "Commands:\n" +
                                names.joinIntoString ("\n"),
                            wanted.isNotEmpty()));
    }
    if (name == "list_devices")
    {
        const auto words = juce::StringArray::fromTokens (arguments["query"].toString().toLowerCase(), true);
        const auto kind = arguments["type"].toString();
        if (kind.isNotEmpty() && kind != "instrument" && kind != "effect")
            return reply (
                text ("type is \"instrument\" or \"effect\" (or left out for both), not \"" + kind + "\"", true));
        juce::Array<juce::var> found;
        for (auto& entry : session.getDeviceList().getEntries())
        {
            if ((kind == "instrument" && ! entry.instrument) || (kind == "effect" && entry.instrument))
                continue;
            const auto hay = (entry.name + " " + entry.maker).toLowerCase();
            bool all = true;
            for (auto& w : words)
                all = all && hay.contains (w);
            if (! all)
                continue;
            auto device = model::deviceToJson (entry.device);
            if (auto* o = device.getDynamicObject())
            {
                o->removeProperty ("id");
                o->removeProperty ("bypassed");
            }
            found.add (object ({ { "name", entry.name },
                                 { "type", juce::String (entry.instrument ? "instrument" : "effect") },
                                 { "available", entry.available },
                                 { "device", device } }));
            if (found.size() >= 40)
                break;
        }
        return reply (text (juce::JSON::toString (found)));
    }
    if (name == "problem_plugins")
    {
        auto* catalog = session.getDeviceList().getCatalog();
        if (catalog == nullptr)
            return reply (text ("This Spinus keeps no list of installed plugins, so it has no problem plugins.", true));
        // The catalog belongs to the scan while it runs.
        const bool scanning = host.pluginScanRunning && host.pluginScanRunning();
        const auto retry = arguments["retry"].toString().trim();
        if (retry.isNotEmpty())
        {
            if (! host.retryProblemPlugins)
                return reply (text ("Not done: this Spinus can't scan for plugins here.", true));
            if (scanning)
                return reply (text ("Not done: a plugin scan is running. Ask problem_plugins again until 'scanning' "
                                    "is false, then try again.",
                                    true));
            juce::StringArray files;
            if (retry != "all")
            {
                const auto& all = catalog->getProblems().getAll();
                if (std::none_of (all.begin(), all.end(), [&] (const auto& p) { return p.file == retry; }))
                    return reply (text ("Not done: " + retry +
                                            " isn't a problem plugin. Give a 'file' as problem_plugins lists it, or "
                                            "\"all\".",
                                        true));
                files.add (retry);
            }
            else if (catalog->getProblems().getAll().empty())
                return reply (text ("There are no problem plugins to try again."));
            host.retryProblemPlugins (files);
            return reply (text (juce::JSON::toString (object (
                { { "scanning", true },
                  { "next", "A plugin scan started. Ask problem_plugins (without retry) until 'scanning' is false: a "
                            "plugin that loads now has left the list and is in list_devices; one that fails again is "
                            "listed with its new reason." } }))));
        }
        if (scanning)
            return reply (text (juce::JSON::toString (
                object ({ { "scanning", true },
                          { "next", "A plugin scan is running: ask again in a while for the list." } }))));
        juce::Array<juce::var> list;
        for (const auto& p : catalog->getProblems().getAll())
        {
            const juce::File file (p.file);
            list.add (object (
                { { "name", juce::File::isAbsolutePath (p.file) ? file.getFileNameWithoutExtension() : p.file },
                  { "format", p.format == "VST" ? juce::String ("VST2") : p.format },
                  { "file", p.file },
                  { "reason", plugins::plainProblemReason (p.reason) },
                  { "details", p.reason },
                  { "failed", p.when.toMilliseconds() != 0 ? juce::var (p.when.toISO8601 (true)) : juce::var() } }));
        }
        return reply (text (juce::JSON::toString (object ({ { "scanning", false }, { "problems", list } }))));
    }
    if (name == "read_pattern")
    {
        markSeen (*agent);
        const auto& project = session.getProject();
        const auto* pattern = project.findPattern (model::PatternId { (uint32_t)(int)arguments["pattern"] });
        if (pattern == nullptr)
            return reply (
                text ("There is no pattern " + arguments["pattern"].toString() + " (song_summary lists the patterns).",
                      true));
        return reply (text (juce::JSON::toString (
            patternToJson (project, *pattern, model::ChannelId { (uint32_t)(int)arguments["channel"] }))));
    }
    if (name == "read_clip")
    {
        markSeen (*agent);
        const auto clip = clipDetails (session.getProject(), model::ClipId { (uint32_t)(int)arguments["clip"] });
        if (! clip.isObject())
            return reply (
                text ("There is no clip " + arguments["clip"].toString() + " (song_summary lists the clips).", true));
        return reply (text (juce::JSON::toString (clip)));
    }
    if (name == "device_settings")
    {
        const model::DeviceId id { (uint32_t)(int)arguments["device"] };
        const auto* device = id.isValid() ? session.getProject().findDevice (id) : nullptr;
        if (device == nullptr)
            return reply (text ("There is no device " + arguments["device"].toString() +
                                    " in the song (song_summary shows the devices' ids).",
                                true));
        // Switched off (it stopped answering or working), waiting in a window of its own, or left out: its
        // settings cannot be read now, and reading would only show numbers that are not its own.
        if (const auto wrong = session.getDeviceProblem (id); wrong.isNotEmpty())
            return reply (text (wrong + (wrong.contains ("Reload") ? " (reload_device with this device's id does that.)"
                                                                   : juce::String()),
                                true));
        const auto words = juce::StringArray::fromTokens (arguments["find"].toString().toLowerCase(), true);
        juce::Array<juce::var> settings;
        int matching = 0;
        for (auto& p : session.getDeviceParameterTexts (id))
        {
            const auto lower = p.name.toLowerCase();
            if (! std::all_of (words.begin(), words.end(), [&] (auto& w) { return lower.contains (w); }))
                continue;
            if (++matching <= 300)
                settings.add (object (
                    { { "id", p.id }, { "name", p.name }, { "value", p.text }, { "range", p.low + " to " + p.high } }));
        }
        auto answer = object ({ { "device", (int)id.value },
                                { "name", model::getDeviceDisplayName (*device) },
                                { "bypassed", device->bypassed },
                                { "settings", settings } });
        if (device->kind == model::Device::Kind::plugin)
            answer.getDynamicObject()->setProperty ("ownProcess", session.runsSeparately (id));
        // It stopped answering while its settings were read: these are not its own.
        if (const auto wrong = session.getDeviceProblem (id); wrong.isNotEmpty())
            return reply (text (wrong + (wrong.contains ("Reload") ? " (reload_device with this device's id does that.)"
                                                                   : juce::String()),
                                true));
        if (matching > settings.size())
            answer.getDynamicObject()->setProperty ("more", "the first 300 of " + juce::String (matching) +
                                                                ": give 'find' words to narrow them");
        return reply (text (juce::JSON::toString (answer)));
    }
    if (name == "reload_device")
    {
        const model::DeviceId id { (uint32_t)(int)arguments["device"] };
        const auto* device = id.isValid() ? session.getProject().findDevice (id) : nullptr;
        if (device == nullptr)
            return reply (text ("There is no device " + arguments["device"].toString() +
                                    " in the song (song_summary shows the devices' ids).",
                                true));
        const auto title = session.getDeviceTitle (id);
        if (arguments.hasProperty ("ownProcess"))
        {
            if (device->kind != model::Device::Kind::plugin || session.getSandboxList() == nullptr)
                return reply (text ("Not done: " + title +
                                        (device->kind != model::Device::Kind::plugin
                                             ? " is one of Spinus's own devices, which run inside Spinus; only "
                                               "plugins can run in a process of their own."
                                             : " cannot be moved: this Spinus keeps no list of plugins that run in "
                                               "a process of their own."),
                                    true));
            session.setRunSeparately (id, (bool)arguments["ownProcess"]); // reloads every device with this plugin
        }
        else
            session.reloadDevice (id);
        deviceProblems.take (session); // said here, not again after the answer
        if (const auto wrong = session.getDeviceProblem (id); wrong.isNotEmpty())
            return reply (text ("Reloaded, and it failed again: " + wrong, true));
        return reply (text ("Reloaded " + title + " with its settings. It runs " +
                            (session.runsSeparately (id) ? "in a process of its own." : "inside Spinus.")));
    }
    if (name == "load_sounds")
    {
        if (auto e = checkPaths (arguments); e.isNotEmpty())
            return reply (text ("Not done: " + e + ".", true));
        const auto kit = arguments.hasProperty ("kit");
        if (kit == arguments.hasProperty ("files"))
            return reply (text ("Not done: give either 'kit' or 'files'.", true));
        // A path that isn't full is in the project's folder (checkPaths keeps it from climbing out).
        const auto folder = host.projectFolder ? host.projectFolder() : juce::File();
        const auto inProject = [&folder] (const juce::var& path)
        {
            const auto given = path.toString();
            return juce::var (juce::File::isAbsolutePath (given) || folder == juce::File()
                                  ? given
                                  : folder.getChildFile (given).getFullPathName());
        };
        auto params = juce::JSON::parse (juce::JSON::toString (arguments));
        if (auto* files = params["files"].getArray())
            for (auto& f : *files)
                f = inProject (f);
        if (const auto given = params["kit"].toString();
            given.endsWithIgnoreCase (dsp::DrumMachineProcessor::kitExtension))
            params.getDynamicObject()->setProperty ("kit", inProject (given));
        const auto done = cli::loadSounds (session, kit ? "loadKit" : "loadSamples", params, false);
        if (done.failed())
            return reply (text ("Not done: " + done.getErrorMessage() + ".", true));
        return reply (text (kit ? "Loaded the kit." : "Loaded the samples."));
    }
    if (name == "learn_instrument")
    {
        auto job = std::make_shared<learning::Job> (learning::prepare (
            session, model::DeviceId { (uint32_t)(int)arguments["device"] }, SoundIndex::getDefaultFolder()));
        if (job->problem.isNotEmpty())
            return reply (text ("Not learned: " + job->problem, true));
        // The helper plays every key: on a thread of its own, the answer when it is done.
        juce::Thread::launch (
            [job, reply]
            {
                const auto outcome = learning::run (*job, {}, [] (const juce::String&) {});
                const auto result = learning::toVar (outcome, job->name);
                juce::MessageManager::callAsync ([reply, result, ok = outcome.ok()]
                                                 { reply (text (juce::JSON::toString (result), ! ok)); });
            });
        return;
    }
    if (name == "teach_instrument" || name == "export_instrument_profile" || name == "import_instrument_profile")
    {
        const auto indexFolder = session.getSoundIndex().getFolder();
        const auto target =
            teaching::targetOf (session, model::DeviceId { (uint32_t)(int)arguments["device"] },
                                indexFolder != juce::File() ? indexFolder : SoundIndex::getDefaultFolder());
        if (name == "teach_instrument")
        {
            if (! target.ok())
                return reply (text ("Not taught: " + target.problem, true));
            const auto taught = teaching::teach (target, arguments);
            if (! taught.ok())
                return reply (text ("Not taught: " + taught.problem, true));
            return reply (text (juce::JSON::toString (teaching::toVar (taught, target))));
        }
        const auto exporting = name == "export_instrument_profile";
        const auto notDone = exporting ? juce::String ("Not exported: ") : juce::String ("Not imported: ");
        if (! target.ok())
            return reply (text (notDone + target.problem, true));
        auto path = arguments["file"].toString().trim();
        if (path.isEmpty())
            return reply (text (notDone + "give 'file', a path in the project's folder.", true));
        if (auto e = checkPaths (arguments); e.isNotEmpty())
            return reply (text (notDone + e + ".", true));
        // A path that isn't full is in the project's folder (checkPaths keeps it from climbing out).
        const auto folder = host.projectFolder ? host.projectFolder() : juce::File();
        if (! juce::File::isAbsolutePath (path) && folder == juce::File())
            return reply (text (notDone + "the project isn't saved yet, so it has no folder (save_project saves "
                                          "it).",
                                true));
        auto file = juce::File::isAbsolutePath (path) ? juce::File (path) : folder.getChildFile (path);
        if (exporting)
        {
            if (file.getFileExtension().isEmpty())
                file = file.withFileExtension ("json");
            if (const auto failed = teaching::exportTo (target, file); failed.isNotEmpty())
                return reply (text (notDone + failed, true));
            return reply (text (juce::JSON::toString (
                object ({ { "ok", true }, { "instrument", target.name }, { "file", file.getFullPathName() } }))));
        }
        const auto imported = teaching::importFrom (target, file);
        if (! imported.ok())
            return reply (text (notDone + imported.problem, true));
        return reply (text (juce::JSON::toString (teaching::toVar (imported, target))));
    }
    if (name == "learned_instruments")
    {
        InstrumentProfiles profiles (session.getSoundIndex().getFolder());
        profiles.load();
        return reply (text (juce::JSON::toString (instrumentbanks::learnedForAgents (
            profiles, session, arguments["find"].toString(), (bool)arguments["keys"]))));
    }
    if (name == "find_sounds")
    {
        const auto words = juce::StringArray::fromTokens (arguments["find"].toString().toLowerCase(), true);
        const auto role = arguments["role"].toString().toLowerCase().trim();
        const auto kind = arguments["kind"].toString().toLowerCase().trim();
        if (kind.isNotEmpty() && kind != "preset" && kind != "sample")
            return reply (text ("'kind' is \"preset\" or \"sample\".", true));
        const auto limit = arguments.hasProperty ("limit") ? juce::jlimit (1, 100, (int)arguments["limit"]) : 30;
        SoundIndex index (session.getSoundIndex().getFolder());
        index.load();
        if (index.instruments.empty() && index.samples.empty())
            return reply (text ("The sound index is empty: the user builds it in Options > Sound index (Update)."));
        const auto has = [&words] (const juce::String& about)
        {
            const auto lower = about.toLowerCase();
            return std::all_of (words.begin(), words.end(), [&] (const juce::String& w) { return lower.contains (w); });
        };
        juce::Array<juce::var> found;
        int matching = 0;
        if (kind != "sample")
            for (const auto& [key, instrument] : index.instruments)
                for (const auto& sound : instrument.sounds)
                {
                    if (sound.hasProperty ("problem") || (bool)sound["silent"])
                        continue;
                    const auto soundRole = sound["role"].toString();
                    if (role.isNotEmpty() && soundRole.toLowerCase() != role)
                        continue;
                    if (! has (sound["name"].toString() + " " + sound["category"].toString() + " " +
                               instrument.source.name + " " + soundRole))
                        continue;
                    if (++matching > limit)
                        continue;
                    auto row = object ({ { "kind", "preset" },
                                         { "name", sound["name"] },
                                         { "instrument", instrument.source.name },
                                         { "role", soundRole },
                                         { "device", parts::deviceJsonOf (instrument.source) } });
                    if (sound["category"].toString().isNotEmpty())
                        row.getDynamicObject()->setProperty ("category", sound["category"]);
                    found.add (row);
                }
        if (kind != "preset")
            for (const auto& sample : index.samples)
            {
                const auto& info = sample.info;
                if (info.hasProperty ("problem") || info["kind"].toString() == "long")
                    continue;
                const auto sampleClass = info["class"].toString();
                if (role.isNotEmpty() && sampleClass.toLowerCase() != role)
                    continue;
                if (! has (sample.path + " " + sampleClass + " " + info["kind"].toString()))
                    continue;
                if (++matching > limit)
                    continue;
                auto row = object ({ { "kind", "sample" },
                                     { "file", sample.path },
                                     { "sampleKind", info["kind"] },
                                     { "class", sampleClass },
                                     { "seconds", info["duration"] } });
                if ((double)info["tempo"] > 0.0)
                    row.getDynamicObject()->setProperty ("tempo", info["tempo"]);
                if (info["key"].toString().isNotEmpty())
                    row.getDynamicObject()->setProperty ("key", info["key"]);
                found.add (row);
            }
        auto answer = object ({ { "sounds", found } });
        if (matching > found.size())
            answer.getDynamicObject()->setProperty ("more", "the first " + juce::String (found.size()) + " of " +
                                                                juce::String (matching) +
                                                                ": give more words, a role or a kind to narrow them");
        return reply (text (juce::JSON::toString (answer)));
    }
    if (name == "import_audio")
    {
        if (! arguments["file"].isString() || arguments["file"].toString().isEmpty())
            return reply (text ("Give import_audio one file.", true));
        if (auto e = checkPaths (arguments); e.isNotEmpty())
            return reply (text (e + ".", true));
        const auto folder = session.getProjectFolder();
        if (folder == juce::File() || ! host.projectFolder || folder != host.projectFolder())
            return reply (text ("Save the project before importing audio into its folder.", true));
        const auto given = arguments["file"].toString();
        const auto file = juce::File::isAbsolutePath (given) ? juce::File (given) : folder.getChildFile (given);
        session.getAudioImports().clips (
            { file.getFullPathName() },
            [this, stillAlive = alive, reply] (const AudioImports::Item& item, bool)
            {
                if (! *stillAlive)
                    return;
                if (item.error.isNotEmpty())
                    return reply (text (item.error, true));
                const auto bpm = session.getProject().settings.tempoBpm;
                return reply (text (juce::JSON::toString (object (
                    { { "file", item.path },
                      { "seconds", item.seconds },
                      { "ticksAtSongTempo",
                        (juce::int64)std::llround (item.seconds * bpm / 60.0 * model::ticksPerQuarterNote) } }))));
            },
            [this, stillAlive = alive, sessionId, folder]
            {
                return *stillAlive && isEnabled() && findSession (sessionId) != nullptr &&
                       host.projectFolder() == folder;
            });
        return;
    }
    if (name == "audio_file_info")
    {
        if (auto e = checkPaths (arguments); e.isNotEmpty())
            return reply (text (e + ".", true));
        const auto given = arguments["file"].toString();
        const auto folder = host.projectFolder ? host.projectFolder() : juce::File();
        const auto file = juce::File::isAbsolutePath (given) || folder == juce::File() ? juce::File (given)
                                                                                       : folder.getChildFile (given);
        juce::AudioFormatManager formats;
        formats.registerBasicFormats();
        std::unique_ptr<juce::AudioFormatReader> reader (formats.createReaderFor (file));
        if (reader == nullptr || reader->sampleRate <= 0.0)
            return reply (
                text ("Can't read \"" + given + "\" as audio (missing, or not WAV, AIFF, FLAC, Ogg or MP3).", true));
        const auto seconds = (double)reader->lengthInSamples / reader->sampleRate;
        const auto bpm = session.getProject().settings.tempoBpm;
        auto answer = object (
            { { "file", file.getFullPathName() },
              { "seconds", seconds },
              { "ticksAtSongTempo", (juce::int64)std::llround (seconds * bpm / 60.0 * model::ticksPerQuarterNote) },
              { "songTempo", bpm },
              { "sampleRate", reader->sampleRate },
              { "channels", (int)reader->numChannels } });
        auto* o = answer.getDynamicObject();
        if (seconds <= 60.0)
        {
            // As the sound index measures a sample (a longer file is a song: only its length).
            const auto count = (int)reader->lengthInSamples;
            juce::AudioBuffer<float> all ((int)reader->numChannels, count), mono (1, count);
            reader->read (&all, 0, count, 0, true, true);
            mono.clear();
            for (int c = 0; c < all.getNumChannels(); ++c)
                mono.addFrom (0, 0, all, c, 0, count, 1.0f / (float)all.getNumChannels());
            const auto heard = sounds::describeSample (mono, reader->sampleRate, file);
            o->setProperty ("sampleKind", heard.kind);
            o->setProperty ("class", heard.sampleClass);
            o->setProperty ("classFrom", heard.classFrom);
            if (heard.tempo > 0.0)
            {
                o->setProperty ("tempo", heard.tempo);
                o->setProperty ("tempoFrom", heard.tempoFrom);
                o->setProperty ("bars", heard.bars);
            }
            if (heard.key.isNotEmpty())
            {
                o->setProperty ("key", heard.key);
                o->setProperty ("keyFrom", heard.keyFrom);
            }
        }
        else if (const auto tempo = model::bpmFromFileName (file.getFileName()))
            o->setProperty ("tempoFromName", *tempo);
        return reply (text (juce::JSON::toString (answer)));
    }
    if (name == "list_presets")
    {
        const auto device = (int)arguments["device"];
        const auto found = device > 0 ? cli::presets (session, device, arguments["find"].toString()) : juce::var();
        if (found.size() == 0)
            return reply (text ("There is no device " + arguments["device"].toString() +
                                    " in the song (song_summary shows the devices' ids).",
                                true));
        const auto& entry = found[0];
        if (auto* list = entry["presets"].getArray(); list != nullptr && list->size() > 300)
        {
            const auto all = list->size();
            list->removeRange (300, all - 300);
            entry.getDynamicObject()->setProperty ("more", "the first 300 of " + juce::String (all) +
                                                               ": give 'find' words to narrow them");
        }
        return reply (text (juce::JSON::toString (entry)));
    }
    if (name == "preset_folders")
    {
        const auto* device = session.getProject().findDevice (model::DeviceId { (uint32_t)(int)arguments["device"] });
        if (device == nullptr)
            return reply (text ("There is no device " + arguments["device"].toString() +
                                    " in the song (song_summary shows the devices' ids).",
                                true));
        if (device->kind != model::Device::Kind::plugin || device->plugin.format == "VST")
            return reply (text (model::getDeviceDisplayName (*device) +
                                    " takes no preset files: only plugins (VST3, CLAP, LV2) do. list_presets shows "
                                    "what it has.",
                                true));
        const auto indexFolder = session.getSoundIndex().getFolder();
        PresetFolders chosen (indexFolder != juce::File() ? indexFolder : SoundIndex::getDefaultFolder());
        chosen.load();
        const auto key = InstrumentPresets::libraryOf (*device);
        const auto adding = arguments["add"].toString().trim();
        const auto removing = arguments["remove"].toString().trim();
        if (adding.isNotEmpty())
        {
            if (! juce::File::isAbsolutePath (adding) || ! juce::File (adding).isDirectory())
                return reply (text ("Not added: " + adding + " is not a folder (give its full path).", true));
            if (! chosen.add (key, juce::File (adding)))
                return reply (text ("Not added: " + adding + " is not a folder.", true));
        }
        if (removing.isNotEmpty() && juce::File::isAbsolutePath (removing))
            chosen.remove (key, juce::File (removing));
        if (adding.isNotEmpty() || removing.isNotEmpty())
        {
            if (! chosen.save())
                return reply (text ("Not kept: Spinus could not write its list of preset folders.", true));
            pluginPresets::forgetFound (*device); // read again, with or without this folder
        }
        juce::Array<juce::var> folders;
        for (const auto& folder : chosen.get (key))
            folders.add (object ({ { "folder", folder.getFullPathName() },
                                   { "presetFiles", (int)InstrumentPresets::findStateFiles ({ folder }).size() } }));
        return reply (text (juce::JSON::toString (
            object ({ { "plugin", model::getDeviceDisplayName (*device) },
                      { "folders", folders },
                      { "note", folders.isEmpty()
                                    ? "No folder is chosen for this plugin: 'add' one."
                                    : "list_presets shows the presets; device.loadPreset loads one by name." } }))));
    }
    if (name == "vocal_notes")
    {
        markSeen (*agent);
        return reply (vocalNotes (arguments));
    }
    if (name == "listen_to_vocal")
    {
        const auto source = session.getTuner().getSourceFile (model::ClipId { (uint32_t)(int)arguments["clip"] });
        if (source == juce::File())
            return reply (text ("There is no audio clip " + arguments["clip"].toString() + ".", true));
        if (session.getTuner().getAnalysis (source).isObject())
            return reply (text ("Spinus has listened to this vocal already: vocal_notes lists its notes."));
        if (! host.listenToVocal)
            return reply (text ("Spinus can't listen to vocals for agents here.", true));
        return host.listenToVocal (source,
                                   [reply] (const juce::String& error)
                                   {
                                       reply (error.isEmpty() ? text ("Listened: vocal_notes lists its notes now.")
                                                              : text ("Not done: " + error, true));
                                   });
    }
    if (name == "match_vocal_to_melody")
        return reply (matchVocal (sessionId, arguments));
    if (name == "run_commands")
    {
        auto steps = arguments["steps"];
        if (steps.isString()) // a list sent as text
            steps = juce::JSON::parse (steps.toString());
        const auto error = apply (sessionId, steps, arguments["summary"].toString());
        return reply (error.isEmpty() ? text ("Done, as one undo step." + soundNotes())
                                      : text ("Not done: " + error, true));
    }
    if (name == "undo_last")
    {
        auto& history = session.getHistory();
        const auto steps = history.getUndoDescriptions();
        if (steps.isEmpty() || agent->own.count (history.getStateId()) == 0)
            return reply (text ("The newest undo step is not yours: nothing undone.", true));
        // Undoing its own change isn't the user's change: the agent knows the song as the undo leaves it, unless
        // something it hadn't seen came before.
        const bool upToDate = userChanges (*agent).isEmpty();
        history.undo();
        if (upToDate)
            markSeen (*agent);
        changes = juce::jmax (0, changes - 1);
        changed();
        return reply (text ("Undone: " + steps[steps.size() - 1].fromFirstOccurrenceOf ("Agent: ", false, false)));
    }
    if (name == "render")
        return render ((bool)arguments["stems"], arguments["reference"].toString().trim(), reply);
    if (name == "export_audio")
        return exportAudio (arguments, reply);

    // The project harness's tools, through the local AI service.
    if (! host.callHarnessTool || ! musicToolsOn())
    {
        juce::StringArray own;
        const auto native = nativeTools();
        for (auto& t : *native.getArray())
            own.add (t["name"].toString());
        return reply (text ("There is no tool \"" + name + "\" among Spinus's own (" + own.joinIntoString (", ") +
                                "). If it is one of the music tools (song_overview, write_part, add_part, "
                                "insert_bars, check...), they need AI turned on in Spinus (Options > AI); they then "
                                "join your tool list.",
                            true));
    }
    if (auto* listed = harnessTools.getArray())
    {
        bool known = false;
        for (auto& t : *listed)
            known = known || t["name"].toString() == name;
        if (! known && ! listed->isEmpty())
            return reply (text ("There is no tool \"" + name + "\": tools/list shows the tools.", true));
    }
    auto context = host.context ? host.context() : juce::var();
    if (auto* o = context.getDynamicObject(); o != nullptr && lastRender.isObject())
        o->setProperty ("measured", lastRender);
    // check also says where an instrument may not play what is written (SongChecks), the sounds listened to now.
    if (auto* o = context.getDynamicObject(); o != nullptr && name == "check")
    {
        InstrumentProfiles profiles (session.getSoundIndex().getFolder());
        profiles.load();
        o->setProperty ("songChecks", songchecks::toVar (songchecks::find (session, profiles, true)));
    }
    auto stillAlive = alive;
    host.callHarnessTool (
        name, arguments, context,
        [this, reply, name, sessionId, stillAlive] (const juce::var& result, const juce::String& error)
        {
            if (! *stillAlive)
                return;
            if (error.isNotEmpty())
                return reply (text (error, true));
            auto said = result["text"].toString();
            if ((bool)result["isError"])
                return reply (text (said, true));
            auto* agentNow = findSession (sessionId);
            if (name == "song_overview" && agentNow != nullptr)
                markSeen (*agentNow);
            const auto& proposal = result["proposal"];
            if (proposal.isObject())
            {
                if (agentNow == nullptr)
                    return reply (text ("Not done: this session ended. Initialize again to go on.", true));
                const auto failure = apply (sessionId, proposal["steps"], proposal["summary"].toString());
                if (failure.isNotEmpty())
                    return reply (text (said + "\nBut Spinus could not do it: " + failure, true));
                said << "\n(Done, as one undo step.)" << soundNotes();
            }
            reply (text (said));
        });
}

juce::String AgentInterface::checkPaths (const juce::var& value) const
{
    // Files a step names must be in the project's folder, the user's sample folders or Spinus's starter pack.
    if (auto* o = value.getDynamicObject())
    {
        for (auto& p : o->getProperties())
        {
            const auto key = p.name.toString();
            if (key == "file" || key == "files" || key == "path" || key == "folder" || key == "kit")
            {
                juce::Array<juce::var> named;
                if (p.value.isArray())
                    named = *p.value.getArray();
                else
                    named.add (p.value);
                for (auto& n : named)
                {
                    const auto path = n.toString();
                    // Relative: the project's own audio, never climbing out of it. A path that starts at a root
                    // ("/etc/x" is relative to the drive on Windows) is checked as absolute.
                    const auto rooted = path.startsWithChar ('/') || path.startsWithChar ('\\');
                    if (! juce::File::isAbsolutePath (path) && ! rooted)
                    {
                        if (path.replaceCharacter ('\\', '/').contains ("../") || path.endsWith (".."))
                            return "\"" + path + "\" climbs out of the project";
                        continue;
                    }
                    if (! juce::File::isAbsolutePath (path))
                        return "\"" + path + "\" is outside the project and your sample folders";
                    const juce::File file (path);
                    juce::Array<juce::File> allowed;
                    if (host.projectFolder)
                        allowed.add (host.projectFolder());
                    if (host.sampleFolders)
                        allowed.addArray (host.sampleFolders());
                    allowed.add (dsp::starter::findPack());
                    bool inside = false;
                    for (auto& folder : allowed)
                        inside = inside || (folder != juce::File() && file.isAChildOf (folder));
                    if (! inside)
                        return "\"" + path + "\" is outside the project and your sample folders";
                }
            }
            else if (auto e = checkPaths (p.value); e.isNotEmpty())
                return e;
        }
    }
    else if (auto* a = value.getArray())
        for (auto& item : *a)
            if (auto e = checkPaths (item); e.isNotEmpty())
                return e;
    return {};
}

juce::String AgentInterface::apply (const juce::String& sessionId, const juce::var& steps, const juce::String& summary)
{
    auto* agent = findSession (sessionId);
    if (agent == nullptr)
        return "this session ended: initialize again";
    if (! steps.isArray() || steps.getArray()->isEmpty())
        return "'steps' must be a list of steps, each {\"command\": ..., \"parameters\": {...}}";
    if (auto e = checkPaths (steps); e.isNotEmpty())
        return e;
    // {command, parameters} or {command, params}; actions (loadKit, loadSamples) are --run's, not here. A step's
    // "as" label becomes its number, so "$bass.channel" is "$2.channel" as Proposal reads it.
    std::map<juce::String, int> labels;
    std::function<juce::var (const juce::var&)> relabel = [&] (const juce::var& value) -> juce::var
    {
        if (value.isString())
        {
            const auto t = value.toString();
            if (! t.startsWithChar ('$'))
                return value;
            const auto label = t.substring (1).upToFirstOccurrenceOf (".", false, false);
            if (auto it = labels.find (label); it != labels.end())
                return "$" + juce::String (it->second) + t.fromFirstOccurrenceOf (label, false, false);
            return value;
        }
        if (auto* array = value.getArray())
        {
            juce::Array<juce::var> copy;
            for (auto& item : *array)
                copy.add (relabel (item));
            return copy;
        }
        if (auto* o = value.getDynamicObject())
        {
            auto* copy = new juce::DynamicObject();
            for (auto& p : o->getProperties())
                copy->setProperty (p.name, relabel (p.value));
            return juce::var (copy);
        }
        return value;
    };
    juce::Array<juce::var> normalised;
    for (auto& step : *steps.getArray())
    {
        if (! step.isObject())
            return "step " + juce::String (normalised.size() + 1) +
                   " is not a step: each is {\"command\": ..., \"parameters\": {...}}";
        if (step.hasProperty ("action"))
            return "\"action\" steps (loadKit, loadSamples) are for spinus --run: load kits and samples with "
                   "load_sounds here, and presets with device.loadPreset";
        normalised.add (object (
            { { "command", step["command"] },
              { "parameters", relabel (step.hasProperty ("parameters") ? step["parameters"] : step["params"]) } }));
        if (const auto label = step["as"].toString().trim(); label.isNotEmpty())
            labels[label] = normalised.size();
    }
    juce::String textError;
    const auto read = cli::readStepTexts (session, normalised, textError);
    if (textError.isNotEmpty())
        return textError;
    // The instruments as they are, when a step loads a preset: those it changes are listened to after.
    afterPreset.clear();
    std::map<uint32_t, model::Device> before;
    bool loadsPreset = false;
    for (const auto& step : normalised)
        loadsPreset = loadsPreset || step["command"].toString() == "device.loadPreset";
    if (loadsPreset)
        for (const auto& channel : session.getProject().channels)
            if (channel.instrument)
                before[channel.instrument->id.value] = *channel.instrument;
    const auto label = summary.isNotEmpty() ? summary : juce::String ("changes");
    auto proposal = Proposal::prepare (object ({ { "summary", label }, { "steps", read } }), session.getHistory());
    if (! proposal.canApply())
    {
        auto error = proposal.error.isNotEmpty() ? proposal.error : juce::String ("nothing to do");
        if (error.contains ("reference"))
            error << " (name an earlier step by its number from 1, \"$1.channel\", or by its \"as\" label)";
        return error;
    }
    proposal.undoName = "Agent: " + label;
    if (const auto done = proposal.apply (session.getHistory()); done.failed())
        return done.getErrorMessage();
    ++changes;
    agent->own.insert (session.getHistory().getStateId());
    markSeen (*agent);        // the agent knows the song as its own change left it
    lastRender = juce::var(); // the song changed: the last render's numbers no longer hold
    // A preset can make an instrument play away from its keys (a capo, a transposition, an octave): heard now,
    // on a copy, and said with the result so the part is written where it will sound.
    if (loadsPreset)
        for (const auto& channel : session.getProject().channels)
            if (channel.instrument)
                if (const auto was = before.find (channel.instrument->id.value);
                    was == before.end() || ! (was->second == *channel.instrument))
                {
                    const auto id = (int)channel.instrument->id.value;
                    const auto sound = cli::soundAfterPreset (session, id, session.getSoundIndex().getFolder());
                    const auto who = channel.name + " (device " + juce::String (id) + "): ";
                    if (const auto note = sound["note"].toString(); note.isNotEmpty())
                        afterPreset.add (who + note);
                    else if (sound.isObject() && ! (bool)sound["measured"])
                        afterPreset.add (who + "whether this sound plays at its keys was not measured (" +
                                         sound["notMeasured"].toString() + ")");
                }
    core::Logs::info ("agents", agent->name + ": " + label);
    changed();
    return {};
}

juce::String AgentInterface::soundNotes() const
{
    return afterPreset.isEmpty() ? juce::String() : "\n" + afterPreset.joinIntoString ("\n");
}

void AgentInterface::markSeen (AgentSession& agent)
{
    const auto& history = session.getHistory();
    agent.seenSteps = history.getUndoDescriptions();
    agent.seenStates = history.getUndoStateIds();
    agent.seenState = history.getStateId();
    agent.projectSwitched = false;
}

juce::String AgentInterface::userChanges (const AgentSession& agent) const
{
    if (agent.projectSwitched)
        return "The user opened another project in Spinus (or started a new one) since you last looked: what you "
               "knew of the song no longer holds, and Undo the agent's changes now starts from this project.";
    const auto& history = session.getHistory();
    if (history.getStateId() == agent.seenState)
        return {};
    const auto now = history.getUndoDescriptions();
    const auto& nowStates = history.getUndoStateIds();
    const auto& seen = agent.seenSteps;
    const auto& seenStates = agent.seenStates;
    // The steps both share (by the states they led to), then what was undone and what was made since.
    int same = 0;
    while (same < now.size() && same < seen.size() && (size_t)same < nowStates.size() &&
           (size_t)same < seenStates.size() && nowStates[(size_t)same] == seenStates[(size_t)same])
        ++same;
    const auto list = [] (const juce::StringArray& names)
    {
        juce::StringArray shown;
        for (int i = 0; i < juce::jmin (names.size(), 20); ++i)
            shown.add ("\"" + names[i] + "\"");
        if (names.size() > 20)
            shown.add ("and " + juce::String (names.size() - 20) + " more");
        return shown.joinIntoString ("; ");
    };
    const auto isOwn = [&agent] (const std::vector<uint64_t>& states, int i)
    { return (size_t)i < states.size() && agent.own.count (states[(size_t)i]) > 0; };
    const auto stripped = [] (const juce::String& step)
    { return step.fromFirstOccurrenceOf ("Agent: ", false, false); };
    juce::StringArray made, byAgents, undone;
    for (int i = same; i < now.size(); ++i)
    {
        if (isOwn (nowStates, i)) // its own step, redone by the user: as it knew it
            continue;
        if (now[i].startsWith ("Agent: "))
            byAgents.add (stripped (now[i]));
        else
            made.add (now[i]);
    }
    for (int i = seen.size(); --i >= same;)
        undone.add (isOwn (seenStates, i)            ? "yours: " + stripped (seen[i])
                    : seen[i].startsWith ("Agent: ") ? "another agent's: " + stripped (seen[i])
                                                     : seen[i]);
    juce::String said;
    if (! made.isEmpty())
        said << "The user made " << made.size() << (made.size() == 1 ? " change: " : " changes: ") << list (made)
             << ".";
    if (! byAgents.isEmpty())
        said << (said.isEmpty() ? "" : " ") << "Another agent made " << byAgents.size()
             << (byAgents.size() == 1 ? " change: " : " changes: ") << list (byAgents) << ".";
    if (! undone.isEmpty())
        said << (said.isEmpty() ? "" : " ") << "The user undid " << undone.size()
             << (undone.size() == 1 ? " step: " : " steps: ") << list (undone) << ".";
    return said;
}

bool AgentInterface::changesProject (const juce::String& tool) const
{
    if (tool == "run_commands" || tool == "undo_last" || tool == "match_vocal_to_melody")
        return true;
    if (auto* listed = harnessTools.getArray())
        for (auto& t : *listed)
            if (t["name"].toString() == tool)
                return ! (bool)t["annotations"]["readOnlyHint"];
    return false; // Spinus's other tools only read; an unknown tool fails on its own
}

juce::String AgentInterface::play (const juce::String& bars, bool loop)
{
    const auto& project = session.getProject();
    const auto barTicks = (model::Ticks)project.settings.timeSignature.barTicks();

    std::optional<Session::LoopRegion> range;
    const auto wanted = bars.trim();
    if (wanted.isNotEmpty())
    {
        // A section by its name (the first of that name), or "Chorus 2" for the second one.
        const auto sections = sectionsOf (project);
        for (auto& s : sections)
            if (! range && s.name.equalsIgnoreCase (wanted))
                range = Session::LoopRegion { s.start, s.end };
        for (auto& s : sections)
            if (! range && (s.name + " " + juce::String (s.number)).equalsIgnoreCase (wanted))
                range = Session::LoopRegion { s.start, s.end };
        if (! range && wanted.containsOnly ("0123456789- "))
        {
            const auto from = wanted.upToFirstOccurrenceOf ("-", false, false).trim().getIntValue();
            const auto to =
                wanted.contains ("-") ? wanted.fromFirstOccurrenceOf ("-", false, false).trim().getIntValue() : from;
            if (from >= 1 && to >= from)
                range = Session::LoopRegion { (from - 1) * barTicks, to * barTicks };
        }
        if (! range || range->end <= range->start)
        {
            juce::StringArray names;
            std::map<juce::String, int> count;
            for (auto& s : sections)
                ++count[s.name.toLowerCase()];
            for (auto& s : sections)
                names.add (count[s.name.toLowerCase()] > 1 ? s.name + " " + juce::String (s.number) : s.name);
            return "\"" + wanted + "\" isn't bars ('9' or '9-16', from 1) or a section's name from the Playlist's " +
                   "markers" +
                   (names.isEmpty() ? juce::String (" (there are none)") : " (" + names.joinIntoString (", ") + ")");
        }
    }

    session.stop();
    session.setMode (Session::Mode::song);
    if (range)
    {
        if (loop)
            session.setLoopRegion (Session::Mode::song, range);
        else if (auto current = session.getLoopRegion (Session::Mode::song);
                 current && (range->start < current->start || range->start >= current->end))
            session.setLoopRegion (Session::Mode::song, std::nullopt); // it would hold the playhead elsewhere
        const auto seconds = (double)range->start * 60.0 / juce::jmax (1.0, (double)project.settings.tempoBpm) /
                             model::ticksPerQuarterNote;
        session.getEdit().getTransport().setPosition (tracktion::TimePosition::fromSeconds (seconds));
    }
    session.play();
    return {};
}

void AgentInterface::render (bool stems, const juce::String& reference, const ToolReply& reply)
{
    // The reference to compare the mix with: an analyzed song, whose kept stems are measured the same way.
    const auto library = AnalysisLibrary::inAiFolder (settingsFile.getParentDirectory().getChildFile ("ai"));
    juce::String referenceKey;
    if (reference.isNotEmpty())
    {
        juce::String error;
        referenceKey = agents::describeSong (library, reference, false, {}, -1.0, -1.0, error)["song"].toString();
        if (error.isNotEmpty())
            return reply (text ("Not rendered: " + error, true));
    }
    const auto scratch = juce::File::getSpecialLocation (juce::File::tempDirectory)
                             .getChildFile ("spinus-agent-render-" + juce::Uuid().toString());
    scratch.createDirectory();
    engine::ExportSettings settings;
    settings.format = engine::ExportSettings::Format::wav24;
    settings.stems = stems;
    settings.tailSeconds = 2.0;
    if (host.projectFolder && host.projectFolder() != juce::File())
        settings.audioFolder = host.projectFolder().getChildFile ("audio");

    // Section times, from the markers (and "Start" before the first), in seconds (the tempo is constant).
    const auto& project = session.getProject();
    const auto secondsPerTick = 60.0 / juce::jmax (1.0, (double)project.settings.tempoBpm) / 960.0;
    std::vector<std::pair<juce::String, double>> marks;
    for (auto& s : sectionsOf (project))
        marks.emplace_back (s.name, (double)s.start * secondsPerTick);

    // Each stem's family (that of the channels playing into its insert), and the stems that are buses (other
    // inserts play into them: their sound is their parts' again).
    std::map<juce::String, juce::String> families;
    std::set<juce::String> buses;
    const auto stemNameOf = [&project] (model::InsertId id) -> juce::String
    {
        for (const auto& i : project.mixer.inserts)
            if (i.id == id)
                return juce::File::createLegalFileName (i.name);
        return {};
    };
    for (const auto& c : project.channels)
        if (const auto stem = stemNameOf (c.targetInsert); stem.isNotEmpty() && c.group.isNotEmpty())
            families.try_emplace (stem, c.group);
    for (const auto& i : project.mixer.inserts)
        if (const auto bus = stemNameOf (i.output); bus.isNotEmpty())
            buses.insert (bus);

    // The job is ours (freed with us if a render is still running); its callback only points back weakly.
    auto job = std::make_shared<std::unique_ptr<engine::ExportJob>>();
    std::weak_ptr<std::unique_ptr<engine::ExportJob>> weakJob = job;
    auto stillAlive = alive;
    *job = session.createExportJob (
        scratch.getChildFile ("Mix.wav"), settings,
        [this, reply, scratch, marks, weakJob, stillAlive, families, buses, library, referenceKey,
         played = cli::stemsChannelsPlay (project)] (const engine::ExportJob::Result& result)
        {
            struct Cleanup
            {
                juce::File folder;
                ~Cleanup() { folder.deleteRecursively(); }
            } cleanup { scratch };
            if (! *stillAlive)
                return;
            // Not freed here, inside its own callback: a moment later.
            juce::MessageManager::callAsync (
                [this, weakJob, stillAlive]
                {
                    if (*stillAlive)
                        std::erase_if (renders, [&] (const auto& r) { return r == weakJob.lock(); });
                });
            if (! result.ok || result.files.empty())
                return reply (text ("The render failed: " + result.error, true));
            const auto mixMeasure = mixmeasure::measure ({ result.files[0] });
            auto mix = mixmeasure::toVar (mixMeasure);
            juce::Array<juce::var> sections;
            juce::AudioFormatManager formats;
            formats.registerBasicFormats();
            if (std::unique_ptr<juce::AudioFormatReader> reader (formats.createReaderFor (result.files[0])); reader)
            {
                const auto end = (double)reader->lengthInSamples / reader->sampleRate;
                for (size_t i = 0; i < marks.size(); ++i)
                {
                    const auto to = i + 1 < marks.size() ? marks[i + 1].second : end;
                    if (to > marks[i].second)
                        sections.add (object (
                            { { "name", marks[i].first }, { "lufs", loudnessOf (*reader, marks[i].second, to) } }));
                }
            }
            juce::Array<juce::var> stemList, silent;
            std::vector<mixmeasure::Part> parts; // the stems that are not buses, for what is said of the mix
            std::vector<mixmeasure::TunedPart> tuned;
            for (size_t i = 1; i < result.files.size(); ++i)
            {
                const auto stemMeasure = mixmeasure::measure ({ result.files[i] });
                auto measured = mixmeasure::toVar (stemMeasure);
                auto* o = measured.getDynamicObject();
                const auto stemName =
                    result.files[i].getFileNameWithoutExtension().fromFirstOccurrenceOf (" ", false, false);
                o->setProperty ("name", stemName);
                if ((double)measured["soundingSeconds"] <= 0.0)
                    silent.add (stemName);
                else if (mixMeasure.ok) // how far under the mix it sits
                    o->setProperty ("level", std::round ((stemMeasure.lufs - mixMeasure.lufs) * 10.0) / 10.0);
                // How far its pitches are from the scale's notes, when it has clear ones.
                const auto tuning = mixmeasure::tuning (result.files[i]);
                if (tuning.measured)
                    o->setProperty ("tuningCents", std::round (tuning.cents * 10.0) / 10.0);
                tuned.push_back ({ stemName, tuning, played.contains (stemName) });
                if (! buses.contains (stemName))
                    parts.push_back ({ stemName, families.contains (stemName) ? families.at (stemName) : juce::String(),
                                       stemMeasure });
                stemList.add (measured);
            }
            lastRender = object ({ { "mix", mix }, { "sections", sections }, { "silentParts", silent } });
            // The parts tuned away from the others: said here, and by check until the song changes.
            if (const auto apart = mixmeasure::tuningProblems (tuned); ! apart.isEmpty())
                lastRender.getDynamicObject()->setProperty ("tuning", juce::var (apart));
            auto out = lastRender.clone();
            if (const auto clashing = mixmeasure::clashes (mixMeasure, parts); ! clashing.isEmpty())
                out.getDynamicObject()->setProperty ("clashes", juce::var (clashing));
            if (referenceKey.isNotEmpty())
            {
                if (const auto profile = mixmeasure::referenceProfile (library, referenceKey); profile.isObject())
                {
                    out.getDynamicObject()->setProperty ("reference", object ({ { "song", profile["song"] },
                                                                                { "mix", profile["mix"] },
                                                                                { "parts", profile["parts"] } }));
                    const auto differs = mixmeasure::compare (mixMeasure, parts, profile);
                    out.getDynamicObject()->setProperty (
                        "againstReference",
                        differs.isEmpty() ? juce::var ("close to the reference in loudness, range, tone, width and "
                                                       "balance")
                                          : juce::var (differs));
                }
                else
                    out.getDynamicObject()->setProperty ("againstReference",
                                                         "Spinus keeps no stems for that song, so there is nothing to "
                                                         "compare with (they are kept when a song is analyzed).");
            }
            if (result.warning.isNotEmpty()) // a plugin crashed: the numbers are without it
                out.getDynamicObject()->setProperty ("warning", result.warning);
            if (! stemList.isEmpty())
                out.getDynamicObject()->setProperty ("stems", stemList);
            // Numbers as measured, to two decimals at most (-16.9, not -16.899999999999999).
            reply (text (juce::JSON::toString (out, false, 2)));
        });
    if (*job == nullptr)
    {
        scratch.deleteRecursively();
        return reply (text ("Nothing to render: the song is empty.", true));
    }
    renders.push_back (job);
    (*job)->start();
}

void AgentInterface::compareCheckpointSound (const juce::var& arguments, const ToolReply& reply)
{
    auto* document = host.document ? host.document() : nullptr;
    if (document == nullptr)
        return reply (text ("Spinus has no checkpoints for agents here.", true));
    const auto all = document->getCheckpoints();
    auto find = [&] (const juce::String& wanted) -> std::optional<project::Checkpoint>
    {
        for (auto& c : all)
            if (c.name.equalsIgnoreCase (wanted.trim()))
                return c;
        return std::nullopt;
    };
    const auto from = find (arguments["from"].toString()), to = find (arguments["to"].toString());
    if (! from || ! to)
        return reply (text ("Not compared: 'sound' needs two checkpoints, 'from' and 'to', by their names as "
                            "list_checkpoints shows them (create_checkpoint keeps the project as it is now as "
                            "one).",
                            true));

    // Both rendered (each once: kept in the checkpoint), then measured.
    auto& audio = document->getCheckpointAudio();
    auto stillAlive = alive;
    auto measureBoth = [this, reply, stillAlive, from = *from, to = *to] (const juce::String& error)
    {
        if (! *stillAlive)
            return;
        if (error.isNotEmpty())
            return reply (text ("Not compared: a checkpoint could not be rendered: " + error, true));
        const auto a = mixmeasure::measure ({ CheckpointAudio::fileOf (from) });
        const auto b = mixmeasure::measure ({ CheckpointAudio::fileOf (to) });
        project::ProjectData dataA, dataB;
        juce::Array<juce::var> lines;
        if (ProjectDocument::loadCheckpoint (from, dataA).wasOk() &&
            ProjectDocument::loadCheckpoint (to, dataB).wasOk())
            for (auto& d : project::describeDifferences (dataA, dataB))
                lines.add (d.toString());

        // By ear, from the first to the second: only what a listener would notice.
        juce::Array<juce::var> heard;
        auto tenth = [] (double v) { return juce::String (std::abs (v), 1); };
        if (a.ok && b.ok)
        {
            if (const auto d = b.lufs - a.lufs; std::abs (d) >= 0.5)
                heard.add (tenth (d) + " LU " + (d > 0 ? "louder" : "quieter") +
                           " (match their loudness before judging which sounds better: louder tends to win)");
            if (const auto d = b.rangeLu - a.rangeLu; std::abs (d) >= 1.0)
                heard.add (tenth (d) + " LU " + (d > 0 ? "more" : "less") + " loudness range (" +
                           (d > 0 ? "more dynamic" : "more squeezed") + ")");
            if (const auto d = b.width - a.width; std::abs (d) >= 0.03)
                heard.add (d > 0 ? "wider" : "narrower");
            for (size_t band = 0; band < a.bands.size(); ++band)
                if (const auto d = b.bands[band] - a.bands[band]; std::abs (d) >= 1.0)
                    heard.add (tenth (d) + " dB " + (d > 0 ? "more " : "less ") + mixmeasure::bandNames()[(int)band]);
        }
        auto sound = object ({ { "from", mixmeasure::toVar (a) }, { "to", mixmeasure::toVar (b) } });
        sound.getDynamicObject()->setProperty (
            "heard", heard.isEmpty() ? juce::var ("They measure the same within what a listener would notice.")
                                     : juce::var (heard));
        reply (text (juce::JSON::toString (object ({ { "from", from.name },
                                                     { "to", to.name },
                                                     { "differences", lines },
                                                     { "sound", sound },
                                                     { "note", "What changed from the first to the second." } }),
                                           false, 2)));
    };
    audio.render (*from,
                  [&audio, to = *to, measureBoth, stillAlive] (const juce::String& error)
                  {
                      if (! *stillAlive)
                          return;
                      if (error.isNotEmpty())
                          return measureBoth (error);
                      audio.render (to, measureBoth);
                  });
}

void AgentInterface::copyStems (const AnalysisLibrary& library, const juce::var& kept, const juce::String& separation,
                                const ToolReply& reply)
{
    const auto folder = host.projectFolder ? host.projectFolder() : juce::File();
    if (folder == juce::File())
        return reply (text ("Not copied: the project isn't saved yet, so it has no folder for the stems "
                            "(save_project saves it).",
                            true));
    juce::String error;
    const auto model = agents::chooseSeparation (kept, separation, error);
    if (error.isNotEmpty())
        return reply (text ("Not copied: " + error, true));

    // Decoded on a thread of its own (seconds), into the cache the Analyzer uses for the same stems, then copied
    // into the project's audio folder as the Analyzer's Add to the project does.
    const auto id = ++lastStemCopy;
    auto restored = std::make_shared<std::map<juce::String, juce::File>>();
    stemCopies[id] = std::make_unique<BackgroundTask> (
        "Spinus agent stems",
        [library, key = kept["song"].toString(), model, restored,
         cache = folder.getChildFile ("cache").getChildFile ("analysis").getChildFile ("kept-stems")] (
            const std::function<bool()>& stop) { return library.restoreStems (key, model, cache, *restored, stop); },
        [this, id, reply, restored, folder, kept, model] (const juce::Result& result)
        {
            stemCopies.erase (id);
            if (result.failed())
                return reply (text ("Not copied: " + result.getErrorMessage(), true));
            juce::Array<juce::var> stems;
            for (const auto& [name, wav] : *restored)
            {
                juce::String relative;
                if (const auto imported = project::importAudioFile (folder, wav, relative); imported.failed())
                    return reply (text ("Not copied: " + imported.getErrorMessage(), true));
                stems.add (object ({ { "stem", name }, { "file", relative } }));
            }
            auto answer = object ({ { "song", kept["song"] },
                                    { "name", kept["name"] },
                                    { "separation", model },
                                    { "stems", stems },
                                    { "use", "Each 'file' is in the project's audio folder: clip.addAudio takes it "
                                             "as given." } });
            for (const auto* measured : { "tempo", "firstDownbeat" })
                if (kept.hasProperty (measured))
                    answer.getDynamicObject()->setProperty (measured, kept[measured]);
            reply (text (juce::JSON::toString (answer)));
        });
}

void AgentInterface::exportAudio (const juce::var& arguments, const ToolReply& reply)
{
    using Format = engine::ExportSettings::Format;
    const auto folder = host.projectFolder ? host.projectFolder() : juce::File();
    if (folder == juce::File())
        return reply (
            text ("Not exported: the project isn't saved yet, so it has no folder (save_project saves it).", true));
    engine::ExportSettings settings;
    settings.maxTailSeconds = engine::ExportSettings::ringOutSeconds; // as the Export dialog: rings out
    static const std::map<juce::String, Format> formats { { "wav16", Format::wav16 },      { "wav24", Format::wav24 },
                                                          { "wav32", Format::wav32Float }, { "flac", Format::flac },
                                                          { "mp3", Format::mp3 },          { "opus", Format::opus },
                                                          { "aac", Format::aac } };
    const auto formatName = arguments.hasProperty ("format") ? arguments["format"].toString() : juce::String ("wav24");
    const auto format = formats.find (formatName);
    if (format == formats.end())
        return reply (text ("Not exported: 'format' is one of wav16, wav24, wav32, flac, mp3, opus, aac.", true));
    settings.format = format->second;
    const auto rate = arguments.hasProperty ("sampleRate")
                          ? (int)arguments["sampleRate"]
                          : juce::roundToInt (session.getProject().settings.sampleRate);
    if (rate != 44100 && rate != 48000)
        return reply (text ("Not exported: 'sampleRate' is 44100 or 48000.", true));
    settings.sampleRate = (double)rate;
    settings.stems = (bool)arguments["stems"];
    if (arguments.hasProperty ("ending"))
    {
        const auto ending = engine::ExportSettings::endingNamed (arguments["ending"].toString());
        if (! ending)
            return reply (text ("Not exported: 'ending' is one of ringOut, cut, loop.", true));
        settings.ending = *ending;
    }
    if (arguments.hasProperty ("pattern"))
    {
        const model::PatternId pattern { (uint32_t)(int)arguments["pattern"] };
        if (! pattern.isValid() || session.getProject().findPattern (pattern) == nullptr)
            return reply (text ("Not exported: there is no pattern " + arguments["pattern"].toString() +
                                    " (song_summary lists the patterns).",
                                true));
        settings.pattern = pattern;
    }
    settings.audioFolder = folder.getChildFile ("audio");
    const auto title = session.getSongInfo().title;
    const auto given = arguments["name"].toString().trim();
    if (given.containsAnyOf ("/\\") || given == "." || given == "..")
        return reply (text ("Not exported: 'name' is a file name without folders.", true));
    auto name = juce::File::createLegalFileName (given.isNotEmpty() ? given : title.isNotEmpty() ? title : "Song");
    const auto extension = engine::ExportSettings::extensionFor (settings.format);
    if (name.endsWithIgnoreCase (extension))
        name = name.dropLastCharacters (extension.length());
    const auto destination = folder.getChildFile (name + extension);

    auto job = std::make_shared<std::unique_ptr<engine::ExportJob>>();
    std::weak_ptr<std::unique_ptr<engine::ExportJob>> weakJob = job;
    auto stillAlive = alive;
    *job = session.createExportJob (
        destination, settings,
        [this, reply, folder, weakJob, stillAlive] (const engine::ExportJob::Result& result)
        {
            if (! *stillAlive)
                return;
            juce::MessageManager::callAsync (
                [this, weakJob, stillAlive]
                {
                    if (*stillAlive)
                        std::erase_if (renders, [&] (const auto& r) { return r == weakJob.lock(); });
                });
            if (! result.ok || result.files.empty())
                return reply (text ("The export failed: " + result.error, true));
            juce::Array<juce::var> files;
            for (const auto& file : result.files)
                files.add (file.getRelativePathFrom (folder));
            auto answer = object ({ { "folder", folder.getFullPathName() }, { "files", files } });
            if (result.warning.isNotEmpty())
                answer.getDynamicObject()->setProperty ("warning", result.warning);
            reply (text (juce::JSON::toString (answer)));
        });
    if (*job == nullptr)
        return reply (text ("Nothing to export: the song is empty.", true));
    if (! (bool)arguments["replace"])
    {
        juce::StringArray there;
        for (const auto& file : (*job)->getPlannedFiles())
            if (file.exists())
                there.add (file.getFileName());
        if (! there.isEmpty())
            return reply (text ("Not exported: " + there.joinIntoString (", ") + (there.size() == 1 ? " is" : " are") +
                                    " already there. Give another 'name', or 'replace': true to replace.",
                                true));
    }
    renders.push_back (job);
    (*job)->start();
}

} // namespace spinus::ai
