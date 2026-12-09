#include <catch2/catch_test_macros.hpp>

#include "session/InstrumentProfiles.h"
#include "session/ManualReading.h"
#include "ui/LearnInstrumentWindow.h"
#include "ui/Theme.h"

using namespace spinus;
using namespace spinus::ui;

/* Learn this instrument (LearnInstrumentPanel): which keys of an instrument play, which switch what it plays, its
   modes and notes on how to play it; heard, read from the plugin or its manual, exported and imported. Opened from
   the Channel Rack, the Sound index and Save a sound. */

TEST_CASE ("Learn this instrument: modes, keys marked by job, forgotten", "[ui][instruments]")
{
    LearnInstrumentPanel panel ("Guitar", std::nullopt);
    CHECK (panel.getSummaryText() == "Which keys play is not known: it plays any note.");
    std::optional<InstrumentProfiles::Profile> saved;
    bool called = false;
    panel.onSave = [&] (std::optional<InstrumentProfiles::Profile> p)
    {
        saved = std::move (p);
        called = true;
    };
    panel.selectKeys (64, 40); // dragged right to left
    panel.markSelected (InstrumentProfiles::Job::plays);
    panel.selectKeys (52, 52);
    panel.markSelected (InstrumentProfiles::Job::special, "  slide  ");
    panel.selectKeys (30, 30);
    panel.markSelected (InstrumentProfiles::Job::unused, "ignored");
    CHECK (panel.getSummaryText() == "Plays E3 to E5, 1 key between does not play; 1 special key; 1 key does nothing.");
    CHECK (panel.describeKey (52) == "E4 (MIDI 52): a special key, slide (set by you)");
    CHECK (panel.describeKey (30) == "F#2 (MIDI 30): does nothing (set by you)");
    CHECK (panel.describeKey (100) == "E8 (MIDI 100): not known");

    // A second mode, with its own keys; removing it leaves the first.
    panel.addMode ("Strummer");
    CHECK (panel.getMode() == 1);
    CHECK (panel.getSummaryText() == "Which keys play is not known: it plays any note.");
    panel.selectKeys (48, 59);
    panel.markSelected (InstrumentProfiles::Job::special, "chord keys");
    panel.save();
    REQUIRE (called);
    REQUIRE (saved.has_value());
    REQUIRE (saved.value().modes.size() == 2);
    CHECK (saved.value().modes[1].name == "Strummer");
    CHECK (saved.value().modes[1].keys[50].what == "chord keys");
    CHECK (saved.value().modes[0].playable().value().lowest() == 40);
    panel.removeMode();
    CHECK (panel.getMode() == 0);
    CHECK (panel.getProfile().value().modes.size() == 1);

    // Listen to every key: what was heard is a proposal; Apply takes it, the keys set by hand staying.
    std::array<InstrumentProfiles::Key, 128> heard {};
    for (int n = 36; n <= 70; ++n)
        heard[(size_t)n] = { InstrumentProfiles::Job::plays, {}, InstrumentProfiles::Source::probing };
    heard[24] = { InstrumentProfiles::Job::switches, "changes how it plays", InstrumentProfiles::Source::probing };
    panel.setListening ("Listening: 3 of 128 keys...");
    CHECK (panel.getHeardText() == "Listening: 3 of 128 keys...");
    panel.setHeard (heard);
    CHECK (panel.hasHeard());
    CHECK (panel.getHeardText().startsWith ("Heard: 35 keys play, 1 switch. Apply changes"));
    CHECK (panel.getProfile().value().modes[0].keys[36].job == InstrumentProfiles::Job::unknown); // not yet
    panel.applyHeard();
    CHECK_FALSE (panel.hasHeard());
    const auto applied = panel.getProfile().value().modes[0];
    CHECK (applied.keys[36].job == InstrumentProfiles::Job::plays);
    CHECK (applied.keys[24].job == InstrumentProfiles::Job::switches);
    CHECK (applied.keys[52].job == InstrumentProfiles::Job::special); // set by hand: stays
    CHECK (applied.keys[52].what == "slide");
    panel.setHeard (std::nullopt, "it made no sound.");
    CHECK (panel.getHeardText() == "Nothing heard: it made no sound.");

    // Ask the plugin: its key names are a proposal too; a plugin that names none says so.
    std::array<InstrumentProfiles::Key, 128> named {};
    named[25] = { InstrumentProfiles::Job::switches, "Palm mute", InstrumentProfiles::Source::plugin };
    named[60] = { InstrumentProfiles::Job::plays, "Open", InstrumentProfiles::Source::plugin };
    panel.setHeard (named, {}, LearnInstrumentPanel::From::plugin);
    CHECK (panel.hasHeard());
    CHECK (panel.getHeardText().startsWith ("The instrument says: 2 keys named, 1 of them switches. Apply changes"));
    panel.applyHeard();
    CHECK (panel.getHeardText() == "Applied what the instrument says. Save keeps it.");
    CHECK (panel.getProfile().value().modes[0].keys[25].what == "Palm mute");
    CHECK (panel.getProfile().value().modes[0].keys[25].source == InstrumentProfiles::Source::plugin);
    panel.setHeard (std::array<InstrumentProfiles::Key, 128> {}, {}, LearnInstrumentPanel::From::plugin);
    CHECK_FALSE (panel.hasHeard());
    CHECK (panel.getHeardText().startsWith ("The instrument names none of its keys"));

    // Read the manual: manuals are added (a web page, a file), the button says why it can't read without AI, and
    // what the AI read is a proposal that adds the Strummer mode.
    CHECK (panel.getManualsText() == "No manual yet");
    panel.addManual ("not a manual");
    CHECK (panel.getManuals().empty());
    CHECK (panel.getHeardText().startsWith ("A manual is a web page's address"));
    panel.addManual ("https://example.org/strummer");
    panel.addManual ("www.example.org/bass");
    panel.addManual ("https://example.org/strummer"); // once
    REQUIRE (panel.getManuals().size() == 2);
    CHECK (panel.getManuals()[1].source == "https://www.example.org/bass");
    panel.removeManual (1);
    CHECK (panel.getManualsText() == "1 manual: example.org/strummer");
    panel.setCanRead ("Reading a manual needs the AI");
    panel.setInstrumentVersion ("1.0.3");
    auto answer = juce::JSON::parse (R"({"middleCSaid": true, "modes": [
        {"name": "Strummer", "enter": "the C#6 key", "enterKey": 97, "voices": "chords",
         "zones": [{"from": 60, "to": 71, "job": "special", "what": "chord keys"}]}], "by": "claude-test"})");
    panel.setReading (manualreading::fromVar (answer));
    CHECK (panel.hasReading());
    CHECK (panel.getHeardText().startsWith ("The manual says: 1 mode: Strummer (entered by C#8, MIDI 97). Apply "
                                            "changes 1 thing (1 new mode)"));
    const auto modesBefore = panel.getProfile().value().modes.size();
    panel.applyHeard();
    CHECK_FALSE (panel.hasReading());
    CHECK (panel.getHeardText().startsWith ("Applied what the manual says"));
    REQUIRE (panel.getProfile().value().modes.size() == modesBefore + 1);
    CHECK (panel.getProfile().value().modes.back().keys[65].what == "chord keys");
    CHECK (panel.getManuals()[0].version == "1.0.3"); // read for this version
    panel.setInstrumentVersion ("1.1.0");
    CHECK (panel.getManualsText().contains ("read for 1.0.3; the instrument is 1.1.0 now"));
    panel.setReading (std::nullopt, "No AI connection.");
    CHECK (panel.getHeardText() == "The manual was not read: No AI connection.");

    // Forgotten: saved as nothing.
    panel.forget();
    CHECK (panel.getSummaryText().startsWith ("Forgotten"));
    called = false;
    panel.save();
    CHECK (called);
    CHECK_FALSE (saved.has_value());
}

TEST_CASE ("Learn this instrument: a profile exported and imported as a proposal", "[ui][instruments]")
{
    InstrumentProfiles::Profile mine;
    InstrumentProfiles::Mode normal;
    normal.setKeys (40, 76, { InstrumentProfiles::Job::plays, {}, InstrumentProfiles::Source::user });
    mine.modes.push_back (normal);
    // Someone else's: a second mode entered by a key.
    InstrumentProfiles::Profile theirs;
    InstrumentProfiles::Mode played, riff;
    played.setKeys (40, 88, { InstrumentProfiles::Job::plays, {}, InstrumentProfiles::Source::probing });
    played.setKeys (24, 24, { InstrumentProfiles::Job::switches, "palm mute", InstrumentProfiles::Source::user });
    riff.name = "Riff";
    riff.enterKey = 85;
    riff.setKeys (48, 72, { InstrumentProfiles::Job::plays, {}, InstrumentProfiles::Source::manual });
    theirs.modes = { played, riff };
    LearnInstrumentPanel exporting ("Guitar M", theirs);
    const auto shared = exporting.getShared();
    CHECK (juce::JSON::toString (shared) == juce::JSON::toString (InstrumentProfiles::toShared (theirs, "Guitar M")));

    LearnInstrumentPanel panel ("Guitar", mine);
    CHECK_FALSE (panel.importShared (juce::JSON::parse ("{}"), "notes.json"));
    CHECK (panel.getHeardText() == "notes.json was not imported: it is not an instrument profile Spinus exported.");
    REQUIRE (panel.importShared (shared, "Guitar M profile.json"));
    CHECK (panel.hasReading());
    INFO (panel.getHeardText());
    CHECK (panel.getHeardText().startsWith (
        "Guitar M profile.json (exported for Guitar M) says: 2 modes: Normal, Riff (entered by C#7, MIDI 85). "
        "Apply changes"));
    panel.applyHeard();
    CHECK (panel.getHeardText().startsWith ("Applied what the file says"));
    const auto profile = panel.getProfile();
    REQUIRE (profile.has_value());
    REQUIRE (profile.value().modes.size() == 2);
    // The keys the user set stay theirs; the others come in as imported.
    CHECK (profile.value().modes[0].keys[50].source == InstrumentProfiles::Source::user);
    CHECK (profile.value().modes[0].keys[24].source == InstrumentProfiles::Source::imported);
    CHECK (profile.value().modes[0].keys[80].job == InstrumentProfiles::Job::plays);
    CHECK (panel.describeKey (24).contains ("(from an imported profile)"));
}

TEST_CASE ("Learn this instrument: notes on how to play, typed, saved and imported", "[ui][instruments]")
{
    InstrumentProfiles::Profile mine;
    InstrumentProfiles::Mode normal, riff;
    normal.setKeys (40, 76, { InstrumentProfiles::Job::plays, {}, InstrumentProfiles::Source::user });
    riff.name = "Riff";
    riff.howToPlay = "One key plays a whole riff.";
    mine.modes = { normal, riff };
    mine.howToPlay = "The pitch wheel bends up to two semitones.";
    LearnInstrumentPanel panel ("Guitar", mine);
    // The boxes show the instrument's notes and the notes of the mode shown.
    CHECK (panel.getHowToPlayText() == "The pitch wheel bends up to two semitones.");
    CHECK (panel.getModeHowToPlayText().isEmpty());
    panel.showMode (1);
    CHECK (panel.getModeHowToPlayText() == "One key plays a whole riff.");
    CHECK (panel.getHowToPlayText() == "The pitch wheel bends up to two semitones.");
    panel.showMode (0);

    // Typed: over several lines, kept with the profile on Save.
    panel.setHowToPlay ("The pitch wheel bends up to two semitones.\nThe mod wheel adds vibrato.");
    panel.setModeHowToPlay ("Press palm mute just before the notes.");
    std::optional<InstrumentProfiles::Profile> saved;
    panel.onSave = [&] (std::optional<InstrumentProfiles::Profile> p) { saved = std::move (p); };
    panel.save();
    REQUIRE (saved.has_value());
    CHECK (saved.value().howToPlay == "The pitch wheel bends up to two semitones.\nThe mod wheel adds vibrato.");
    CHECK (saved.value().modes[0].howToPlay == "Press palm mute just before the notes.");
    CHECK (saved.value().modes[1].howToPlay == "One key plays a whole riff.");
    // Exported with it.
    CHECK (panel.getShared()["profile"]["howToPlay"].toString().contains ("vibrato"));

    // Imported: notes fill what is empty, and never replace what is written here.
    InstrumentProfiles::Profile theirs;
    InstrumentProfiles::Mode played;
    played.howToPlay = "Their notes for the first mode.";
    theirs.modes = { played };
    theirs.howToPlay = "Their notes for the instrument.";
    LearnInstrumentPanel empty ("Guitar", std::nullopt);
    REQUIRE (empty.importShared (InstrumentProfiles::toShared (theirs, "Guitar"), "guitar.json"));
    empty.applyHeard();
    CHECK (empty.getHowToPlayText() == "Their notes for the instrument.");
    CHECK (empty.getModeHowToPlayText() == "Their notes for the first mode.");
    REQUIRE (empty.getProfile().has_value());
    CHECK (empty.getProfile().value().howToPlay == "Their notes for the instrument.");
    REQUIRE (panel.importShared (InstrumentProfiles::toShared (theirs, "Guitar"), "guitar.json"));
    panel.applyHeard();
    CHECK (panel.getHowToPlayText().startsWith ("The pitch wheel"));
    CHECK (panel.getModeHowToPlayText() == "Press palm mute just before the notes.");

    // A profile that is notes alone opens with the mode the instrument opens in.
    InstrumentProfiles::Profile notes;
    notes.howToPlay = "Turn the strummer on first.";
    LearnInstrumentPanel only ("Guitar", notes);
    CHECK (only.getHowToPlayText() == "Turn the strummer on first.");
    CHECK (only.getSummaryText().startsWith ("Which keys play is not known"));

    // Forgotten: the notes go too.
    panel.forget();
    CHECK (panel.getHowToPlayText().isEmpty());
    CHECK (panel.getModeHowToPlayText().isEmpty());
}

TEST_CASE ("Learn this instrument screenshot for the manual", "[.screenshot][manual]")
{
    SpinusLookAndFeel look (Theme::dark());
    juce::LookAndFeel::setDefaultLookAndFeel (&look);
    {
        InstrumentProfiles::Mode normal;
        normal.setKeys (40, 88, { InstrumentProfiles::Job::plays, {}, InstrumentProfiles::Source::user });
        normal.setKeys (
            24, 26,
            { InstrumentProfiles::Job::switches, "palm mute, slide, harmonics", InstrumentProfiles::Source::user });
        normal.setKeys (27, 39, { InstrumentProfiles::Job::unused, {}, InstrumentProfiles::Source::user });
        InstrumentProfiles::Mode strummer;
        strummer.name = "Strummer";
        LearnInstrumentPanel panel ("a sampled guitar", InstrumentProfiles::Profile { { normal, strummer } });
        panel.selectKeys (24, 26);
        const auto file = juce::File (SPINUS_TEST_FILES_DIR)
                              .getParentDirectory()
                              .getChildFile ("docs/user/images/learn-instrument.png");
        file.deleteFile();
        juce::FileOutputStream stream (file);
        const auto image = panel.createComponentSnapshot (panel.getLocalBounds());
        REQUIRE (juce::PNGImageFormat().writeImageToStream (image, stream));
    }
    juce::LookAndFeel::setDefaultLookAndFeel (nullptr);
}

TEST_CASE ("Learn this instrument: the manual shown is removed by Remove, and Forget empties the list",
           "[ui][instruments][manuals]")
{
    LearnInstrumentPanel panel ("Bass", std::nullopt);
    panel.setSize (1100, 700);
    for (const auto* page : { "https://example.org/main-panel.pdf", "https://example.org/fx-panel.pdf",
                              "https://example.org/bass-amp.pdf", "https://example.org/guitar-strummer.pdf" })
        panel.addManual (page);
    REQUIRE (panel.getManuals().size() == 4);

    juce::ComboBox* box = nullptr;
    juce::Button* remove = nullptr;
    for (auto* child : panel.getChildren())
    {
        if (auto* b = dynamic_cast<juce::ComboBox*> (child); b != nullptr && b->getTooltip().contains ("manuals"))
            box = b;
        if (auto* b = dynamic_cast<juce::Button*> (child); b != nullptr && b->getButtonText() == "Remove")
            remove = b;
    }
    REQUIRE (box != nullptr);
    REQUIRE (remove != nullptr);
    CHECK (box->getNumItems() == 4);
    CHECK (box->getText() == "example.org/guitar-strummer.pdf"); // the one just added is shown

    // Pick another in the list and remove it: that one goes.
    box->setSelectedItemIndex (1, juce::sendNotificationSync);
    remove->triggerClick();
    juce::MessageManager::getInstance()->runDispatchLoopUntil (50);
    REQUIRE (panel.getManuals().size() == 3);
    CHECK (panel.getManuals()[1].source == "https://example.org/bass-amp.pdf");
    CHECK (box->getNumItems() == 3);

    // Forget: no manual left, in the list too.
    panel.forget();
    CHECK (panel.getManuals().empty());
    CHECK (box->getNumItems() == 0);
    CHECK (box->getTextWhenNothingSelected() == "No manual yet");
    CHECK_FALSE (remove->isEnabled());
}
