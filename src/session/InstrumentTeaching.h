#pragma once

#include "InstrumentProfiles.h"
#include "ManualReading.h"
#include "Session.h"

namespace spinus::teaching
{

/** The profile a device's instrument keeps what is known of it in: the instrument's own, or, when its loaded bank
    decides its keys (Profile::byBank), the own profile of the bank its channel plays. */
struct Target
{
    juce::String key, name; // the profile's key (InstrumentPresets::libraryOf, or keyForBank), the instrument's name
    juce::String bankName;  // the bank's name, for a bank's own profile
    juce::File indexFolder; // the sound index's folder, beside which the profiles are kept
    juce::String problem;   // why there is none (no such device, an effect, a bank that isn't known)
    bool ok() const { return problem.isEmpty(); }
};
/** The target for a device of the open song, which must be a channel's instrument. Message thread. */
Target targetOf (Session&, model::DeviceId, const juce::File& indexFolder);

/** What teaching changed in a profile. */
struct Taught
{
    juce::String problem;                // why nothing was taught (the input is wrong, the file could not be saved)
    InstrumentProfiles::Profile profile; // as saved
    juce::StringArray changed;           // what changed, in words ("mode Strummer added", "mode Normal: 12 keys")
    int keysSet = 0;                     // keys whose job, name or rule changed
    int keysLeftAlone = 0;               // keys the user set, left as they are
    bool ok() const { return problem.isEmpty(); }
};

/** What an agent worked out of an instrument, written into its profile (the agents' teach_instrument) and saved.
    `input` is {howToPlay, modes: [{name, enter, enterKey, goodFor, voices: "chords" | "one" | "unknown", octaves,
    howToPlay, keys: [{from, to, job: "plays" | "switches" | "special" | "unused", what, how}]}]}, a merge: what is
    given replaces what was there, what is left out stays. A mode is matched by its name, whatever the case, and
    added when there is none. The keys written are Source::agent, each run replacing what those keys were, but a key
    the user set stays as they set it (counted in keysLeftAlone). All of the input is checked before anything
    changes. Not the audio thread. */
Taught teach (const Target&, const juce::var& input);
/** {ok, instrument, bank, changed, keysSet, keysLeftAlone, note, keys (InstrumentProfiles::describeForAgents),
    problem}. */
juce::var toVar (const Taught&, const Target&);

/** The target's profile written to `file` as a profile to share (InstrumentProfiles::toShared, as the window's
    Export... writes it). Returns what went wrong, or nothing. */
juce::String exportTo (const Target&, const juce::File& file);

/** A shared profile as a proposal for a profile (the window's Import..., the agents' import_instrument_profile):
    its modes and notes, applied with manualreading::apply. `fileName` is what the user is told it came from. */
manualreading::Reading readingOf (const InstrumentProfiles::Profile& shared, const juce::String& fileName);

/** A shared profile file read into the target's profile and saved, as the window's Import... then Apply and Save:
    modes it lacks are added, fields that are empty are filled, and the file's keys are taken except where the
    user set a key (manualreading::apply). */
struct Imported
{
    juce::String problem;
    InstrumentProfiles::Profile profile; // as saved
    juce::String exportedFor;            // the instrument's name the file was exported under
    int changed = 0;                     // how many things changed
    bool ok() const { return problem.isEmpty(); }
};
Imported importFrom (const Target&, const juce::File& file);
juce::var toVar (const Imported&, const Target&);

} // namespace spinus::teaching
