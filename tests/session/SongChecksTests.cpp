#include <catch2/catch_test_macros.hpp>

#include "engine/BundledDevices.h"
#include "engine/DeviceFactory.h"
#include "engine/EngineHost.h"
#include "session/AgentCommandLine.h"
#include "session/Session.h"
#include "session/SongChecks.h"
#include "session/SoundPitch.h"

#include <cmath>

using namespace spinus;

namespace
{
constexpr model::Ticks bar = 3840, beat = 960;

/** A song built by hand: channels, one pattern per channel as long as the song, placed at the start. */
struct Song
{
    model::Project project;
    uint32_t nextId = 1;

    model::ChannelId channel (const juce::String& name)
    {
        model::Channel c;
        c.id = model::ChannelId { nextId++ };
        c.name = name;
        project.channels.push_back (c);
        return c.id;
    }

    /** The channel's notes ({start, length, pitch}) in a pattern of `bars` bars placed at the song's start. */
    void notes (model::ChannelId c, int bars, const std::vector<std::array<model::Ticks, 3>>& list)
    {
        model::Pattern pattern;
        pattern.id = model::PatternId { nextId++ };
        pattern.length = bars * bar;
        for (const auto& n : list)
        {
            model::Note note;
            note.start = n[0];
            note.length = n[1];
            note.pitch = (int)n[2];
            pattern.notes[c].push_back (note);
        }
        project.patterns.push_back (pattern);
        model::Clip clip;
        clip.id = model::ClipId { nextId++ };
        clip.start = 0;
        clip.length = pattern.length;
        clip.content = model::PatternClip { pattern.id, 0 };
        project.playlist.clips.push_back (clip);
    }

    void marker (int atBar, const juce::String& name)
    {
        project.playlist.markers.push_back ({ model::MarkerId { nextId++ }, (atBar - 1) * bar, name });
    }

    /** A pitch wheel curve for the channel from `start`, `length` long: {time from its start, value}. */
    void wheel (model::ChannelId c, model::Ticks start, model::Ticks length,
                const std::vector<std::pair<model::Ticks, float>>& points)
    {
        model::AutomationClip automation;
        automation.target.kind = model::ParameterTarget::Kind::channelPitchWheel;
        automation.target.channel = c;
        for (const auto& [time, value] : points)
            automation.points.push_back ({ time, value, 0.0f });
        model::Clip clip;
        clip.id = model::ClipId { nextId++ };
        clip.start = start;
        clip.length = length;
        clip.content = automation;
        project.playlist.clips.push_back (clip);
    }
};

/** A made-up learned guitar: E2 to E7 play, three low switch keys, an unused key, a noise up high, and a
    strummer mode entered by a key, played by chord and pattern keys. */
InstrumentProfiles::Profile madeUpGuitar()
{
    using Job = InstrumentProfiles::Job;
    InstrumentProfiles::Mode normal;
    normal.setKeys (40, 88, { Job::plays, {}, InstrumentProfiles::Source::agent });
    normal.setKeys (24, 26, { Job::switches, "palm mute", InstrumentProfiles::Source::agent });
    normal.setKeys (30, 30, { Job::unused, {}, InstrumentProfiles::Source::agent });
    normal.setKeys (102, 102, { Job::special, "a noise", InstrumentProfiles::Source::agent });
    InstrumentProfiles::Mode strummer;
    strummer.name = "Strummer";
    strummer.enterKey = 97;
    strummer.setKeys (60, 83, { Job::special, "chord", InstrumentProfiles::Source::agent });
    strummer.setKeys (36, 36, { Job::special, "pattern: strum", InstrumentProfiles::Source::agent });
    return { { normal, strummer }, {} };
}

juce::String textOf (const std::vector<songchecks::Finding>& found)
{
    juce::StringArray lines;
    for (const auto& f : found)
        lines.add (f.text);
    return lines.joinIntoString ("\n");
}

struct Fixture
{
    EngineHost host { { .openAudioDevice = false } };
    Session session { host.getEngine(), makeDevices (host.getEngine()) };

    static std::unique_ptr<engine::DeviceFactory> makeDevices (tracktion::Engine& engine)
    {
        auto devices = std::make_unique<engine::DefaultDeviceFactory>();
        engine::registerBundledDevices (*devices, engine, {});
        return devices;
    }

    std::vector<juce::var> run (const juce::String& script)
    {
        std::vector<juce::var> said;
        const auto steps = juce::JSON::parse (script);
        REQUIRE (steps.isArray());
        REQUIRE (cli::runSteps (session, steps, {},
                                [&] (const juce::String& line) { said.push_back (juce::JSON::parse (line)); }) == 0);
        return said;
    }
};
} // namespace

TEST_CASE ("Song checks: notes on keys that do not play notes on a learned instrument", "[session][songchecks]")
{
    Song song;
    const auto guitar = song.channel ("Guitar");
    const auto piano = song.channel ("Piano");
    std::vector<std::array<model::Ticks, 3>> notes {
        { 0, 60, 24 }, // a switch key just before a note: as it should be
        { 60, beat, 52 },
        { 2 * bar, beat, 30 }, // a key learned as doing nothing, twice from bar 3
        { 2 * bar + beat, beat, 30 },
        { 18 * bar, beat, 95 }, // above the keys it plays
        { 19 * bar, beat, 25 }, // a switch key that no note follows
        { 21 * bar, 60, 97 },   // enters the Strummer: its chord and pattern keys are then right
        { 21 * bar + 60, bar, 60 },
        { 21 * bar + 60, bar, 64 },
        { 21 * bar + 90, beat, 36 },
    };
    for (int i = 0; i < 7; ++i) // a noise key, seven times from bar 17
        notes.push_back ({ 16 * bar + (model::Ticks)i * 240, 240, 102 });
    song.notes (guitar, 24, notes);
    song.notes (piano, 24, { { 0, beat, 102 }, { beat, beat, 30 } }); // nothing is learned of it

    const std::vector<songchecks::Part> parts { { guitar, "Guitar", false, madeUpGuitar() }, { piano, "Piano" } };
    const auto found = songchecks::keysThatDoNotPlay (song.project, parts);
    INFO (textOf (found));
    REQUIRE (found.size() == 1);
    const auto& said = found[0].text;
    CHECK (said.startsWith ("Guitar: 11 notes on keys that do not play notes on its instrument"));
    CHECK (said.contains ("key 102 (" + keyName (102) + ") x7 from bar 17: learned as 'a noise'"));
    CHECK (said.contains ("key 30 (" + keyName (30) + ") x2 from bar 3: learned as doing nothing"));
    CHECK (said.contains ("key 95 (" + keyName (95) + ") x1 from bar 19: above the keys it plays"));
    CHECK (said.contains ("key 25 (" + keyName (25) +
                          ") x1 from bar 20: learned as a switch key ('palm mute'), and no "
                          "note follows it"));
    CHECK_FALSE (said.contains ("key 24 "));
    CHECK_FALSE (said.contains ("key 97 "));
    CHECK_FALSE (said.contains ("key 60 "));
    CHECK_FALSE (said.contains ("key 36 "));
    CHECK (found[0].firstBar == 3);
    CHECK (found[0].lastBar == 20);
    // The most notes first.
    CHECK (said.indexOf ("key 102") < said.indexOf ("key 30"));

    // What only listening to the keys found is said as heard; a key heard at another pitch is left alone.
    using Job = InstrumentProfiles::Job;
    auto listened = madeUpGuitar();
    listened.modes[0].setKeys (102, 102, { Job::special, "a sound, not a note", InstrumentProfiles::Source::probing });
    listened.modes[0].setKeys (30, 30, { Job::special, "sounds as G3", InstrumentProfiles::Source::probing });
    const auto heard = songchecks::keysThatDoNotPlay (song.project, { { guitar, "Guitar", false, listened } });
    REQUIRE (heard.size() == 1);
    CHECK (heard[0].text.contains ("x7 from bar 17: heard as 'a sound, not a note'"));
    CHECK_FALSE (heard[0].text.contains ("key 30 "));

    // A mode entered another way (a button in the plugin) may be on: its keys are left alone.
    auto profile = madeUpGuitar();
    profile.modes[1].enterKey = -1;
    profile.modes[1].enter = "the Strummer button";
    Song other;
    const auto strummed = other.channel ("Strum");
    other.notes (strummed, 4, { { 0, bar, 100 }, { 0, bar, 36 }, { bar, beat, 102 }, { 2 * bar, beat, 30 } });
    const auto left = songchecks::keysThatDoNotPlay (other.project, { { strummed, "Strum", false, profile } });
    INFO (textOf (left));
    REQUIRE (left.size() == 1);
    CHECK (left[0].text.contains ("key 30 "));
    CHECK (left[0].text.contains ("key 102 "));
    CHECK_FALSE (left[0].text.contains ("key 36 "));
}

TEST_CASE ("Song checks: two parts a semitone apart for much of a section", "[session][songchecks]")
{
    Song song;
    const auto rhythm = song.channel ("Rhythm");
    const auto doubled = song.channel ("Double");
    const auto bass = song.channel ("Bass");
    const auto drums = song.channel ("Drums");
    song.marker (1, "Verse");
    song.marker (5, "Chorus");
    song.marker (9, "Tag"); // two bars: too short to say anything of
    std::vector<std::array<model::Ticks, 3>> e, other, low, hits;
    for (int b = 0; b < 10; ++b)
    {
        // Rhythm holds E major; its double plays G major in the verse and the tag (as a sound three semitones up
        // would), the same chord an octave down in the chorus. The bass holds the E below a major seventh chord's
        // D#: no clash, the chord means it.
        for (const auto pitch : { 64, 68, 71 })
        {
            e.push_back ({ b * bar, bar, pitch });
            other.push_back ({ b * bar, bar, b >= 4 && b < 8 ? pitch - 12 : pitch + 3 });
        }
        e.push_back ({ b * bar, bar, 75 });
        low.push_back ({ b * bar, bar, 40 });
        for (int i = 0; i < 4; ++i)
            hits.push_back ({ b * bar + i * beat, 240, 65 }); // a drum on F: not a pitch
    }
    song.notes (rhythm, 10, e);
    song.notes (doubled, 10, other);
    song.notes (bass, 10, low);
    song.notes (drums, 10, hits);

    std::vector<songchecks::Part> parts {
        { rhythm, "Rhythm" }, { doubled, "Double" }, { bass, "Bass" }, { drums, "Drums", true }
    };
    auto found = songchecks::semitoneClashes (song.project, parts);
    INFO (textOf (found));
    REQUIRE (found.size() == 1);
    CHECK (found[0].text.startsWith ("Rhythm and Double, Verse (bars 1-4): a semitone apart for 100% of the time they "
                                     "both play (first "));
    CHECK (found[0].text.contains ("in bar 1"));
    CHECK (found[0].text.contains ("Look at it"));
    CHECK (found[0].firstBar == 1);
    CHECK (found[0].lastBar == 4);

    // The other way round: the double's notes are written the same, and its sound plays 3 semitones above its
    // keys. Then the chorus clashes, and the verse (written 3 higher, sounding 6 higher) does too.
    parts[1].soundsSemitones = 3;
    found = songchecks::semitoneClashes (song.project, parts);
    INFO (textOf (found));
    CHECK (textOf (found).contains ("Rhythm and Double, Chorus (bars 5-8)"));

    // A passing semitone now and then is music: under a fifth of the time, nothing is said.
    Song passing;
    const auto lead = passing.channel ("Lead");
    const auto pad = passing.channel ("Pad");
    std::vector<std::array<model::Ticks, 3>> tune, chords;
    for (int b = 0; b < 4; ++b)
    {
        chords.push_back ({ b * bar, bar, 60 });
        chords.push_back ({ b * bar, bar, 67 });
        tune.push_back ({ b * bar, 3 * beat + 480, 76 });
        tune.push_back ({ b * bar + 3 * beat + 480, 480, 73 }); // C# against the pad's C for an eighth of each bar
    }
    passing.notes (lead, 4, tune);
    passing.notes (pad, 4, chords);
    CHECK (songchecks::semitoneClashes (passing.project, { { lead, "Lead" }, { pad, "Pad" } }).empty());
}

TEST_CASE ("Song checks: the pitch wheel left bent, and bends under chords", "[session][songchecks]")
{
    Song song;
    const auto lead = song.channel ("Lead");
    song.notes (lead, 8,
                { { 0, beat, 64 },   // bar 1: bent up, and the curve ends there
                  { bar, beat, 67 }, // bar 2: starts with the wheel still bent
                  { 4 * bar, bar, 60 },
                  { 4 * bar, bar, 64 },     // bar 5: a chord, bent
                  { 6 * bar, beat, 62 } }); // bar 7: a single note, bent and returned
    song.wheel (lead, 0, 2 * beat, { { 0, 0.5f }, { 480, 0.75f } });
    song.wheel (lead, 4 * bar, bar, { { 0, 0.5f }, { beat, 0.8f }, { 2 * beat, 0.5f } });
    song.wheel (lead, 6 * bar, bar, { { 0, 0.5f }, { 240, 0.7f }, { 720, 0.5f } });
    const std::vector<songchecks::Part> parts { { lead, "Lead" } };
    auto found = songchecks::pitchWheel (song.project, parts);
    INFO (textOf (found));
    REQUIRE (found.size() == 2);
    CHECK (found[0].text.startsWith ("Lead: the pitch wheel is left bent while new notes start (from bar 2)"));
    CHECK (found[0].text.contains ("return the wheel to the centre (0.5) before the next note"));
    CHECK (found[0].firstBar == 2);
    CHECK (found[1].text.startsWith ("Lead: the pitch wheel bends while two or more notes sound (bar 5)"));
    CHECK (found[1].text.contains ("bend single notes"));

    // Returned to the centre before the next note, and single notes bent: nothing to say.
    Song fine;
    const auto solo = fine.channel ("Solo");
    fine.notes (solo, 4, { { 0, beat, 64 }, { bar, beat, 67 }, { 3 * bar, beat, 69 } });
    fine.wheel (solo, 0, 2 * beat, { { 0, 0.5f }, { 480, 0.75f }, { 900, 0.5f } });
    // The last curve ends bent, but nothing starts under it: after it the wheel is at rest again.
    fine.wheel (solo, 3 * bar, beat, { { 0, 0.5f }, { 480, 0.6f } });
    CHECK (songchecks::pitchWheel (fine.project, { { solo, "Solo" } }).empty());

    const auto told = songchecks::toVar (found);
    REQUIRE (told.size() == 2);
    CHECK ((int)told[0]["bars"][0] == 2);
}

TEST_CASE ("Sound pitch: how far from its keys a sound plays is heard from a few keys", "[session][songchecks]")
{
    // A player whose every key sounds `semitones` and `cents` away: a sawtooth-like tone.
    const auto player = [] (double semitones, double cents)
    {
        return [semitones, cents] (const std::vector<sounds::Note>& notes, double tail)
        {
            const double rate = 48000.0;
            const auto& n = notes.back();
            juce::AudioBuffer<float> audio (1, (int)((n.start + n.length + tail) * rate));
            audio.clear();
            const auto hz = 440.0 * std::pow (2.0, (n.note + semitones + cents / 100.0 - 69.0) / 12.0);
            for (int i = (int)(n.start * rate); i < (int)((n.start + n.length) * rate); ++i)
                for (int h = 1; h <= 6; ++h)
                    audio.addSample (
                        0, i, (float)(0.2 / h * std::sin (2.0 * juce::MathConstants<double>::pi * h * hz * i / rate)));
            return audio;
        };
    };
    const auto plain = soundpitch::hear (player (0.0, 0.0));
    REQUIRE (plain.measured);
    CHECK (plain.semitones == 0);
    CHECK (std::abs (plain.cents) < 4.0);
    CHECK (soundpitch::inWords (plain).isEmpty());

    const auto capo = soundpitch::hear (player (3.0, 0.0));
    REQUIRE (capo.measured);
    CHECK (capo.semitones == 3);
    CHECK (soundpitch::inWords (capo) ==
           "this sound plays 3 semitones above its keys (a capo or a transposition saved in the sound): write the "
           "part 3 semitones lower, or change the setting that causes it");
    // Corrected with the channel's own pitch: nothing more to say.
    CHECK (soundpitch::inWords (capo, -300.0).isEmpty());

    const auto bass = soundpitch::hear (player (-12.0, 0.0));
    REQUIRE (bass.measured);
    CHECK (bass.semitones == -12);
    CHECK (soundpitch::inWords (bass).startsWith ("this sound plays an octave below its keys"));
    // The instrument's learned profile says so already (Mode::octaves): not said again.
    CHECK (soundpitch::inWords (bass, 0.0, -1).isEmpty());

    const auto sharp = soundpitch::hear (player (0.0, 21.0));
    REQUIRE (sharp.measured);
    CHECK (sharp.semitones == 0);
    CHECK (std::abs (sharp.cents - 21.0) < 4.0);
    CHECK (soundpitch::inWords (sharp).startsWith ("this sound is tuned 2"));
    CHECK (soundpitch::inWords (sharp).contains ("cents sharp"));
    CHECK (soundpitch::inWords (sharp, -21.0).isEmpty());

    // Silence (a sampler still loading), and a sound that is not a note: not measured, with why.
    const auto silent = soundpitch::hear (
        [] (const std::vector<sounds::Note>&, double)
        {
            juce::AudioBuffer<float> a (1, 48000);
            a.clear();
            return a;
        });
    CHECK_FALSE (silent.measured);
    CHECK (silent.notHeard.contains ("no sound"));
    juce::Random random (3);
    const auto noise = soundpitch::hear (
        [&random] (const std::vector<sounds::Note>&, double)
        {
            juce::AudioBuffer<float> a (1, 36000);
            for (int i = 0; i < a.getNumSamples(); ++i)
                a.setSample (0, i, random.nextFloat() - 0.5f);
            return a;
        });
    CHECK_FALSE (noise.measured);
    CHECK (soundpitch::inWords (noise).isEmpty());
    CHECK (soundpitch::toVar (noise)["notMeasured"].toString().isNotEmpty());

    // The keys to play: a learned mode's own playing keys; none for a kit or a chord mode.
    const auto guitar = madeUpGuitar();
    const auto options = soundpitch::optionsFor (&guitar.modes[0]);
    REQUIRE (options.has_value());
    CHECK (options.value().keys.size() == 4);
    CHECK_FALSE (soundpitch::optionsFor (&guitar.modes[1]).has_value());
    REQUIRE (soundpitch::optionsFor (nullptr).has_value());
}

TEST_CASE ("Sound pitch: a stock synth set some semitones off is heard, and said where agents look",
           "[session][songchecks]")
{
    Fixture f;
    const auto said = f.run (R"([
      {"command": "channel.add", "params": {"name": "Lead", "instrument": {"kind": "stock", "stockType": "spinus.3x-osc"}}, "as": "lead"},
      {"command": "channel.add", "params": {"name": "Pad", "instrument": {"kind": "stock", "stockType": "spinus.3x-osc"}}, "as": "pad"},
      {"command": "device.loadPreset", "params": {"device": "$pad.device", "preset": "Default"}},
      {"command": "pattern.add", "params": {"name": "Tune", "length": 15360}, "as": "tune"},
      {"command": "pattern.setNotes", "params": {"pattern": "$tune.pattern", "channel": "$lead.channel", "notes": [
        {"start": 0, "length": 3840, "pitch": 64}, {"start": 3840, "length": 3840, "pitch": 64},
        {"start": 7680, "length": 3840, "pitch": 64}, {"start": 11520, "length": 3840, "pitch": 64}]}},
      {"command": "pattern.setNotes", "params": {"pattern": "$tune.pattern", "channel": "$pad.channel", "notes": [
        {"start": 0, "length": 3840, "pitch": 67}, {"start": 3840, "length": 3840, "pitch": 67},
        {"start": 7680, "length": 3840, "pitch": 67}, {"start": 11520, "length": 3840, "pitch": 67}]}},
      {"command": "lane.add", "params": {"name": "Music"}, "as": "lane"},
      {"command": "clip.addPattern", "params": {"lane": "$lane.lane", "pattern": "$tune.pattern", "start": 0}}
    ])");
    // Loading a preset says how the sound plays: this one at its keys.
    REQUIRE (said[2].hasProperty ("sound"));
    CHECK ((bool)said[2]["sound"]["measured"]);
    CHECK ((int)said[2]["sound"]["semitones"] == 0);
    CHECK_FALSE (said[2]["sound"].hasProperty ("note"));

    const auto& lead = f.session.getProject().channels[0];
    REQUIRE (lead.instrument.has_value());
    const auto leadDevice = lead.instrument.value_or (model::Device {}); // its id and kind; its settings are the song's
    const auto asMade = soundpitch::measure (f.session, leadDevice);
    INFO (asMade.notHeard);
    REQUIRE (asMade.measured);
    CHECK (asMade.semitones == 0);

    // Nothing to look at yet: E against G is a third.
    auto summary = cli::summarize (f.session, {});
    CHECK (summary["lookAt"].size() == 0);
    CHECK_FALSE (summary["channels"][0]["sound"].hasProperty ("note"));

    // The synth's own transposition, 4 semitones up (as a preset's would be): heard, and said in the summary for
    // the channel and under lookAt.
    f.run (R"([{"command": "device.setParameters", "params": {"device": )" + juce::String ((int)leadDevice.id.value) +
           R"(, "text": {"Osc 1 Coarse": "4 st"}}}])");
    CHECK_FALSE (soundpitch::known (f.session, leadDevice).has_value()); // another sound: not heard yet
    summary = cli::summarize (f.session, {}, {}, true);
    INFO (juce::JSON::toString (summary["lookAt"]));
    CHECK ((int)summary["channels"][0]["sound"]["semitones"] == 4);
    CHECK (
        summary["channels"][0]["sound"]["note"].toString().startsWith ("this sound plays 4 semitones above its keys"));
    juce::StringArray lookAt;
    for (int i = 0; i < summary["lookAt"].size(); ++i)
        lookAt.add (summary["lookAt"][i].toString());
    CHECK (lookAt.joinIntoString ("\n").contains ("Lead: this sound plays 4 semitones above its keys"));
    // Written E, sounding G#, against the pad's G: a semitone apart all the way.
    CHECK (lookAt.joinIntoString ("\n").contains ("Lead and Pad, the song (bars 1-4): a semitone apart for 100%"));
    CHECK (summary["problems"].size() == 0); // to look at, not something missing

    // Heard once: the same sound is known without playing again.
    const auto again = soundpitch::known (f.session, leadDevice);
    REQUIRE (again.has_value());
    CHECK (again.value().semitones == 4);

    // Corrected with the channel's pitch: nothing left to say.
    f.run (R"([{"command": "channel.set", "params": {"channel": )" + juce::String ((int)lead.id.value) +
           R"(, "pitchCents": -400}}])");
    summary = cli::summarize (f.session, {}, {}, true);
    INFO (juce::JSON::toString (summary["lookAt"]));
    CHECK (summary["lookAt"].size() == 0);
}
