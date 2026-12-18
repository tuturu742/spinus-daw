#pragma once

#include "InstrumentProfiles.h"

#include <juce_core/juce_core.h>

#include <array>

namespace spinus::model
{
struct Channel;
}

namespace spinus
{
class Session;
}

/** Which sample bank an instrument plays (InstrumentBank), for instruments whose keys depend on it
    (InstrumentProfiles::Profile::byBank): a sample player's .sfz file, a drum kit and its key map. Found the same
    way for every plugin, with no plugin's name in it: the files the plugin's saved sound names (its state, read
    through the wrappings hosts and plugins put around it: a host's binary XML, base64 text, file:// addresses),
    else the plugin's own name for its current program, else the name the user gave the channel's bank (Bank, in
    the Channel Rack's menu), which always wins. Message thread for the Session one. */
namespace spinus::instrumentbanks
{

/** The files a plugin's saved state names, in the order they first appear: absolute paths (or file://
    addresses) of files with an extension, as written in it, with / between folders. */
juce::StringArray filesNamedIn (const juce::MemoryBlock& state);

/** The bank a state names (filesNamedIn): every file in its id, the first one's name without its extension as
    its name. Not known when the state names no file. */
InstrumentBank fromState (const juce::MemoryBlock& state);
/** The bank a state file names (a saved sound's, a preset's). */
InstrumentBank fromStateFile (const juce::File& state);
/** The bank the user named (Bank › Name this bank...). */
InstrumentBank named (const juce::String& name);
/** The bank a program name stands for, when the state names no file. */
InstrumentBank fromProgram (const juce::String& programName);

/** The bank the channel's instrument plays now: the one its user named (model::Channel::bank), else the one its
    plugin's state names, else its program's (when the plugin has more than one). Not known for Spinus's own
    instruments and plugins that say nothing of a bank. */
InstrumentBank of (Session&, const model::Channel&);

/** The names a bank's own files give its keys (a drum kit's key map: which key is the kick), as a profile's keys:
    each named key plays, with the name as what it does, Source::manual (a person wrote the file down, so it
    counts above the plugin's names and listening: keyprobe::rankOf). Read from the files in the bank's id, with no
    plugin's name in it: in an XML file, every element with a key number (an attribute `note`, `key`, `pitch` or
    `midinote`, 0 to 127) and a name (`name`, `instr`, `instrument` or `label`); in a text file, lines
    `label_key<number>=<name>`. A name that is only a note's name says nothing and is left out; files over 4 MB
    are not read. All unknown when the files name nothing. */
std::array<InstrumentProfiles::Key, 128> keyNamesIn (const InstrumentBank&);
/** What agents are told of an instrument's keys when it plays `bank` (InstrumentProfiles::describeForAgents of
    InstrumentProfiles::get), or, when the loaded bank decides its keys and this bank isn't learned yet (or isn't
    known), {bank, learned: false, note} saying so, so an agent doesn't take another bank's keys for these. Void
    when there is nothing to tell. */
juce::var keysForAgents (const InstrumentProfiles&, const juce::String& instrument, const InstrumentBank&);
/** The channel's current bank or model, retaining any personal teaching unchanged. */
std::optional<InstrumentProfiles::Profile> forChannel (const InstrumentProfiles&, Session&, const model::Channel&);
/** Personal profiles and installed Wingfret instruments that can be added here, for agents:
    [{instrument (its name), device (channel.add's 'instrument'), modes?: [{name, goodFor?, plays (in words)}],
    banks?: [{bank (its name), preset? ("Learned banks/<name>" for device.loadPreset, when its sound was kept),
    note? (why it can't be loaded by name), plays?}]}]. A sample player whose bank decides its keys lists the
    banks learned for it; a bank named twice is listed once, the one that loads first. `find`: only those whose
    instrument or bank name has every word. `withKeys`: each mode's and bank's keys in full too
    (InstrumentProfiles::describeForAgents), with the notes on how to play; without it, an instrument or bank that
    has such notes says so (`howToPlay`: a hint to ask with the keys). */
juce::var learnedForAgents (const InstrumentProfiles&, Session&, const juce::String& find = {}, bool withKeys = false);
/** learnedForAgents in a few words, for the start of a task: [{instrument, banks?: [names]}]. */
juce::var learnedInShort (const InstrumentProfiles&, Session&);
/** keysForAgents for a channel's instrument, asking for its bank (of) only when the bank decides its keys. */
juce::var keysForAgents (const InstrumentProfiles&, Session&, const model::Channel&);

} // namespace spinus::instrumentbanks
