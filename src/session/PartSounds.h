#pragma once

#include "InstrumentProfiles.h"
#include "Session.h"
#include "SoundIndex.h"

#include <array>
#include <functional>
#include <optional>

/** Sounds of the sound index (SoundIndex) for a channel, and the sound helper's other jobs:
    - the roles a sound can play, as the user marks them (UserRoles) and the Sound index window lists them;
    - a sound of an instrument (a preset, or a sound the user saved with Save a sound) put into a channel's
      instrument, as the Analyzer does for a drum kit;
    - playing an instrument, listening to its keys and asking it for its key names, out of Spinus's process
      (spinus-plugin-scanner --sound-index), so a plugin that crashes or hangs takes only the helper down: the
      sound index's Listen, Learn this instrument.

    Plain data and blocking helper runs: any thread but the audio thread. */
namespace spinus::parts
{

/** drums, percussion, bass, sub, rhythm-guitar, acoustic-guitar, clean-guitar, lead-guitar, chords, piano, organ,
    pad, strings, choir, brass, woodwinds, arp, vocals, lead, counter, riser, impact: the roles the user can give a
    sound (UserRoles). */
const juce::StringArray& songRoles();
/** How the Sound index window names a role: "Synth chords", "Arpeggio", "Riser (effect)"... */
juce::String roleName (const juce::String& role);

/** A sound of an instrument of the index: one of its presets (an id; empty for the instrument as it opens), or a
    sound the user saved (SavedSounds: `state` is the file with the plugin's state). */
struct Choice
{
    SoundSource source;  // the instrument
    juce::String preset; // the preset's id, or a saved sound's ("saved:...")
    juce::String name;   // the preset's or the saved sound's name
    juce::File state;    // a sound the user saved: the plugin's state, put in place instead of a preset
};

/** The device that plays an instrument of the index, as channel.add's 'instrument' takes it. */
juce::var deviceJsonOf (const SoundSource&);

/** A choice's preset or saved sound into a channel's instrument (message thread): a saved sound as a state preset,
    a preset through the plugin's own way of loading presets. Nothing to do for the instrument as it opens. */
juce::Result loadChoice (Session&, model::ChannelId, const Choice&);

//==============================================================================
// Out of Spinus's process (spinus-plugin-scanner --sound-index: SoundRender's "render", "probe" and "keynames"
// modes), so a plugin that crashes or hangs takes only the helper down. Blocking: run them on a thread of their own.

/** The helper's request for an instrument (its "mode" set by the caller). */
juce::var instrumentRequest (const SoundSource&);

/** Plays the items (SoundRender's render mode: {id, preset, settings, notes, tail, output}, {id, cut}, {id, mix})
    and returns each item's {id, output} or {id, problem}; `problem` says why none came (the helper crashed,
    hung or the instrument did not load). */
juce::Array<juce::var> renderInHelper (const SoundIndexer::Options&, const SoundSource&,
                                       const juce::Array<juce::var>& items, const std::function<bool()>& shouldStop,
                                       juce::String& problem);

/** Listen to every key in the helper (KeyProbe): the instrument with the preset (an id; empty for its own sound; for
    a saved sound, `presetState` is the file with its state), in the mode `enterKey` enters (-1: as it opens).
    `progress` gets (keys done, keys in all). The keys heard, as a mode's (Source::probing; the others unknown); none
    when nothing could be heard (`problem` says why: it made no sound in tune, a crash, a hang, a stop). `octaves`
    gets how many octaves from their keys the keys sound (Mode::octaves). */
std::optional<std::array<InstrumentProfiles::Key, 128>>
probeInHelper (const SoundIndexer::Options&, const SoundSource&, const juce::String& preset,
               const juce::File& presetState, int enterKey, const std::function<bool()>& shouldStop,
               const std::function<void (int, int)>& progress, juce::String& problem, int* octaves = nullptr);

/** Ask the plugin (pluginkeys), in the helper: the names the instrument (with the preset, as for probeInHelper)
    gives its keys, as a mode's keys (Source::plugin; the others unknown). All unknown when it names none; none when
    it could not be asked (`problem` says why). */
std::optional<std::array<InstrumentProfiles::Key, 128>>
keyNamesInHelper (const SoundIndexer::Options&, const SoundSource&, const juce::String& preset,
                  const juce::File& presetState, const std::function<bool()>& shouldStop, juce::String& problem);

} // namespace spinus::parts
