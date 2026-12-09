#include "FakeProvider.h"
#include "commands/CommandRegistry.h"
#include "dsp/SpinusPluginFormat.h"
#include "engine/BundledDevices.h"
#include "engine/DeviceFactory.h"
#include "engine/EngineAdapter.h"
#include "engine/EngineHost.h"
#include "session/AnalysisLibrary.h"
#include "session/InstrumentProfiles.h"
#include "session/LeftOutSounds.h"
#include "session/PartSounds.h"
#include "session/Session.h"
#include "session/UserRoles.h"
#include "ui/AnalysisLibraryView.h"
#include "ui/LearnInstrumentWindow.h"
#include "ui/SaveSoundWindow.h"
#include "ui/SoundIndexView.h"
#include "ui/SoundIndexWindow.h"
#include "ui/Theme.h"

#include <catch2/catch_test_macros.hpp>

using namespace spinus;
using namespace spinus::ui;
using spinus::test::waitFor;

#if defined(SPINUS_PLUGIN_SCANNER) && defined(SPINUS_BROKEN_PLUGINS_DIR)
namespace
{
struct TempFolder
{
    TempFolder() { root.createDirectory(); }
    ~TempFolder() { root.deleteRecursively(); }
    juce::File root = juce::File::getSpecialLocation (juce::File::tempDirectory)
                          .getChildFile ("spinus-sound-index-window-" + juce::Uuid().toString());
};

SoundSource threeOsc()
{
    SoundSource s;
    s.key = "stock-spinus.3x-osc";
    s.name = "3x Osc";
    s.format = "Spinus";
    s.file = "spinus:3x-osc";
    s.stockType = "spinus.3x-osc";
    s.badge = "Spinus";
    s.fingerprint = "Spinus test";
    return s;
}

SoundSource testSynth()
{
    SoundSource s;
    s.key = "plugin-test-synth.clap";
    s.name = s.pluginName = "Spinus Test Synth";
    s.format = "CLAP";
    s.badge = "CLAP";
    s.file = juce::File (SPINUS_BROKEN_PLUGINS_DIR).getChildFile ("test-synth.clap").getFullPathName();
    s.fingerprint = "1";
    return s;
}

void writeTone (const juce::File& file, double hz)
{
    file.getParentDirectory().createDirectory();
    juce::AudioBuffer<float> b (1, 22050);
    for (int i = 0; i < b.getNumSamples(); ++i)
        b.setSample (0, i,
                     (float)(0.5 * std::sin (2.0 * juce::MathConstants<double>::pi * hz * i / 44100.0) *
                             std::exp (-i / 6000.0)));
    std::unique_ptr<juce::OutputStream> stream = std::make_unique<juce::FileOutputStream> (file);
    auto writer = juce::WavAudioFormat().createWriterFor (
        stream, juce::AudioFormatWriterOptions().withSampleRate (44100).withNumChannels (1).withBitsPerSample (16));
    REQUIRE (writer != nullptr);
    writer->writeFromAudioSampleBuffer (b, 0, b.getNumSamples());
}

/** A session whose sound index is kept in a temporary folder, measures 3x Osc and the test synth, and the
    samples in one folder. */
struct Fixture
{
    TempFolder t;
    EngineHost host { { .openAudioDevice = false } };
    Session session { host.getEngine() };
    SoundIndexService& index = session.getSoundIndex();
    juce::File samples = t.root.getChildFile ("Samples");

    Fixture()
    {
        index.setFolder (t.root.getChildFile ("ai/sounds"));
        SoundIndexer::Options options;
        options.helper = juce::File (SPINUS_PLUGIN_SCANNER);
        index.setOptions (options);
        index.getSources = [] { return std::vector<SoundSource> { threeOsc(), testSynth() }; };
        index.getSampleFolders = [this] { return juce::Array<juce::File> { samples }; };
        writeTone (samples.getChildFile ("low.wav"), 55.0);
        writeTone (samples.getChildFile ("Leads/high.wav"), 880.0);
    }

    ~Fixture() { SoundIndexWindow::close(); }

    bool waitForIt()
    {
        return waitFor ([&] { return ! index.isUpdating() && index.getWaiting() == 0; }, 180000);
    }
};

void settle() { juce::MessageManager::getInstance()->runDispatchLoopUntil (30); }

const SoundIndexPage::InstrumentRow* rowOf (const SoundIndexPage& page, const juce::String& key)
{
    for (const auto& r : page.getInstruments())
        if (r.source.key == key)
            return &r;
    return nullptr;
}

juce::SparseSet<int> rowSet (int row)
{
    juce::SparseSet<int> set;
    set.addRange ({ row, row + 1 });
    return set;
}

int rowIndex (const SoundIndexPage& page, const juce::String& key)
{
    for (size_t i = 0; i < page.getInstruments().size(); ++i)
        if (page.getInstruments()[i].source.key == key)
            return (int)i;
    return -1;
}
} // namespace

TEST_CASE ("Options > Sound index lists, ticks, measures, forgets and deletes", "[ui][sounds][index][helper]")
{
    Fixture f;
    SoundIndexWindow::show (f.index, nullptr);
    auto* page = SoundIndexWindow::getOpenPage();
    REQUIRE (page != nullptr);
    CHECK (page->getStatusText().contains ("No sound index yet"));

    // Spinus's own is always measured; the user's plugin only once ticked.
    REQUIRE (rowOf (*page, threeOsc().key) != nullptr);
    CHECK (rowOf (*page, threeOsc().key)->always);
    CHECK (rowOf (*page, threeOsc().key)->measured);
    REQUIRE (rowOf (*page, testSynth().key) != nullptr);
    CHECK_FALSE (rowOf (*page, testSynth().key)->measured);
    CHECK (rowOf (*page, testSynth().key)->state.contains ("tick it"));
    page->toggle (rowIndex (*page, threeOsc().key)); // stays ticked
    settle();
    CHECK (rowOf (*page, threeOsc().key)->measured);
    page->toggle (rowIndex (*page, testSynth().key));
    REQUIRE (waitFor ([&] { return rowOf (*page, testSynth().key)->measured; }, 10000));
    CHECK (f.index.getIncludedPlugins() == juce::StringArray { testSynth().key });
    CHECK (rowOf (*page, testSynth().key)->measured);
    CHECK (rowOf (*page, testSynth().key)->state.contains ("Not measured yet"));

    CHECK (f.index.getIndexedSources().size() == 2); // the ticked ones are what an update measures

    f.index.update();
    CHECK (f.index.isUpdating());
    CHECK (waitFor ([&] { return page->getStatusText().contains ("Updating"); }, 10000));
    REQUIRE (f.waitForIt());
    REQUIRE (waitFor ([&] { return page->getStatusText().contains ("2 instruments"); }, 10000));
    CHECK (page->getStatusText().contains ("2 samples"));
    CHECK (rowOf (*page, testSynth().key)->state.contains ("6 presets measured"));
    // The user's plugin is not learned: it says so (Spinus's own needn't be).
    INFO (rowOf (*page, testSynth().key)->state);
    CHECK (rowOf (*page, testSynth().key)->state.contains ("not learned"));
    CHECK_FALSE (rowOf (*page, threeOsc().key)->state.contains ("learned"));
    REQUIRE (page->getFolders().size() == 1);
    CHECK (page->getFolders()[0].samples == 2);
    CHECK (page->getSounds().getShown().size() > 6);

    // Show its sounds: the Sounds tab, searched for it.
    page->showSoundsOf (rowIndex (*page, testSynth().key));
    CHECK (page->getTabs().getCurrentTabIndex() == 1);
    CHECK (page->getSounds().getShown().size() == 6);
    CHECK (page->getSounds().getFrom() == testSynth().name);

    // The filters: only samples, only presets, only problems; a folder's samples from the Samples tab.
    page->getSounds().setFilter (SoundIndexView::Show::samples);
    CHECK (page->getSounds().getShown().size() == 2);
    page->getSounds().setFilter (SoundIndexView::Show::presets);
    CHECK (std::none_of (page->getSounds().getShown().begin(), page->getSounds().getShown().end(),
                         [] (const SoundIndex::Row& r) { return r.sample; }));
    page->getSounds().setFilter (SoundIndexView::Show::problems);
    CHECK (page->getSounds().getShown().empty());
    page->getTabs().setCurrentTabIndex (2);
    page->showSamplesOf (0, false);
    CHECK (page->getTabs().getCurrentTabIndex() == 1);
    CHECK (page->getSounds().getShow() == SoundIndexView::Show::samples);
    CHECK (page->getSounds().getShown().size() == 2);
    page->getSounds().setFilter (SoundIndexView::Show::samples, f.samples.getChildFile ("Leads").getFullPathName());
    CHECK (page->getSounds().getShown().size() == 1); // a folder holds the folders inside it

    // Listen: a sample plays as it is.
    juce::File played;
    f.index.play = [&] (const juce::File& file) { played = file; };
    juce::String heard = "not yet";
    f.index.listen (page->getSounds().getShown()[0], [&] (const juce::String& problem) { heard = problem; });
    CHECK (heard.isEmpty());
    CHECK (played == f.samples.getChildFile ("Leads/high.wav"));

    // Leave out: one sample, then a preset; they leave the index and an update doesn't bring them back.
    auto& sounds = page->getSounds();
    sounds.selectRows (rowSet (0));
    sounds.actOnSelected();
    CHECK (sounds.getMessage().startsWith ("1 sound left out"));
    page->getSounds().setFilter (SoundIndexView::Show::presets, testSynth().name);
    REQUIRE (waitFor ([&] { return page->getSounds().getShown().size() == 6; }, 10000));
    const auto preset = page->getSounds().getShown()[2];
    page->getSounds().selectRows (rowSet (2));
    page->getSounds().actOnSelected();
    REQUIRE (waitFor ([&] { return page->getSounds().getShown().size() == 5; }, 10000));
    {
        SoundIndex saved (f.index.getFolder());
        saved.load();
        CHECK (saved.samples.size() == 1);
        const auto& kept = saved.instruments[testSynth().key].sounds;
        CHECK (std::none_of (kept.begin(), kept.end(), [&] (const juce::var& s) { return s["id"] == preset.id; }));
    }
    page->getSounds().setFilter (SoundIndexView::Show::leftOut);
    CHECK (page->getSounds().getShown().size() == 2);
    f.index.update();
    REQUIRE (f.waitForIt());
    {
        SoundIndex saved (f.index.getFolder());
        saved.load();
        CHECK (saved.samples.size() == 1);
        CHECK (saved.instruments[testSynth().key].sounds.size() == 5);
    }

    // The Role menu: only one role's sounds.
    page->getSounds().setFilter (SoundIndexView::Show::everything);
    const auto aRole = page->getSounds().getShown()[0].role;
    page->getSounds().setRole (aRole);
    CHECK (std::all_of (page->getSounds().getShown().begin(), page->getSounds().getShown().end(),
                        [&] (const SoundIndex::Row& r) { return r.role == aRole; }));
    page->getSounds().setRole ({});

    // Use as, on several selected presets at once.
    page->getSounds().setFilter (SoundIndexView::Show::presets, testSynth().name);
    {
        juce::SparseSet<int> three;
        three.addRange ({ 0, 3 });
        page->getSounds().selectRows (three);
    }
    CHECK (page->getSounds().markSelected ("bass") == 3);
    for (int row = 0; row < 3; ++row)
        CHECK (page->getSounds().markOf (row) == "bass");
    CHECK (page->getSounds().markOf (3).isEmpty());
    CHECK (page->getSounds().markSelected ({}) == 3);
    CHECK (page->getSounds().markOf (0).isEmpty());
    page->getSounds().setFilter (SoundIndexView::Show::everything);

    // Put back: the update measures them again.
    REQUIRE (waitFor ([&] { return ! f.index.isUpdating(); }, 10000));
    page->getSounds().setFilter (SoundIndexView::Show::leftOut);
    page->getSounds().actOnAllShown(); // two: asks first
    // The question comes up (on a slow machine, after a moment), is answered No, and goes away.
    const auto question = []
    { return dynamic_cast<juce::AlertWindow*> (juce::Component::getCurrentlyModalComponent()); };
    REQUIRE (waitFor ([&] { return question() != nullptr; }, 10000));
    question()->exitModalState (0);
    REQUIRE (waitFor ([&] { return question() == nullptr; }, 10000));
    settle();
    {
        LeftOutSounds left (f.index.getFolder());
        left.load();
        CHECK (left.getEntries().size() == 2); // not before Yes
    }
    {
        std::vector<SoundIndex::Row> rows (page->getSounds().getShown());
        page->getSounds().onPutBack (rows);
    }
    REQUIRE (f.waitForIt());
    {
        LeftOutSounds left (f.index.getFolder());
        left.load();
        CHECK (left.getEntries().empty());
        SoundIndex saved (f.index.getFolder());
        saved.load();
        CHECK (saved.samples.size() == 2);
        CHECK (saved.instruments[testSynth().key].sounds.size() == 6);
    }
    page->getSounds().setFilter (SoundIndexView::Show::everything);

    // Forget: its sounds leave the index, and it is unticked.
    page->forget (rowIndex (*page, testSynth().key));
    CHECK (waitFor ([&] { return ! rowOf (*page, testSynth().key)->measured; }, 10000));
    CHECK (f.index.getIncludedPlugins().isEmpty());
    {
        SoundIndex saved (f.index.getFolder());
        saved.load();
        CHECK_FALSE (saved.instruments.contains (testSynth().key));
        CHECK (saved.instruments.contains (threeOsc().key));
    }

    // Measure again: one instrument measured anew, ticked again.
    page->measureAgain (rowIndex (*page, testSynth().key));
    REQUIRE (f.waitForIt());
    CHECK (f.index.getIncludedPlugins() == juce::StringArray { testSynth().key });
    CHECK (f.index.getLastResult().value().soundsMeasured == 6);
    CHECK (f.index.getStatusText().startsWith ("Spinus Test Synth: 6 sounds measured."));
    CHECK (waitFor ([&] { return rowOf (*page, testSynth().key)->state.contains ("6 presets measured"); }, 10000));

    // Learned (it plays C4 to C6 only): the next update measures it again, its test notes on those keys.
    {
        InstrumentProfiles profiles (f.index.getFolder());
        profiles.load();
        InstrumentProfiles::Profile profile;
        profile.modes.emplace_back();
        profile.modes[0].setKeys (60, 84, { InstrumentProfiles::Job::plays, {}, InstrumentProfiles::Source::user });
        profiles.set (testSynth().key, profile);
        REQUIRE (profiles.save());
    }
    page->reload();
    CHECK (rowOf (*page, testSynth().key)->learned);
    CHECK (rowOf (*page, testSynth().key)->state.contains ("learned since it was measured"));
    {
        SoundIndex saved (f.index.getFolder());
        saved.load();
        CHECK (saved.learnedKeys (testSynth().key) == "60-84");
        CHECK (saved.needsVisit (testSynth()));
    }
    f.index.update();
    REQUIRE (f.waitForIt());
    CHECK (waitFor ([&] { return rowOf (*page, testSynth().key)->state.contains ("measured on the keys it plays"); },
                    10000));
    {
        SoundIndex saved (f.index.getFolder());
        saved.load();
        CHECK (saved.instruments[testSynth().key].playedKeys == "60-84");
        CHECK_FALSE (saved.needsVisit (testSynth()));
        CHECK (saved.instruments[testSynth().key].sounds.size() == 6);
        for (const auto& sound : saved.instruments[testSynth().key].sounds)
            CHECK ((int)sound["low"] >= 60);
    }

    // Delete, after the user said yes.
    CHECK (page->deleteIndex());
    settle();
    CHECK_FALSE (f.index.getFolder().getChildFile ("index.json").exists());
    CHECK (page->getStatusText().contains ("No sound index yet"));
}

TEST_CASE ("Sound index: Refresh sound index measures one sample or folder again, and waits for an update",
           "[ui][sounds][index][helper]")
{
    Fixture f;
    f.index.update();
    // Asked while the update runs: it waits, then runs.
    f.index.refreshSamples ({ f.samples.getChildFile ("Leads") });
    CHECK (f.index.getWaiting() == 1);
    CHECK (f.index.getStatusText().contains ("then 1 more"));
    REQUIRE (f.waitForIt());
    CHECK (f.index.getLastResult().value().samplesMeasured == 1); // the refresh, after the update's 2
    {
        SoundIndex saved (f.index.getFolder());
        saved.load();
        CHECK (saved.samples.size() == 2);
        CHECK (saved.instruments.size() == 1); // 3x Osc: the test synth isn't ticked
    }

    // A file that is gone leaves the index when its folder is refreshed; the others stay.
    f.samples.getChildFile ("Leads/high.wav").deleteFile();
    f.index.refreshSamples ({ f.samples.getChildFile ("Leads") });
    REQUIRE (f.waitForIt());
    CHECK (f.index.getLastResult().value().samplesRemoved == 1);
    {
        SoundIndex saved (f.index.getFolder());
        saved.load();
        REQUIRE (saved.samples.size() == 1);
        CHECK (saved.samples[0].path.endsWith ("low.wav"));
    }

    // One file.
    f.index.refreshSamples ({ f.samples.getChildFile ("low.wav") });
    REQUIRE (f.waitForIt());
    CHECK (f.index.getLastResult().value().samplesMeasured == 1);

    // An instrument Spinus can't measure is said so; Stop drops what waits.
    CHECK_FALSE (f.index.refreshInstrument ("plugin-not-installed"));
    f.index.update();
    f.index.refreshSamples ({ f.samples });
    f.index.cancel();
    CHECK (f.index.getWaiting() == 0);
    REQUIRE (f.waitForIt());
}
TEST_CASE ("Options > Sound index screenshot for the manual", "[.screenshot][manual]")
{
    SpinusLookAndFeel look (Theme::dark());
    juce::LookAndFeel::setDefaultLookAndFeel (&look);
    {
        Fixture f;
        f.index.setIncluded (testSynth().key, true);
        f.index.update();
        REQUIRE (f.waitForIt());
        SoundIndexPage page (f.index);
        page.setSession (&f.session); // Save a sound... on
        page.setSize (860, 560);
        const auto file =
            juce::File (SPINUS_TEST_FILES_DIR).getParentDirectory().getChildFile ("docs/user/images/sound-index.png");
        file.deleteFile();
        juce::FileOutputStream stream (file);
        const auto image = page.createComponentSnapshot (page.getLocalBounds());
        REQUIRE (juce::PNGImageFormat().writeImageToStream (image, stream));
    }
    juce::LookAndFeel::setDefaultLookAndFeel (nullptr);
}
TEST_CASE ("Sound index service: the plugins ticked for the sound index are read back", "[ui][sounds][index]")
{
    // The list once crashed Spinus when read (Choose plugins...): it pointed into a file read already freed.
    TempFolder t;
    EngineHost host { { .openAudioDevice = false } };
    Session session { host.getEngine() };
    auto& index = session.getSoundIndex();
    index.setFolder (t.root.getChildFile ("sounds"));
    CHECK (index.getIncludedPlugins().isEmpty());
    const juce::StringArray ticked { "plugin-one-with-a-long-key-name-to-leave-the-small-string-buffer",
                                     "plugin-two-with-a-long-key-name-to-leave-the-small-string-buffer" };
    index.setIncludedPlugins (ticked);
    CHECK (index.getIncludedPlugins() == ticked);
    index.setIncluded (ticked[0], false);
    CHECK (index.getIncludedPlugins() == juce::StringArray { ticked[1] });
}

TEST_CASE ("Sound index: updated in the background, listed, searched and deleted, without AI",
           "[ui][sounds][index][helper]")
{
    TempFolder t;
    EngineHost host { { .openAudioDevice = false } };
    Session session { host.getEngine() }; // no AI service: the sound index does not need it
    auto& index = session.getSoundIndex();
    const auto folder = t.root.getChildFile ("sounds");
    index.setFolder (folder);
    SoundIndexer::Options options;
    options.helper = juce::File (SPINUS_PLUGIN_SCANNER);
    index.setOptions (options);
    auto synth = testSynth();
    synth.key = "plugin-test-synth";
    index.getSources = [synth] { return std::vector<SoundSource> { synth }; };
    index.setIncluded (synth.key, true); // one of the user's plugins: measured once ticked
    const auto samples = t.root.getChildFile ("Samples");
    {
        // A kick: a falling sine, half a second.
        samples.createDirectory();
        juce::AudioBuffer<float> kick (1, 24000);
        double phase = 0.0;
        for (int i = 0; i < kick.getNumSamples(); ++i)
        {
            const auto time = i / 48000.0;
            phase += (50.0 + 100.0 * std::exp (-time / 0.03)) / 48000.0;
            kick.setSample (
                0, i,
                (float)(0.9 * std::sin (2.0 * juce::MathConstants<double>::pi * phase) * std::exp (-time / 0.12)));
        }
        std::unique_ptr<juce::OutputStream> stream =
            std::make_unique<juce::FileOutputStream> (samples.getChildFile ("one.wav"));
        auto writer = juce::WavAudioFormat().createWriterFor (
            stream, juce::AudioFormatWriterOptions().withSampleRate (48000).withNumChannels (1).withBitsPerSample (16));
        REQUIRE (writer != nullptr);
        writer->writeFromAudioSampleBuffer (kick, 0, kick.getNumSamples());
    }
    index.getSampleFolders = [samples] { return juce::Array<juce::File> { samples }; };

    settle();
    CHECK (index.getStatusText().contains ("No sound index yet"));
    index.update();
    CHECK (index.isUpdating());
    REQUIRE (waitFor ([&] { return ! index.isUpdating(); }, 120000));
    REQUIRE (index.getLastResult());
    CHECK (index.getLastResult().value().soundsMeasured == 6);
    CHECK (index.getLastResult().value().samplesMeasured == 1);
    settle();
    CHECK (index.getStatusText().contains ("1 instrument, 6 presets, 1 sample"));

    // The list, with search.
    SoundIndexView view (folder);
    CHECK (view.getShown().size() == 7);
    view.search ("pad");
    REQUIRE (view.getShown().size() == 1);
    CHECK (view.getShown()[0].name == "Soft Sine Pad");
    view.search ("kick sample");
    REQUIRE (view.getShown().size() == 1);
    CHECK (view.getShown()[0].name == "one.wav");
    CHECK (SoundIndexView::describe (view.getShown()[0]).contains ("kick"));

    // Its space in Saved analyses, and deleting it.
    AnalysisLibraryView saved (AnalysisLibrary (t.root.getChildFile ("library")), folder);
    CHECK (saved.getSoundIndexText().contains ("KB"));
    REQUIRE (saved.deleteSoundIndex());
    CHECK_FALSE (folder.exists());
    CHECK (saved.getSoundIndexText().contains ("none yet"));
}

TEST_CASE ("Sound index: a role the user gave a sound survives a new scan", "[ui][sounds][index]")
{
    TempFolder t;
    const auto folder = t.root.getChildFile ("sounds");
    SoundIndex index (folder);
    SoundIndex::Instrument synth;
    synth.source.key = "synth-x";
    synth.source.name = "Synth X";
    synth.source.format = "CLAP";
    synth.complete = true;
    for (const auto* name : { "Bright Lead", "Plain Patch" })
        synth.sounds.add (juce::JSON::parse ("{\"id\": \"" + juce::String (name) + "\", \"name\": \"" + name +
                                             "\", \"role\": \"lead\", \"low\": 36, \"high\": 96, "
                                             "\"tracksPitch\": true, \"polyphonic\": true}"));
    index.instruments[synth.source.key] = synth;
    REQUIRE (index.saveInstrument (synth));
    REQUIRE (index.saveIndex());

    SoundIndexView view (folder);
    view.search ("plain");
    REQUIRE (view.getShown().size() == 1);
    REQUIRE (view.mark (0, "rhythm-guitar"));
    CHECK (view.markOf (0) == "rhythm-guitar");
    // A new scan writes the index again: the mark stays, kept beside the index.
    REQUIRE (index.saveInstrument (synth));
    REQUIRE (index.saveIndex());
    UserRoles roles (folder);
    roles.load();
    CHECK (roles.get ("synth-x", "Plain Patch") == "rhythm-guitar");
    SoundIndexView again (folder);
    again.search ("plain");
    REQUIRE (again.getShown().size() == 1);
    CHECK (again.markOf (0) == "rhythm-guitar");
    // Back to Spinus's own guess.
    REQUIRE (again.mark (0, {}));
    roles.load();
    CHECK (roles.get ("synth-x", "Plain Patch").isEmpty());
}

namespace
{
/** A session with Spinus's own instruments (3x Osc among them), its sound index in a temporary folder. */
struct SavingFixture
{
    TempFolder t;
    EngineHost host { { .openAudioDevice = false } };
    Session session { host.getEngine(), devices (host) };
    SoundIndexService& index = session.getSoundIndex();

    static std::unique_ptr<engine::DefaultDeviceFactory> devices (EngineHost& host)
    {
        auto made = std::make_unique<engine::DefaultDeviceFactory>();
        engine::registerBundledDevices (*made, host.getEngine(), {});
        return made;
    }

    SavingFixture()
    {
        index.setFolder (t.root.getChildFile ("ai/sounds"));
        SoundIndexer::Options options;
        options.helper = juce::File (SPINUS_PLUGIN_SCANNER);
        index.setOptions (options);
        index.getSources = [] { return std::vector<SoundSource> { threeOsc() }; };
        index.getSampleFolders = [] { return juce::Array<juce::File>(); };
    }

    ~SavingFixture()
    {
        SaveSoundWindow::closeAll();
        LearnInstrumentWindow::closeAll();
        SoundIndexWindow::close();
    }

    bool waitForIt()
    {
        return waitFor ([&] { return ! index.isUpdating() && index.getWaiting() == 0; }, 180000);
    }
};

juce::var perform (Session& session, const juce::String& name, const juce::String& params)
{
    juce::String error;
    auto command = commands::CommandRegistry::get().create (name, juce::JSON::parse (params), error);
    INFO (name << ": " << error);
    REQUIRE (command != nullptr);
    auto* raw = command.get();
    REQUIRE (session.getHistory().perform (std::move (command)).wasOk());
    return raw->getResult();
}
} // namespace

#if ! JUCE_WINDOWS // its window plays live through the sound card: checked on Linux (as before it moved here)
TEST_CASE ("Sound index: Save a sound keeps an instrument's sound as the user set it up, measured and loaded by name",
           "[ui][sounds][index][helper][serial]")
{
    SavingFixture f;
    const auto osc = threeOsc();

    // Without the session (a page made on its own) the button is off, and saving says why.
    {
        SoundIndexPage alone (f.index);
        CHECK_FALSE (alone.saveSound (osc));
        CHECK (alone.getMessage().contains ("Options"));
        CHECK (SaveSoundWindow::getNumOpen() == 0);
    }

    SoundIndexWindow::show (f.index, nullptr, nullptr, &f.session);
    auto* page = SoundIndexWindow::getOpenPage();
    REQUIRE (page != nullptr);

    // The menu of Save a sound...: every installed instrument.
    {
        juce::PopupMenu menu;
        page->fillSaveSoundMenu (menu);
        juce::StringArray items;
        for (juce::PopupMenu::MenuItemIterator it (menu); it.next();)
            items.add (it.getItem().text);
        CHECK (items.contains ("3x Osc (Spinus)"));
    }

    // 3x Osc's window opens outside the project; the user sets it up and saves.
    const auto channelsBefore = f.session.getProject().channels.size();
    REQUIRE (page->saveSound (osc));
    CHECK (page->getMessage().contains ("3x Osc's window"));
    REQUIRE (SaveSoundWindow::getNumOpen() == 1);
    CHECK (f.session.getProject().channels.size() == channelsBefore); // the project does not change
    // Live through the sound card while open; Play plays a short phrase on it, heard before saving.
    CHECK (f.session.getSamplePreview().getLive() != nullptr);
    CHECK (SaveSoundWindow::mixLastOpened (0.5) < 1.0e-4f); // nothing played yet
    CHECK (SaveSoundWindow::playLastOpened());
    CHECK (SaveSoundWindow::mixLastOpened (3.0) > 0.01f);

    // Keys...: Learn this instrument, for one whose low keys switch what it plays. Once saved, Play keeps to the keys
    // that play (kept beside the index for this instrument).
    REQUIRE (SaveSoundWindow::learnLastOpened());
    REQUIRE (LearnInstrumentWindow::getNumOpen() == 1);
    auto* learn = LearnInstrumentWindow::lastOpened();
    REQUIRE (learn != nullptr);
    // 3x Osc comes with a profile (every key plays); here it stands in for a sampled instrument.
    CHECK (learn->describeKey (36).contains ("(comes with Spinus)"));
    learn->selectKeys (0, 127);
    learn->markSelected (InstrumentProfiles::Job::unknown);
    learn->selectKeys (60, 84);
    learn->markSelected (InstrumentProfiles::Job::plays);
    learn->selectKeys (36, 36);
    learn->markSelected (InstrumentProfiles::Job::switches, "palm mute");
    CHECK (learn->getSummaryText() == "Plays C5 to C7; 1 switch key.");
    learn->save();
    REQUIRE (waitFor ([] { return LearnInstrumentWindow::getNumOpen() == 0; }, 5000));
    const auto played = SaveSoundWindow::playedNotesLastOpened();
    CHECK_FALSE (played.empty());
    for (const auto note : played)
    {
        CHECK (note >= 60);
        CHECK (note <= 84);
    }
    {
        InstrumentProfiles kept (f.index.getFolder());
        kept.load();
        CHECK (kept.playable (osc.key) == std::optional<PlayableKeys> (PlayableKeys::between (60, 84)));
    }

    // Saved: kept as the user's own, then measured into the index as a preset of 3x Osc, in its own category.
    REQUIRE (SaveSoundWindow::saveLastOpened ("Deep Bass"));
    REQUIRE (waitFor ([] { return SaveSoundWindow::getNumOpen() == 0; }, 10000));
    CHECK (f.session.getSamplePreview().getLive() == nullptr); // off the sound card with its window
    INFO (page->getMessage());
    CHECK (page->getMessage().startsWith ("Saved Deep Bass."));
    REQUIRE (f.waitForIt());
    SavedSounds saved (f.index.getFolder());
    saved.load();
    REQUIRE (saved.all().size() == 1);
    const auto deep = saved.all().front();
    CHECK (deep.name == "Deep Bass");
    CHECK (deep.instrument == osc.key);
    CHECK (saved.stateFile (deep.id).existsAsFile());
    {
        SoundIndex index (f.index.getFolder());
        index.load();
        REQUIRE (index.instruments.contains (osc.key));
        const juce::var* measured = nullptr;
        for (const auto& s : index.instruments.at (osc.key).sounds)
            if (s["id"].toString() == deep.id)
                measured = &s;
        REQUIRE (measured != nullptr);
        CHECK ((*measured)["category"].toString() == SavedSounds::category);
        CHECK_FALSE ((bool)(*measured)["silent"]);
    }
    // In the Sounds tab, under its instrument.
    page->getSounds().search ("deep bass");
    REQUIRE (page->getSounds().getShown().size() == 1);

    // Listen plays the saved sound (its state, in the helper).
    std::optional<juce::String> heard;
    f.index.listen (page->getSounds().getShown()[0], [&] (const juce::String& problem) { heard = problem; });
    REQUIRE (waitFor ([&] { return heard.has_value(); }, 120000));
    INFO (heard.value());
    CHECK (heard.value().isEmpty());

    // Several sounds from one window: Save and keep open for each, then Close keeps them all.
    REQUIRE (page->saveSound (osc));
    REQUIRE (SaveSoundWindow::keepLastOpened ("Clean"));
    REQUIRE (SaveSoundWindow::keepLastOpened ("Crunch"));
    CHECK (SaveSoundWindow::getNumOpen() == 1); // still open for the next one
    SaveSoundWindow::closeLastOpened();
    REQUIRE (waitFor ([] { return SaveSoundWindow::getNumOpen() == 0; }, 10000));
    CHECK (page->getMessage().startsWith ("Saved Clean, Crunch."));
    REQUIRE (f.waitForIt());
    saved.load();
    juce::StringArray names;
    for (const auto& sound : saved.all())
        names.add (sound.name);
    CHECK (names == juce::StringArray { "Deep Bass", "Clean", "Crunch" });

    // A saved sound loads into a channel's 3x Osc as it was set up (as the Analyzer loads a kit the user saved).
    const auto made = perform (f.session, "channel.add",
                               R"({"name": "Bass", "instrument": {"kind": "stock", "stockType": "spinus.3x-osc"}})");
    const model::ChannelId channel { (uint32_t)(int)made["channel"] };
    parts::Choice sound;
    sound.source = osc;
    sound.preset = deep.id;
    sound.name = deep.name;
    sound.state = SavedSounds::stateFileIn (f.index.getFolder(), deep.id);
    const auto loaded = parts::loadChoice (f.session, channel, sound);
    INFO (loaded.getErrorMessage());
    CHECK (loaded.wasOk());
    const auto* added = f.session.getProject().findChannel (channel);
    REQUIRE (added != nullptr);
    REQUIRE (added->instrument);
    auto* plugin = dynamic_cast<tracktion::ExternalPlugin*> (
        f.session.getAdapter().getDevicePlugin (added->instrument.value().id));
    REQUIRE (plugin != nullptr);
    auto* instance = plugin->getAudioPluginInstance();
    REQUIRE (instance != nullptr);
    juce::MemoryBlock state;
    REQUIRE (sound.state.loadFileAsData (state));
    auto reference = dsp::SpinusPluginFormat::create ("spinus:3x-osc");
    REQUIRE (reference != nullptr);
    reference->setStateInformation (state.getData(), (int)state.getSize());
    const auto& theirs = reference->getParameters();
    const auto& ours = instance->getParameters();
    REQUIRE (theirs.size() == ours.size());
    for (int i = 0; i < ours.size(); ++i)
        CHECK (std::abs (ours[i]->getValue() - theirs[i]->getValue()) < 1.0e-4f);
    // Gone: said, nothing loaded.
    sound.state = f.t.root.getChildFile ("no such state");
    CHECK (parts::loadChoice (f.session, channel, sound).getErrorMessage().contains ("is gone"));

    // Deleting the sound index keeps saved sounds, unless the user says they go too.
    AnalysisLibraryView view (AnalysisLibrary (f.t.root.getChildFile ("library")), f.index.getFolder());
    CHECK (view.deleteSoundIndex());
    saved.load();
    CHECK (saved.all().size() == 3);
    CHECK (view.deleteSoundIndex (true));
    saved.load();
    CHECK (saved.all().empty());
}

#endif

TEST_CASE ("Save a sound screenshot for the manual", "[.screenshot][manual]")
{
    SpinusLookAndFeel look (Theme::dark());
    juce::LookAndFeel::setDefaultLookAndFeel (&look);
    {
        SavingFixture f;
        SoundIndexPage page (f.index);
        page.setSession (&f.session);
        REQUIRE (page.saveSound (threeOsc()));
        juce::MessageManager::getInstance()->runDispatchLoopUntil (500);
        SaveSoundWindow* window = nullptr;
        for (int i = 0; i < juce::Desktop::getInstance().getNumComponents(); ++i)
            if (auto* w = dynamic_cast<SaveSoundWindow*> (juce::Desktop::getInstance().getComponent (i)))
                window = w;
        REQUIRE (window != nullptr);
        auto* content = window->getContentComponent();
        REQUIRE (content != nullptr);
        const auto file =
            juce::File (SPINUS_TEST_FILES_DIR).getParentDirectory().getChildFile ("docs/user/images/save-sound.png");
        file.deleteFile();
        juce::FileOutputStream stream (file);
        const auto image = content->createComponentSnapshot (content->getLocalBounds());
        REQUIRE (juce::PNGImageFormat().writeImageToStream (image, stream));
    }
    juce::LookAndFeel::setDefaultLookAndFeel (nullptr);
}
#endif
