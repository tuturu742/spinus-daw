#include "InstrumentTeaching.h"

#include "InstrumentBanks.h"
#include "InstrumentPresets.h"
#include "model/StockDevices.h"

#include <cmath>

namespace spinus::teaching
{

namespace
{
using Profile = InstrumentProfiles::Profile;
using Mode = InstrumentProfiles::Mode;
using Key = InstrumentProfiles::Key;
using Job = InstrumentProfiles::Job;
using Voices = InstrumentProfiles::Voices;
using Source = InstrumentProfiles::Source;

constexpr int longestNotes = 20000; // characters of how-to-play notes, for the instrument or a mode

/** What is known for the target so far: its own profile (or the one Spinus ships), else nothing yet. */
Profile startOf (const InstrumentProfiles& profiles, const Target& target)
{
    auto profile = profiles.get (target.key).value_or (Profile {});
    if (target.bankName.isNotEmpty())
    {
        profile.byBank = false;
        profile.bankName = target.bankName;
    }
    return profile;
}

bool isWholeNumber (const juce::var& v)
{
    return v.isInt() || v.isInt64() || (v.isDouble() && std::abs ((double)v - std::round ((double)v)) < 1.0e-9);
}

/** One mode as given: what to set (only the fields given) and its key runs. */
struct GivenMode
{
    juce::String name;
    std::optional<juce::String> enter, goodFor, howToPlay;
    std::optional<int> enterKey, octaves;
    std::optional<Voices> voices;
    struct Run
    {
        int from = 0, to = 0;
        Key key;
    };
    std::vector<Run> runs;
};

/** A text field: fine when left out; `problem` says what is wrong otherwise. */
bool readText (const juce::var& from, const char* field, const juce::String& where, int longest,
               std::optional<juce::String>& into, juce::String& problem)
{
    if (! from.hasProperty (field))
        return true;
    if (! from[field].isString())
    {
        problem = where + "'" + field + "' is text.";
        return false;
    }
    const auto text = from[field].toString().trim();
    if (text.length() > longest)
    {
        problem = where + "'" + field + "' is too long (" + juce::String (text.length()) + " characters; " +
                  juce::String (longest) + " at most).";
        return false;
    }
    into = text;
    return true;
}

bool readNumber (const juce::var& from, const char* field, const juce::String& where, int low, int high,
                 std::optional<int>& into, juce::String& problem)
{
    if (! from.hasProperty (field))
        return true;
    if (! isWholeNumber (from[field]) || (int)from[field] < low || (int)from[field] > high)
    {
        problem =
            where + "'" + field + "' is a whole number from " + juce::String (low) + " to " + juce::String (high) + ".";
        return false;
    }
    into = (int)from[field];
    return true;
}

std::optional<GivenMode> readMode (const juce::var& m, int index, juce::String& problem)
{
    auto where = "modes[" + juce::String (index) + "]: ";
    if (! m.isObject())
    {
        problem = where + "a mode is an object with a 'name'.";
        return std::nullopt;
    }
    GivenMode given;
    given.name = m["name"].isString() ? m["name"].toString().trim() : juce::String();
    if (given.name.isEmpty())
    {
        problem = where + "give the mode's 'name' (an existing mode's to change it, a new one to add a mode).";
        return std::nullopt;
    }
    if (given.name.length() > 80)
    {
        problem = where + "'name' is too long (80 characters at most).";
        return std::nullopt;
    }
    where = "mode \"" + given.name + "\": ";
    if (! readText (m, "enter", where, 300, given.enter, problem) ||
        ! readText (m, "goodFor", where, 300, given.goodFor, problem) ||
        ! readText (m, "howToPlay", where, longestNotes, given.howToPlay, problem) ||
        ! readNumber (m, "enterKey", where, -1, 127, given.enterKey, problem) ||
        ! readNumber (m, "octaves", where, -3, 3, given.octaves, problem))
        return std::nullopt;
    if (m.hasProperty ("voices"))
    {
        const auto voices = m["voices"].toString();
        if (voices == "chords")
            given.voices = Voices::chords;
        else if (voices == "one")
            given.voices = Voices::one;
        else if (voices == "unknown")
            given.voices = Voices::unknown;
        else
        {
            problem = where + "'voices' is \"chords\" or \"one\" (\"unknown\" when it isn't known).";
            return std::nullopt;
        }
    }
    if (m.hasProperty ("keys"))
    {
        const auto* keys = m["keys"].getArray();
        if (keys == nullptr)
        {
            problem = where + "'keys' is a list of {from, to, job, what, how}.";
            return std::nullopt;
        }
        for (int k = 0; k < keys->size(); ++k)
        {
            const auto& r = keys->getReference (k);
            const auto at = where + "keys[" + juce::String (k) + "]: ";
            GivenMode::Run run;
            std::optional<int> from, to;
            std::optional<juce::String> what, how;
            if (! r.isObject() || ! r.hasProperty ("from"))
            {
                problem = at + "give 'from' (a MIDI key number, 0 to 127) and 'job'.";
                return std::nullopt;
            }
            if (! readNumber (r, "from", at, 0, 127, from, problem) ||
                ! readNumber (r, "to", at, 0, 127, to, problem) || ! readText (r, "what", at, 120, what, problem) ||
                ! readText (r, "how", at, 600, how, problem))
                return std::nullopt;
            const auto job = r["job"].toString();
            if (job == "plays")
                run.key.job = Job::plays;
            else if (job == "switches" || job == "switch")
                run.key.job = Job::switches;
            else if (job == "special")
                run.key.job = Job::special;
            else if (job == "unused")
                run.key.job = Job::unused;
            else
            {
                problem = at + "'job' is one of \"plays\", \"switches\", \"special\", \"unused\".";
                return std::nullopt;
            }
            const int first = from.value_or (0);
            run.from = juce::jmin (first, to.value_or (first));
            run.to = juce::jmax (first, to.value_or (first));
            run.key.what = what.value_or (juce::String());
            run.key.how = how.value_or (juce::String());
            run.key.source = Source::agent;
            given.runs.push_back (std::move (run));
        }
    }
    return given;
}
} // namespace

Target targetOf (Session& session, model::DeviceId id, const juce::File& indexFolder)
{
    Target target;
    target.indexFolder = indexFolder;
    const model::Channel* channel = nullptr;
    for (const auto& c : session.getProject().channels)
        if (c.instrument && c.instrument->id == id)
            channel = &c;
    if (channel == nullptr || ! channel->instrument)
    {
        target.problem = session.getProject().findDevice (id) != nullptr
                             ? "device " + juce::String ((int)id.value) +
                                   " is not a channel's instrument (song_summary shows each channel's instrument "
                                   "with its id)."
                             : "there is no device " + juce::String ((int)id.value) + " in the song.";
        return target;
    }
    const auto instrument = InstrumentPresets::libraryOf (*channel->instrument);
    target.key = instrument;
    target.name = model::getDeviceDisplayName (*channel->instrument);
    // When the loaded bank decides its keys, what is known is kept for the bank this channel plays.
    InstrumentProfiles profiles (indexFolder);
    profiles.load();
    if (profiles.byBank (instrument))
    {
        const auto bank = instrumentbanks::of (session, *channel);
        if (! bank.isKnown())
        {
            target.problem = "what " + target.name +
                             "'s keys do depends on the bank it plays, and Spinus can't tell which bank this "
                             "channel plays: name it first (Bank, in the channel's menu, or channel.set with a "
                             "bank).";
            return target;
        }
        target.key = InstrumentProfiles::keyForBank (instrument, bank);
        target.bankName = bank.name;
    }
    return target;
}

Taught teach (const Target& target, const juce::var& input)
{
    Taught taught;
    if (! target.ok())
    {
        taught.problem = target.problem;
        return taught;
    }
    // All of it is read and checked first: nothing changes when a part of it is wrong.
    std::optional<juce::String> notes;
    if (! readText (input, "howToPlay", {}, longestNotes, notes, taught.problem))
        return taught;
    std::vector<GivenMode> modes;
    if (input.hasProperty ("modes"))
    {
        const auto* list = input["modes"].getArray();
        if (list == nullptr)
        {
            taught.problem = "'modes' is a list of modes, each with a 'name'.";
            return taught;
        }
        for (int i = 0; i < list->size(); ++i)
        {
            auto mode = readMode (list->getReference (i), i, taught.problem);
            if (! mode.has_value())
                return taught;
            modes.push_back (std::move (*mode));
        }
    }
    if (! notes.has_value() && modes.empty())
    {
        taught.problem = "give 'howToPlay' (how the instrument is played, in your own words), 'modes', or both.";
        return taught;
    }

    InstrumentProfiles profiles (target.indexFolder);
    profiles.load();
    auto profile = startOf (profiles, target);
    if (notes.has_value() && profile.howToPlay != *notes)
    {
        profile.howToPlay = *notes;
        taught.changed.add (notes->isEmpty() ? "the instrument's notes on how to play it removed"
                                             : "the instrument's notes on how to play it");
    }
    for (const auto& given : modes)
    {
        auto found = std::find_if (profile.modes.begin(), profile.modes.end(),
                                   [&] (const Mode& m) { return m.name.equalsIgnoreCase (given.name); });
        const auto added = found == profile.modes.end();
        if (added)
        {
            Mode mode;
            mode.name = given.name;
            profile.modes.push_back (std::move (mode));
            found = profile.modes.end() - 1;
        }
        auto& mode = *found;
        juce::StringArray fields;
        const auto set = [&fields] (auto& field, const auto& value, const char* said)
        {
            if (value.has_value() && field != *value)
            {
                field = *value;
                fields.add (said);
            }
        };
        set (mode.enter, given.enter, "how to enter it");
        set (mode.enterKey, given.enterKey, "the key that enters it");
        set (mode.goodFor, given.goodFor, "what it suits");
        set (mode.voices, given.voices, "chords or one note");
        set (mode.octaves, given.octaves, "the octave its keys sound in");
        set (mode.howToPlay, given.howToPlay, "its notes on how to play");
        int keys = 0;
        for (const auto& run : given.runs)
            for (int n = run.from; n <= run.to; ++n)
            {
                auto& key = mode.keys[(size_t)n];
                if (key.job == run.key.job && key.what == run.key.what && key.how == run.key.how)
                    continue; // as it is already, whoever said so
                if (key.job != Job::unknown && key.source == Source::user)
                {
                    ++taught.keysLeftAlone; // the user's word wins
                    continue;
                }
                key = run.key;
                ++keys;
            }
        if (keys > 0)
            fields.add (juce::String (keys) + (keys == 1 ? " key" : " keys"));
        taught.keysSet += keys;
        if (added)
            taught.changed.add ("mode " + mode.name + " added" +
                                (fields.isEmpty() ? juce::String() : " (" + fields.joinIntoString (", ") + ")"));
        else if (! fields.isEmpty())
            taught.changed.add ("mode " + mode.name + ": " + fields.joinIntoString (", "));
    }
    // Notes alone still belong to an instrument with a mode: the one it opens in.
    if (profile.modes.empty() && profile.howToPlay.isNotEmpty())
        profile.modes.emplace_back();
    if (! taught.changed.isEmpty())
    {
        profiles.set (target.key, profile);
        if (! profiles.save())
        {
            taught.problem = "what you taught could not be saved.";
            return taught;
        }
    }
    taught.profile = std::move (profile);
    return taught;
}

juce::var toVar (const Taught& taught, const Target& target)
{
    auto* o = new juce::DynamicObject();
    o->setProperty ("ok", taught.ok());
    o->setProperty ("instrument", target.name);
    if (target.bankName.isNotEmpty())
        o->setProperty ("bank", target.bankName);
    if (! taught.ok())
    {
        o->setProperty ("problem", taught.problem);
        return juce::var (o);
    }
    juce::Array<juce::var> changed;
    for (const auto& c : taught.changed)
        changed.add (c);
    o->setProperty ("changed", changed);
    o->setProperty ("keysSet", taught.keysSet);
    o->setProperty ("keysLeftAlone", taught.keysLeftAlone);
    if (taught.keysLeftAlone > 0)
        o->setProperty ("note", juce::String (taught.keysLeftAlone) +
                                    (taught.keysLeftAlone == 1 ? " key the user set was" : " keys the user set were") +
                                    " left as they set " + (taught.keysLeftAlone == 1 ? "it" : "them") +
                                    ": the user's word wins (they can change them in Learn this instrument)");
    else if (taught.changed.isEmpty())
        o->setProperty ("note", "nothing changed: the profile already says all of this");
    if (const auto keys = InstrumentProfiles::describeForAgents (taught.profile); ! keys.isVoid())
        o->setProperty ("keys", keys);
    else
        o->setProperty ("keys", "it plays every key as a note");
    return juce::var (o);
}

juce::String exportTo (const Target& target, const juce::File& file)
{
    if (! target.ok())
        return target.problem;
    InstrumentProfiles profiles (target.indexFolder);
    profiles.load();
    const auto profile = profiles.get (target.key);
    if (! profile.has_value() || ! profile->holdsAnything())
        return "Spinus knows nothing of " + target.name +
               (target.bankName.isNotEmpty() ? " playing " + target.bankName : juce::String()) +
               " yet: learn it (learn_instrument) or teach it (teach_instrument) first.";
    if (! file.getParentDirectory().createDirectory().wasOk() ||
        ! file.replaceWithText (juce::JSON::toString (InstrumentProfiles::toShared (*profile, target.name))))
        return file.getFullPathName() + " could not be written.";
    return {};
}

manualreading::Reading readingOf (const InstrumentProfiles::Profile& shared, const juce::String& fileName)
{
    manualreading::Reading read;
    read.modes = shared.modes;
    read.howToPlay = shared.howToPlay;
    read.file = fileName;
    return read;
}

Imported importFrom (const Target& target, const juce::File& file)
{
    Imported imported;
    if (! target.ok())
    {
        imported.problem = target.problem;
        return imported;
    }
    if (! file.existsAsFile())
    {
        imported.problem = "there is no file " + file.getFullPathName() + ".";
        return imported;
    }
    juce::String problem;
    const auto shared = InstrumentProfiles::fromShared (juce::JSON::parse (file), imported.exportedFor, problem);
    if (! shared.has_value())
    {
        imported.problem = file.getFileName() + " was not imported: " + problem;
        return imported;
    }
    InstrumentProfiles profiles (target.indexFolder);
    profiles.load();
    auto profile = startOf (profiles, target);
    imported.changed = manualreading::apply (profile, readingOf (*shared, file.getFileName()));
    if (profile.modes.empty() && profile.howToPlay.isNotEmpty())
        profile.modes.emplace_back();
    if (imported.changed > 0)
    {
        profiles.set (target.key, profile);
        if (! profiles.save())
        {
            imported.problem = "the imported profile could not be saved.";
            return imported;
        }
    }
    imported.profile = std::move (profile);
    return imported;
}

juce::var toVar (const Imported& imported, const Target& target)
{
    auto* o = new juce::DynamicObject();
    o->setProperty ("ok", imported.ok());
    o->setProperty ("instrument", target.name);
    if (target.bankName.isNotEmpty())
        o->setProperty ("bank", target.bankName);
    if (! imported.ok())
    {
        o->setProperty ("problem", imported.problem);
        return juce::var (o);
    }
    if (imported.exportedFor.isNotEmpty() && imported.exportedFor != target.name)
        o->setProperty ("exportedFor", imported.exportedFor);
    o->setProperty ("changed", imported.changed);
    if (imported.changed == 0)
        o->setProperty ("note", "nothing changed: the profile already has what the file says, or the user set it "
                                "otherwise");
    if (const auto keys = InstrumentProfiles::describeForAgents (imported.profile); ! keys.isVoid())
        o->setProperty ("keys", keys);
    else
        o->setProperty ("keys", "it plays every key as a note");
    return juce::var (o);
}

} // namespace spinus::teaching
