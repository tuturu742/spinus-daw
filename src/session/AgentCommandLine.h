#pragma once

#include <juce_core/juce_core.h>

#include <functional>
#include <map>
#include <set>

namespace spinus
{
class Session;
class ProjectDocument;
} // namespace spinus

namespace spinus::model
{
struct Project;
}

/** Spinus from the command line, for scripts and AI agents (docs/user/command-line.md): no window, no audio
    device. The app's `--run`, `--check`, `--render`, `--describe` and `--commands` call these.

    A script is a JSON list of steps, each either a command, exactly as the CommandRegistry and
    commands.schema.json take it, or one of the few actions that change a device's sounds rather than the project:

        {"command": "channel.add", "params": {...}, "as": "bass"}
        {"action": "loadKit", "params": {"device": "$drums.device", "kit": "Magpie"}}
        {"action": "loadSamples", "params": {"device": "$keys.device", "files": ["Rhodes C4.wav"]}}

    Each command is one undo step, as a user's edit is. `as` names the step's result: a string parameter
    "$bass.channel" is that result's field, "$bass" a result that is not an object; "$3.channel" is the third
    step's. Message thread only. */
namespace spinus::cli
{

using Say = std::function<void (const juce::String&)>;

/** Replaces references ("$label.field", "$label", "$<step>.field") in strings anywhere in `value` with the
    earlier results they name. A reference that names nothing sets `error` (the first one) and stays as it is. */
juce::var resolveReferences (const juce::var& value, const std::map<juce::String, juce::var>& results,
                             juce::String& error);

/** Steps ([{command, parameters or params}]) with their automation points' `text` ("-12 dB", "30% L", "1.2 kHz")
    read as values for each clip's target, as --run reads them; the steps as they were when none has text. A text
    that can't be read sets `error` (the first one). A target made by an earlier step of the same list ("$3.device")
    can't be read yet: its points stay as they are, and the command says what is wrong. */
juce::var readStepTexts (Session&, const juce::var& steps, juce::String& error);

struct RunOptions
{
    juce::File scriptFolder; // relative file paths in parameters are looked for here first
    bool keepGoing = false;  // run the remaining steps after a failed one
};

/** Runs the steps on the session's project; `say` gets one JSON line per step ({step, command or action, ok,
    result or error}). Colours are only what the steps set (the spinus skills say how): nothing is coloured
    automatically. 0 when every step worked, 2 when one failed, 1 when `steps` is not a list of steps. */
int runSteps (Session&, const juce::var& steps, const RunOptions&, const Say& say);

/** Changes a device's sounds, as the device's window does (not an undo step): `action` "loadKit" ({device, kit}: a
    starter pack kit by name, "Spinus Synth Kit" or a .spinuskit file) on a Drum Machine, or "loadSamples" ({device,
    files, replace} on a Sampler; {device, files, pad} on a Drum Machine, one file per pad from `pad`, 1 to 16).
    --run's actions and the live interface's load_sounds. With `wait`, waits for the engine to make a device that
    was just added; without, such a device fails at once. */
juce::Result loadSounds (Session&, const juce::String& action, const juce::var& params, bool wait);

/** The Drum Machine's kits by name: the Spinus Synth Kit and the starter pack's. */
juce::StringArray kitNames();

/** The devices' problems that are new since the last look (Session::getDeviceProblems): a plugin that stopped
    answering or working in its own process and was switched off, one that waits in a window of its own, one that
    could not be loaded. Each as "device <id>: <what happened>", once, and again if it happens again after a
    reload. */
class DeviceProblemNews
{
public:
    juce::StringArray take (const Session&);

private:
    std::set<juce::String> told;
};

/** What the open project holds, for --check: tempo, key, length, channels, inserts (effects, sends,
    sidechains), patterns, lanes, clips, markers, and what is missing here (devices, audio files) under
    `problems`. `projectFolder` is where its audio/ folder is (none for an unsaved project). A channel whose
    instrument Spinus has learned (Learn this instrument) has `keys`: its modes, the keys that play and its switch
    keys (InstrumentProfiles::describeForAgents), from the profiles beside `profilesFolder` (the sound index's
    folder; SoundIndex::getDefaultFolder() when empty). A channel whose instrument was heard with the sound it has
    (SoundPitch) has `sound`: {measured, semitones, cents, note?} when it plays away from its keys; with
    `playSounds`, the instruments of the channels that play are heard now (a second or two each, about ten in all at
    most), without it only what was heard before is told. `lookAt` lists, in plain words with bars, where an
    instrument may not play what is written (SongChecks): sounds that play away from their keys, notes on keys that
    do not play notes, parts a semitone apart, the pitch wheel left bent. They are not `problems`. */
juce::var summarize (Session&, const juce::File& projectFolder, const juce::File& profilesFolder = {},
                     bool playSounds = false);

/** The stems (as the render names them, "<insert's name>") that channels play straight into: the parts whose
    tuning is compared (mixmeasure::tuningProblems); a reverb's or a bus's stem only carries other parts' sound. */
std::set<juce::String> stemsChannelsPlay (const model::Project&);

/** After a step that loaded a preset on a channel's instrument (device.loadPreset): whether the sound now plays
    away from its keys, heard on a copy (SoundPitch): {measured, semitones, cents, note?} or {measured: false,
    notMeasured}. Void when `device` is not a channel's instrument that plays notes. `profilesFolder` as for
    summarize. */
juce::var soundAfterPreset (Session&, int device, const juce::File& profilesFolder = {});

/** A device for --describe: its parameters (ID, name, the value it shows at 0, 0.25, 0.5, 0.75 and 1, and for
    a choice or switch every value by name, `choices`), its
    presets (3x Osc), its pads and kits (Drum Machine). Made on the session's project for a moment and removed
    again (undone). An object with `error` when the type is unknown or its plugin is not installed. */
juce::var describe (Session&, const juce::String& stockType);

/** The presets device.loadPreset can load on the open project's devices, for --presets and the live interface's
    list_presets: [{device, name, presets: [{name, category}]}], for one device (when `device` is set) or every
    one that has presets; `find` keeps the presets whose name or category holds all its words. A device whose
    plugin can't be loaded here has `problem`; one of Spinus's own devices other than 3x Osc, asked for by its id,
    has none and a `note` saying how its sound changes instead. */
juce::var presets (Session&, int device, const juce::String& find);

/** The stock types --describe all covers: Spinus's own devices and the bundled ones installed here. */
juce::StringArray describableTypes (Session&);

/** The bundled (free) devices that are not installed here, with how to get them: --describe all's last line. */
juce::var notInstalled (Session&);

/** The command-line usage, one option per line, for --help. */
juce::String usage();

/** The port for the live interface for agents, for this run only (a second Spinus on the same settings): the
    value after `--agent-port`, else `environment` (the SPINUS_AGENT_PORT variable's value). 0 when neither is
    given; a value that is not a port from 1024 to 65535 sets `error` (and gives 0). */
int agentPortAtStart (const juce::StringArray& args, const juce::String& environment, juce::String& error);

/** The first argument that looks like an option ("--x", "-h") but is not one of Spinus's; empty when there is
    none. Values after an option (a file, a number) are not options. */
juce::String unknownOption (const juce::StringArray& args);

/** A rendered file's length, integrated loudness (LUFS) and true peak (dBTP): WAV or FLAC. */
juce::var measureFile (const juce::File&);

/** Renders the open project (the song, as File > Export does) to `out` (.wav, .flac, .opus or .mp3 by its
    extension), and one file per insert into `stems` when that is set; says a JSON line with what it measured (each
    stem with its `tuningCents` when it has clear pitches, and `tuning`: the parts tuned away from the others).
    0 on success. With `loop` the files are exactly as long as the song, the ring-out (`tailSeconds` of it) mixed
    into their start. */
int render (Session&, const juce::File& audioFolder, const juce::File& out, const juce::File& stems, double tailSeconds,
            const Say& say, bool loop = false);

} // namespace spinus::cli
