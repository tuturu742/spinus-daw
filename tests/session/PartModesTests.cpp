#include <catch2/catch_test_macros.hpp>

#include "session/PartModes.h"
#include "session/InstrumentPresets.h"
#include "session/Wingfret.h"

using namespace spinus;
using Job = InstrumentProfiles::Job;
using Profile = InstrumentProfiles::Profile;

namespace
{
juce::var parse (const char* json) { return juce::JSON::parse (juce::String (json)); }

/** A sampled guitar: Normal (E2 to E6, palm mute and slide switches low), Riff (entered by C#7, its own keys),
    Strummer (entered by C#8: chord keys, three pattern keys and a strum-time key) and Tapping (a plugin setting,
    no key). */
Profile guitar()
{
    Profile p;
    InstrumentProfiles::Mode normal;
    normal.goodFor = "picked lines, metal rhythm with palm mutes";
    normal.voices = InstrumentProfiles::Voices::one;
    normal.setKeys (40, 88, { Job::plays, {}, InstrumentProfiles::Source::probing });
    normal.setKeys (24, 24, { Job::switches, "palm mute", InstrumentProfiles::Source::manual });
    normal.setKeys (25, 25, { Job::switches, "slide", InstrumentProfiles::Source::manual });
    normal.setKeys (26, 26, { Job::switches, "open", InstrumentProfiles::Source::manual });
    normal.setKeys (97, 97, { Job::switches, "strummer", InstrumentProfiles::Source::manual });
    InstrumentProfiles::Mode riff;
    riff.name = "Riff";
    riff.enterKey = 85;
    riff.goodFor = "funk riffs";
    riff.setKeys (48, 72, { Job::plays, {}, InstrumentProfiles::Source::probing });
    InstrumentProfiles::Mode strummer;
    strummer.name = "Strummer";
    strummer.enterKey = 97;
    strummer.goodFor = "strummed rhythm, country and folk";
    strummer.setKeys (36, 59, { Job::special, "chord keys", InstrumentProfiles::Source::manual });
    strummer.setKeys (60, 60, { Job::special, "play SEQ 1", InstrumentProfiles::Source::manual });
    strummer.setKeys (61, 61, { Job::special, "play SEQ 2", InstrumentProfiles::Source::manual });
    strummer.setKeys (63, 63, { Job::special, "play SEQ 3", InstrumentProfiles::Source::manual });
    strummer.setKeys (86, 86, { Job::special, "strum time control", InstrumentProfiles::Source::manual });
    strummer.setKeys (25, 25, { Job::switches, "slide-in strum", InstrumentProfiles::Source::manual });
    InstrumentProfiles::Mode tapping;
    tapping.name = "Tapping";
    tapping.goodFor = "country tapping";
    tapping.setKeys (40, 88, { Job::plays, {}, InstrumentProfiles::Source::user });
    p.modes = { normal, riff, strummer, tapping };
    return p;
}

/** A sketch song with a guitar layer playing in a verse and a chorus, resting in the bridge. */
juce::var song (const char* modes = "{}")
{
    auto s = parse (R"({
        "sections": [{"id": "verse"}, {"id": "chorus"}, {"id": "bridge"}],
        "layerParts": {"gtr": {
            "verse": [{"start": 0, "length": 240, "pitch": 30, "velocity": 0.8},
                      {"start": 480, "length": 240, "pitch": 64, "velocity": 0.8}],
            "chorus": [{"start": 4, "length": 240, "pitch": 100, "velocity": 0.8}],
            "bridge": []
        }},
        "parts": {}
    })");
    s.getDynamicObject()->setProperty ("modes", parse (modes));
    return s;
}

juce::Array<juce::var> notes (const juce::var& song, const char* section)
{
    return *song["layerParts"]["gtr"][section].getArray();
}
} // namespace

TEST_CASE ("Part modes: the modes songwriting can use, and what the AI is told of them", "[instruments][songwriting]")
{
    const auto g = guitar();
    // Tapping has no key to enter it.
    CHECK (partmodes::usable (g) == std::vector<int> { 0, 1, 2 });

    const auto told = partmodes::brief (g);
    REQUIRE (told.size() == 3);
    CHECK (told[0]["name"].toString() == "Normal");
    CHECK ((bool)told[0]["first"]);
    CHECK ((int)told[0]["low"] == 40);
    CHECK ((int)told[0]["high"] == 88);
    CHECK (told[0]["voices"].toString() == "one note at a time");
    // The switch that enters a mode is not an articulation.
    REQUIRE (told[0]["switches"].size() == 3);
    CHECK (told[0]["switches"][0]["what"].toString() == "palm mute");
    CHECK ((int)told[0]["switches"][0]["key"] == 24);
    CHECK (told[1]["name"].toString() == "Riff");
    CHECK_FALSE (told[1].hasProperty ("first"));
    CHECK_FALSE (told[1].hasProperty ("switches"));
    // A chord mode: its chord keys and pattern keys (not the strum-time key).
    CHECK (told[2]["name"].toString() == "Strummer");
    CHECK ((bool)told[2]["chordKeys"]);
    CHECK ((int)told[2]["low"] == 36);
    CHECK ((int)told[2]["high"] == 59);
    REQUIRE (told[2]["patterns"].size() == 3);
    CHECK (told[2]["patterns"][0]["what"].toString() == "play SEQ 1");
    CHECK ((int)told[2]["patterns"][2]["key"] == 63);
    CHECK (told[2]["switches"][0]["what"].toString() == "slide-in strum");
    CHECK (partmodes::isChordMode (g.modes[2]));
    CHECK_FALSE (partmodes::isChordMode (g.modes[0]));

    Profile none;
    CHECK (partmodes::brief (none).size() == 0);
    CHECK (partmodes::pick (none, "rhythm guitar") == -1);
}

TEST_CASE ("Part modes: a mode picked by the words of what it is good for", "[instruments][songwriting]")
{
    const auto g = guitar();
    CHECK (partmodes::pick (g, "Guitar, funk riffs") == 1);
    CHECK (partmodes::pick (g, "Rhythm guitar, funk") == 0); // as good a match: the first
    CHECK (partmodes::pick (g, "Lead guitar, metal") == 0);
    CHECK (partmodes::pick (g, "Guitar, country") == 0); // Strummer only for a part that plays chords
    CHECK (partmodes::pick (g, "Rhythm guitar, country", true) == 2);
    CHECK (partmodes::pick (g, "") == 0);
}

TEST_CASE ("Part modes: the song's own choice, checked against the profile", "[instruments][songwriting]")
{
    const auto g = guitar();
    auto use = partmodes::useFor (song (R"({"gtr": {"mode": "riff", "articulations": {"verse": "Palm Mute"}}})"), "gtr",
                                  g, "");
    CHECK (use.mode == 1);
    CHECK_FALSE (use.picked);
    CHECK (use.articulations.empty()); // Riff has no palm mute

    use = partmodes::useFor (song (R"({"gtr": {"mode": "Normal", "articulations": {"verse": "Palm Mute",
                                      "chorus": "wah"}}})"),
                             "gtr", g, "");
    CHECK (use.mode == 0);
    REQUIRE (use.articulations.size() == 1);
    CHECK (use.articulations["verse"] == "palm mute");

    // A chord mode's patterns are named as its articulations are.
    use = partmodes::useFor (song (R"({"gtr": {"mode": "Strummer", "articulations": {"chorus": "play seq 2"}}})"),
                             "gtr", g, "");
    CHECK (use.mode == 2);
    CHECK (use.articulations["chorus"] == "play SEQ 2");

    // A mode the song can't use (Tapping has no key to enter it): picked by the words instead.
    use = partmodes::useFor (song (R"({"gtr": {"mode": "Tapping"}})"), "gtr", g, "funk");
    CHECK (use.mode == 1);
    CHECK (use.picked);
}

TEST_CASE ("Part modes: notes kept to the mode's keys, switch keys written at each section's start",
           "[instruments][songwriting]")
{
    std::map<juce::String, partmodes::Instrument> instruments { { "gtr", { guitar(), "lead guitar" } } };

    SECTION ("Normal mode: palm mute in the verse carries into the chorus; no switch where the part rests")
    {
        const auto out = partmodes::apply (
            song (R"({"gtr": {"mode": "Normal", "articulations": {"verse": "palm mute"}}})"), instruments);
        const auto verse = notes (out, "verse");
        REQUIRE (verse.size() == 3);
        CHECK ((int)verse[0]["pitch"] == 24);
        CHECK ((bool)verse[0]["switch"]);
        CHECK ((int)verse[0]["start"] == 0);
        CHECK ((int)verse[0]["length"] == (int)partmodes::switchTicks);
        // 30 folded up by an octave onto the playing keys, moved just after the switch.
        CHECK ((int)verse[1]["pitch"] == 42);
        CHECK ((int)verse[1]["start"] == (int)partmodes::switchLead);
        CHECK ((int)verse[1]["length"] == 240 - (int)partmodes::switchLead);
        CHECK ((int)verse[2]["start"] == 480);
        const auto chorus = notes (out, "chorus");
        REQUIRE (chorus.size() == 2);
        CHECK ((int)chorus[0]["pitch"] == 24);
        CHECK ((int)chorus[1]["pitch"] == 88);
        CHECK ((int)chorus[1]["start"] == (int)partmodes::switchLead);
        CHECK (notes (out, "bridge").isEmpty());
        CHECK (out["modes"]["gtr"]["mode"].toString() == "Normal");
        CHECK (out["modes"]["gtr"]["articulations"]["verse"].toString() == "palm mute");

        // Applying it again changes nothing: the switch notes are written once.
        const auto again = partmodes::apply (out, instruments);
        CHECK (juce::JSON::toString (again) == juce::JSON::toString (out));
    }

    SECTION ("An articulation named later goes back to the first section")
    {
        const auto out = partmodes::apply (song (R"({"gtr": {"mode": "Normal", "articulations": {"chorus": "open"}}})"),
                                           instruments);
        CHECK ((int)notes (out, "verse")[0]["pitch"] == 26);
        CHECK ((int)notes (out, "chorus")[0]["pitch"] == 26);
    }

    SECTION ("A mode entered by a key: that key starts every section, and the notes keep to its keys")
    {
        const auto out = partmodes::apply (song (R"({"gtr": {"mode": "Riff"}})"), instruments);
        const auto verse = notes (out, "verse");
        REQUIRE (verse.size() == 3);
        CHECK ((int)verse[0]["pitch"] == 85);
        CHECK ((int)verse[1]["pitch"] == 54);
        CHECK ((int)verse[2]["pitch"] == 64);
        CHECK ((int)notes (out, "chorus")[1]["pitch"] == 64);
    }

    SECTION ("No mode named: picked by the part's words, no switches")
    {
        const auto out = partmodes::apply (song(), instruments);
        CHECK (out["modes"]["gtr"]["mode"].toString() == "Normal");
        CHECK ((bool)out["modes"]["gtr"]["picked"]);
        const auto verse = notes (out, "verse");
        REQUIRE (verse.size() == 2);
        CHECK ((int)verse[0]["start"] == 0);
        CHECK ((int)verse[0]["pitch"] == 42);
    }

    SECTION ("What the note says")
    {
        const auto out = partmodes::apply (
            song (R"({"gtr": {"mode": "Normal", "articulations": {"verse": "palm mute", "chorus": "open"}}})"),
            instruments);
        CHECK (partmodes::describe (out, instruments, { { "gtr", "Guitar" } }) ==
               juce::StringArray { "Guitar: Normal mode; palm mute, open" });
    }
}

TEST_CASE ("Instrument profiles: every file Spinus ships reads, for the instrument it names", "[instruments][profiles]")
{
    const auto folder = juce::File (SPINUS_TEST_FILES_DIR).getSiblingFile ("packaging/share/instrument-profiles");
    const auto files = folder.findChildFiles (juce::File::findFiles, false, "*.json");
    REQUIRE (files.size() >= 6);
    for (const auto& file : files)
    {
        INFO (file.getFileName());
        const auto shared = juce::JSON::parse (file);
        juce::String name, problem;
        const auto profile = InstrumentProfiles::fromShared (shared, name, problem);
        REQUIRE (profile.has_value());
        CHECK (name.isNotEmpty());
        const auto shipped = InstrumentProfiles::bundled (shared["for"].toString());
        REQUIRE (shipped.has_value());
        CHECK (shipped.value().modes.size() == profile.value().modes.size());
    }
}

TEST_CASE ("Instrument profiles: the ones Spinus ships, and a profile shared as a file", "[instruments][profiles]")
{
    // Spinus's own synth and the free ones it gets come with a profile; the user's own wins, and forgetting it
    // brings the shipped one back.
    const auto root = juce::File::createTempFile ("shipped");
    const auto indexFolder = root.getChildFile ("sound-index");
    InstrumentProfiles profiles (indexFolder);
    for (const auto* key :
         { "stock-spinus.3x-osc", "stock-spinus.sampler", "surge-xt", "ob-xf", "odin2", "stock-bundled.six-sines" })
    {
        const auto shipped = profiles.get (key);
        REQUIRE (shipped.has_value());
        REQUIRE (shipped.value().modes.size() == 1);
        CHECK (shipped.value().modes[0].keys[64].source == InstrumentProfiles::Source::bundled);
        CHECK (shipped.value().modes[0].goodFor.isNotEmpty());
        CHECK_FALSE (profiles.hasOwn (key));
        CHECK (profiles.playable (key) == std::optional<PlayableKeys> (PlayableKeys::between (0, 127)));
    }
    CHECK_FALSE (profiles.get ("plugin-1234").has_value());
    auto own = guitar();
    profiles.set ("surge-xt", own);
    CHECK (profiles.hasOwn ("surge-xt"));
    CHECK (profiles.get ("surge-xt") == std::optional<Profile> (own));
    profiles.set ("surge-xt", std::nullopt);
    CHECK (profiles.get ("surge-xt") == InstrumentProfiles::bundled ("surge-xt"));

    // Shared: facts only, the web-page manuals only; read back with every known key imported.
    own.manuals = { { "/home/me/Guitar.pdf", "1.0" }, { "https://example.org/guitar-manual", "1.0" } };
    const auto shared = InstrumentProfiles::toShared (own, "Guitar M");
    CHECK (shared["kind"].toString() == "spinus.instrument-profile");
    CHECK (shared["instrument"].toString() == "Guitar M");
    CHECK_FALSE (juce::JSON::toString (shared).contains ("/home/me"));
    juce::String name, problem;
    const auto back = InstrumentProfiles::fromShared (juce::JSON::parse (juce::JSON::toString (shared)), name, problem);
    REQUIRE (back.has_value());
    CHECK (name == "Guitar M");
    REQUIRE (back.value().modes.size() == own.modes.size());
    CHECK (back.value().modes[0].keys[24].what == "palm mute");
    CHECK (back.value().modes[0].keys[24].source == InstrumentProfiles::Source::imported);
    CHECK (back.value().modes[0].keys[10].job == InstrumentProfiles::Job::unknown);
    CHECK (back.value().manuals.size() == 1);
    CHECK (back.value().modes[1].enterKey == 85);

    CHECK_FALSE (InstrumentProfiles::fromShared (juce::JSON::parse ("{\"kind\": \"spinus.song\"}"), name, problem));
    CHECK (problem == "it is not an instrument profile Spinus exported.");
    CHECK_FALSE (InstrumentProfiles::fromShared (
        juce::JSON::parse ("{\"kind\": \"spinus.instrument-profile\", \"version\": 2}"), name, problem));
    CHECK (problem == "it was exported by a newer Spinus.");
    CHECK_FALSE (InstrumentProfiles::fromShared (
        juce::JSON::parse ("{\"kind\": \"spinus.instrument-profile\", \"version\": 1, \"profile\": {}}"), name,
        problem));
    CHECK (problem == "it holds no mode and no notes.");
    root.deleteRecursively();
}

TEST_CASE ("Part modes: a chord mode plays the song's chords on its chord keys, with a pattern key",
           "[instruments][songwriting]")
{
    std::map<juce::String, partmodes::Instrument> instruments { { "gtr",
                                                                  { guitar(), "rhythm guitar, country", true } } };
    auto chorded = [] (const char* modes)
    {
        auto s = song (modes);
        s.getDynamicObject()->setProperty ("barTicks", 3840);
        s.getDynamicObject()->setProperty ("sections", juce::JSON::parse (R"([
                {"id": "verse", "bars": 4, "energy": 0.4, "chords": [
                    {"bar": 0, "name": "Am", "tones": [9, 0, 4]}, {"bar": 1, "name": "Am", "tones": [9, 0, 4]},
                    {"bar": 2, "name": "F", "tones": [5, 9, 0]}, {"bar": 3, "name": "G", "tones": [7, 11, 2]}]},
                {"id": "chorus", "bars": 2, "energy": 1.0, "chords": [
                    {"bar": 0, "name": "C", "tones": [0, 4, 7]}, {"bar": 1, "name": "B", "tones": [11, 3, 6]}]},
                {"id": "bridge", "bars": 2, "energy": 0.6, "chords": []}])"));
        return s;
    };

    SECTION ("Picked for a part that plays chords; the patterns by the sections' energy")
    {
        const auto out = partmodes::apply (chorded ("{}"), instruments);
        CHECK (out["modes"]["gtr"]["mode"].toString() == "Strummer");
        const auto verse = notes (out, "verse");
        // The entering key, then Am held two bars (A2 C3 E3 on the chord keys), F, G; SEQ 2 with each (energy 0.4).
        REQUIRE (verse.size() == 1 + 3 * 4);
        CHECK ((int)verse[0]["pitch"] == 97);
        CHECK ((bool)verse[0]["switch"]);
        CHECK ((int)verse[1]["pitch"] == 45);
        CHECK ((int)verse[2]["pitch"] == 48);
        CHECK ((int)verse[3]["pitch"] == 52);
        CHECK ((int)verse[1]["start"] == (int)partmodes::switchLead);
        CHECK ((int)verse[1]["length"] == 2 * 3840 - (int)partmodes::switchLead);
        CHECK ((int)verse[4]["pitch"] == 61);
        CHECK ((int)verse[5]["start"] == 2 * 3840);
        CHECK ((int)verse[5]["pitch"] == 41); // F2 A2 C3
        CHECK ((int)verse[12]["pitch"] == 61);
        CHECK ((int)verse[12]["start"] == 3 * 3840 + (int)partmodes::switchLead);
        // The chorus (energy 1): SEQ 3; B (B2 D#3 F#3) stays inside the chord keys.
        const auto chorus = notes (out, "chorus");
        CHECK ((int)chorus[4]["pitch"] == 63);
        CHECK ((int)chorus[5]["pitch"] == 47);
        CHECK ((int)chorus[7]["pitch"] == 54);
        CHECK (notes (out, "bridge").isEmpty()); // the part rests there
        // Applying again writes the same.
        CHECK (juce::JSON::toString (partmodes::apply (out, instruments)) == juce::JSON::toString (out));
        CHECK (partmodes::describe (out, instruments, { { "gtr", "Guitar" } }) ==
               juce::StringArray { "Guitar: Strummer mode (it plays the song's chords)" });
    }

    SECTION ("The pattern and a switch the song named")
    {
        const auto out =
            partmodes::apply (chorded (R"({"gtr": {"mode": "Strummer", "articulations": {"verse": "play SEQ 1",
                         "chorus": "slide-in strum"}}})"),
                              instruments);
        // The switch named first goes back to the verse too (as any articulation).
        const auto verse = notes (out, "verse");
        CHECK ((int)verse[1]["pitch"] == 25);
        CHECK ((int)verse[5]["pitch"] == 60);
        // The chorus keeps SEQ 1 (carried) and switches to slide-in strum after the entering key.
        const auto chorus = notes (out, "chorus");
        CHECK ((int)chorus[0]["pitch"] == 97);
        CHECK ((int)chorus[1]["pitch"] == 25);
        CHECK ((int)chorus[5]["pitch"] == 60);
    }

    SECTION ("Not for a part that plays one note at a time")
    {
        std::map<juce::String, partmodes::Instrument> lead { { "gtr", { guitar(), "lead guitar, country", false } } };
        CHECK (partmodes::apply (chorded ("{}"), lead)["modes"]["gtr"]["mode"].toString() == "Normal");
    }
}

TEST_CASE ("Instrument profiles: what agents are told of an instrument's keys", "[instruments][profiles]")
{
    // An instrument that plays every key in one mode: nothing to tell.
    const auto osc = InstrumentProfiles::bundled ("stock-spinus.3x-osc");
    REQUIRE (osc.has_value());
    CHECK (InstrumentProfiles::describeForAgents (osc.value()).isVoid());
    CHECK (InstrumentProfiles::describeForAgents ({}).isVoid());

    // A guitar: E2 to G6 play, C1 switches to palm mutes; a Strummer mode entered with D1, C3 to B3 chords.
    using J = InstrumentProfiles::Job;
    InstrumentProfiles::Mode normal, strummer;
    normal.setKeys (40, 91, { J::plays, {}, InstrumentProfiles::Source::user });
    normal.setKeys (12, 12, { J::switches, "palm mute", InstrumentProfiles::Source::user });
    normal.voices = InstrumentProfiles::Voices::one;
    strummer.name = "Strummer";
    strummer.enter = "the Strummer button";
    strummer.enterKey = 14;
    strummer.goodFor = "strummed rhythm";
    strummer.setKeys (36, 47, { J::special, "chord", InstrumentProfiles::Source::user });
    strummer.setKeys (60, 72, { J::plays, {}, InstrumentProfiles::Source::user });
    const auto told = InstrumentProfiles::describeForAgents ({ { normal, strummer }, {} });
    REQUIRE (told["modes"].size() == 2);
    const auto first = told["modes"][0];
    CHECK (first["name"].toString() == "Normal");
    CHECK (first["voices"].toString() == "one");
    CHECK (juce::JSON::toString (first["plays"], true) == "[[40, 91]]");
    CHECK (first["playsInWords"].toString() == PlayableKeys::between (40, 91).describe());
    REQUIRE (first["switches"].size() == 1);
    CHECK ((int)first["switches"][0]["key"] == 12);
    CHECK (first["switches"][0]["note"].toString() == "C1");
    CHECK (first["switches"][0]["what"].toString() == "palm mute");
    CHECK_FALSE (first.hasProperty ("special"));
    const auto second = told["modes"][1];
    CHECK (second["enter"].toString() == "the Strummer button");
    CHECK ((int)second["enterKey"] == 14);
    CHECK (second["goodFor"].toString() == "strummed rhythm");
    CHECK_FALSE (second.hasProperty ("voices"));
    CHECK (second["special"].size() == 12);
    CHECK (juce::JSON::toString (second["plays"], true) == "[[60, 72]]");

    // A chord mode (no key plays a note by itself; chord keys and pattern keys): told how to play it.
    InstrumentProfiles::Mode chords;
    chords.name = "Strummer";
    chords.enterKey = 97;
    chords.setKeys (
        36, 59,
        { J::special, "chord keys: they recognise the chord played on them", InstrumentProfiles::Source::manual });
    chords.setKeys (60, 60, { J::special, "pattern: SEQ 1", InstrumentProfiles::Source::manual });
    chords.setKeys (61, 61, { J::special, "pattern: SEQ 2", InstrumentProfiles::Source::manual });
    const auto strum = InstrumentProfiles::describeForAgents ({ { normal, chords }, {} })["modes"][1];
    CHECK_FALSE (strum.hasProperty ("plays"));
    CHECK (juce::JSON::toString (strum["chordKeys"], true) == "[36, 59]");
    REQUIRE (strum["patterns"].size() == 2);
    CHECK ((int)strum["patterns"][1]["key"] == 61);
    CHECK (strum["patterns"][1]["what"].toString() == "pattern: SEQ 2");
    CHECK (strum["howToPlayChords"].toString().startsWith (
        "chords, not single notes: hold each chord on the chord keys C3 to B4 (its root at or above C3"));
    CHECK (strum["howToPlayChords"].toString().contains ("press a pattern key with each chord"));
    CHECK_FALSE (strum.hasProperty ("howToPlay")); // the mode's own notes: none here
}

TEST_CASE ("Instrument profiles: notes on how to play are kept, shared and told to agents", "[instruments][profiles]")
{
    using J = InstrumentProfiles::Job;
    auto own = guitar();
    own.howToPlay = "Pick near the bridge for a brighter tone.\nThe pitch wheel bends up to two semitones.";
    own.modes[0].howToPlay = "Press palm mute just before the notes it should change.";

    // In the profile's file and back.
    const auto back =
        InstrumentProfiles::fromVar (juce::JSON::parse (juce::JSON::toString (InstrumentProfiles::toVar (own))));
    REQUIRE (back.has_value());
    CHECK (back.value() == own);
    CHECK (back.value().howToPlay.contains ("\nThe pitch wheel"));
    CHECK (back.value().hasHowToPlay());
    CHECK_FALSE (guitar().hasHowToPlay());

    // In a shared file and back.
    juce::String name, problem;
    const auto shared = InstrumentProfiles::fromShared (
        juce::JSON::parse (juce::JSON::toString (InstrumentProfiles::toShared (own, "Guitar M"))), name, problem);
    REQUIRE (shared.has_value());
    CHECK (shared.value().howToPlay == own.howToPlay);
    CHECK (shared.value().modes[0].howToPlay == own.modes[0].howToPlay);
    CHECK (shared.value().modes[1].howToPlay.isEmpty());

    // Agents are told both.
    const auto told = InstrumentProfiles::describeForAgents (own);
    CHECK (told["howToPlay"].toString() == own.howToPlay);
    CHECK (told["modes"][0]["howToPlay"].toString() == own.modes[0].howToPlay);
    CHECK_FALSE (told["modes"][1].hasProperty ("howToPlay"));

    // An instrument that plays every key in one mode has nothing to tell, until it has notes.
    InstrumentProfiles::Mode all;
    all.setKeys (0, 127, { J::plays, {}, InstrumentProfiles::Source::user });
    Profile plain { { all }, {} };
    CHECK (InstrumentProfiles::describeForAgents (plain).isVoid());
    plain.howToPlay = "The mod wheel opens the filter.";
    CHECK (InstrumentProfiles::describeForAgents (plain)["howToPlay"].toString() == "The mod wheel opens the filter.");
    plain.howToPlay = {};
    plain.modes[0].howToPlay = "Play it softly.";
    CHECK (InstrumentProfiles::describeForAgents (plain)["modes"][0]["howToPlay"].toString() == "Play it softly.");

    // Notes alone are a profile worth keeping: in the file, and in what agents are told.
    Profile notes;
    notes.howToPlay = "Turn the strummer on in the plugin's window first.";
    const auto kept =
        InstrumentProfiles::fromVar (juce::JSON::parse (juce::JSON::toString (InstrumentProfiles::toVar (notes))));
    REQUIRE (kept.has_value());
    CHECK (kept.value().howToPlay == notes.howToPlay);
    CHECK (InstrumentProfiles::describeForAgents (notes)["howToPlay"].toString() == notes.howToPlay);
    CHECK_FALSE (InstrumentProfiles::fromVar (juce::JSON::parse ("{\"modes\": []}")).has_value());

    const auto root = juce::File::createTempFile ("notes-profiles");
    const auto indexFolder = root.getChildFile ("ai/sounds");
    {
        InstrumentProfiles profiles (indexFolder);
        profiles.set ("plugin-1234", notes);
        CHECK (profiles.hasOwn ("plugin-1234"));
        profiles.set ("plugin-5678", Profile {}); // nothing: forgotten
        CHECK_FALSE (profiles.hasOwn ("plugin-5678"));
        REQUIRE (profiles.save());
    }
    InstrumentProfiles again (indexFolder);
    again.load();
    REQUIRE (again.get ("plugin-1234").has_value());
    CHECK (again.get ("plugin-1234").value().howToPlay == notes.howToPlay);

    // What an agent taught has its own source, kept in the file.
    Profile taught { { InstrumentProfiles::Mode {} }, {} };
    taught.modes[0].setKeys (24, 24, { J::switches, "palm mute", InstrumentProfiles::Source::agent });
    CHECK (InstrumentProfiles::sourceName (InstrumentProfiles::Source::agent) == "agent");
    const auto read =
        InstrumentProfiles::fromVar (juce::JSON::parse (juce::JSON::toString (InstrumentProfiles::toVar (taught))));
    REQUIRE (read.has_value());
    CHECK (read.value().modes[0].keys[24].source == InstrumentProfiles::Source::agent);
    root.deleteRecursively();
}

TEST_CASE ("Instrument profiles: a bass that sounds an octave under its keys keeps it, and agents are told",
           "[instruments][profiles]")
{
    using J = InstrumentProfiles::Job;
    InstrumentProfiles::Mode bass;
    bass.setKeys (40, 77, { J::plays, {}, InstrumentProfiles::Source::probing });
    bass.octaves = -1;
    CHECK (bass.keyFor (28) == 40); // the low E sounds from key 40
    // A note heard in the song goes on the key that sounds it; one under its lowest string moves up an octave
    // rather than landing on a switch key below the ones that play.
    bass.setKeys (24, 35, { J::switches, "articulation", InstrumentProfiles::Source::probing });
    CHECK (bass.keyToSound (28) == 40);
    CHECK (bass.keyToSound (33) == 45);
    CHECK (bass.keyToSound (23) == 47); // key 35 is a switch: an octave up
    InstrumentProfiles::Mode unknown;   // no key known to play: only the octave
    unknown.octaves = -1;
    CHECK (unknown.keyToSound (28) == 40);
    CHECK (unknown.keyToSound (120) == 127);

    const InstrumentProfiles::Profile profile { { bass }, {} };
    CHECK (InstrumentProfiles::fromVar (InstrumentProfiles::toVar (profile)) == profile);
    const auto told = InstrumentProfiles::describeForAgents (profile)["modes"][0];
    CHECK ((int)told["soundsOctaves"] == -1);
    CHECK (told["soundsInWords"].toString().contains ("an octave lower"));

    // Every key playing, but an octave off: still worth telling.
    InstrumentProfiles::Mode all;
    all.setKeys (0, 127, { J::plays, {}, InstrumentProfiles::Source::probing });
    all.octaves = 1;
    CHECK_FALSE (InstrumentProfiles::describeForAgents ({ { all }, {} }).isVoid());
    all.octaves = 0;
    CHECK (InstrumentProfiles::describeForAgents ({ { all }, {} }).isVoid());
}

TEST_CASE ("Wingfret profiles keep the libraries separate and cover every neck", "[instruments][profiles][wingfret]")
{
    InstrumentProfiles profiles (juce::File::createTempFile ("index"));
    model::Device d;
    d.kind = model::Device::Kind::plugin;
    d.plugin = { "CLAP", "Wingfret Guitars", "Wingfret", "custom/Wingfret Guitars.clap" };
    const auto guitarKey = InstrumentPresets::libraryOf (d);
    auto guitars = profiles.get (guitarKey).value_or (Profile {});
    REQUIRE (guitars.modes.size() == 7);
    d.plugin.name = "Wingfret Bass";
    auto bass = profiles.get (InstrumentPresets::libraryOf (d)).value_or (Profile {});
    REQUIRE (bass.modes.size() == 4);
    d.plugin.format = "VST3";
    d.plugin.fileOrIdentifier = "somewhere/Wingfret Guitars.vst3";
    CHECK (profiles.get (InstrumentPresets::libraryOf (d)) == bass);
    d.plugin.name = "Wingfret Guitars";
    const auto vst = InstrumentPresets::libraryOf (d);
    CHECK (vst != guitarKey);
    CHECK (profiles.get (vst) == guitars);
    profiles.set (vst, guitar());
    CHECK (profiles.get (vst) == guitar());
    CHECK (profiles.get (guitarKey) == guitars);
    d.plugin.manufacturer = "Another maker";
    d.plugin.fileOrIdentifier = "other.vst3";
    CHECK_FALSE (profiles.get (InstrumentPresets::libraryOf (d)));

    const auto check = [] (const Profile& p, int i, const char* name, int low, int high)
    {
        const auto& m = p.modes.at ((size_t)i);
        CHECK (m.name == name);
        CHECK (m.playable() == PlayableKeys::between (low, high));
        CHECK (m.keyToSound (low) == low);
        CHECK (m.keys[1].what == "palm mute");
        CHECK (m.keys[10].job == Job::unused);
        CHECK (m.howToPlay.contains (name));
        for (int j = 0; j < 10; ++j)
        {
            CHECK (m.keys[(size_t)j].job == Job::switches);
            CHECK (m.keys[(size_t)j].how.isNotEmpty());
        }
    };
    check (guitars, 0, "Wren", 40, 88);
    check (guitars, 1, "Kestrel", 35, 88);
    check (guitars, 2, "Noctule", 25, 88);
    check (guitars, 3, "Swift", 40, 86);
    check (guitars, 4, "Rook", 40, 86);
    check (guitars, 5, "Linnet", 40, 86);
    check (bass, 0, "Tawny", 28, 64);
    check (bass, 1, "Vesper", 23, 67);
    check (bass, 2, "Serotine", 28, 63);

    auto mpe = guitars;
    wingfret::select (mpe, { .instrument = "Kestrel", .input = "MPE", .strumming = true });
    CHECK (mpe.modes.front().keys[9].job == Job::switches);
    CHECK (mpe.modes.front().keys[10].job == Job::unused);
    auto direct = guitars;
    wingfret::select (direct, { .instrument = "Noctule", .base = 24, .switches = false });
    CHECK (direct.modes.front().keyToSound (25) == 25);
    CHECK (direct.modes.front().keys[25].job == Job::plays);
    wingfret::select (guitars, { .instrument = "Noctule", .base = 24, .strumming = true });
    REQUIRE (guitars.modes.size() == 1);
    const auto& m = guitars.modes.front();
    CHECK (m.keys[25].what == "palm mute");
    CHECK (m.keys[34].what == "downstroke");
    CHECK (m.keys[37].job == Job::special);
    CHECK (m.keys[38].job == Job::plays);
    CHECK (m.keys[0].job == Job::unused);
    wingfret::select (bass, { .instrument = "Vesper", .input = "MIDI Guitar", .capo = 2, .strumming = true });
    CHECK (bass.modes.front().playable() == PlayableKeys::between (25, 67));
    CHECK (bass.modes.front().keys[1].job == Job::unused);
}
