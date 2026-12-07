#pragma once

#include "InstrumentProfiles.h"
#include "model/Automation.h"
#include "model/Model.h"

#include <juce_core/juce_core.h>

#include <optional>
#include <vector>

namespace spinus
{
class Session;
}

/** What to look at in a song's notes when an instrument may not be playing what was written: things a person
    hears at once ("the guitar is out of tune", "a high-pitched mistake") and an agent writing through commands
    cannot. Found from the project's notes, the instruments' learned profiles (InstrumentProfiles) and what was
    heard of their sounds (SoundPitch); nothing here plays or changes anything, except `find` with `playSounds`,
    which listens to copies of the instruments nobody hears.

    Each finding is a sentence in plain words with the bars it is about. They are things to look at, not errors:
    a chromatic passing note or a held bend can be meant. Plain data for the first three; message thread for
    partsOf and find. Never the audio thread. */
namespace spinus::songchecks
{

struct Finding
{
    juce::String text;
    int firstBar = 0, lastBar = 0; // the bars it is about, from 1 (0: the whole song)
    bool operator== (const Finding&) const = default;
};

/** A channel as the checks see it. */
struct Part
{
    model::ChannelId channel;
    juce::String name;
    bool drums = false; // drums, percussion or effects: no pitches to compare
    /** What its instrument's keys do, when Spinus has learned them (for the bank it plays). */
    std::optional<InstrumentProfiles::Profile> profile;
    /** How far above its keys its sound plays, in semitones (SoundPitch, with the channel's own pitch), when
        that was heard: its notes are compared where they sound. */
    int soundsSemitones = 0;
};

/** Notes on keys that do not play notes on the part's instrument, in the mode the part is in when each plays:
    per part, which keys, how many notes, the first bar and what the key was learned as ("key 102 (F#8) x7 from bar
    17: learned as 'a noise'"; "heard as" when only listening to the keys found it, the least sure source: a key
    that listening heard at another pitch is left alone). A key
    counts when its job is special or unused, when it is outside every key that
    plays, or when it is a switch key no note follows. The mode is the instrument's first, then the one whose
    entering key the part pressed last; a mode entered another way (a button in the plugin) may be on, so a key
    that has a job there is left alone. In a mode that plays chords from chord and pattern keys, those keys are
    how it is played. Nothing for a part without a learned profile. */
std::vector<Finding> keysThatDoNotPlay (const model::Project&, const std::vector<Part>&);

/** Two parts a semitone apart at the same time: per pair of pitched parts and per section (between the Playlist's
    markers, 4 bars or more), the share of the 16th steps both play in where one sounds a note and the other the
    note a semitone from it for half the step or more, neither playing the other's note too (a chord that holds
    both means it). Said from clashShare up, the worst first, eight at most. Only keys that play notes count. */
std::vector<Finding> semitoneClashes (const model::Project&, const std::vector<Part>&);
constexpr double clashShare = 0.2;

/** The pitch wheel (automation of a channel's pitch wheel, in the Playlist or a pattern): a curve that ends away
    from the centre while a later note of the channel starts before another curve takes over (the notes after
    it stay bent), and a bend drawn while two or more of the channel's notes sound (on many instruments only one
    note of a chord follows the wheel, or all of them go out of tune together). */
std::vector<Finding> pitchWheel (const model::Project&, const std::vector<Part>&);

/** The project's channels as parts: their learned profiles from `profiles` (for the bank each plays), which are
    drums (Spinus's drum instruments, a learned kit, or a name or group that says so), and how far from its keys
    each sounds when that was heard before (SoundPitch::known). */
std::vector<Part> partsOf (Session&, const InstrumentProfiles& profiles);

/** All of the above for the open project, and each instrument that plays away from its keys or is tuned away
    from the scale ("Rhythm Guitar: this sound plays 3 semitones above its keys..."). With `playSounds`, the
    instruments not heard yet with the sound they have are heard now (a second or two each, at most about ten
    seconds in all: the rest are left for the next time); without, only what was heard before is said. */
std::vector<Finding> find (Session&, const InstrumentProfiles& profiles, bool playSounds);

/** [{text, bars?: [first, last]}] for agents. */
juce::var toVar (const std::vector<Finding>&);

} // namespace spinus::songchecks
