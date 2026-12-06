#include "SongChecks.h"

#include "InstrumentBanks.h"
#include "InstrumentPresets.h"
#include "PartModes.h"
#include "Session.h"
#include "SoundPitch.h"

#include <algorithm>
#include <cmath>
#include <map>
#include <set>

namespace spinus::songchecks
{

namespace
{
using Job = InstrumentProfiles::Job;
using Mode = InstrumentProfiles::Mode;
using model::Ticks;

constexpr Ticks stepTicks = model::ticksPerQuarterNote / 4;

/** What a note's key does on its instrument where it plays. */
enum class Kind
{
    note,    // it plays a note (or nothing is known of the instrument)
    control, // a key written on purpose: one that enters a mode, a switch before notes, a chord or pattern key
    wrong    // a key that does not play a note
};

struct Placed
{
    Ticks start = 0, end = 0;
    int pitch = 60;
    Kind kind = Kind::note;
    juce::String learned; // wrong: what the key was learned as
};

Ticks barTicksOf (const model::Project& project)
{
    return juce::jmax ((Ticks)1, (Ticks)project.settings.timeSignature.barTicks());
}

int barOf (const model::Project& project, Ticks tick) { return (int)(tick / barTicksOf (project)) + 1; }

/** A channel's notes as the song plays them (pattern clips on lanes that are not muted; a pattern does not loop
    in its clip), in time order. Nothing for a muted channel. */
std::vector<Placed> placedNotes (const model::Project& project, model::ChannelId channel)
{
    std::vector<Placed> out;
    const auto* c = project.findChannel (channel);
    if (c == nullptr || c->muted)
        return out;
    for (const auto& clip : project.playlist.clips)
    {
        const auto* placed = std::get_if<model::PatternClip> (&clip.content);
        const auto* lane = project.findLane (clip.lane);
        if (placed == nullptr || clip.muted || (lane != nullptr && project.isLaneMuted (lane->id)))
            continue;
        const auto* pattern = project.findPattern (placed->pattern);
        if (pattern == nullptr)
            continue;
        const auto notes = pattern->notes.find (channel);
        if (notes == pattern->notes.end())
            continue;
        const auto length = std::min (clip.length, pattern->length - placed->offset);
        for (const auto& n : notes->second)
            if (n.start >= placed->offset && n.start < placed->offset + length)
                out.push_back ({ clip.start + n.start - placed->offset,
                                 clip.start +
                                     std::min (n.start + std::max ((Ticks)1, n.length), placed->offset + length) -
                                     placed->offset,
                                 juce::jlimit (0, 127, n.pitch),
                                 Kind::note,
                                 {} });
    }
    std::stable_sort (out.begin(), out.end(), [] (const Placed& a, const Placed& b)
                      { return a.start != b.start ? a.start < b.start : a.pitch < b.pitch; });
    return out;
}

bool hasKnownKeys (const Mode& mode)
{
    return std::any_of (mode.keys.begin(), mode.keys.end(), [] (const auto& k) { return k.job != Job::unknown; });
}

bool playsAny (const Mode& mode)
{
    return std::any_of (mode.keys.begin(), mode.keys.end(), [] (const auto& k) { return k.job == Job::plays; });
}

/** What a key does in a mode: a note, a key pressed on purpose, or one that does not play (with what it was
    learned as). A switch key is judged by the caller (whether a note follows). */
Kind kindIn (const Mode& mode, int key, juce::String& learned)
{
    const auto& k = mode.keys[(size_t)key];
    switch (k.job)
    {
    case Job::plays:
        return Kind::note;
    case Job::switches:
        return Kind::control;
    case Job::special:
    {
        if (partmodes::isChordMode (mode))
            return Kind::control; // its chord and pattern keys are how it is played
        const auto heard = k.source == InstrumentProfiles::Source::probing;
        // A key that listening alone heard at another pitch ("sounds as G3", KeyProbe) did play a note; which
        // one depends on what the instrument was doing then. Not sure enough to call the note wrong.
        if (heard && k.what.startsWith ("sounds as "))
            return Kind::note;
        // What listening alone found is the least sure of what Spinus knows: said, so it can be weighed.
        learned = juce::String (heard ? "heard as '" : "learned as '") +
                  (k.what.isNotEmpty() ? k.what : juce::String ("a special key")) + "'";
        return Kind::wrong;
    }
    case Job::unused:
        learned = k.source == InstrumentProfiles::Source::probing ? "heard doing nothing" : "learned as doing nothing";
        return Kind::wrong;
    case Job::unknown:
        break;
    }
    if (const auto playable = mode.playable(); playable.has_value() && playsAny (mode))
    {
        learned = juce::String (key > playable.value().highest()  ? "above"
                                : key < playable.value().lowest() ? "below"
                                                                  : "not among") +
                  " the keys it plays (" + keyName (playable.value().lowest()) + " to " +
                  keyName (playable.value().highest()) + ")";
        return Kind::wrong;
    }
    return Kind::note; // nothing is known of this key
}

/** The part's notes with what each key does where it plays. */
std::vector<Placed> judgedNotes (const model::Project& project, const Part& part)
{
    auto notes = placedNotes (project, part.channel);
    if (! part.profile.has_value() || part.profile.value().modes.empty())
        return notes;
    const auto& modes = part.profile.value().modes;
    if (std::none_of (modes.begin(), modes.end(), hasKnownKeys))
        return notes;
    // The modes that may be on without a key saying so: the first, and those entered another way.
    std::vector<const Mode*> open { &modes.front() };
    for (size_t m = 1; m < modes.size(); ++m)
        if (modes[m].enterKey < 0)
            open.push_back (&modes[m]);
    const Mode* entered = nullptr; // the mode whose entering key was pressed last
    for (auto& n : notes)
    {
        bool enters = false;
        for (const auto& mode : modes)
            if (mode.enterKey == n.pitch && (&mode != &modes.front() || entered != nullptr))
            {
                entered = &mode == &modes.front() ? nullptr : &mode;
                enters = true;
            }
        if (enters)
        {
            n.kind = Kind::control;
            continue;
        }
        if (entered != nullptr)
        {
            n.kind = kindIn (*entered, n.pitch, n.learned);
            continue;
        }
        // Wrong only when wrong in every mode that may be on; said as the first mode has it.
        n.kind = kindIn (*open.front(), n.pitch, n.learned);
        for (size_t m = 1; m < open.size() && n.kind == Kind::wrong; ++m)
            if (const auto job = open[m]->keys[(size_t)n.pitch].job;
                job == Job::plays || job == Job::switches || job == Job::special)
                n.kind = Kind::control; // it has a job in a mode that may be on
    }
    // A switch key is pressed before notes: one that no note follows (within a beat of its end) changes the
    // instrument for nothing, or was meant as a note.
    for (size_t i = 0; i < notes.size(); ++i)
    {
        auto& n = notes[i];
        if (n.kind != Kind::control)
            continue;
        const Mode* mode = nullptr;
        for (const auto* candidate : open)
            if (candidate->keys[(size_t)n.pitch].job == Job::switches)
                mode = candidate;
        if (mode == nullptr)
            continue; // an entering key, a chord key, or a switch of a mode entered by key
        bool followed = false;
        for (size_t o = 0; o < notes.size() && ! followed; ++o)
            followed = notes[o].kind == Kind::note && notes[o].start >= n.start &&
                       notes[o].start <= n.end + model::ticksPerQuarterNote;
        if (! followed)
        {
            const auto& what = mode->keys[(size_t)n.pitch].what;
            n.kind = Kind::wrong;
            n.learned = "learned as a switch key" + (what.isNotEmpty() ? " ('" + what + "')" : juce::String()) +
                        ", and no note follows it";
        }
    }
    return notes;
}

struct Section
{
    juce::String name;
    Ticks start = 0, end = 0;
};

/** The sections between the Playlist's markers ("Start" before the first when it is not at the start; the last
    to the song's end in whole bars); the whole song as one when there are no markers. */
std::vector<Section> sectionsOf (const model::Project& project)
{
    const auto barTicks = barTicksOf (project);
    Ticks clipsEnd = 0;
    for (const auto& clip : project.playlist.clips)
        clipsEnd = std::max (clipsEnd, clip.start + clip.length);
    const auto songEnd = (clipsEnd + barTicks - 1) / barTicks * barTicks;
    auto markers = project.playlist.markers;
    std::stable_sort (markers.begin(), markers.end(), [] (const auto& a, const auto& b) { return a.at < b.at; });
    std::vector<Section> out;
    if (markers.empty() || markers.front().at > 0)
        out.push_back ({ markers.empty() ? "the song" : "Start", 0, 0 });
    for (const auto& m : markers)
        out.push_back ({ m.name, m.at, 0 });
    for (size_t i = 0; i < out.size(); ++i)
        out[i].end = i + 1 < out.size() ? out[i + 1].start : std::max (songEnd, out[i].start);
    std::erase_if (out, [] (const Section& s) { return s.end <= s.start; });
    return out;
}

juce::String barsInWords (int first, int last)
{
    return first == last ? "bar " + juce::String (first) : "bars " + juce::String (first) + "-" + juce::String (last);
}

const char* const noteNames[] = { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B" };

/** A wheel curve as it plays in the song: its points in song ticks, from `start` to `end`. */
struct WheelSpan
{
    Ticks start = 0, end = 0;
    std::vector<model::AutomationPoint> points; // times from `start`
    bool fromPattern = false;

    float valueAt (Ticks tick) const { return model::automationValueAt (points, (double)(tick - start)); }
};

std::vector<WheelSpan> wheelSpans (const model::Project& project, model::ChannelId channel)
{
    std::vector<WheelSpan> spans;
    const auto isWheel = [channel] (const model::ParameterTarget& target)
    { return target.kind == model::ParameterTarget::Kind::channelPitchWheel && target.channel == channel; };
    for (const auto& clip : project.playlist.clips)
    {
        const auto* lane = project.findLane (clip.lane);
        if (clip.muted || clip.length <= 0 || (lane != nullptr && project.isLaneMuted (lane->id)))
            continue;
        if (const auto* automation = std::get_if<model::AutomationClip> (&clip.content))
        {
            if (isWheel (automation->target) && ! automation->points.empty())
                spans.push_back ({ clip.start, clip.start + clip.length, automation->points, false });
        }
        else if (const auto* placed = std::get_if<model::PatternClip> (&clip.content))
        {
            const auto* pattern = project.findPattern (placed->pattern);
            if (pattern == nullptr)
                continue;
            const auto length = std::min (clip.length, pattern->length - placed->offset);
            for (const auto& own : pattern->automation)
                if (isWheel (own.target) && ! own.points.empty() && length > 0)
                {
                    auto points = own.points;
                    for (auto& point : points)
                        point.time -= placed->offset;
                    spans.push_back ({ clip.start, clip.start + length, std::move (points), true });
                }
        }
    }
    // Where a Playlist clip and a pattern's automation both move the wheel, the Playlist's plays: a pattern's
    // span under one is left out (in whole: a rare case, and the Playlist's curve is the one checked).
    std::vector<WheelSpan> playing;
    for (const auto& span : spans)
    {
        const auto covered =
            span.fromPattern &&
            std::any_of (spans.begin(), spans.end(), [&span] (const WheelSpan& other)
                         { return ! other.fromPattern && other.start < span.end && span.start < other.end; });
        if (! covered)
            playing.push_back (span);
    }
    std::stable_sort (playing.begin(), playing.end(),
                      [] (const WheelSpan& a, const WheelSpan& b) { return a.start < b.start; });
    return playing;
}

constexpr float wheelCentre = 0.5f, wheelOff = 0.01f;
bool bent (float value) { return std::abs (value - wheelCentre) > wheelOff; }
} // namespace

std::vector<Finding> keysThatDoNotPlay (const model::Project& project, const std::vector<Part>& parts)
{
    std::vector<Finding> found;
    for (const auto& part : parts)
    {
        struct Key
        {
            int count = 0;
            Ticks first = 0;
            juce::String learned;
        };
        std::map<int, Key> keys;
        int notes = 0, firstBar = 0, lastBar = 0;
        for (const auto& n : judgedNotes (project, part))
            if (n.kind == Kind::wrong)
            {
                auto& key = keys[n.pitch];
                if (key.count++ == 0)
                {
                    key.first = n.start;
                    key.learned = n.learned;
                }
                const auto bar = barOf (project, n.start);
                firstBar = notes == 0 ? bar : std::min (firstBar, bar);
                lastBar = std::max (lastBar, bar);
                ++notes;
            }
        if (keys.empty())
            continue;
        // The keys with the most notes first, six at most.
        std::vector<std::pair<int, Key>> listed (keys.begin(), keys.end());
        std::stable_sort (listed.begin(), listed.end(),
                          [] (const auto& a, const auto& b) { return a.second.count > b.second.count; });
        juce::StringArray said;
        for (size_t i = 0; i < listed.size() && i < 6; ++i)
            said.add ("key " + juce::String (listed[i].first) + " (" + keyName (listed[i].first) + ") x" +
                      juce::String (listed[i].second.count) + " from bar " +
                      juce::String (barOf (project, listed[i].second.first)) + ": " + listed[i].second.learned);
        if (listed.size() > 6)
            said.add ("and " + juce::String ((int)listed.size() - 6) + " more keys");
        juce::String where;
        if (part.profile.has_value() && ! part.profile.value().modes.empty())
            if (const auto playable = part.profile.value().modes.front().playable())
                where = " (it plays " + playable.value().describe() + ")";
        found.push_back ({ part.name + ": " + juce::String (notes) + (notes == 1 ? " note" : " notes") +
                               " on keys that do not play notes on its instrument" + where + ": " +
                               said.joinIntoString ("; ") +
                               ". Move them onto keys that play, or take them out; a key meant as a switch goes "
                               "just before the note it changes",
                           firstBar, lastBar });
    }
    return found;
}

std::vector<Finding> semitoneClashes (const model::Project& project, const std::vector<Part>& parts)
{
    const auto barTicks = barTicksOf (project);
    Ticks songEnd = 0;
    for (const auto& clip : project.playlist.clips)
        songEnd = std::max (songEnd, clip.start + clip.length);
    const auto steps = (size_t)((songEnd + stepTicks - 1) / stepTicks);
    // Each pitched part's pitch classes (a bit each, as they sound) in every 16th step, where a note that plays
    // sounds for half the step or more.
    struct Sounding
    {
        const Part* part = nullptr;
        std::vector<uint32_t> classes;
    };
    std::vector<Sounding> sounding;
    for (const auto& part : parts)
    {
        if (part.drums)
            continue;
        Sounding s { &part, std::vector<uint32_t> (steps, 0u) };
        bool any = false;
        for (const auto& n : judgedNotes (project, part))
        {
            if (n.kind != Kind::note)
                continue;
            const auto bit = 1u << (unsigned)(((n.pitch + part.soundsSemitones) % 12 + 12) % 12);
            for (auto step = (size_t)(n.start / stepTicks); step < steps && (Ticks)step * stepTicks < n.end; ++step)
            {
                const auto from = std::max (n.start, (Ticks)step * stepTicks);
                const auto to = std::min (n.end, (Ticks)(step + 1) * stepTicks);
                if (2 * (to - from) >= stepTicks)
                {
                    s.classes[step] |= bit;
                    any = true;
                }
            }
        }
        if (any)
            sounding.push_back (std::move (s));
    }
    struct Clash
    {
        double share = 0.0;
        Finding finding;
    };
    std::vector<Clash> clashes;
    const auto around = [] (uint32_t classes) // each class's two neighbours a semitone away
    { return ((classes << 1u) | (classes >> 11u) | (classes >> 1u) | (classes << 11u)) & 0x0fffu; };
    for (const auto& section : sectionsOf (project))
    {
        if (section.end - section.start < 4 * barTicks)
            continue;
        const auto from = (size_t)(section.start / stepTicks);
        const auto to = std::min (steps, (size_t)(section.end / stepTicks));
        for (size_t a = 0; a < sounding.size(); ++a)
            for (size_t b = a + 1; b < sounding.size(); ++b)
            {
                int both = 0, apart = 0;
                size_t firstStep = 0;
                int firstA = 0, firstB = 0;
                for (auto step = from; step < to; ++step)
                {
                    const auto ca = sounding[a].classes[step], cb = sounding[b].classes[step];
                    if (ca == 0u || cb == 0u)
                        continue;
                    ++both;
                    // A note of one a semitone from a note of the other, neither part playing the other's note.
                    const auto onlyA = ca & ~cb, onlyB = cb & ~ca;
                    const auto hit = onlyA & around (onlyB);
                    if (hit == 0u)
                        continue;
                    if (apart++ == 0)
                    {
                        firstStep = step;
                        for (unsigned pc = 0; pc < 12u; ++pc)
                            if (((hit >> pc) & 1u) != 0u)
                            {
                                firstA = (int)pc;
                                firstB = (int)(((onlyB >> ((pc + 1u) % 12u)) & 1u) != 0u ? (pc + 1u) % 12u
                                                                                         : (pc + 11u) % 12u);
                                break;
                            }
                    }
                }
                // A bar's worth of steps together at least: less says little.
                if (both < 16 || (double)apart < clashShare * (double)both)
                    continue;
                const auto share = (double)apart / (double)both;
                const auto firstBar = barOf (project, section.start), lastBar = barOf (project, section.end - 1);
                clashes.push_back (
                    { share,
                      { sounding[a].part->name + " and " + sounding[b].part->name + ", " + section.name + " (" +
                            barsInWords (firstBar, lastBar) + "): a semitone apart for " +
                            juce::String (juce::roundToInt (share * 100.0)) + "% of the time they both play (first " +
                            noteNames[firstA] + " against " + noteNames[firstB] + " in bar " +
                            juce::String (barOf (project, (Ticks)firstStep * stepTicks)) +
                            "). Look at it: if it is not meant, one of them is in another key, a chord differs, or "
                            "one sound plays away from its keys",
                        firstBar, lastBar } });
            }
    }
    std::stable_sort (clashes.begin(), clashes.end(),
                      [] (const Clash& a, const Clash& b) { return a.share > b.share; });
    std::vector<Finding> found;
    for (size_t i = 0; i < clashes.size() && i < 8; ++i)
        found.push_back (clashes[i].finding);
    if (clashes.size() > 8)
        found.push_back ({ "and " + juce::String ((int)clashes.size() - 8) +
                               " more pairs of parts a semitone apart in a section (the worst are above)",
                           0, 0 });
    return found;
}

std::vector<Finding> pitchWheel (const model::Project& project, const std::vector<Part>& parts)
{
    std::vector<Finding> found;
    for (const auto& part : parts)
    {
        const auto spans = wheelSpans (project, part.channel);
        if (spans.empty())
            continue;
        std::vector<Placed> notes;
        for (const auto& n : judgedNotes (project, part))
            if (n.kind == Kind::note)
                notes.push_back (n);
        if (notes.empty())
            continue;

        // A curve that ends bent: its last value holds to the clip's end and on to the next curve (after the last
        // curve the wheel is at rest again), so the notes that start there play out of tune.
        std::vector<int> leftBent; // the bar of the first such note, per curve
        for (size_t i = 0; i < spans.size(); ++i)
        {
            const auto& span = spans[i];
            const auto last = span.start + std::min (span.points.back().time, span.end - span.start);
            if (! bent (span.valueAt (span.end)))
                continue;
            const auto holdsTo = i + 1 < spans.size() ? std::max (span.end, spans[i + 1].start) : span.end;
            for (const auto& n : notes)
                if (n.start >= last && n.start < holdsTo)
                {
                    leftBent.push_back (barOf (project, n.start));
                    break;
                }
        }
        if (! leftBent.empty())
        {
            juce::StringArray bars;
            for (size_t i = 0; i < leftBent.size() && i < 6; ++i)
                bars.addIfNotAlreadyThere (juce::String (leftBent[i]));
            found.push_back ({ part.name + ": the pitch wheel is left bent while new notes start (from bar " +
                                   bars.joinIntoString (", ") + (leftBent.size() > 6 ? ", ..." : "") +
                                   "), so they play out of tune: return the wheel to the centre (0.5) before the "
                                   "next note",
                               leftBent.front(), leftBent.back() });
        }

        // A bend while two or more notes sound, for a 32nd note or longer.
        const Ticks grain = stepTicks / 4;
        std::vector<int> chordBars;
        for (const auto& span : spans)
        {
            int run = 0;
            for (auto tick = span.start; tick < span.end; tick += grain)
            {
                int held = 0;
                if (bent (span.valueAt (tick)))
                    for (const auto& n : notes)
                        held += n.start <= tick && tick < n.end ? 1 : 0;
                run = held >= 2 ? run + 1 : 0;
                if (run == 2)
                    if (const auto bar = barOf (project, tick); chordBars.empty() || chordBars.back() != bar)
                        chordBars.push_back (bar);
            }
        }
        if (! chordBars.empty())
        {
            juce::StringArray bars;
            for (size_t i = 0; i < chordBars.size() && i < 6; ++i)
                bars.add (juce::String (chordBars[i]));
            found.push_back ({ part.name + ": the pitch wheel bends while two or more notes sound (bar " +
                                   bars.joinIntoString (", ") + (chordBars.size() > 6 ? ", ..." : "") +
                                   "): bend single notes; on many instruments only one note of a chord follows the "
                                   "wheel",
                               chordBars.front(), chordBars.back() });
        }
    }
    return found;
}

std::vector<Part> partsOf (Session& session, const InstrumentProfiles& profiles)
{
    std::vector<Part> parts;
    for (const auto& channel : session.getProject().channels)
    {
        if (channel.audioTrack || ! channel.instrument)
            continue;
        Part part { channel.id, channel.name };
        const auto& device = *channel.instrument;
        const auto instrument = InstrumentPresets::libraryOf (device);
        part.profile = profiles.byBank (instrument) ? profiles.get (instrument, instrumentbanks::of (session, channel))
                                                    : profiles.get (instrument);
        const auto words = (channel.name + " " + channel.group).toLowerCase();
        bool said = false;
        for (const auto* word : { "drum", "perc", "kick", "snare", "hat", "clap", "cymbal", "tom", "shaker", "fx",
                                  "riser", "noise", "sweep", "impact" })
            said = said || words.contains (word);
        // A learned kit: its playing keys all have names.
        bool kit = false;
        if (part.profile.has_value() && ! part.profile.value().modes.empty())
        {
            const auto& keys = part.profile.value().modes.front().keys;
            kit = std::any_of (keys.begin(), keys.end(), [] (const auto& k) { return k.job == Job::plays; }) &&
                  std::all_of (keys.begin(), keys.end(),
                               [] (const auto& k) { return k.job != Job::plays || k.what.isNotEmpty(); });
        }
        part.drums = said || kit ||
                     (device.kind == model::Device::Kind::stock &&
                      (device.stockType == "spinus.drum-machine" || device.stockType == "spinus.beat-slicer"));
        if (! part.drums)
            if (const auto heard = soundpitch::known (session, device); heard.has_value() && heard.value().measured)
            {
                const auto octaves = part.profile.has_value() && ! part.profile.value().modes.empty()
                                         ? part.profile.value().modes.front().octaves
                                         : 0;
                // Where its notes sound against the others: octaves do not matter there, the rest does.
                part.soundsSemitones =
                    (int)std::round ((100.0 * heard.value().semitones + heard.value().cents + channel.pitchCents) /
                                     100.0) -
                    12 * octaves;
            }
        parts.push_back (std::move (part));
    }
    return parts;
}

std::vector<Finding> find (Session& session, const InstrumentProfiles& profiles, bool playSounds)
{
    const auto& project = session.getProject();
    std::vector<Finding> found;
    // The sounds first: a part that plays away from its keys is then compared where it sounds.
    const auto started = juce::Time::getMillisecondCounterHiRes();
    int notHeard = 0;
    for (const auto& channel : project.channels)
    {
        if (channel.muted || placedNotes (project, channel.id).empty())
            continue;
        const auto play = playSounds && juce::Time::getMillisecondCounterHiRes() - started < 10000.0;
        const auto sound = soundpitch::forChannel (session, profiles, channel, play);
        if (sound.isVoid() && playSounds && ! play && channel.instrument && ! channel.audioTrack)
            ++notHeard;
        if (const auto note = sound["note"].toString(); note.isNotEmpty())
            found.push_back ({ channel.name + ": " + note, 0, 0 });
    }
    if (notHeard > 0)
        found.push_back ({ juce::String (notHeard) +
                               (notHeard == 1 ? " instrument's sound was" : " instruments' sounds were") +
                               " not listened to yet (whether it plays away from its keys): ask again",
                           0, 0 });
    const auto parts = partsOf (session, profiles);
    for (const auto& list :
         { keysThatDoNotPlay (project, parts), semitoneClashes (project, parts), pitchWheel (project, parts) })
        found.insert (found.end(), list.begin(), list.end());
    return found;
}

juce::var toVar (const std::vector<Finding>& findings)
{
    juce::Array<juce::var> out;
    for (const auto& f : findings)
    {
        auto* o = new juce::DynamicObject();
        o->setProperty ("text", f.text);
        if (f.firstBar > 0)
            o->setProperty ("bars", juce::Array<juce::var> { f.firstBar, f.lastBar });
        out.add (juce::var (o));
    }
    return out;
}

} // namespace spinus::songchecks
