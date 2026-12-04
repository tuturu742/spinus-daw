#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "AnalysisFakes.h"
#include "ai/AnalysisJobs.h"
#include "ai/Proposal.h"
#include "FakeProvider.h"
#include "engine/BundledDevices.h"
#include "engine/DeviceFactory.h"
#include "engine/EngineHost.h"
#include "session/PartSounds.h"
#include "session/UserRoles.h"
#include "ui/PartSoundsPanel.h"
#include "ui/LearnInstrumentWindow.h"
#include "ui/SaveSoundWindow.h"
#include "dsp/SpinusPluginFormat.h"
#include "session/SongPreparation.h"
#include "session/SoundDescriptors.h"
#include "ui/AnalysisLibraryView.h"
#include "ui/Analyzer.h"
#include "ui/Automixer.h"
#include "ui/SongWriterPanel.h"
#include "ui/SoundIndexView.h"
#include "ui/Theme.h"
#include "session/SongWriter.h"
#include "ui/TrackCreator.h"

using namespace spinus;
using namespace spinus::ui;
using spinus::test::waitFor;
using namespace spinus::test::analysis;

/* The Track creator's first step: reference songs in, the style they share out. The AI service runs for
   real, with stand-ins for PyTorch, Demucs and Beat This! (as in the Analyzer's tests). */

namespace
{
bool allSettled (const TrackCreator& creator) { return ! creator.isBusy(); }

TrackCreator::Status statusOf (const TrackCreator& creator, int index)
{
    return creator.getReferences()[(size_t)index].status;
}

/** The AI service, with the analysis engine's stand-in once installEngine() is called and the model files
    the Track creator needs once placeModels() is. */
struct Analysis
{
    TempFolder t;
    FakeAnalysis fake;
    EngineHost host { { .openAudioDevice = false } };
    Session session { host.getEngine() };
    juce::File models = t.root.getChildFile ("models");
    ai::AiService service { t.root, models };

    bool installEngine()
    {
        service.call ("ai.v1.compute.install", juce::JSON::parse (R"({"build": "cpu"})"), {});
        return waitFor (
            [this] { return models.getSiblingFile ("python").getChildFile ("cpu/spinus-build.json").existsAsFile(); },
            60000);
    }

    void placeModels()
    {
        placeModel (models, "beat_this_small0", { { "small0.ckpt", 8451101 } });
        placeModel (models, "htdemucs", { { "htdemucs.yaml", 21 }, { "955717e8.safetensors", 84025440 } },
                    "models: ['955717e8']\n");
        placeModel (models, "htdemucs_6s", { { "htdemucs_6s.yaml", 21 }, { "5c90dfd2.safetensors", 54885744 } },
                    "models: ['5c90dfd2']\n");
        placeBasicPitch (models);
        placeDrumModel (models);
    }
};

using Notes = std::initializer_list<std::tuple<int, double, double>>;

/** As if Demucs (6 stems; none with a guitar here) had split the song and Basic Pitch had found these notes in its bass
   and its other instruments before (Basic Pitch's model is not in the repository); the drums are clicks. */
void placeFindings (const TrackCreator& creator, const juce::File& song, Notes bass, Notes other)
{
    const auto digest = contentDigest (song);
    const auto work = creator.getWorkFolder (digest);
    const auto prepared = preparedSongFile (work, song, digest);
    std::atomic<double> progress { 0.0 };
    REQUIRE (prepareSong (song, prepared, [] { return false; }, progress).wasOk());
    const auto made = work.getChildFile ("stems made by the test"); // deleted with the work folder
    const std::map<juce::String, juce::File> stems {
        { "bass", makeStem (made.getChildFile ("bass.wav"), 110.0, false) },
        { "drums", makeStem (made.getChildFile ("drums.wav"), 0.0, true) },
        { "other", makeStem (made.getChildFile ("other.wav"), 220.0, false) },
        { "vocals", makeStem (made.getChildFile ("vocals.wav"), 440.0, false) },
    };
    placeSeparation (work, prepared, "htdemucs_6s", "3c5ee475be622df764938de97e4281a7b07ffa58", stems);
    placeNotes (work, stems.at ("bass"), bass);
    placeNotes (work, stems.at ("other"), other);
    placeNotes (work, stems.at ("vocals"), { { 69, 0.5, 1.0 }, { 72, 1.0, 1.5 } });
}

// Bars start at 0.1 s and last 2 s (the stand-in's beat: 120 BPM). A minor, F, A minor:
const Notes minorBass { { 45, 0.1, 1.0 }, { 45, 1.1, 2.0 }, { 41, 2.1, 3.0 },
                        { 41, 3.1, 4.0 }, { 45, 4.1, 5.0 }, { 45, 5.1, 5.9 } };
const Notes minorChords { { 57, 0.1, 2.0 }, { 60, 0.1, 2.0 }, { 64, 0.1, 2.0 }, { 53, 2.1, 4.0 }, { 57, 2.1, 4.0 },
                          { 60, 2.1, 4.0 }, { 57, 4.1, 5.9 }, { 60, 4.1, 5.9 }, { 64, 4.1, 5.9 } };

/** Another 6-second song: a C major chord with the clicks (makeSong's is A minor). */
juce::File makeMajorSong (const juce::File& folder, const juce::String& name)
{
    const auto file = folder.getChildFile (name + ".wav");
    const double rate = 44100.0;
    juce::AudioBuffer<float> audio (2, (int)(6.0 * rate));
    for (int i = 0; i < audio.getNumSamples(); ++i)
    {
        const auto t = (double)i / rate;
        float v = 0.0f;
        for (auto f : { 261.63, 329.63, 392.0 })
            v += 0.1f * (float)std::sin (juce::MathConstants<double>::twoPi * f * t);
        if (i % 22050 < 300)
            v += 0.5f;
        audio.setSample (0, i, v);
        audio.setSample (1, i, v);
    }
    std::unique_ptr<juce::OutputStream> stream = std::make_unique<juce::FileOutputStream> (file);
    auto writer = juce::WavAudioFormat().createWriterFor (
        stream, juce::AudioFormatWriterOptions().withSampleRate (rate).withNumChannels (2).withBitsPerSample (16));
    writer->writeFromAudioSampleBuffer (audio, 0, audio.getNumSamples());
    return file;
}
} // namespace

TEST_CASE ("Track creator: songs from files and an album folder, removed and cleared", "[ui][trackcreator]")
{
    TempFolder t;
    EngineHost host { { .openAudioDevice = false } };
    Session session (host.getEngine());
    TrackCreator creator (session, nullptr);
    creator.setSize (680, 600);
    CHECK (creator.getPanelId() == "trackCreator");
    CHECK (creator.getPanelTitle() == "Track creator (experimental)");

    // An album: its songs, and those one folder down (not deeper); other files are left out.
    const auto album = t.root.getChildFile ("Album");
    REQUIRE (album.getChildFile ("CD 2/Extras").createDirectory().wasOk());
    makeSong (album, "02 Second");
    makeSong (album, "01 First");
    album.getChildFile ("cover.jpg").create();
    album.getChildFile ("notes.txt").replaceWithText ("liner notes");
    makeSong (album.getChildFile ("CD 2"), "03 Third");
    makeSong (album.getChildFile ("CD 2/Extras"), "04 Too deep");
    const auto single = makeSong (t.root, "Single");

    CHECK (creator.addReferences ({ album }) == 3);
    REQUIRE (creator.getReferences().size() == 3);
    CHECK (creator.getReferences()[0].file.getFileName() == "01 First.wav");
    CHECK (creator.getReferences()[1].file.getFileName() == "02 Second.wav");
    CHECK (creator.getReferences()[2].file.getFileName() == "03 Third.wav");
    // Added again: nothing new. A single song, and a file that is not audio.
    CHECK (creator.addReferences ({ album }) == 0);
    CHECK (creator.addReferences ({ single, album.getChildFile ("notes.txt") }) == 1);
    CHECK (creator.getReferences().size() == 4);

    // Without the AI service, the first song is read and decoded, then it says AI is needed; all wait.
    REQUIRE (waitFor ([&] { return allSettled (creator); }));
    CHECK (creator.getNeedsText().contains ("turn on AI"));
    for (int i = 0; i < 4; ++i)
        CHECK (statusOf (creator, i) == TrackCreator::Status::waiting);
    CHECK (creator.describe (creator.getReferences()[0]) == "Waiting");
    CHECK (! creator.getSummary().isObject());
    CHECK (! creator.saveSummary (t.root.getChildFile ("summary.json")));

    CHECK (creator.removeReference (1));
    CHECK (creator.getReferences().size() == 3);
    CHECK (creator.getReferences()[1].file.getFileName() == "03 Third.wav");
    CHECK (! creator.removeReference (7));
    creator.clearReferences();
    CHECK (creator.getReferences().empty());
    CHECK (! creator.isBusy());

    // Nothing here changes the project.
    CHECK (session.getHistory().getUndoDescriptions().isEmpty());
}

TEST_CASE ("Track creator: the kept analyses follow the style's version", "[ui][trackcreator]")
{
    // spinus_ai.style.FEATURES_VERSION and TrackCreator::analysisVersion change together, so an analysis
    // kept by an older Spinus is made again rather than refused by the AI service.
    const auto style = juce::File (SPINUS_TEST_FILES_DIR)
                           .getParentDirectory()
                           .getChildFile ("ai/spinus_ai/style.py")
                           .loadFileAsString();
    REQUIRE (style.contains ("FEATURES_VERSION = "));
    CHECK (style.fromFirstOccurrenceOf ("FEATURES_VERSION = ", false, false).getIntValue() ==
           TrackCreator::analysisVersion);
}

TEST_CASE ("Track creator: says what is missing, analyzes a song, keeps it, sums up the style",
           "[ui][ai][trackcreator]")
{
    if (ai::AiService::findInstallation().python == juce::File())
        SKIP ("the AI service's Python environment is not set up (uv sync in ai/)");

    Analysis a;
    auto& t = a.t;
    auto& session = a.session;
    auto& service = a.service;
    TrackCreator creator (session, &service);
    creator.setSize (680, 600);
    const auto song = makeSong (t.root, "Song One");

    // AI off: it says so, and the song waits.
    REQUIRE (creator.addReferences ({ song }) == 1);
    REQUIRE (waitFor ([&] { return allSettled (creator); }));
    CHECK (creator.getNeedsText().contains ("turn on AI"));
    CHECK (statusOf (creator, 0) == TrackCreator::Status::waiting);

    // AI on, no engine: it offers to set it up.
    service.setEnabled (true);
    creator.analyzeAgain();
    REQUIRE (waitFor ([&] { return allSettled (creator); }));
    CHECK (creator.getNeedsText().contains ("analysis engine"));

    // The engine (the stand-in) installed: the model files are missing, with their size.
    REQUIRE (a.installEngine());
    creator.analyzeAgain();
    REQUIRE (waitFor ([&] { return allSettled (creator); }));
    CHECK (creator.getNeedsText().contains ("MB"));
    // Demucs (6 stems), Beat This!, Basic Pitch, Inverse Drum Machine
    CHECK (creator.getDownloadSize() == 54885744 + 21 + 8451101 + 230444 + 2544694);
    CHECK (statusOf (creator, 0) == TrackCreator::Status::waiting);

    // With the model files there, and what Demucs and Basic Pitch found as if from before.
    a.placeModels();
    placeFindings (creator, song, minorBass, minorChords);
    const auto digest = contentDigest (song);
    const auto work = creator.getWorkFolder (digest);

    creator.analyzeAgain();
    CHECK (creator.isBusy());
    // The drum recogniser learns Spinus's drum sounds the first time: allow for it.
    REQUIRE (waitFor ([&] { return allSettled (creator); }, 240000));
    INFO (creator.getStatusText());
    INFO (creator.describe (creator.getReferences()[0]));
    REQUIRE (statusOf (creator, 0) == TrackCreator::Status::done);
    CHECK (creator.describe (creator.getReferences()[0]) == "Done");
    CHECK (creator.getNeedsText().isEmpty());

    const auto& features = creator.getReferences()[0].features;
    CHECK (juce::approximatelyEqual ((double)features["tempo"], 120.0));
    CHECK (features["key"]["name"].toString() == "A minor");
    REQUIRE (features["chords"].size() >= 3);
    CHECK (features["chords"][0]["roman"].toString() == "i");
    CHECK (features["chords"][1]["roman"].toString() == "bVI");
    CHECK (! (bool)features["parts"]["bass"]["present"]); // 6 notes: too few to count as a part

    // The summary, in plain words, and saved as JSON.
    const auto& summary = creator.getSummary();
    REQUIRE (summary.isObject());
    CHECK (summary["kind"].toString() == "spinus.style-summary");
    CHECK ((int)summary["songs"] == 1);
    const auto text = creator.getSummaryText();
    CHECK (text.contains ("1 song: Song One."));
    CHECK (text.contains ("Tempo: 120 BPM"));
    CHECK (text.contains ("A minor"));
    CHECK (text.contains ("Loudness: about"));
    const auto saved = t.root.getChildFile ("Style summary.json");
    REQUIRE (creator.saveSummary (saved));
    CHECK (juce::JSON::parse (saved)["kind"].toString() == "spinus.style-summary");
    CHECK (juce::JSON::parse (saved)["plain"].size() == summary["plain"].size());

    // Everything found is in the analysis library (the settings folder), by the song's contents: the stems as
    // FLAC too. The large files are gone.
    const auto library = creator.getLibrary();
    CHECK (library.getFolder().isAChildOf (t.root));
    const auto entry = library.read (digest);
    CHECK ((int)entry["features"]["version"] == TrackCreator::analysisVersion);
    CHECK (entry["rhythm"].isObject());
    CHECK (entry["key"]["name"].toString() == "A minor");
    CHECK (entry["loudness"].isObject());
    CHECK (entry["notes"]["htdemucs_6s/bass"].isArray());
    CHECK (entry["drums"]["htdemucs_6s"].isArray());
    CHECK (library.findStems (digest, "htdemucs_6s").size() == 4);
    CHECK (! work.exists());

    // Removed and added again (a copy under another name): ready at once, from what was kept.
    REQUIRE (creator.removeReference (0));
    REQUIRE (waitFor ([&] { return allSettled (creator); }));
    CHECK (! creator.getSummary().isObject());
    const auto copy = t.root.getChildFile ("Copy of Song One.wav");
    REQUIRE (song.copyFileTo (copy));
    REQUIRE (creator.addReferences ({ copy }) == 1);
    REQUIRE (waitFor ([&] { return allSettled (creator); }, 20000));
    REQUIRE (statusOf (creator, 0) == TrackCreator::Status::done);
    CHECK (creator.getReferences()[0].keptBefore);
    CHECK (creator.describe (creator.getReferences()[0]) == "Done (analyzed before)");
    CHECK (! work.exists());                                                   // not decoded again
    CHECK (creator.getSummary()["names"][0].toString() == "Copy of Song One"); // named as it is now

    // One path: the songs' style is written into the description (step 2) and read; the parts and the song work
    // from it. Changing the words changes the song; the rest of the songs' style stays.
    auto& describer = creator.getDescriber();
    REQUIRE (waitFor (
        [&]
        {
            return describer.getText().startsWith ("Like your songs:") && ! describer.isBusy() &&
                   creator.isFromDescription();
        },
        20000));
    CHECK (describer.hasReferences());
    CHECK (describer.getUnderstoodText().startsWith ("Understood: like your songs"));
    CHECK ((bool)creator.getActiveSummary()["described"]["references"]);
    describer.setText (describer.getText() + " Make it 150 BPM.");
    REQUIRE (describer.read());
    REQUIRE (waitFor ([&] { return ! describer.isBusy(); }, 20000));
    CHECK (describer.getUnderstoodText().contains ("changed: 150 BPM"));
    CHECK ((int)creator.getActiveSummary()["tempo"]["median"] == 150);
    CHECK (creator.getActiveSummary()["perSong"].size() == creator.getSummary()["perSong"].size());

    // A song that cannot be read: a problem on its row, the others carry on.
    const auto broken = t.root.getChildFile ("Broken.wav");
    broken.replaceWithText ("not audio");
    REQUIRE (creator.addReferences ({ broken }) == 1);
    REQUIRE (waitFor ([&] { return allSettled (creator); }, 20000));
    CHECK (statusOf (creator, 1) == TrackCreator::Status::failed);
    CHECK (creator.describe (creator.getReferences()[1]).startsWith ("Problem: Spinus cannot read Broken.wav"));
    CHECK (statusOf (creator, 0) == TrackCreator::Status::done);

    // Nothing here changes the project.
    CHECK (session.getHistory().getUndoDescriptions().isEmpty());
}

TEST_CASE ("Track creator screenshot for the manual", "[.screenshot][manual]")
{
    if (ai::AiService::findInstallation().python == juce::File())
        SKIP ("the AI service's Python environment is not set up (uv sync in ai/)");
    Analysis a;
    a.service.setEnabled (true);
    REQUIRE (a.installEngine());
    a.placeModels();
    SpinusLookAndFeel look (Theme::dark());
    TrackCreator creator (a.session, &a.service);
    creator.setLookAndFeel (&look);
    creator.setSize (720, 720);
    // A sound index as a computer with Surge XT and a few sample packs might have.
    const auto sounds = a.t.root.getChildFile ("sounds");
    sounds.createDirectory();
    sounds.getChildFile ("index.json")
        .replaceWithText (R"({"kind": "spinus.sound-index", "version": )" + juce::String (SoundIndex::version) +
                          R"(, "descriptorsVersion": )" + juce::String (sounds::descriptorsVersion) +
                          R"(, "updated": "2026-10-26T14:02:00", "summary": {"instruments": 6, "presets": 3204,
                              "samples": 418, "problems": 0}})");
    a.session.getSoundIndex().setFolder (sounds);
    const auto album = a.t.root.getChildFile ("Album");
    REQUIRE (album.createDirectory().wasOk());
    const auto first = makeSong (album, "01 Morning Light");
    const auto second = makeMajorSong (album, "02 Night Drive");
    placeFindings (creator, first, minorBass, minorChords);
    placeFindings (creator, second,
                   { { 36, 0.1, 1.0 }, { 36, 1.1, 2.0 }, { 43, 2.1, 3.0 }, { 43, 3.1, 4.0 }, { 36, 4.1, 5.0 } },
                   { { 60, 0.1, 2.0 },
                     { 64, 0.1, 2.0 },
                     { 67, 0.1, 2.0 },
                     { 55, 2.1, 4.0 },
                     { 59, 2.1, 4.0 },
                     { 62, 2.1, 4.0 },
                     { 60, 4.1, 5.9 },
                     { 64, 4.1, 5.9 },
                     { 67, 4.1, 5.9 } });
    REQUIRE (creator.addReferences ({ album }) == 2);
    REQUIRE (waitFor ([&] { return ! creator.isBusy(); }, 240000));
    REQUIRE (creator.getSummary().isObject());
    juce::MessageManager::getInstance()->runDispatchLoopUntil (200);
    const auto file =
        juce::File (SPINUS_TEST_FILES_DIR).getParentDirectory().getChildFile ("docs/user/images/track-creator.png");
    file.deleteFile();
    juce::FileOutputStream stream (file);
    REQUIRE (
        juce::PNGImageFormat().writeImageToStream (creator.createComponentSnapshot (creator.getLocalBounds()), stream));
    creator.setLookAndFeel (nullptr);
}

TEST_CASE ("Track creator: the songs and the summary are remembered, without starting the AI service",
           "[ui][ai][trackcreator]")
{
    if (ai::AiService::findInstallation().python == juce::File())
        SKIP ("the AI service's Python environment is not set up (uv sync in ai/)");
    Analysis a;
    a.t.root.getChildFile ("Song").createDirectory();
    a.session.setProjectFolder (a.t.root.getChildFile ("Song")); // kept per project: a saved one
    a.service.setEnabled (true);
    REQUIRE (a.installEngine());
    a.placeModels();
    const auto song = makeSong (a.t.root, "Song One");
    const auto waiting = makeMajorSong (a.t.root, "Not Yet");
    juce::String summaryText;
    {
        TrackCreator creator (a.session, &a.service);
        placeFindings (creator, song, minorBass, minorChords);
        REQUIRE (creator.addReferences ({ song }) == 1);
        REQUIRE (waitFor ([&] { return allSettled (creator); }, 240000));
        REQUIRE (statusOf (creator, 0) == TrackCreator::Status::done);
        summaryText = creator.getSummaryText();
        REQUIRE (summaryText.contains ("Song One"));
        // A second song, stopped before it is analyzed.
        REQUIRE (creator.addReferences ({ waiting }) == 1);
        creator.cancel();
        CHECK (creator.getListFile().existsAsFile());
    }

    // The next start: a new AI service (not running), the same settings folder.
    ai::AiService next (a.t.root, a.models);
    TrackCreator creator (a.session, nullptr);
    CHECK (creator.getReferences().empty());
    creator.setService (&next);
    REQUIRE (creator.getReferences().size() == 2);
    INFO (creator.getListFile().loadFileAsString());
    CHECK (statusOf (creator, 0) == TrackCreator::Status::done);
    CHECK (creator.getReferences()[0].keptBefore);
    CHECK (statusOf (creator, 1) != TrackCreator::Status::done);
    CHECK (creator.getSummaryText() == summaryText);
    CHECK (! creator.isBusy());
    juce::MessageManager::getInstance()->runDispatchLoopUntil (300);
    CHECK (next.getState() != ai::AiService::State::running);
    CHECK (next.getState() != ai::AiService::State::starting);
    CHECK (creator.getMethodsRun().isEmpty());
}

TEST_CASE ("Track creator: each project keeps its own description and parts; a new project starts empty",
           "[ui][trackcreator]")
{
    Analysis a; // the AI service is never started
    const auto first = a.t.root.getChildFile ("First"), second = a.t.root.getChildFile ("Second");
    first.createDirectory();
    a.session.setProjectFolder (first);
    TrackCreator creator (a.session, &a.service);
    creator.setSize (720, 720);
    auto settle = [] { juce::MessageManager::getInstance()->runDispatchLoopUntil (50); };
    auto partsOf = [&creator] { return creator.getPartSounds().getRemembered()["parts"].size(); };
    settle();

    const auto text = juce::String ("A slow reggae song with an organ");
    creator.getDescriber().setText (text);
    REQUIRE (creator.getPartSounds().addPart ("bass")); // a change of the parts list: remembered
    const auto firstFile = first.getChildFile ("track-creator.json");
    REQUIRE (firstFile.existsAsFile());
    CHECK (juce::JSON::parse (firstFile)["description"].toString() == text);
    CHECK (creator.getListFile().loadFileAsString() == firstFile.loadFileAsString()); // the AI service's copy

    // File > New: an empty Track creator, and the first project's state stays where it is.
    a.session.setProjectFolder ({});
    a.session.loadProject ({});
    settle();
    CHECK (creator.getDescriber().getText().isEmpty());
    CHECK (partsOf() == 0);
    CHECK (creator.getReferences().empty());
    CHECK (creator.getProjectFile() == juce::File());
    CHECK (juce::JSON::parse (firstFile)["description"].toString() == text);
    CHECK (juce::JSON::parse (creator.getListFile())["description"].toString().isEmpty());

    // Opening the first project again brings its state back.
    a.session.setProjectFolder (first);
    a.session.loadProject ({});
    settle();
    CHECK (creator.getDescriber().getText() == text);
    CHECK (partsOf() == 1);

    // Save As (which makes the folder first): the state goes with the project.
    second.createDirectory();
    a.session.setProjectFolder (second);
    settle();
    REQUIRE (second.getChildFile ("track-creator.json").existsAsFile());
    CHECK (juce::JSON::parse (second.getChildFile ("track-creator.json"))["description"].toString() == text);

    // A project that never used the Track creator gets no file.
    const auto third = a.t.root.getChildFile ("Third");
    third.createDirectory();
    a.session.setProjectFolder (third);
    a.session.loadProject ({});
    settle();
    CHECK_FALSE (third.getChildFile ("track-creator.json").exists());
}

TEST_CASE ("Track creator: a range says how much of a song with lyrics is sung, the genre's until the user moves it",
           "[ui][trackcreator]")
{
    DescribeSongPanel describer ([]() -> ai::AiService* { return nullptr; });
    describer.setSize (720, 720);
    juce::DynamicObject::Ptr vocals = new juce::DynamicObject(), described = new juce::DynamicObject(),
                             read = new juce::DynamicObject();
    vocals->setProperty ("low", 0.1);
    vocals->setProperty ("high", 0.7);
    described->setProperty ("vocals", juce::var (vocals.get()));
    read->setProperty ("described", juce::var (described.get()));

    // Without lyrics there is nothing sung: no range.
    describer.show (juce::var (read.get()));
    CHECK_FALSE (describer.isShareShown());
    describer.setLyrics ("[Verse]\nRunning through the night");
    describer.show (juce::var (read.get()));
    REQUIRE (describer.isShareShown());
    CHECK (describer.getShareText() == "Sung: 10% to 70% (the genre's range)");
    CHECK_FALSE (describer.getSummary().hasProperty ("vocalShare"));

    // Moved: the summary carries it, kept when read again; at least 5% apart.
    int changed = 0;
    describer.onShareChanged = [&] { ++changed; };
    juce::DynamicObject::Ptr mine = new juce::DynamicObject();
    mine->setProperty ("low", 0.4);
    mine->setProperty ("high", 0.42);
    describer.setVocalShare (juce::var (mine.get()));
    CHECK (describer.getShareText() == "Sung: 40% to 42% (the genre: 10% to 70%)");
    CHECK ((double)describer.getSummary()["vocalShare"]["low"] == Catch::Approx (0.4));
    juce::DynamicObject::Ptr again = new juce::DynamicObject();
    again->setProperty ("described", juce::var (described.get()));
    describer.show (juce::var (again.get()));
    CHECK ((double)describer.getSummary()["vocalShare"]["high"] == Catch::Approx (0.42));

    // "This song has no vocals" hides it.
    describer.setNoVocals (true);
    CHECK_FALSE (describer.isShareShown());
    describer.setNoVocals (false);
    CHECK (describer.isShareShown());

    // Genre's range takes it back.
    describer.setVocalShare ({});
    CHECK_FALSE (describer.getSummary().hasProperty ("vocalShare"));
    CHECK (describer.getShareText() == "Sung: 10% to 70% (the genre's range)");
    CHECK (changed == 0); // only the user's own moves say so
}

TEST_CASE ("Track creator: the AI's tags for untagged lyrics wait for Use these tags or Keep mine",
           "[ui][trackcreator]")
{
    DescribeSongPanel describer ([]() -> ai::AiService* { return nullptr; });
    describer.setSize (720, 720);
    const juce::String mine = "Ein Tag am Meer\nDie Sonne scheint";
    const juce::String tagged = "[Verse 1]\nEin Tag am Meer\nDie Sonne scheint";
    describer.setLyrics (mine);
    juce::DynamicObject::Ptr lyrics = new juce::DynamicObject(), read = new juce::DynamicObject();
    lyrics->setProperty ("proposal", tagged);
    lyrics->setProperty ("note", "Your lyrics have no section tags: the AI tagged them (below).");
    read->setProperty ("lyrics", juce::var (lyrics.get()));

    // Shown, not used: the lyrics stay the user's until they say so.
    describer.show (juce::var (read.get()));
    CHECK (describer.getProposal() == tagged);
    CHECK (describer.getLyrics() == mine);
    CHECK (describer.getStatusText().startsWith ("Your lyrics have no section tags"));
    describer.keepMine();
    CHECK (describer.getProposal().isEmpty());
    CHECK (describer.getLyrics() == mine);

    // Use these tags: the box takes the tagged text (and it is read again: here, with no AI service, the page
    // says so).
    describer.setText ("a pop song");
    describer.show (juce::var (read.get()));
    describer.useProposal();
    CHECK (describer.getProposal().isEmpty());
    CHECK (describer.getLyrics() == tagged);
    CHECK (describer.getStatusText().contains ("Options > AI"));
}

TEST_CASE ("Track creator: a song described in words is read, written from and remembered", "[ui][ai][trackcreator]")
{
    if (ai::AiService::findInstallation().python == juce::File())
        SKIP ("the AI service's Python environment is not set up (uv sync in ai/)");
    Analysis a;
    a.t.root.getChildFile ("Song").createDirectory();
    a.session.setProjectFolder (a.t.root.getChildFile ("Song")); // kept per project: a saved one
    const auto text = juce::String ("A slow, dark depressive black metal song in D minor at 72 BPM, with a piano");
    {
        TrackCreator creator (a.session, &a.service);
        creator.setSize (720, 720);
        creator.showPage (TrackCreator::Page::describe);
        auto& describer = creator.getDescriber();
        CHECK (describer.isVisible());
        describer.setText (text);
        describer.setLyrics ("[Verse 1]\nThe city lights are fading out\nI walk alone without a doubt\n\n[Chorus]\n"
                             "Hold on to the night\n\n[Guitar Solo]");
        // AI off: the page says what to do, and nothing starts.
        CHECK_FALSE (describer.read());
        CHECK (describer.getStatusText().contains ("Options > AI"));

        a.service.setEnabled (true);
        REQUIRE (describer.read());
        REQUIRE (waitFor ([&] { return ! describer.isBusy(); }, 120000));
        INFO (describer.getStatusText());
        CHECK (describer.getUnderstoodText() ==
               "Understood: 72 BPM, D minor, slow, dark; genre: depressive black metal; sounds: piano.");
        CHECK (describer.getDetailsText().contains ("As depressive black metal usually is"));
        REQUIRE (creator.isFromDescription());
        CHECK (creator.getActiveSummary()["described"]["genre"].toString() == "dsbm");
        // The lyrics, read with it: the sections and their lines.
        const auto lyrics = creator.getActiveSummary()["lyrics"];
        CHECK (lyrics["sections"].size() == 3);
        CHECK ((int)lyrics["lines"] == 3);
        CHECK ((bool)lyrics["sections"][2]["instrumental"]);
        CHECK (describer.getDetailsText().contains ("Lyrics: Verse 1, Chorus, Guitar Solo (instrumental); 3 lines"));
        // "This song has no vocals": the lyrics stay in the box and are not read.
        describer.setNoVocals (true);
        REQUIRE (describer.read());
        REQUIRE (waitFor ([&] { return ! describer.isBusy(); }, 120000));
        CHECK_FALSE (creator.getActiveSummary().hasProperty ("lyrics"));
        CHECK (describer.getLyrics().isNotEmpty());
        describer.setNoVocals (false);
        REQUIRE (describer.read());
        REQUIRE (waitFor ([&] { return ! describer.isBusy(); }, 120000));
        CHECK (creator.getActiveSummary().hasProperty ("lyrics"));

        // The song is written from it, in a full arrangement.
        auto& writer = creator.getSongWriter();
        writer.setSeed (1);
        REQUIRE (creator.getPartSounds().suggestParts ("full"));
        creator.showPage (TrackCreator::Page::song);
        REQUIRE (writer.write());
        REQUIRE (waitFor ([&] { return ! writer.isBusy(); }, 120000));
        INFO (writer.getStatusText());
        CHECK (writer.getText().startsWith ("From your description. Understood: 72 BPM"));
        // A description's style, not songs: said as such; parts without a chosen sound named as Spinus's own.
        CHECK (writer.getText().contains ("Compared with the style of your description:"));
        CHECK_FALSE (writer.getText().contains ("Compared with the songs"));
        CHECK (writer.getText().contains ("Spinus's own instruments for: Drums"));
        CHECK ((int)writer.getSong()["tempo"] == 72);
        CHECK (song::isFull (writer.getSong()));
        // The lyrics' form: their sections in order, sized to their lines (with instrumental room around them for
        // the share of the song sung: an intro, say); the Write page says what is sung where, and an instrument plays
        // the vocals.
        juce::StringArray order;
        for (const auto& sid : *writer.getSong()["plan"]["order"].getArray())
            order.add (sid.toString());
        INFO (order.joinIntoString (" "));
        CHECK (order.indexOf ("verse") >= 0);
        CHECK (order.indexOf ("verse") < order.indexOf ("chorus"));
        CHECK (order.indexOf ("chorus") < order.indexOf ("solo"));
        CHECK (writer.getText().contains ("Verse (bar "));
        CHECK (writer.getText().contains (": 2 lines"));
        CHECK (writer.getText().contains ("The city lights are fading out / I walk alone without a doubt"));
        bool vocals = false;
        for (const auto& layer : *writer.getSong()["layers"].getArray())
            vocals = vocals || layer["role"].toString() == "vocals";
        CHECK (vocals);
        const auto channels = a.session.getProject().channels.size();
        REQUIRE (writer.apply());
        CHECK (a.session.getProject().channels.size() > channels + 8);
        CHECK (a.session.getHistory().getUndoDescriptions().size() == 1);
    }

    // The next start: the description and what was understood come back, and the pages still work from it.
    ai::AiService next (a.t.root, a.models);
    TrackCreator creator (a.session, nullptr);
    creator.setService (&next);
    CHECK (creator.isFromDescription());
    CHECK (creator.getDescriber().getText() == text);
    CHECK (creator.getDescriber().getLyrics().startsWith ("[Verse 1]"));
    CHECK_FALSE (creator.getDescriber().hasNoVocals());
    CHECK (creator.getDescriber().getUnderstoodText().startsWith ("Understood: 72 BPM, D minor"));
    CHECK ((int)creator.getActiveSummary()["tempo"]["median"] == 72);
    CHECK (next.getState() != ai::AiService::State::running);
}

TEST_CASE ("Track creator: the parts are the user's list: none at first, what the description names, suggested, "
           "any instrument",
           "[ui][trackcreator]")
{
    Analysis a;
    PartSoundsPanel::Context context;
    context.summary = juce::JSON::parse (R"({"kind": "spinus.style-summary", "tempo": {"median": 108},
        "parts": {"bass": {"songs": 3, "low": 28, "median": 38, "high": 50, "notesPerBar": 8},
                  "other": {"songs": 3, "low": 52, "median": 62, "high": 76, "notesPerBar": 6, "voices": 3},
                  "vocals": {"songs": 3, "low": 55, "median": 64, "high": 74, "notesPerBar": 3},
                  "drums": {"songs": 3, "notesPerBar": 13}}})");
    SoundSource heavy, mystery;
    heavy.key = "heavy-guitar";
    heavy.name = "Heavy Guitar";
    heavy.format = "VST3";
    heavy.file = "C:/Program Files/Common Files/VST3/Heavy Guitar.vst3";
    mystery.key = "mystery-synth";
    mystery.name = "Mystery Synth";
    mystery.format = "CLAP";
    context.sources = { heavy, mystery };
    context.indexFolder = a.t.root.getChildFile ("sounds");
    PartSoundsPanel panel (a.session, [&] { return context; });
    panel.setSize (700, 600);
    auto roles = [&]
    {
        juce::StringArray r;
        for (const auto& p : panel.getParts())
            r.add (p.role);
        return r.joinIntoString (" ");
    };
    // Songs' summary: no parts until the user adds or asks for some.
    panel.resetParts();
    CHECK (panel.getParts().empty());
    CHECK_FALSE (panel.chooseSounds());
    CHECK (panel.getStatusText().contains ("Suggest parts"));

    // A description names its parts.
    auto described = context.summary;
    described.getDynamicObject()->setProperty ("described", juce::JSON::parse (R"({"genreName": "rock",
        "parts": [{"role": "rhythm-guitar", "name": "Guitar"}, {"role": "bass", "name": "Bass"},
                  {"role": "drums", "name": "Drums"}],
        "suggested": ["drums", "bass", "rhythm-guitar", "rhythm-guitar", "lead-guitar"]})"));
    context.summary = described;
    panel.resetParts ("A new description was read.");
    CHECK (roles() == "rhythm-guitar bass drums");
    CHECK (panel.getParts()[0].name == "Guitar");
    CHECK (panel.getStatusText().startsWith ("A new description was read."));

    // Suggest parts: the genre's, or a sketch or a full arrangement.
    REQUIRE (panel.suggestParts ("genre"));
    CHECK (roles() == "drums bass rhythm-guitar rhythm-guitar lead-guitar");
    CHECK (panel.getParts()[3].name == "Rhythm guitar 2");
    REQUIRE (panel.suggestParts ("sketch"));
    CHECK (roles() == "drums bass chords lead");
    REQUIRE (panel.suggestParts ("full"));
    CHECK (roles() == "drums bass chords pad arp lead counter riser impact");
    REQUIRE (panel.addPart ("piano"));
    REQUIRE (panel.setRole (3, "strings"));
    REQUIRE (panel.removePart (8)); // the impacts
    CHECK (panel.getParts().size() == 9);
    CHECK_FALSE (panel.addPart ("kazoo"));

    // Vocals (an instrument playing the sung tune) only for a song with lyrics.
    CHECK_FALSE (panel.addPart ("vocals"));
    CHECK_FALSE (panel.setRole (0, "vocals"));
    const auto withoutLyrics = context.summary;
    auto sung = juce::JSON::parse (juce::JSON::toString (context.summary));
    sung.getDynamicObject()->setProperty ("lyrics", juce::JSON::parse (R"({"kind": "spinus.lyrics", "lines": 8})"));
    context.summary = sung;
    REQUIRE (panel.suggestParts ("sketch"));
    CHECK (roles() == "drums bass chords vocals lead");
    CHECK (panel.getParts()[3].name == "Vocals");
    REQUIRE (panel.removePart (3));
    REQUIRE (panel.addPart ("vocals"));
    CHECK (roles() == "drums bass chords lead vocals");
    // The lyrics taken away (or "This song has no vocals" ticked): the list has no Vocals part again.
    const auto remembered = panel.getRemembered();
    context.summary = withoutLyrics;
    panel.restore (remembered);
    CHECK (roles() == "drums bass chords lead");
    REQUIRE (panel.suggestParts ("full"));
    REQUIRE (panel.addPart ("piano"));
    REQUIRE (panel.setRole (3, "strings"));
    REQUIRE (panel.removePart (8));

    // Any instrument, measured or not: a part from it takes the role its name says, and plays it.
    parts::Choice guitar;
    guitar.kind = parts::Choice::Kind::preset;
    guitar.source = heavy;
    guitar.instrument = heavy.key;
    guitar.name = "Default sound";
    guitar.why = { "chosen by you", "not measured" };
    REQUIRE (panel.addPartFrom (guitar));
    CHECK (panel.getParts().back().role == "rhythm-guitar");
    const auto& row = panel.getRows().back();
    REQUIRE (row.chosen() != nullptr);
    CHECK (row.chosen()->source.name == "Heavy Guitar");
    CHECK (row.picked.has_value());
    // Picked for another part, it says what it is.
    REQUIRE (panel.pickSound (0, guitar));
    CHECK (panel.getRows()[0].note.contains ("rhythm guitar"));
    CHECK (panel.makePlan().parts.front().choice.source.name == "Heavy Guitar"); // it wins

    // A name that says nothing: the user marks the instrument, and that is its role from then on (kept beside
    // the sound index, not in it).
    auto synth = guitar;
    synth.source = mystery;
    synth.instrument = mystery.key;
    REQUIRE (panel.markInstrument (mystery.key, "acoustic-guitar"));
    CHECK (UserRoles::fileIn (context.indexFolder).existsAsFile());
    REQUIRE (panel.addPartFrom (synth));
    CHECK (panel.getParts().back().role == "acoustic-guitar");
    UserRoles kept (context.indexFolder);
    kept.load();
    CHECK (kept.get (mystery.key) == "acoustic-guitar");
    CHECK (kept.get (mystery.key, "any preset") == "acoustic-guitar");
    REQUIRE (panel.markInstrument (mystery.key, {}));
    kept.load();
    CHECK (kept.get (mystery.key).isEmpty());

    // An effect part may play any sound: no "change the role" for impacts on a drum instrument.
    REQUIRE (panel.suggestParts ("full"));
    SoundSource drumMachine;
    drumMachine.key = "stock-spinus.drum-machine";
    drumMachine.name = "Drum Machine";
    drumMachine.stockType = "spinus.drum-machine";
    parts::Choice kitChoice;
    kitChoice.source = drumMachine;
    kitChoice.instrument = drumMachine.key;
    kitChoice.name = "Default sound";
    const auto impacts = (int)panel.getParts().size() - 1;
    REQUIRE (panel.getParts()[(size_t)impacts].role == "impact");
    REQUIRE (panel.pickSound (impacts, kitChoice));
    CHECK_FALSE (panel.getRows()[(size_t)impacts].note.contains ("change the role"));

    // An organ preset filed under keys, for an Organ part: no warning either (nor an electric piano for it).
    REQUIRE (panel.addPart ("organ"));
    parts::Choice organ;
    organ.source.key = organ.instrument = "a-synth";
    organ.source.name = "A Synth";
    organ.name = "House Organ";
    organ.category = "Keys";
    CHECK (parts::roleFromName ("A Synth House Organ Keys") == "organ"); // its name wins over its category
    REQUIRE (panel.pickSound ((int)panel.getParts().size() - 1, organ));
    CHECK_FALSE (panel.getRows().back().note.contains ("change the role"));
    // No reference songs: their part's button (The songs') is not shown.
    CHECK_FALSE (panel.hasReferences());

    CHECK (parts::roleFromName ("Fingered Bass") == "bass");
    CHECK (parts::roleFromName ("Electric Guitar") == "rhythm-guitar");
    CHECK (parts::roleFromName ("Grand Piano") == "piano");
    CHECK (parts::roleFromName ("Kick Drum Kit") == "drums");
    CHECK (parts::roleFromName ("Nylon Guitar") == "acoustic-guitar");
}

TEST_CASE ("Track creator: a sound the user marked is chosen first for its role, and the mark survives a new scan",
           "[ui][trackcreator]")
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

    parts::SongPart guitar { "guitar", "Guitar", "rhythm-guitar" };
    const auto target = parts::targetFor (guitar, 0, {});
    UserRoles roles (folder);
    roles.set ("synth-x", "Plain Patch", "rhythm-guitar");
    REQUIRE (roles.save());
    // A new scan writes the index again: the mark stays.
    REQUIRE (index.saveInstrument (synth));
    REQUIRE (index.saveIndex());
    SoundIndex again (folder);
    again.load();
    const auto found = parts::choose (target, {}, again, 5);
    REQUIRE_FALSE (found.empty());
    CHECK (found.front().name == "Plain Patch");
    CHECK (found.front().reasons().contains ("you marked it as rhythm guitar"));
    // Marked as something this part is not, it is not offered for it at all (a clean guitar once played a choir).
    roles.set ("synth-x", "Plain Patch", "strings");
    REQUIRE (roles.save());
    REQUIRE (! target.roles.contains ("strings"));
    const auto others = parts::choose (target, {}, again, 5);
    CHECK (std::none_of (others.begin(), others.end(), [] (const auto& c) { return c.name == "Plain Patch"; }));
    // For a part it fits, it is still offered first.
    parts::SongPart strings { "strings", "Strings", "strings" };
    CHECK (parts::choose (parts::targetFor (strings, 0, {}), {}, again, 5).front().name == "Plain Patch");
}

TEST_CASE ("Track creator describe a song screenshot for the manual", "[.screenshot][manual]")
{
    if (ai::AiService::findInstallation().python == juce::File())
        SKIP ("the AI service's Python environment is not set up (uv sync in ai/)");
    Analysis a;
    a.service.setEnabled (true);
    SpinusLookAndFeel look (Theme::dark());
    TrackCreator creator (a.session, &a.service);
    creator.setLookAndFeel (&look);
    creator.setSize (720, 720);
    creator.showPage (TrackCreator::Page::describe);
    auto& describer = creator.getDescriber();
    describer.setText ("A sunny, upbeat indie pop song at 118 BPM in G major, with acoustic guitar, handclaps and a "
                       "catchy whistled lead");
    describer.setLyrics ("[Verse 1]\nSunlight on the windowsill\nCoffee's warm and the morning's still\n\n[Chorus]\n"
                         "Oh, we've got all summer long\nSinging out our summer song\n\n[Whistle Solo]\n\n[Chorus]");
    REQUIRE (describer.read());
    REQUIRE (waitFor ([&] { return ! describer.isBusy(); }, 120000));
    juce::MessageManager::getInstance()->runDispatchLoopUntil (200);
    const auto file = juce::File (SPINUS_TEST_FILES_DIR)
                          .getParentDirectory()
                          .getChildFile ("docs/user/images/track-creator-describe.png");
    file.deleteFile();
    juce::FileOutputStream stream (file);
    REQUIRE (
        juce::PNGImageFormat().writeImageToStream (creator.createComponentSnapshot (creator.getLocalBounds()), stream));
    creator.setLookAndFeel (nullptr);
}

TEST_CASE ("Track creator and Analyzer share the analysis library: nothing is found twice", "[ui][ai][trackcreator]")
{
    if (ai::AiService::findInstallation().python == juce::File())
        SKIP ("the AI service's Python environment is not set up (uv sync in ai/)");
    Analysis a;
    a.service.setEnabled (true);
    REQUIRE (a.installEngine());
    a.placeModels();
    const auto song = makeSong (a.t.root, "Shared Song");
    const auto digest = contentDigest (song);

    // The Analyzer finds the tempo and key and separates (the stand-in Demucs); the stems go into the
    // library as FLAC in the background.
    Analyzer analyzer (a.session, &a.service);
    analyzer.setMeasuresStyle (false); // the style after the stems has a test of its own
    analyzer.setSize (660, 560);
    REQUIRE (analyzer.analyze (song));
    REQUIRE (waitFor ([&] { return ! analyzer.isBusy(); }, 60000));
    INFO (analyzer.getStatusText());
    REQUIRE (analyzer.getRhythm().has_value());
    CHECK (! analyzer.hasEarlierAnalysis()); // the first time
    REQUIRE (analyzer.separate (6));         // the Track creator's separation (6 stems)
    REQUIRE (waitFor ([&] { return ! analyzer.isBusy(); }, 60000));
    REQUIRE (analyzer.getStems().size() == 6);
    const auto library = analyzer.getLibrary();
    REQUIRE (waitFor ([&] { return library.findStems (digest, "htdemucs_6s").size() == 6; }, 30000));
    CHECK (library.read (digest)["rhythm"].isObject());
    CHECK (library.read (digest)["key"].isObject());

    // The same song dropped again: continue from the earlier analysis, nothing separated again.
    REQUIRE (analyzer.analyze (song));
    REQUIRE (waitFor ([&] { return ! analyzer.isBusy(); }, 60000));
    REQUIRE (analyzer.hasEarlierAnalysis());
    CHECK (analyzer.getStatusText().contains ("analyzed this song before (tempo, key, 6 stems)"));
    CHECK (analyzer.getStems().empty());
    REQUIRE (analyzer.continueFromEarlier());
    REQUIRE (waitFor ([&] { return ! analyzer.isBusy(); }, 60000));
    INFO (analyzer.getStatusText());
    CHECK (analyzer.getStatusText().startsWith ("Continued from the earlier analysis"));
    CHECK (analyzer.getTempoText() == "120.0 BPM, 4 beats per bar");
    CHECK (analyzer.getKeyText().startsWith ("A minor"));
    REQUIRE (analyzer.getStems().size() == 6);
    CHECK (analyzer.getStems().at ("bass").getParentDirectory().getParentDirectory().getFileName() == "kept-stems");
    CHECK (analyzer.getStems().at ("bass").hasFileExtension ("wav"));

    // The Track creator takes all that from the library: only the loudness, the drums and the style are new.
    // (The notes, as if the Analyzer had found them with Basic Pitch, which is not in the repository.)
    auto lib = library;
    lib.setIn (digest, {}, "notes", "htdemucs_6s/bass",
               juce::JSON::parse (R"([{"start": 0.1, "end": 1.9, "pitch": 45}])"));
    lib.setIn (digest, {}, "notes", "htdemucs_6s/other",
               juce::JSON::parse (R"([{"start": 0.1, "end": 1.9, "pitch": 57}, {"start": 0.1, "end": 1.9, "pitch": 60},
                                     {"start": 0.1, "end": 1.9, "pitch": 64}])"));
    lib.setIn (digest, {}, "notes", "htdemucs_6s/vocals", juce::JSON::parse ("[]"));
    lib.setIn (digest, {}, "notes", "htdemucs_6s/guitar", juce::JSON::parse ("[]"));
    lib.setIn (digest, {}, "notes", "htdemucs_6s/piano", juce::JSON::parse ("[]"));
    TrackCreator creator (a.session, &a.service);
    REQUIRE (creator.addReferences ({ song }) == 1);
    REQUIRE (waitFor ([&] { return allSettled (creator); }, 240000));
    INFO (creator.describe (creator.getReferences()[0]));
    REQUIRE (statusOf (creator, 0) == TrackCreator::Status::done);
    const auto& run = creator.getMethodsRun();
    INFO (run.joinIntoString (", "));
    CHECK (! run.contains ("ai.v1.analyze.tempo"));
    CHECK (! run.contains ("ai.v1.analyze.key"));
    CHECK (! run.contains ("ai.v1.stems.separate"));
    CHECK (! run.contains ("ai.v1.transcribe.notes"));
    CHECK (run.contains ("ai.v1.style.summarize"));
    CHECK (creator.getReferences()[0].features["chords"][0]["roman"].toString() == "i");

    // Analyze anew: everything is found again, the notes of the old stems forgotten.
    REQUIRE (analyzer.analyze (song));
    REQUIRE (waitFor ([&] { return ! analyzer.isBusy(); }, 60000));
    REQUIRE (analyzer.hasEarlierAnalysis());
    REQUIRE (analyzer.analyzeAnew());
    CHECK (! library.read (digest)["notes"].isObject());
    REQUIRE (waitFor ([&] { return ! analyzer.isBusy(); }, 60000));
    CHECK (analyzer.getStatusText().startsWith ("Done."));
    CHECK (analyzer.getStems().empty());
    CHECK (library.read (digest)["features"].isObject()); // the style stays
}

namespace
{
/** A song the Analyzer has found the tempo and key of and split into 6 stems (the stand-in Demucs), kept in the
    library, with notes as if Basic Pitch had found them (it is not in the repository). */
void splitWithNotes (Analyzer& analyzer, const juce::File& song)
{
    const auto digest = contentDigest (song);
    REQUIRE (analyzer.analyze (song));
    REQUIRE (waitFor ([&] { return ! analyzer.isBusy(); }, 60000));
    REQUIRE (analyzer.separate (6));
    REQUIRE (waitFor ([&] { return ! analyzer.isBusy(); }, 60000));
    auto library = analyzer.getLibrary();
    REQUIRE (waitFor ([&] { return library.findStems (digest, "htdemucs_6s").size() == 6; }, 30000));
    library.setIn (digest, {}, "notes", "htdemucs_6s/bass",
                   juce::JSON::parse (R"([{"start": 0.1, "end": 1.9, "pitch": 45}])"));
    library.setIn (
        digest, {}, "notes", "htdemucs_6s/other",
        juce::JSON::parse (R"([{"start": 0.1, "end": 1.9, "pitch": 57}, {"start": 0.1, "end": 1.9, "pitch": 60},
                                         {"start": 0.1, "end": 1.9, "pitch": 64}])"));
    for (const auto* stem : { "vocals", "guitar", "piano" })
        library.setIn (digest, {}, "notes", "htdemucs_6s/" + juce::String (stem), juce::JSON::parse ("[]"));
}
} // namespace

TEST_CASE ("Analyzer: after the stems, the song's style is measured too, for the Track creator and agents",
           "[ui][ai][trackcreator][analyzer]")
{
    if (ai::AiService::findInstallation().python == juce::File())
        SKIP ("the AI service's Python environment is not set up (uv sync in ai/)");
    Analysis a;
    a.service.setEnabled (true);
    REQUIRE (a.installEngine());
    a.placeModels();
    const auto song = makeSong (a.t.root, "Styled Song");
    const auto digest = contentDigest (song);

    Analyzer analyzer (a.session, &a.service);
    analyzer.setSize (660, 560);
    CHECK (analyzer.measuresStyle()); // on until the user unticks it
    analyzer.setMeasuresStyle (false);
    splitWithNotes (analyzer, song);
    const auto library = analyzer.getLibrary();
    CHECK (! library.read (digest)["features"].isObject()); // unticked: only the stems

    // Ticked: the same song again, continued from its stems, then its style.
    analyzer.setMeasuresStyle (true);
    REQUIRE (analyzer.analyze (song));
    REQUIRE (waitFor ([&] { return ! analyzer.isBusy(); }, 60000));
    REQUIRE (analyzer.continueFromEarlier());
    // The drum recogniser learns Spinus's drum sounds the first time: allow for it.
    REQUIRE (waitFor ([&] { return ! analyzer.isBusy(); }, 240000));
    INFO (analyzer.getStatusText());
    CHECK (analyzer.getStatusText().startsWith ("Continued from the earlier analysis. Choose"));
    CHECK (! analyzer.getStatusText().contains ("not measured"));
    CHECK (analyzer.getStems().size() == 6); // the stems are there to choose from, as before
    const auto features = library.read (digest)["features"];
    CHECK ((int)features["version"] == TrackCreator::analysisVersion);
    CHECK (features["chords"][0]["roman"].toString() == "i");
    CHECK (library.read (digest)["loudness"].isObject());
    CHECK (library.read (digest)["drums"]["htdemucs_6s"].isArray());

    // The Track creator has nothing left to find.
    TrackCreator creator (a.session, &a.service);
    REQUIRE (creator.addReferences ({ song }) == 1);
    REQUIRE (waitFor ([&] { return allSettled (creator); }, 60000));
    REQUIRE (statusOf (creator, 0) == TrackCreator::Status::done);
    CHECK (creator.getReferences()[0].keptBefore);
    CHECK (creator.getMethodsRun().isEmpty());

    // The tick box is remembered.
    analyzer.setMeasuresStyle (false);
    Analyzer next (a.session, &a.service);
    CHECK (! next.measuresStyle());
}

TEST_CASE ("spinus --analyze: songs analyzed without a window, said as JSON lines, kept in the library",
           "[ui][ai][trackcreator][cli]")
{
    if (ai::AiService::findInstallation().python == juce::File())
        SKIP ("the AI service's Python environment is not set up (uv sync in ai/)");
    Analysis a;
    const auto album = a.t.root.getChildFile ("Album");
    album.getChildFile ("CD 1").createDirectory();
    const auto song = makeSong (album.getChildFile ("CD 1"), "Command Song");
    album.getChildFile ("cover.jpg").replaceWithText ("not a song");
    const auto digest = contentDigest (song);

    // A folder: its songs, and those one folder down.
    CHECK (ai::songsIn ({ album }) == juce::Array<juce::File> { song });
    CHECK (ai::songsIn ({ song, album, a.t.root.getChildFile ("Missing.wav") }) == juce::Array<juce::File> { song });

    juce::Array<juce::var> lines;
    const auto say = [&lines] (const juce::String& line) { lines.add (juce::JSON::parse (line)); };
    const auto last = [&lines] { return lines.getLast(); };

    // AI off: nothing is analyzed, and it says what to do.
    CHECK (ai::analyzeSongs (a.service, { song }, false, say) == 1);
    CHECK_FALSE ((bool)last()["ok"]);
    CHECK ((int)last()["failed"] == 1);
    CHECK (last()["hint"].toString().contains ("Turn on AI"));
    CHECK (lines[lines.size() - 2]["error"].toString() == "AI is off.");

    // On, with the engine but no model files: it names them, and how to get them.
    a.service.setEnabled (true);
    REQUIRE (a.installEngine());
    lines.clear();
    CHECK (ai::analyzeSongs (a.service, { song }, false, say) == 1);
    CHECK (lines[lines.size() - 2]["error"].toString().startsWith ("Model files are missing: "));
    CHECK (last()["hint"].toString().contains ("--download-models"));

    // With everything there (the stems and notes as if found before): each step is said, then the song.
    a.placeModels();
    {
        Analyzer analyzer (a.session, &a.service);
        analyzer.setMeasuresStyle (false);
        splitWithNotes (analyzer, song);
    }
    lines.clear();
    CHECK (ai::analyzeSongs (a.service, { song }, false, say) == 0);
    juce::StringArray steps;
    for (const auto& line : lines)
        if (line.hasProperty ("step"))
        {
            CHECK (line["song"].toString() == "Command Song.wav");
            steps.add (line["step"].toString());
        }
    INFO (steps.joinIntoString (" | "));
    CHECK (steps.contains ("Preparing..."));
    CHECK (steps.contains ("Measuring its style..."));
    CHECK (! steps.contains ("Separating...")); // the stems kept before
    const auto done = lines[lines.size() - 2];
    CHECK ((bool)done["ok"]);
    CHECK (done["key"].toString() == AnalysisLibrary::keyOf (digest));
    CHECK (! done.hasProperty ("analyzedBefore"));
    CHECK ((bool)last()["ok"]);
    CHECK ((int)last()["analyzed"] == 1);
    const auto library = AnalysisLibrary::inAiFolder (a.service.getFolder());
    CHECK ((int)library.read (digest)["features"]["version"] == ai::SongAnalyzer::featuresVersion);

    // Again: ready at once, from the library.
    lines.clear();
    CHECK (ai::analyzeSongs (a.service, { song }, false, say) == 0);
    CHECK ((bool)lines[lines.size() - 2]["analyzedBefore"]);
}

TEST_CASE ("Track creator on real songs (a folder named by SPINUS_REALMUSIC_BATCH)", "[.realmusic]")
{
    // A check by hand, not run in CI: real songs through the real analysis engine and models, installed the
    // way Spinus installs them into the settings and models folders of the HOME it runs with (use a scratch
    // HOME). Writes <batch>.txt (per song: time, tempo, key; the summary in words) and <batch>.json (the
    // summary) into SPINUS_REALMUSIC_OUT. The songs are only read.
    const juce::File batch (juce::SystemStats::getEnvironmentVariable ("SPINUS_REALMUSIC_BATCH", {}));
    const juce::File out (juce::SystemStats::getEnvironmentVariable ("SPINUS_REALMUSIC_OUT", {}));
    const juce::File settings (juce::SystemStats::getEnvironmentVariable ("SPINUS_REALMUSIC_SETTINGS", {}));
    if (! batch.isDirectory() || out == juce::File() || settings == juce::File())
        SKIP ("set SPINUS_REALMUSIC_BATCH, SPINUS_REALMUSIC_OUT and SPINUS_REALMUSIC_SETTINGS");
    REQUIRE (out.createDirectory().wasOk());

    EngineHost host { { .openAudioDevice = false } };
    Session session (host.getEngine(), makeDevices (host.getEngine())); // Spinus's own and the built Surge XT
    ai::AiService service (settings);
    service.setEnabled (true);
    const auto python = ai::AiService::getDefaultModelsFolder().getSiblingFile ("python");
    if (! python.getChildFile ("cpu/spinus-build.json").existsAsFile() &&
        python.findChildFiles (juce::File::findFiles, true, "spinus-build.json").isEmpty())
    {
        service.call ("ai.v1.compute.install", juce::JSON::parse (R"({"build": "cpu"})"), {});
        REQUIRE (waitFor ([&] { return python.getChildFile ("cpu/spinus-build.json").existsAsFile(); }, 3600000));
    }

    TrackCreator creator (session, &service);
    creator.clearReferences(); // only this batch
    const auto started = juce::Time::getMillisecondCounterHiRes();
    REQUIRE (creator.addReferences ({ batch }) > 0);
    // Each song's time: from when it starts to when it is done. The model files are downloaded when asked
    // for (the first time), then the songs carry on.
    std::map<juce::String, double> begun, took;
    bool downloaded = false;
    REQUIRE (waitFor (
        [&]
        {
            const auto now = juce::Time::getMillisecondCounterHiRes();
            for (const auto& r : creator.getReferences())
            {
                const auto name = r.file.getFileName();
                if (r.status == TrackCreator::Status::preparing || r.status == TrackCreator::Status::analyzing)
                    begun.emplace (name, now);
                if ((r.status == TrackCreator::Status::done || r.status == TrackCreator::Status::failed) &&
                    ! took.contains (name))
                    took[name] = (now - (begun.contains (name) ? begun[name] : started)) / 1000.0;
            }
            if (! creator.isBusy() && ! downloaded && creator.getDownloadSize() > 0 &&
                creator.getNeedsText().isNotEmpty())
            {
                downloaded = true;
                creator.downloadModels(); // it carries on with the songs once they are there
                return false;
            }
            return ! creator.isBusy();
        },
        6 * 3600000));

    juce::StringArray lines;
    lines.add ("Batch: " + batch.getFileName() + " (" + juce::String (creator.getReferences().size()) + " songs, " +
               juce::String ((juce::Time::getMillisecondCounterHiRes() - started) / 1000.0, 0) + " s in all)");
    for (const auto& r : creator.getReferences())
    {
        const auto& f = r.features;
        lines.add (r.file.getFileName() + " | " + creator.describe (r) + " | " +
                   juce::String (took.contains (r.file.getFileName()) ? took[r.file.getFileName()] : 0.0, 0) +
                   " s | tempo " + juce::String ((double)f["tempo"], 1) +
                   (f["tempoDoubt"].isString() ? " (" + f["tempoDoubt"].toString() + "?)" : juce::String()) +
                   " | key " + f["key"]["name"].toString() + " (" + f["key"]["confidence"].toString() + ", found " +
                   f["keyFound"].toString() + ") | bars " + f["bars"].toString() + " | sections " +
                   juce::String (f["sections"].size()) + " | LUFS " + juce::String ((double)f["loudness"]["lufs"], 1) +
                   " | swing " + f["groove"]["swing"].toString() + " | drums from " + f["groove"]["from"].toString());
    }
    lines.add ({});
    lines.add (creator.getSummaryText());
    out.getChildFile (batch.getFileName() + ".txt").replaceWithText (lines.joinIntoString ("\n") + "\n");
    creator.saveSummary (out.getChildFile (batch.getFileName() + ".json"));
    CHECK (creator.getSummary().isObject());
}

//==============================================================================
#if defined(SPINUS_PLUGIN_SCANNER) && defined(SPINUS_BROKEN_PLUGINS_DIR)
TEST_CASE ("Sound index service: the plugins ticked for the sound index are read back", "[ui][trackcreator][sounds]")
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

TEST_CASE ("Track creator: the sound index is updated in the background, listed and deleted, without AI",
           "[ui][trackcreator][sounds]")
{
    TempFolder t;
    EngineHost host { { .openAudioDevice = false } };
    Session session { host.getEngine() };
    TrackCreator creator (session, nullptr); // no AI service: the sound index does not need it
    auto& index = session.getSoundIndex();
    const auto folder = t.root.getChildFile ("sounds");
    index.setFolder (folder);
    SoundIndexer::Options options;
    options.helper = juce::File (SPINUS_PLUGIN_SCANNER);
    index.setOptions (options);
    SoundSource synth;
    synth.key = "plugin-test-synth";
    synth.name = synth.pluginName = "Spinus Test Synth";
    synth.format = "CLAP";
    synth.badge = "CLAP";
    synth.file = juce::File (SPINUS_BROKEN_PLUGINS_DIR).getChildFile ("test-synth.clap").getFullPathName();
    synth.fingerprint = "1";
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
            kick.setSample (0, i, (float)(0.9 * std::sin (2.0 * M_PI * phase) * std::exp (-time / 0.12)));
        }
        std::unique_ptr<juce::OutputStream> stream =
            std::make_unique<juce::FileOutputStream> (samples.getChildFile ("one.wav"));
        auto writer = juce::WavAudioFormat().createWriterFor (
            stream, juce::AudioFormatWriterOptions().withSampleRate (48000).withNumChannels (1).withBitsPerSample (16));
        REQUIRE (writer != nullptr);
        writer->writeFromAudioSampleBuffer (kick, 0, kick.getNumSamples());
    }
    index.getSampleFolders = [samples] { return juce::Array<juce::File> { samples }; };

    juce::MessageManager::getInstance()->runDispatchLoopUntil (20);
    CHECK (creator.getSoundIndexText().contains ("No sound index yet"));
    creator.updateSoundIndex();
    CHECK (creator.isIndexingSounds());
    REQUIRE (waitFor ([&] { return ! creator.isIndexingSounds(); }, 120000));
    REQUIRE (index.getLastResult());
    CHECK (index.getLastResult().value().soundsMeasured == 6);
    CHECK (index.getLastResult().value().samplesMeasured == 1);
    juce::MessageManager::getInstance()->runDispatchLoopUntil (50);
    CHECK (creator.getSoundIndexText().contains ("1 instrument, 6 presets, 1 sample"));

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

namespace
{
SoundSource partTestSynth()
{
    SoundSource synth;
    synth.key = "plugin-test-synth";
    synth.name = synth.pluginName = "Spinus Test Synth";
    synth.format = "CLAP";
    synth.badge = "CLAP";
    synth.file = juce::File (SPINUS_BROKEN_PLUGINS_DIR).getChildFile ("test-synth.clap").getFullPathName();
    synth.fingerprint = "1";
    return synth;
}

void writeMono (const juce::File& file, const juce::AudioBuffer<float>& audio)
{
    file.getParentDirectory().createDirectory();
    file.deleteFile();
    std::unique_ptr<juce::OutputStream> stream = std::make_unique<juce::FileOutputStream> (file);
    auto writer = juce::WavAudioFormat().createWriterFor (
        stream, juce::AudioFormatWriterOptions().withSampleRate (48000).withNumChannels (1).withBitsPerSample (24));
    REQUIRE (writer != nullptr);
    writer->writeFromAudioSampleBuffer (audio, 0, audio.getNumSamples());
}

juce::AudioBuffer<float> drumSound (const juce::String& kind)
{
    juce::AudioBuffer<float> b (1, kind == "kick" ? 20000 : 9000);
    juce::Random random (kind.hashCode());
    double phase = 0.0;
    for (int i = 0; i < b.getNumSamples(); ++i)
    {
        const auto t = i / 48000.0;
        float v = 0.0f;
        if (kind == "kick")
        {
            phase += (50.0 + 100.0 * std::exp (-t / 0.03)) / 48000.0;
            v = (float)(0.9 * std::sin (2.0 * M_PI * phase) * std::exp (-t / 0.12));
        }
        else
            v = (random.nextFloat() * 2.0f - 1.0f) * (float)std::exp (-t / (kind == "snare" ? 0.06 : 0.015)) *
                (kind == "snare" ? 0.7f : 0.4f);
        b.setSample (0, i, v);
    }
    return b;
}

juce::var notesJson (const std::vector<std::tuple<int, double, double>>& notes)
{
    juce::Array<juce::var> list;
    for (const auto& [pitch, start, end] : notes)
    {
        auto* o = new juce::DynamicObject();
        o->setProperty ("pitch", pitch);
        o->setProperty ("start", start);
        o->setProperty ("end", end);
        o->setProperty ("velocity", 0.8);
        list.add (juce::var (o));
    }
    return list;
}
} // namespace

namespace
{
/** A sound index (the test synth's presets, drum samples) and a reference song in the analysis library whose
    bass the test synth's Dark Square plays, with its notes and drum hits; the context the panel gets. */
PartSoundsPanel::Context makePartSoundsContext (Analysis& a)
{
    SoundIndexer::Options helper;
    helper.helper = juce::File (SPINUS_PLUGIN_SCANNER);
    const auto synth = partTestSynth();

    // The sound index: the test synth's presets and a kick, a snare and two hats.
    const auto samples = a.t.root.getChildFile ("Samples");
    writeMono (samples.getChildFile ("Kicks/Kick 1.wav"), drumSound ("kick"));
    writeMono (samples.getChildFile ("Snares/Snare 1.wav"), drumSound ("snare"));
    writeMono (samples.getChildFile ("Hats/Hat 1.wav"), drumSound ("hat"));
    writeMono (samples.getChildFile ("Hats/Hat 2.wav"), drumSound ("hat"));
    const auto indexFolder = a.t.root.getChildFile ("sounds");
    SoundIndex index (indexFolder);
    SoundIndexer::update (index, helper, { synth }, { samples }, {}, {});
    juce::String dark;
    for (const auto& s : index.instruments.at (synth.key).sounds)
        if (s["name"].toString() == "Dark Square")
            dark = s["id"].toString();
    REQUIRE (dark.isNotEmpty());

    // A reference song in the analysis library: its bass played by Dark Square, a chord-less other part, a
    // tune, and drums, with their notes and hits (as Basic Pitch and the drum recogniser keep them).
    std::vector<std::tuple<int, double, double>> bass, other, vocals;
    for (int i = 0; i < 24; ++i)
    {
        bass.emplace_back (i % 4 == 2 ? 43 : 36, 0.5 + i * 0.5, 0.9 + i * 0.5);
        other.emplace_back (60 + (i % 3) * 4, 0.5 + i * 0.5, 0.8 + i * 0.5);
        vocals.emplace_back (67 + (i % 2) * 2, 0.5 + i * 0.5, 0.95 + i * 0.5);
    }
    const auto made = a.t.root.getChildFile ("made");
    auto render = [&] (const juce::String& part, const juce::String& preset,
                       const std::vector<std::tuple<int, double, double>>& notes)
    {
        juce::Array<juce::var> list;
        for (const auto& [pitch, start, end] : notes)
        {
            auto* o = new juce::DynamicObject();
            o->setProperty ("note", pitch);
            o->setProperty ("start", start);
            o->setProperty ("length", end - start);
            list.add (juce::var (o));
        }
        auto* item = new juce::DynamicObject();
        item->setProperty ("id", part);
        item->setProperty ("preset", preset);
        item->setProperty ("notes", list);
        item->setProperty ("output", made.getChildFile (part + ".wav").getFullPathName());
        juce::String problem;
        parts::renderInHelper (helper, synth, { juce::var (item) }, {}, problem);
        INFO (problem);
        REQUIRE (made.getChildFile (part + ".wav").existsAsFile());
        return made.getChildFile (part + ".wav");
    };
    std::map<juce::String, juce::File> stems { { "bass", render ("bass", dark, bass) },
                                               { "other", render ("other", {}, other) },
                                               { "vocals", render ("vocals", {}, vocals) } };
    juce::AudioBuffer<float> drums (1, 48000 * 14);
    drums.clear();
    juce::Array<juce::var> hits;
    for (int i = 0; i < 48; ++i)
    {
        const auto kind = i % 4 == 0   ? juce::String ("kick")
                          : i % 4 == 2 ? juce::String ("snare")
                                       : juce::String ("closed_hat");
        const auto sound = drumSound (kind == "closed_hat" ? "hat" : kind);
        const auto at = (int)((0.5 + i * 0.25) * 48000);
        drums.addFrom (0, at, sound, 0, 0, juce::jmin (sound.getNumSamples(), drums.getNumSamples() - at));
        auto* h = new juce::DynamicObject();
        h->setProperty ("time", 0.5 + i * 0.25);
        h->setProperty ("kind", kind);
        hits.add (juce::var (h));
    }
    writeMono (made.getChildFile ("drums.wav"), drums);
    stems["drums"] = made.getChildFile ("drums.wav");
    AnalysisLibrary library (a.t.root.getChildFile ("library"));
    const juce::String digest = "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef";
    REQUIRE (library.keepStems (digest, "htdemucs", stems, [] { return false; }).wasOk());
    library.setIn (digest, "Song.wav", "notes", "htdemucs/bass", notesJson (bass));
    library.setIn (digest, "Song.wav", "notes", "htdemucs/other", notesJson (other));
    library.setIn (digest, "Song.wav", "notes", "htdemucs/vocals", notesJson (vocals));
    library.setIn (digest, "Song.wav", "drums", "htdemucs", hits);

    const auto summary = juce::JSON::parse (R"({"kind": "spinus.style-summary", "tempo": {"median": 120.0},
        "keys": [{"name": "C major", "count": 1}], "loudness": {"lufs": -10.0},
        "parts": {"bass": {"songs": 1, "low": 36, "median": 36, "high": 43, "notesPerBar": 8, "voices": 1.0},
                  "other": {"songs": 1, "low": 60, "median": 64, "high": 68, "notesPerBar": 8, "voices": 1.0},
                  "vocals": {"songs": 1, "low": 67, "median": 68, "high": 69, "notesPerBar": 8, "voices": 1.0},
                  "drums": {"songs": 1, "notesPerBar": 16}}})");
    PartSoundsPanel::Context c;
    c.summary = summary;
    c.songs.push_back ({ digest, "Song" });
    c.library = std::move (library);
    c.indexFolder = indexFolder;
    c.workFolder = a.t.root.getChildFile ("work");
    c.helper = std::move (helper);
    c.service = &a.service;
    return c;
}
} // namespace

TEST_CASE ("Track creator: sounds for each part, chosen, heard, tuned, mixed and added in one undo step",
           "[ui][trackcreator][sounds][parts]")
{
    if (ai::AiService::findInstallation().python == juce::File())
        SKIP ("the AI service's Python environment is not set up (uv sync in ai/)");
    Analysis a;
    auto context = makePartSoundsContext (a);
    Session session { a.host.getEngine(), makeDevices (a.host.getEngine()) }; // with the Drum Machine
    PartSoundsPanel panel (session, [context] { return context; });
    panel.setSize (700, 600);

    // Without AI: chosen by the measurements alone, and it says so (for a sketch's parts).
    panel.setTune (false);
    REQUIRE (panel.suggestParts ("sketch"));
    REQUIRE (panel.chooseSounds());
    REQUIRE (waitFor ([&] { return ! panel.isBusy(); }, 120000));
    INFO (panel.getStatusText());
    CHECK (panel.getStatusText().contains ("AI is off"));
    const auto& rows = panel.getRows();
    REQUIRE (rows.size() == 4);
    for (const auto& row : rows)
        CHECK_FALSE (row.choices.empty());
    // The sketch's parts, in its order: drums, bass, chords, lead.
    CHECK (rows[0].part.role == "drums");
    CHECK (rows[1].target.part == "bass");
    CHECK (rows[1].measured >= 10);
    REQUIRE (rows[1].chosen() != nullptr);
    for (const auto& c : rows[1].choices)
        UNSCOPED_INFO (c.title() << " " << c.distance << ": " << c.reasons());
    CHECK (rows[1].chosen()->name == "Dark Square"); // its own sound, measured back
    CHECK (rows[0].chosen()->kind == parts::Choice::Kind::drumSamples);
    CHECK (rows[0].chosen()->drums.at ("kick").endsWith ("Kick 1.wav"));
    // Every kind of drum source there is can be picked: the sample set, Spinus's Drum Machine.
    CHECK (std::any_of (rows[0].choices.begin(), rows[0].choices.end(),
                        [] (const parts::Choice& c) { return c.source.stockType == "spinus.drum-machine"; }));
    CHECK (panel.describe (1).contains ("attack"));
    CHECK (rows[1].effects.isEmpty());

    // Heard: the chosen sound playing a phrase, and the song's part.
    REQUIRE (panel.listen (1));
    REQUIRE (waitFor ([&] { return ! panel.isBusy(); }, 60000));
    CHECK (panel.getLastPlayed().existsAsFile());
    REQUIRE (panel.listenToSongs (0));
    REQUIRE (waitFor ([&] { return ! panel.isBusy(); }, 60000));
    CHECK (panel.getLastPlayed().getFileName() == "drums-song.wav");

    // With AI on: tuned (in the helper), then effects and levels toward the songs (the CLAP model is not there:
    // listening closer is skipped, saying so).
    a.service.setEnabled (true);
    REQUIRE (a.installEngine());
    panel.setTune (true);
    panel.setTuneTries (30);
    REQUIRE (panel.suggestParts ("sketch"));
    REQUIRE (panel.chooseSounds());
    REQUIRE (waitFor ([&] { return ! panel.isBusy(); }, 240000));
    INFO (panel.getStatusText());
    CHECK (panel.getStatusText().contains ("CLAP model"));
    REQUIRE (rows[1].tuned.has_value());
    CHECK (rows[1].note.contains ("Tuned toward the song"));
    const auto plan = panel.makePlan();
    REQUIRE (plan.parts.size() == 4);
    CHECK_FALSE (plan.master.isEmpty());
    CHECK (plan.master[0]["kind"].toString() == "limiter");
    CHECK (
        std::any_of (plan.parts.begin(), plan.parts.end(), [] (const auto& p) { return std::abs (p.volumeDb) > 0.0; }));

    // Swapped: its tuning and effects are dropped.
    if (rows[2].choices.size() > 1)
    {
        REQUIRE (panel.select (2, 1));
        CHECK (rows[2].effects.isEmpty());
        CHECK_FALSE (rows[2].tuned.has_value());
    }

    // Added as one undo step.
    const auto channels = session.getProject().channels.size();
    const auto steps = session.getHistory().getUndoDescriptions().size();
    REQUIRE (panel.addToProject());
    INFO (panel.getStatusText());
    CHECK (panel.getStatusText().contains ("one undo step"));
    CHECK_FALSE (panel.getStatusText().contains ("Not every sound loaded"));
    CHECK (session.getProject().channels.size() == channels + 4);
    CHECK (session.getHistory().getUndoDescriptions().size() == steps + 1);
    CHECK (session.getHistory().getUndoDescriptions().strings.getLast() == "Track creator: sounds for 4 parts");
    REQUIRE (panel.getAddedChannels().size() == 4);
    const auto* bassChannel = session.getProject().findChannel (panel.getAddedChannels()[1]);
    REQUIRE (bassChannel != nullptr);
    CHECK (bassChannel->name == "Bass (Track creator)");
    CHECK_FALSE (bassChannel->instrument.value().parameters.empty()); // the tuned settings
    REQUIRE (session.getHistory().undo());
    CHECK (session.getProject().channels.size() == channels);
}

TEST_CASE ("Track creator: a written song's parts start at their roles' levels, measured with their sounds",
           "[ui][trackcreator][sounds][parts]")
{
    if (ai::AiService::findInstallation().python == juce::File())
        SKIP ("the AI service's Python environment is not set up (uv sync in ai/)");
    Analysis a;
    auto context = makePartSoundsContext (a);
    Session session { a.host.getEngine(), makeDevices (a.host.getEngine()) };
    PartSoundsPanel panel (session, [context] { return context; });
    a.service.setEnabled (true);
    panel.setTune (false);
    panel.setEffects (false); // no level toward the songs: the starting balance sets them
    panel.setListenCloser (false);
    REQUIRE (panel.suggestParts ("sketch"));
    REQUIRE (panel.chooseSounds());
    REQUIRE (waitFor ([&] { return ! panel.isBusy(); }, 120000));

    SongWriterPanel writer (session,
                            [&]
                            {
                                SongWriterPanel::Context c;
                                c.summary = context.summary;
                                c.service = &a.service;
                                c.workFolder = a.t.root.getChildFile ("song");
                                c.sounds = panel.makePlan();
                                c.indexFolder = context.indexFolder;
                                c.parts = panel.getParts();
                                c.partsFromPage = true;
                                c.helper = context.helper;
                                return c;
                            });
    writer.setSeed (3);
    REQUIRE (writer.write());
    REQUIRE (waitFor ([&] { return ! writer.isBusy(); }, 240000));
    INFO (writer.getStatusText());
    CHECK (writer.getStatusText().contains ("Each part starts at its role's level"));

    // The parts played with the test synth's presets were measured: their faders go in with Apply, the loudest
    // at 0 dB, none turned up.
    const auto proposal = writer.makeProposal();
    REQUIRE (proposal.isObject());
    int set = 0;
    for (const auto& step : *proposal["steps"].getArray())
        if (step["command"].toString() == "insert.set" && step["parameters"].hasProperty ("volumeDb"))
        {
            ++set;
            CHECK ((double)step["parameters"]["volumeDb"] <= 0.0);
        }
    CHECK (set >= 2);
}
#endif

#if defined(SPINUS_PLUGIN_SCANNER) && defined(SPINUS_BROKEN_PLUGINS_DIR)
TEST_CASE ("Track creator sounds for each part screenshot for the manual", "[.screenshot][manual]")
{
    if (ai::AiService::findInstallation().python == juce::File())
        SKIP ("the AI service's Python environment is not set up (uv sync in ai/)");
    Analysis a;
    auto context = makePartSoundsContext (a);
    a.service.setEnabled (true);
    REQUIRE (a.installEngine());
    SpinusLookAndFeel look (Theme::dark());
    PartSoundsPanel panel (a.session, [context] { return context; });
    panel.setLookAndFeel (&look);
    panel.setSize (820, 560);
    panel.setTune (true);
    panel.setTuneTries (30);
    REQUIRE (panel.suggestParts ("sketch"));
    REQUIRE (panel.chooseSounds());
    REQUIRE (waitFor ([&] { return ! panel.isBusy(); }, 240000));
    juce::MessageManager::getInstance()->runDispatchLoopUntil (200);
    const auto file = juce::File (SPINUS_TEST_FILES_DIR)
                          .getParentDirectory()
                          .getChildFile ("docs/user/images/track-creator-sounds.png");
    file.deleteFile();
    juce::FileOutputStream stream (file);
    juce::Image image (juce::Image::RGB, panel.getWidth() + 20, panel.getHeight() + 20, true);
    {
        juce::Graphics g (image);
        g.fillAll (look.findColour (juce::ResizableWindow::backgroundColourId));
        g.drawImageAt (panel.createComponentSnapshot (panel.getLocalBounds()), 10, 10);
    }
    REQUIRE (juce::PNGImageFormat().writeImageToStream (image, stream));
    panel.setLookAndFeel (nullptr);
}
#endif

#if defined(SPINUS_PLUGIN_SCANNER)
TEST_CASE ("Track creator: sounds for the parts of real songs (SPINUS_REALMUSIC_BATCH)", "[.realsounds]")
{
    // A check by hand, not run in CI, after "Track creator on real songs" analyzed the batch (its summary is
    // <batch>.json in SPINUS_REALMUSIC_OUT, its analyses in SPINUS_REALMUSIC_SETTINGS' library). Builds or
    // updates the sound index in SPINUS_REALSOUNDS_INDEX from Spinus's 3x Osc and Drum Machine, Surge XT
    // (SPINUS_SURGE_CLAP) and the sample folder SPINUS_REALSOUNDS_SAMPLES, then chooses, tunes and mixes the
    // sounds for each part with the AI service on. Writes <batch>-sounds.txt. Only reads the songs.
    auto env = [] (const char* name) { return juce::SystemStats::getEnvironmentVariable (name, {}); };
    const juce::File batch (env ("SPINUS_REALMUSIC_BATCH")), out (env ("SPINUS_REALMUSIC_OUT")),
        settings (env ("SPINUS_REALMUSIC_SETTINGS")), indexFolder (env ("SPINUS_REALSOUNDS_INDEX"));
    if (! batch.isDirectory() || ! settings.isDirectory() || indexFolder == juce::File())
        SKIP ("set SPINUS_REALMUSIC_BATCH, _OUT, _SETTINGS and SPINUS_REALSOUNDS_INDEX");
    const auto summary = juce::JSON::parse (out.getChildFile (batch.getFileName() + ".json"));
    REQUIRE (summary.isObject());

    SoundIndexer::Options helper;
    helper.helper = juce::File (SPINUS_PLUGIN_SCANNER);
    std::vector<SoundSource> sources;
    for (const auto* own : { "3x-osc", "drum-machine" })
    {
        SoundSource s;
        s.key = juce::String ("stock-spinus.") + own;
        s.name = juce::String (own) == "3x-osc" ? "3x Osc" : "Drum Machine";
        s.format = "Spinus";
        s.file = juce::String ("spinus:") + own;
        s.stockType = juce::String ("spinus.") + own;
        s.badge = "Spinus";
        s.fingerprint = "real check";
        sources.push_back (s);
    }
    if (const juce::File surge (env ("SPINUS_SURGE_CLAP")); surge.exists())
    {
        SoundSource s;
        s.key = "surge-xt";
        s.name = s.pluginName = "Surge XT";
        s.format = "CLAP";
        s.file = surge.getFullPathName();
        s.stockType = "bundled.surge-xt";
        s.badge = "CLAP";
        s.fingerprint = "real check";
        sources.push_back (s);
    }
    juce::Array<juce::File> folders;
    if (const juce::File samples (env ("SPINUS_REALSOUNDS_SAMPLES")); samples.isDirectory())
        folders.add (samples);
    SoundIndex index (indexFolder);
    index.load();
    const auto started = juce::Time::getMillisecondCounterHiRes();
    const auto updated = SoundIndexer::update (index, helper, sources, folders, {}, {});
    juce::StringArray lines;
    lines.add ("Sound index: " + juce::String (index.summarize().presets) + " presets, " +
               juce::String (index.summarize().samples) + " samples (" + juce::String (updated.soundsMeasured) +
               " sounds and " + juce::String (updated.samplesMeasured) + " samples measured now, " +
               juce::String ((juce::Time::getMillisecondCounterHiRes() - started) / 1000.0, 0) +
               " s); roles learnt from " + juce::String (index.roleExamples) + " named presets");

    EngineHost host { { .openAudioDevice = false } };
    Session session (host.getEngine(), makeDevices (host.getEngine())); // Spinus's own and the built Surge XT
    ai::AiService service (settings);
    service.setEnabled (true);
    const auto library = AnalysisLibrary::inAiFolder (service.getFolder());
    if (env ("SPINUS_REALSOUNDS_CLAP") == "1")
    {
        // Closest preset's CLAP model, downloaded once into the models folder of the HOME this runs with.
        auto alive = std::make_shared<bool> (true);
        bool done = false;
        juce::String error;
        ai::runJob (service, "ai.v1.stems.download", juce::JSON::parse (R"({"model": "clap_music"})"), alive, {},
                    [&] (const juce::var&, const juce::String& e)
                    {
                        error = e;
                        done = true;
                    });
        REQUIRE (waitFor ([&] { return done; }, 3600000));
        INFO (error);
        CHECK (error.isEmpty());
    }
    PartSoundsPanel::Context context;
    context.summary = summary;
    for (const auto& entry : juce::RangedDirectoryIterator (batch, true, "*.mp3;*.flac;*.wav", juce::File::findFiles))
        context.songs.push_back ({ contentDigest (entry.getFile()), entry.getFile().getFileNameWithoutExtension() });
    context.library = library;
    context.indexFolder = indexFolder;
    context.workFolder = out.getChildFile (batch.getFileName() + "-work");
    context.helper = helper;
    context.service = &service;
    PartSoundsPanel panel (session, [context] { return context; });
    panel.setTune (env ("SPINUS_REALSOUNDS_TUNE") != "0");
    panel.setTuneTries (
        env ("SPINUS_REALSOUNDS_TRIES").getIntValue() > 0 ? env ("SPINUS_REALSOUNDS_TRIES").getIntValue() : 300);
    const auto chose = juce::Time::getMillisecondCounterHiRes();
    REQUIRE (panel.suggestParts ("sketch"));
    REQUIRE (panel.chooseSounds());
    REQUIRE (waitFor ([&] { return ! panel.isBusy(); }, 4 * 3600000));
    lines.add ("Batch " + batch.getFileName() + ": " + juce::String (context.songs.size()) + " songs, " +
               juce::String ((juce::Time::getMillisecondCounterHiRes() - chose) / 1000.0, 0) + " s");
    lines.add (panel.getStatusText());
    for (int i = 0; i < (int)panel.getRows().size(); ++i)
    {
        const auto& row = panel.getRows()[(size_t)i];
        lines.add ({});
        lines.add (panel.describe (i));
        lines.add ("  reference song: " + row.songName + ", excerpt at " + juce::String (row.excerpt.start, 1) + " s");
        for (size_t k = 0; k < row.choices.size(); ++k)
        {
            const auto& c = row.choices[k];
            lines.add ("  " + juce::String ((int)k + 1) + ". " + c.title() + " | role " + c.role + " (" + c.roleFrom +
                       ") | distance " + juce::String (c.distance, 2) +
                       (c.clap > -2.0 ? " | CLAP " + juce::String (c.clap, 3) : juce::String()) + " | " + c.reasons());
        }
        for (const auto& e : row.effects)
            lines.add ("  effect: " + e["title"].toString() + ": " + e["reason"].toString());
        if (std::abs (row.volumeDb) > 0.0)
            lines.add ("  fader " + juce::String (row.volumeDb, 1) + " dB");
    }
    for (const auto& m : panel.makePlan().master)
        lines.add ("master: " + m["title"].toString() + ": " + m["reason"].toString());
    REQUIRE (panel.addToProject());
    lines.add ({});
    lines.add (panel.getStatusText());
    out.getChildFile (batch.getFileName() + "-sounds.txt").replaceWithText (lines.joinIntoString ("\n") + "\n");
}
#endif

#if defined(SPINUS_PLUGIN_SCANNER)
TEST_CASE ("Track creator: a new song in the style of real songs (SPINUS_REALMUSIC_BATCH)", "[.realsong]")
{
    // A check by hand, not run in CI, after "Track creator on real songs" analyzed the batch and the sound index
    // was built (as for "[.realsounds]"). Chooses the sounds for each part and adds them, writes a song in the
    // style (rules only, seed SPINUS_REALSONG_SEED, default 1), applies it, exports it to <batch>-unmixed.flac,
    // runs the automixer toward the first song (rules only) and exports <batch>.flac, into SPINUS_REALSONG_OUT,
    // with the song (<batch>-song.json) and what the panel says about it (<batch>-song.txt). Never plays a sound
    // out loud; only reads the songs.
    auto env = [] (const char* name) { return juce::SystemStats::getEnvironmentVariable (name, {}); };
    const juce::File batch (env ("SPINUS_REALMUSIC_BATCH")), out (env ("SPINUS_REALMUSIC_OUT")),
        settings (env ("SPINUS_REALMUSIC_SETTINGS")), indexFolder (env ("SPINUS_REALSOUNDS_INDEX")),
        songOut (env ("SPINUS_REALSONG_OUT"));
    if (! batch.isDirectory() || ! settings.isDirectory() || indexFolder == juce::File() || songOut == juce::File())
        SKIP ("set SPINUS_REALMUSIC_BATCH, _OUT, _SETTINGS, SPINUS_REALSOUNDS_INDEX and SPINUS_REALSONG_OUT");
    const auto summary = juce::JSON::parse (out.getChildFile (batch.getFileName() + ".json"));
    REQUIRE (summary.isObject());
    songOut.createDirectory();
    const auto name = batch.getFileName();
    juce::StringArray log;
    auto note = [&] (const juce::String& line)
    {
        log.add (line);
        songOut.getChildFile (name + "-run.log").replaceWithText (log.joinIntoString ("\n") + "\n");
    };

    SoundIndexer::Options helper;
    helper.helper = juce::File (SPINUS_PLUGIN_SCANNER);
    std::vector<SoundSource> sources;
    for (const auto* own : { "3x-osc", "drum-machine" })
    {
        SoundSource s;
        s.key = juce::String ("stock-spinus.") + own;
        s.name = juce::String (own) == "3x-osc" ? "3x Osc" : "Drum Machine";
        s.format = "Spinus";
        s.file = juce::String ("spinus:") + own;
        s.stockType = juce::String ("spinus.") + own;
        s.badge = "Spinus";
        s.fingerprint = "real check";
        sources.push_back (s);
    }
    if (const juce::File surge (env ("SPINUS_SURGE_CLAP")); surge.exists())
    {
        SoundSource s;
        s.key = "surge-xt";
        s.name = s.pluginName = "Surge XT";
        s.format = "CLAP";
        s.file = surge.getFullPathName();
        s.stockType = "bundled.surge-xt";
        s.badge = "CLAP";
        s.fingerprint = "real check";
        sources.push_back (s);
    }
    juce::Array<juce::File> folders;
    if (const juce::File samples (env ("SPINUS_REALSOUNDS_SAMPLES")); samples.isDirectory())
        folders.add (samples);
    SoundIndex index (indexFolder);
    index.load();
    SoundIndexer::update (index, helper, sources, folders, {}, {});
    note ("Sound index: " + juce::String (index.summarize().presets) + " presets, " +
          juce::String (index.summarize().samples) + " samples");

    EngineHost host { { .openAudioDevice = false } };
    Session session (host.getEngine(), makeDevices (host.getEngine()));
    ai::AiService service (settings);
    service.setEnabled (true);
    PartSoundsPanel::Context context;
    context.summary = summary;
    juce::Array<juce::File> songs;
    for (const auto& entry : juce::RangedDirectoryIterator (batch, true, "*.mp3;*.flac;*.wav", juce::File::findFiles))
    {
        songs.add (entry.getFile());
        context.songs.push_back ({ contentDigest (entry.getFile()), entry.getFile().getFileNameWithoutExtension() });
    }
    songs.sort();
    context.library = AnalysisLibrary::inAiFolder (service.getFolder());
    context.indexFolder = indexFolder;
    context.workFolder = songOut.getChildFile (name + "-work");
    context.helper = helper;
    context.service = &service;
    PartSoundsPanel sounds (session, [context] { return context; });
    sounds.setTune (env ("SPINUS_REALSOUNDS_TUNE") != "0");
    sounds.setTuneTries (
        env ("SPINUS_REALSOUNDS_TRIES").getIntValue() > 0 ? env ("SPINUS_REALSOUNDS_TRIES").getIntValue() : 300);
    REQUIRE (sounds.chooseSounds());
    REQUIRE (waitFor ([&] { return ! sounds.isBusy(); }, 4 * 3600000));
    note (sounds.getStatusText());
    for (int i = 0; i < (int)sounds.getRows().size(); ++i)
        note (sounds.describe (i).upToFirstOccurrenceOf ("\n", false, false));
    REQUIRE (sounds.addToProject());
    note (sounds.getStatusText());

    SongWriterPanel writer (session,
                            [&]
                            {
                                SongWriterPanel::Context c;
                                c.summary = summary;
                                c.service = &service;
                                c.workFolder = songOut.getChildFile (name + "-work");
                                c.songs = songs;
                                c.sounds = sounds.makePlan();
                                return c;
                            });
    writer.setSeed (env ("SPINUS_REALSONG_SEED").isNotEmpty() ? env ("SPINUS_REALSONG_SEED").getIntValue() : 1);
    REQUIRE (writer.write());
    REQUIRE (waitFor ([&] { return ! writer.isBusy(); }, 600000));
    INFO (writer.getStatusText());
    REQUIRE (writer.getSong().isObject());
    REQUIRE (writer.apply());
    note (writer.getStatusText());
    songOut.getChildFile (name + "-song.json").replaceWithText (juce::JSON::toString (writer.getSong()));
    songOut.getChildFile (name + "-song.txt").replaceWithText (writer.getText() + "\n");

    auto exportTo = [&] (const juce::File& file)
    {
        engine::ExportSettings exportSettings;
        exportSettings.format = engine::ExportSettings::Format::flac;
        std::optional<engine::ExportJob::Result> result;
        auto job =
            session.createExportJob (file, exportSettings, [&] (const engine::ExportJob::Result& r) { result = r; });
        job->start();
        REQUIRE (waitFor ([&] { return result.has_value(); }, 3600000));
        INFO (result->error);
        CHECK (result->ok);
        note ("Exported " + file.getFullPathName());
    };
    exportTo (songOut.getChildFile (name + "-unmixed.flac"));

    // Then mixed: the automixer toward the first reference song (rules only: no AI connection here).
    Automixer automixer (session, &service);
    if (! songs.isEmpty())
        automixer.setReference (songs.getFirst());
    REQUIRE (automixer.analyze (Automixer::Target::club));
    REQUIRE (waitFor ([&] { return ! automixer.isBusy(); }, 3600000));
    note ("Automixer: " + automixer.getStatusText() + " " + automixer.getNote());
    for (const auto& item : automixer.getItems())
        note ("  " + item.json["title"].toString() + ": " + item.json["reason"].toString());
    if (! automixer.getItems().empty())
        CHECK (automixer.apply());
    exportTo (songOut.getChildFile (name + ".flac"));
}
#endif

#if defined(SPINUS_PLUGIN_SCANNER)
TEST_CASE ("Track creator: Save this sound keeps an instrument's sound as the user set it, measured, chosen, added "
           "and remembered with the parts list",
           "[ui][trackcreator][sounds][serial]")
{
    TempFolder t;
    EngineHost host { { .openAudioDevice = false } };
    auto devices = std::make_unique<engine::DefaultDeviceFactory>();
    engine::registerBundledDevices (*devices, host.getEngine(), {});
    Session session { host.getEngine(), std::move (devices) };
    SoundSource osc;
    osc.key = "stock-spinus.3x-osc";
    osc.name = "3x Osc";
    osc.format = "Spinus";
    osc.file = "spinus:3x-osc";
    osc.stockType = "spinus.3x-osc";
    osc.badge = "Spinus";
    osc.fingerprint = "Spinus test";
    PartSoundsPanel::Context context;
    context.indexFolder = t.root.getChildFile ("sounds");
    context.workFolder = t.root.getChildFile ("work");
    context.helper.helper = juce::File (SPINUS_PLUGIN_SCANNER);
    context.sources = { osc };
    PartSoundsPanel panel (session, [&] { return context; });
    int changes = 0;
    panel.onChanged = [&] { ++changes; };
    panel.setParts ({ { "bass", "Bass", "bass" } });
    CHECK (changes > 0);

    // Without an instrument for the part, there is nothing to open: the button is off and says why.
    CHECK (panel.whySaveSoundIsOff (0).contains ("Other sound"));
    CHECK_FALSE (panel.saveSound (0));
    CHECK (panel.getStatusText().contains ("Other sound"));
    CHECK (SaveSoundWindow::getNumOpen() == 0);
    // Nor with a sample: not an instrument plugin's own sound.
    parts::Choice sample;
    sample.kind = parts::Choice::Kind::sample;
    sample.name = "808.wav";
    sample.file = "/nowhere/808.wav";
    REQUIRE (panel.pickSound (0, sample));
    CHECK (panel.whySaveSoundIsOff (0).contains ("plays samples"));
    CHECK_FALSE (panel.saveSound (0));

    // The part plays 3x Osc: its window opens outside the project, the user sets it up and saves.
    parts::Choice start;
    start.kind = parts::Choice::Kind::preset;
    start.instrument = osc.key;
    start.source = osc;
    start.name = "Default sound";
    REQUIRE (panel.pickSound (0, start));
    CHECK (panel.whySaveSoundIsOff (0).isEmpty()); // an instrument not measured yet is fine
    const auto channelsBefore = session.getProject().channels.size();
    const bool opened = panel.saveSound (0);
    INFO (panel.getStatusText());
    REQUIRE (opened);
    REQUIRE (SaveSoundWindow::getNumOpen() == 1);
    CHECK (session.getProject().channels.size() == channelsBefore); // the project does not change
    // Live through the sound card while open; Play plays the part's phrase on it, heard before saving.
    CHECK (session.getSamplePreview().getLive() != nullptr);
    CHECK (SaveSoundWindow::mixLastOpened (0.5) < 1.0e-4f); // nothing played yet
    CHECK (SaveSoundWindow::playLastOpened());
    CHECK (SaveSoundWindow::mixLastOpened (3.0) > 0.01f);
    // Keys...: Learn this instrument, for one whose low keys switch what it plays. Once saved, Play keeps to the keys
    // that play, and so does the rest of the Track creator (kept beside the index for this instrument).
    panel.learnInstrument (osc.key, osc, {}, {},
                           [] (std::optional<PlayableKeys> keys) { SaveSoundWindow::setNotesLastOpened (keys); });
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
    CHECK (learn->describeKey (36).startsWith ("C3 (MIDI 36): a switch key, palm mute (set by you)"));
    learn->save();
    REQUIRE (waitFor ([] { return LearnInstrumentWindow::getNumOpen() == 0; }, 5000));
    for (const auto note : SaveSoundWindow::playedNotesLastOpened())
    {
        CHECK (note >= 60);
        CHECK (note <= 84);
    }
    {
        InstrumentProfiles kept (context.indexFolder);
        kept.load();
        CHECK (kept.playable (osc.key) == std::optional<PlayableKeys> (PlayableKeys::between (60, 84)));
    }
    CHECK (parts::playableFor (start, context.indexFolder).has_value());
    CHECK (panel.getStatusText().contains ("plays C5 to C7 now"));
    REQUIRE (SaveSoundWindow::saveLastOpened ("Deep Bass"));
    REQUIRE (waitFor (
        [&]
        {
            const auto& rows = panel.getRows();
            return ! panel.isBusy() && rows[0].picked && SavedSounds::isSaved (rows[0].picked->preset);
        },
        120000));
    juce::MessageManager::getInstance()->runDispatchLoopUntil (100);
    CHECK (SaveSoundWindow::getNumOpen() == 0);
    CHECK (session.getSamplePreview().getLive() == nullptr); // off the sound card with its window
    const auto picked = panel.getRows()[0].picked.value_or (parts::Choice {});
    INFO (panel.getStatusText());
    CHECK (picked.name == "Deep Bass");
    CHECK (picked.state.existsAsFile());
    CHECK (picked.reasons().contains ("your saved sound"));
    CHECK_FALSE (picked.reasons().contains ("not measured"));
    CHECK (panel.getStatusText().contains ("Saved Deep Bass"));

    // Listen plays the saved sound (its state, in the helper).
    REQUIRE (panel.listen (0));
    REQUIRE (waitFor ([&] { return ! panel.isBusy(); }, 120000));
    INFO (panel.getStatusText());
    CHECK (panel.getStatusText().startsWith ("Playing 3x Osc: Deep Bass"));

    // Measured in the helper as a preset of 3x Osc, in its own category.
    SoundIndex index (context.indexFolder);
    index.load();
    const juce::var* measured = nullptr;
    for (const auto& s : index.instruments.at (osc.key).sounds)
        if (s["id"].toString() == picked.preset)
            measured = &s;
    REQUIRE (measured != nullptr);
    CHECK ((*measured)["category"].toString() == SavedSounds::category);
    CHECK_FALSE ((bool)(*measured)["silent"]);

    // Several sounds from one window: Save and keep open for each, then Close keeps them all; the first is chosen.
    REQUIRE (panel.pickSound (0, start));
    REQUIRE (panel.saveSound (0));
    REQUIRE (SaveSoundWindow::keepLastOpened ("Clean"));
    REQUIRE (SaveSoundWindow::keepLastOpened ("Crunch"));
    CHECK (SaveSoundWindow::getNumOpen() == 1); // still open for the next one
    SaveSoundWindow::closeLastOpened();
    REQUIRE (waitFor (
        [&]
        {
            const auto& rows = panel.getRows();
            return ! panel.isBusy() && rows[0].picked && rows[0].picked->name == "Clean";
        },
        120000));
    INFO (panel.getStatusText());
    CHECK (panel.getStatusText().contains ("Saved Clean, Crunch and chose Clean"));
    {
        SavedSounds all (context.indexFolder);
        all.load();
        juce::StringArray names;
        for (const auto& sound : all.all())
            names.add (sound.name);
        CHECK (names.contains ("Deep Bass"));
        CHECK (names.contains ("Clean"));
        CHECK (names.contains ("Crunch"));
    }
    REQUIRE (panel.pickSound (0, picked));

    // Other sound... lists it first, under Your saved sounds.
    juce::PopupMenu menu;
    panel.fillInstrumentMenu (menu, [] (const parts::Choice&) {});
    juce::PopupMenu::MenuItemIterator item (menu);
    REQUIRE (item.next());
    CHECK (item.getItem().text == SavedSounds::category);

    // Added to the project (one undo step): the channel's 3x Osc plays the saved state.
    panel.setEffects (false);
    panel.setListenCloser (false);
    REQUIRE (panel.addToProject());
    CHECK_FALSE (panel.getStatusText().contains ("Not every sound loaded"));
    REQUIRE (panel.getAddedChannels().size() == 1);
    const auto* channel = session.getProject().findChannel (panel.getAddedChannels()[0]);
    REQUIRE (channel != nullptr);
    REQUIRE (channel->instrument);
    const auto device = channel->instrument.value_or (model::Device {});
    auto* plugin = dynamic_cast<tracktion::ExternalPlugin*> (session.getAdapter().getDevicePlugin (device.id));
    REQUIRE (plugin != nullptr);
    auto* instance = plugin->getAudioPluginInstance();
    REQUIRE (instance != nullptr);
    juce::MemoryBlock saved;
    REQUIRE (picked.state.loadFileAsData (saved));
    auto reference = dsp::SpinusPluginFormat::create ("spinus:3x-osc");
    REQUIRE (reference != nullptr);
    reference->setStateInformation (saved.getData(), (int)saved.getSize());
    const auto& theirs = reference->getParameters();
    const auto& ours = instance->getParameters();
    REQUIRE (theirs.size() == ours.size());
    for (int i = 0; i < ours.size(); ++i)
        CHECK (std::abs (ours[i]->getValue() - theirs[i]->getValue()) < 1.0e-4f);

    // Remembered: the parts list and its sounds come back in a new panel.
    const auto remembered = panel.getRemembered();
    PartSoundsPanel next (session, [&] { return context; });
    next.restore (juce::JSON::parse (juce::JSON::toString (remembered)));
    REQUIRE (next.getRows().size() == 1);
    CHECK (next.getRows()[0].part.name == "Bass");
    CHECK (next.getRows()[0].part.role == "bass");
    REQUIRE (next.getRows()[0].picked);
    const auto restored = next.getRows()[0].picked.value_or (parts::Choice {});
    CHECK (restored.preset == picked.preset);
    CHECK (restored.state == picked.state);
    CHECK (next.getRows()[0].chosen() != nullptr);
    next.restore ({}); // nothing remembered: nothing changes
    CHECK (next.getRows().size() == 1);

    // Deleting the sound index keeps saved sounds, unless the user says they go too.
    AnalysisLibraryView view (AnalysisLibrary (t.root.getChildFile ("library")), context.indexFolder);
    CHECK (view.deleteSoundIndex());
    SavedSounds kept (context.indexFolder);
    kept.load();
    CHECK (kept.all().size() == 3); // Deep Bass, Clean and Crunch
    CHECK (view.deleteSoundIndex (true));
    kept.load();
    CHECK (kept.all().empty());
}
#endif

TEST_CASE ("Track creator Save this sound screenshot for the manual", "[.screenshot][manual]")
{
    EngineHost host { { .openAudioDevice = false } };
    auto devices = std::make_unique<engine::DefaultDeviceFactory>();
    engine::registerBundledDevices (*devices, host.getEngine(), {});
    Session session { host.getEngine(), std::move (devices) };
    SpinusLookAndFeel look (Theme::dark());
    juce::LookAndFeel::setDefaultLookAndFeel (&look);
    parts::Choice start;
    start.kind = parts::Choice::Kind::preset;
    start.source.key = "stock-spinus.3x-osc";
    start.source.name = "3x Osc";
    start.source.format = "Spinus";
    start.source.file = "spinus:3x-osc";
    start.source.stockType = "spinus.3x-osc";
    juce::String problem;
    SaveSoundWindow::Notes notes;
    notes.playable = PlayableKeys::between (40, 76);
    notes.learn = [] (const std::function<void (std::optional<PlayableKeys>)>&) {};
    const auto opened =
        SaveSoundWindow::open (session, start, "Bass (3x Osc)", {}, std::move (notes), nullptr, {}, problem);
    REQUIRE (opened);
    juce::MessageManager::getInstance()->runDispatchLoopUntil (500);
    SaveSoundWindow* window = nullptr;
    for (int i = 0; i < juce::Desktop::getInstance().getNumComponents(); ++i)
        if (auto* w = dynamic_cast<SaveSoundWindow*> (juce::Desktop::getInstance().getComponent (i)))
            window = w;
    REQUIRE (window != nullptr);
    auto* content = window->getContentComponent();
    REQUIRE (content != nullptr);
    const auto file = juce::File (SPINUS_TEST_FILES_DIR)
                          .getParentDirectory()
                          .getChildFile ("docs/user/images/track-creator-save-sound.png");
    file.deleteFile();
    juce::FileOutputStream stream (file);
    const auto image = content->createComponentSnapshot (content->getLocalBounds());
    REQUIRE (juce::PNGImageFormat().writeImageToStream (image, stream));
    SaveSoundWindow::closeAll();
    juce::LookAndFeel::setDefaultLookAndFeel (nullptr);
}

TEST_CASE ("Learn this instrument: modes, keys marked by job, forgotten", "[ui][trackcreator]")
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

TEST_CASE ("Learn this instrument: a profile exported and imported as a proposal", "[ui][trackcreator]")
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

TEST_CASE ("Learn this instrument: notes on how to play, typed, saved and imported", "[ui][trackcreator]")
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
