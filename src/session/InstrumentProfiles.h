#pragma once

#include <juce_core/juce_core.h>

#include <array>
#include <bitset>
#include <map>
#include <optional>
#include <vector>

namespace spinus
{

/** The keys an instrument (in one of its modes) plays as notes. Many sampled instruments use other keys as
    switches (a low C changes a guitar to palm mutes) or for other jobs (a strummer's chord keys), so a note that
    lands on one changes the instrument instead of playing it. The Track creator moves every note it plays on such
    an instrument onto these keys (fit): Listen, Play in Save this sound, the sounds added and the written song. */
struct PlayableKeys
{
    std::bitset<128> keys;

    /** Every key from `low` to `high`. */
    static PlayableKeys between (int low, int high);
    bool any() const noexcept { return keys.any(); }
    bool plays (int note) const noexcept { return note >= 0 && note < 128 && keys.test ((size_t)note); }
    int lowest() const noexcept;
    int highest() const noexcept;
    bool operator== (const PlayableKeys&) const = default;

    /** A note moved by octaves onto a playable key, as few as it takes (a phrase keeps its shape where it can; up
        before down when as far), or the nearest playable key when no octave of it plays. Unchanged with no keys. */
    int fit (int note) const noexcept;
    /** "E2 to G6", and how many keys between those do something else ("E2 to G6, 3 keys between do not play"). */
    juce::String describe() const;
};

/** The sample bank an instrument plays (a sample player's .sfz file, a drum kit and its key map), when what its
    keys do depends on it (InstrumentProfiles::Profile::byBank). `id` tells banks apart (the files the instrument's
    saved sound names, or the name the user gave it); `name` is what the user sees ("Growlybass"). Empty: not
    known. */
struct InstrumentBank
{
    juce::String id, name;
    bool isKnown() const noexcept { return id.isNotEmpty(); }
    bool operator== (const InstrumentBank&) const = default;
};

/** What Spinus knows of each instrument, by the sound index's instrument key: its playing modes and, for each,
    what every key does, how to enter the mode and what it suits. Kept beside the index's folder
    (`sound-profiles.json` next to it), like the user's roles (UserRoles), so it survives a new scan. The notes the
    user set before (Notes it plays, `sound-notes.json`) come in as the first mode's playing keys, and the old file
    goes once the profiles are saved.

    Every key's job records where Spinus learned it (the user now; probing, the plugin's own report and the manual
    later), and the user's word always wins. A profile holds facts (key numbers, names, a few words) and notes on
    how to play (Profile::howToPlay for the whole instrument, Mode::howToPlay for a mode): free text written in
    one's own words by the user or an agent, never text copied from a manual. Plain data: any thread but the audio
    thread, one at a time. */
class InstrumentProfiles
{
public:
    /** What a key does in a mode. */
    enum class Job
    {
        unknown,  // not learned yet
        plays,    // sounds as a note, at its pitch
        switches, // changes the articulation (palm mute, slide) or the mode instead of sounding
        special,  // another job in this mode (a chord key, a strum pattern, a mute)
        unused    // does nothing
    };
    enum class Source
    {
        user,
        probing,
        plugin,
        manual,
        bundled,
        imported, // from a profile file someone exported
        agent     // an agent taught it (teach_instrument)
    };
    struct Key
    {
        Job job = Job::unknown;
        juce::String what; // what it does, in a few words ("palm mute"); for switch and special keys
        Source source = Source::user;
        juce::String how; // its rule, when there is more to say ("press before the notes; a low velocity mutes more")
        bool operator== (const Key&) const = default;
    };
    /** Whether the mode plays chords or one note at a time. */
    enum class Voices
    {
        unknown,
        chords,
        one
    };
    struct Mode
    {
        juce::String name = "Normal";
        juce::String enter;   // how to enter it, in words ("the Strummer button"); empty: as the instrument opens
        int enterKey = -1;    // the switch key that enters it, if one does
        juce::String goodFor; // which parts it suits ("strummed rhythm, country and folk")
        Voices voices = Voices::unknown;
        std::array<Key, 128> keys {};
        // How many octaves from its keys it sounds, as listening heard (-1: a bass whose key 52 sounds E3, as 40
        // would on most instruments). Its keys stay what they are; a note meant to sound at a pitch goes on the key
        // 12 x octaves above it (keyFor).
        int octaves = 0;
        // How to play in this mode, in plain words over as many lines as it takes: playing techniques, which switch
        // keys to combine and when, what the wheels and other MIDI controllers do here. Written by the user or an
        // agent in their own words.
        juce::String howToPlay;

        /** The key that sounds `pitch` (a MIDI number as heard). */
        int keyFor (int pitch) const noexcept { return pitch - 12 * octaves; }
        /** The key to press for a note meant to sound at `pitch`: keyFor, moved by octaves onto a key that plays
            when it lands on one that does something else (a switch, a special key, a key that does not play). */
        int keyToSound (int pitch) const;

        /** The keys that play, if any is known to. */
        std::optional<PlayableKeys> playable() const;
        /** Sets keys `from` to `to` (in either order) to `key`. */
        void setKeys (int from, int to, const Key& key);
        bool operator== (const Mode&) const = default;
    };
    /** A manual of the instrument (Read the manual): a PDF or other file on this computer, or a web page, and
        the plugin version it was last read for (empty until read), so a profile can say it may be out of date
        after the plugin is updated. Only where the manual is, never its text. */
    struct Manual
    {
        juce::String source; // a file's full path, or a web page's address
        juce::String version;
        bool isWebPage() const { return source.startsWith ("https://") || source.startsWith ("http://"); }
        bool operator== (const Manual&) const = default;
    };
    struct Profile
    {
        std::vector<Mode> modes;
        std::vector<Manual> manuals;
        /** The loaded bank decides what the keys do (a sample player: sfz files, drum kits): the instrument's own
            profile then holds no modes, and each bank has a profile of its own (keyForBank), learned on a channel
            playing it. */
        bool byBank = false;
        juce::String bankName; // a bank's own profile: the bank's name, for the user and agents
        // How to play the instrument and what is possible, in plain words over as many lines as it takes: playing
        // techniques, what the pitch wheel, mod wheel and other MIDI controllers do and their range, which of the
        // plugin's settings to set (to turn a strummer on), what suits which genre. Written by the user or an agent
        // in their own words; a mode's own notes are Mode::howToPlay.
        juce::String howToPlay;
        /** Whether there is anything to keep: a mode, the byBank setting or notes. */
        bool holdsAnything() const { return ! modes.empty() || byBank || howToPlay.isNotEmpty(); }
        /** Whether it has notes on how to play, its own or a mode's. */
        bool hasHowToPlay() const;
        bool operator== (const Profile&) const = default;
    };

    explicit InstrumentProfiles (const juce::File& indexFolder);
    static juce::File fileIn (const juce::File& indexFolder)
    {
        return indexFolder.getSiblingFile ("sound-profiles.json");
    }
    /** Notes it plays, before profiles: read once into them. */
    static juce::File oldNotesFileIn (const juce::File& indexFolder)
    {
        return indexFolder.getSiblingFile ("sound-notes.json");
    }

    void load();
    bool save() const;

    /** The instrument's profile: the user's, else the one Spinus ships for it (bundled), else none. */
    std::optional<Profile> get (const juce::String& instrument) const;
    /** The profile for an instrument playing `bank`: when the loaded bank decides its keys (byBank), that bank's own
        (none for a bank not learned yet, or not known); else the instrument's, as get(). */
    std::optional<Profile> get (const juce::String& instrument, const InstrumentBank& bank) const;
    /** Whether the loaded bank decides what the instrument's keys do (Profile::byBank). */
    bool byBank (const juce::String& instrument) const;
    /** The key a bank's own profile is kept under, beside its instrument's. */
    static juce::String keyForBank (const juce::String& instrument, const InstrumentBank& bank)
    {
        return instrument + "|bank|" + bank.id;
    }
    /** The banks learned for an instrument: their keys' bank ids and names, as kept. */
    std::vector<InstrumentBank> banksOf (const juce::String& instrument) const;
    /** Every profile the user has, by key: an instrument's, and each bank's own (keyForBank). */
    const std::map<juce::String, Profile>& getAll() const noexcept { return profiles; }
    /** The sound that loads a learned bank: the plugin's state as it was when the bank was learned (kept in
        `bank-sounds` beside the profiles, by the bank's key), so the bank can be loaded again by its name (a
        preset in "Learned banks": pluginPresets). The file need not exist: a bank learned before sounds were
        kept has none. */
    juce::File bankSoundFile (const juce::String& bankKey) const;
    /** Keeps `state` (a plugin state file) as the sound that loads the bank. False when it could not be copied. */
    bool keepBankSound (const juce::String& bankKey, const juce::File& state) const;
    /** The category learned banks are listed under among a plugin's presets. */
    static constexpr const char* bankCategory = "Learned banks";
    /** Whether the user has a profile of their own for it (not only the bundled one). */
    bool hasOwn (const juce::String& instrument) const { return profiles.contains (instrument); }
    /** The profile Spinus ships for one of its own instruments or the free ones it gets, by the instrument's key
        (InstrumentPresets::libraryOf); none for others. They are files in packaging/share/instrument-profiles,
        each as an exported profile (toShared) with the key it is `for`, built into Spinus; their keys are
        Source::bundled. */
    static std::optional<Profile> bundled (const juce::String& instrument);
    /** Sets the instrument's profile (nullopt, or one with no modes, no notes and not byBank: forgotten). Not saved
       until save(). A bank's own profile goes under keyForBank. */
    void set (const juce::String& instrument, std::optional<Profile>);
    /** The keys the instrument plays as it opens (its first mode's), if they are known (for `bank`, as get()). */
    std::optional<PlayableKeys> playable (const juce::String& instrument) const;
    std::optional<PlayableKeys> playable (const juce::String& instrument, const InstrumentBank& bank) const;

    /** What the assistant and outside agents are told of an instrument's keys: per mode its name, how to enter it,
        what it suits, chords or one note, the keys that play (as runs, and in words: "E2 to G6") and its switch
        and special keys by number, name, job and rule (`how`), the playing keys that have a name (`named`: a kit's
       drums), the notes on how to play (`howToPlay`, the instrument's and each mode's; `howToPlayChords` is what
       Spinus itself says of a chord mode), and the bank they are for (a bank's own profile). Void when it plays
       every key in one mode and has no notes (nothing to tell). */
    static juce::var describeForAgents (const Profile&);

    static juce::String jobName (Job);
    static juce::String sourceName (Source);
    /** A profile as JSON, and back (a profile file's entry); nullopt when it holds no mode and no notes (and is not
        byBank). */
    static juce::var toVar (const Profile&);
    static std::optional<Profile> fromVar (const juce::var&);
    /** A profile as a file to share ({kind: "spinus.instrument-profile", version, instrument, profile}): the facts
        and the notes on how to play, and only the manuals that are web pages (a file on this computer means nothing
        elsewhere). */
    static juce::var toShared (const Profile&, const juce::String& instrumentName);
    /** A shared profile back, every key it knows marked as imported (`instrumentName`: the name it was exported
        under); nullopt when it is not one (`problem` says why). */
    static std::optional<Profile> fromShared (const juce::var&, juce::String& instrumentName, juce::String& problem);

private:
    juce::File file, oldNotes;
    std::map<juce::String, Profile> profiles;
};

/** "C#6", middle C being C5 as in the Piano roll. */
juce::String keyName (int note);

} // namespace spinus
