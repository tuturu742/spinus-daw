#pragma once

#include "InstrumentProfiles.h"
#include "SoundDescriptors.h"

#include <juce_core/juce_core.h>

#include <optional>
#include <vector>

namespace spinus
{
class Session;
}

namespace spinus::model
{
struct Device;
struct Channel;
} // namespace spinus::model

/** Whether an instrument, with the sound it has now, plays away from its keys: a preset can make it sound a
    whole number of semitones above or below the key played (a capo or a transposition saved in the sound), an
    octave away (many bass sounds), or a few cents sharp or flat (a sample library recorded off the scale). A part
    written at the right notes then sounds wrong against the others, and nothing in its notes shows it.

    Found by ear: a few keys in the middle are played on a copy of the instrument nobody hears (HiddenInstrument,
    offline, as KeyProbe hears keys) and the pitch of each is heard. It depends on the plugin's state, not on the
    instrument's learned profile, so what was heard is kept only in memory, by the instrument and its state: asked
    again with the same sound, the answer is there at once; with another sound, it is heard again. Nothing is
    written to the project or to the profiles. Message thread; never the audio thread. */
namespace spinus::soundpitch
{

struct Heard
{
    bool measured = false;
    int semitones = 0;     // how far above (below, when negative) its keys it sounds
    double cents = 0.0;    // and how far from the scale's notes beside that (0 when that could not be told)
    juce::String notHeard; // not measured: why, in a few words ("it made no sound")
    bool operator== (const Heard&) const = default;
};

struct Options
{
    std::vector<int> keys { 50, 57, 64, 69 }; // the keys played, a few in the middle
    int enterKey = -1;                        // a key pressed before each (the mode's entering key)
    double seconds = 4.0;                     // after two keys, stop once playing them took longer than this
};

/** Plays the keys and hears where they sound. Measured when at least two keys sound a clear pitch and most of
    them agree on how far it is from the key. */
Heard hear (const sounds::Player&, const Options& = {});

/** The keys to play for a mode (keysFor a mode not learned: the usual ones): four of its playing keys in the
    middle, and its entering key. None when the mode's keys do not play single notes (a chord mode, a drum kit). */
std::optional<Options> optionsFor (const InstrumentProfiles::Mode*);

/** The device's instrument as it sounds now (its plugin's state in the song), heard on a copy of it; kept by its
    state, so the same sound is heard once. Not measured (with why) when it is not there, makes no sound (a
    sampler still loading its samples), or plays no single notes. Takes a second or two the first time. */
Heard measure (Session&, const model::Device&, const Options& = {});
/** What was heard before for the device as it sounds now, if anything; never plays. */
std::optional<Heard> known (Session&, const model::Device&);

/** What to tell of it in words, or nothing when it plays at its keys. `channelCents`: the channel's own pitch
    (model::Channel::pitchCents), added to what was heard, so a sound corrected there is fine. `learnedOctaves`:
    the octaves the instrument's learned mode is known to sound from its keys (Mode::octaves): the same octaves
    heard are not said again. E.g. "this sound plays 3 semitones above its keys (a capo or a transposition saved in
    the sound): write the part 3 semitones lower, or change the setting that causes it". */
juce::String inWords (const Heard&, double channelCents = 0.0, int learnedOctaves = 0);

/** {measured, semitones?, cents?, note? (inWords), notMeasured? (why)} for agents. */
juce::var toVar (const Heard&, double channelCents = 0.0, int learnedOctaves = 0);

/** A channel's instrument for agents (toVar of measure, or of known when `play` is false; void when nothing is
    known or the channel has no instrument that plays notes): with the keys and octaves of its learned first mode,
    from `profiles`. */
juce::var forChannel (Session&, const InstrumentProfiles& profiles, const model::Channel&, bool play);

} // namespace spinus::soundpitch
