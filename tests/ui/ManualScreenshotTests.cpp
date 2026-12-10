#include <catch2/catch_test_macros.hpp>

#include "engine/BundledDevices.h"
#include "engine/EngineHost.h"
#include "plugins/PluginCatalog.h"
#include "project/ProjectFiles.h"
#include "session/DemoSong.h"
#include "session/ProjectDocument.h"
#include "ui/AnalysisLibraryView.h"
#include "ui/Browser.h"
#include "../model/ExampleProject.h"
#include "commands/CommandRegistry.h"
#include "ui/ChannelRack.h"
#include "ui/CheckpointCompare.h"
#include "ui/MainView.h"
#include "ui/Manual.h"
#include "ui/ManualDemo.h"
#include "ui/PianoRoll.h"
#include "ui/Playlist.h"

using namespace spinus;
using namespace spinus::ui;

namespace
{
juce::File bundledPlugins()
{
#if defined(SPINUS_PLUGINS_DIR)
    return juce::File (SPINUS_PLUGINS_DIR);
#else
    return {};
#endif
}

std::unique_ptr<engine::DeviceFactory> makeDevices (tracktion::Engine& engine)
{
    auto devices = std::make_unique<engine::DefaultDeviceFactory>();
    engine::registerBundledDevices (*devices, engine, { bundledPlugins() });
    return devices;
}

void write (const juce::Image& image, const juce::String& name)
{
    const auto file = juce::File (SPINUS_TEST_FILES_DIR).getParentDirectory().getChildFile ("docs/user/images/" + name);
    file.deleteFile();
    juce::FileOutputStream stream (file);
    REQUIRE (juce::PNGImageFormat().writeImageToStream (image, stream));
}

/** A panel with its title bar, as it sits in the workspace. */
juce::Image snapshotPanel (MainView& view, const juce::String& id)
{
    view.getWorkspace().showPanel (id);
    juce::MessageManager::getInstance()->runDispatchLoopUntil (200);
    auto* panel = view.getWorkspace().getPanel (id);
    REQUIRE (panel != nullptr);
    auto* frame = panel->getParentComponent();
    REQUIRE (frame != nullptr);
    return view.createComponentSnapshot (view.getLocalArea (frame, frame->getLocalBounds()), true, 1.0f);
}

/** Scrolls the component's horizontal scroll bar to `start` (in the bar's own units). */
void scrollTo (juce::Component& c, double start)
{
    for (auto* child : c.getChildren())
        if (auto* bar = dynamic_cast<juce::ScrollBar*> (child); bar != nullptr && ! bar->isVertical())
            bar->setCurrentRangeStart (start, juce::sendNotificationSync);
}

/** The id of the channel or pattern with this name. */
template <typename Items> auto idOf (const Items& items, const juce::String& name)
{
    for (const auto& item : items)
        if (item.name == name)
            return item.id;
    FAIL ("no " << name);
    return items.front().id;
}
} // namespace

TEST_CASE ("Main window and panel screenshots for the manual", "[.screenshot][manual]")
{
    // The demo song (Browser › Projects), as a user sees it: its copy opened with the free plugins
    // it uses (Surge XT, Surge XT Effects, Dragonfly) from the build's plugins folder.
    const auto root = juce::File::getSpecialLocation (juce::File::tempDirectory)
                          .getChildFile ("spinus-manual-shots-" + juce::Uuid().toString());
    const auto shipped = juce::File (SPINUS_TEST_FILES_DIR).getSiblingFile ("demo").getChildFile (demo::demoSongName);
    const auto copy = demo::copyDemo (shipped, root.getChildFile ("Music"));
    REQUIRE (copy.result.wasOk());
    {
        EngineHost host { { .openAudioDevice = false } };
        Session session (host.getEngine(), makeDevices (host.getEngine()));
        session.getDeviceList().setBundledFolders ({ bundledPlugins() });
        ProjectDocument document (session, root.getChildFile ("settings"));
        MainView view (session, &document);
        juce::StringArray questions;
        view.setMessageBoxHandler ([&] (const juce::MessageBoxOptions& options, const std::function<void (int)>&)
                                   { questions.add (options.getTitle()); });
        view.setSize (1280, 800);
        REQUIRE (view.openProjectFile (copy.projectFile));
        juce::MessageManager::getInstance()->runDispatchLoopUntil (2000);
        INFO (questions.joinIntoString ("; "));
        REQUIRE (questions.isEmpty());

        // The lead's melody in the Piano Roll, the lead channels in the Channel Rack, the first drop on the
        // Playlist.
        const auto& project = session.getProject();
        session.setCurrentPattern (idOf (project.patterns, "Lead B"));
        session.setSelectedChannel (idOf (project.channels, "Lead (Surge XT)"));
        auto& workspace = view.getWorkspace();
        REQUIRE (view.useLayout ("Compose"));
        juce::MessageManager::getInstance()->runDispatchLoopUntil (300);
        auto* rack = dynamic_cast<ChannelRack*> (workspace.getPanel ("channelRack"));
        auto* roll = dynamic_cast<PianoRoll*> (workspace.getPanel ("pianoRoll"));
        auto* playlist = dynamic_cast<Playlist*> (workspace.getPanel ("playlist"));
        REQUIRE (rack != nullptr);
        REQUIRE (roll != nullptr);
        REQUIRE (playlist != nullptr);
        rack->showGroup ("Leads");
        roll->handleUpdateNowIfNeeded();
        roll->scrollToPitch (78);
        scrollTo (*playlist, 32.0 * 3840.0);

        view.getCommandManager().commandStatusChanged();
        juce::MessageManager::getInstance()->runDispatchLoopUntil (500);
        write (view.createComponentSnapshot (view.getLocalBounds(), true, 1.0f), "main-window.png");

        write (snapshotPanel (view, "channelRack"), "channel-rack.png");
        write (snapshotPanel (view, "pianoRoll"), "piano-roll.png");
        REQUIRE (view.useLayout ("Arrange")); // the Playlist over the whole workspace
        juce::MessageManager::getInstance()->runDispatchLoopUntil (300);
        playlist->zoom (1.0 / 3.5, 0.0f); // the song's first half: intro, verse, build and drop
        scrollTo (*playlist, 0.0);
        write (snapshotPanel (view, "playlist"), "playlist.png");
    }
    root.deleteRecursively();
}

TEST_CASE ("Browser projects and Manual screenshots for the manual", "[.screenshot][manual]")
{
    const auto root = juce::File::getSpecialLocation (juce::File::tempDirectory)
                          .getChildFile ("spinus-projects-shot-" + juce::Uuid().toString());
    {
        EngineHost host { { .openAudioDevice = false } };
        Session session (host.getEngine(), makeDevices (host.getEngine()));
        SpinusLookAndFeel lf { Theme::dark() };

        // Projects: the demo songs and a folder of projects.
        Browser browser (session);
        browser.setLookAndFeel (&lf);
        browser.setSize (300, 560);
        browser.setDemos (demo::listDemos (juce::File (SPINUS_TEST_FILES_DIR).getSiblingFile ("demo")));
        browser.setProjectsFile (root.getChildFile ("settings/projects.json"));
        const auto library = root.getChildFile ("Beats");
        for (auto name : { "2025/Summer Groove", "2025/Club Edit", "2026/Lo-fi Sketch", "Synthwave Demo" })
            REQUIRE (project::saveProject (library.getChildFile (name), {}).wasOk());
        REQUIRE (browser.addProjectFolder (library));
        browser.getProjects().waitForScan();
        browser.toggleProjectFolder (library.getChildFile ("2025"));
        browser.toggleOpen ("samples");
        juce::MessageManager::getInstance()->runDispatchLoopUntil (100);
        write (browser.createComponentSnapshot (browser.getLocalBounds(), true, 1.0f), "browser-projects.png");
        browser.setLookAndFeel (nullptr);

        // The manual, searched.
        ManualWindow manual (juce::File (SPINUS_TEST_FILES_DIR).getSiblingFile ("docs/user"));
        manual.setLookAndFeel (&lf);
        manual.setSize (1060, 700);
        manual.setSearchText ("freeze");
        manual.openResult (0);
        juce::MessageManager::getInstance()->runDispatchLoopUntil (100);
        write (manual.createComponentSnapshot (manual.getLocalBounds(), true, 1.0f), "manual.png");
        manual.setLookAndFeel (nullptr);
    }
    root.deleteRecursively();
}

TEST_CASE ("Browser problem plugins screenshot for the manual", "[.screenshot][manual]")
{
    const auto root = juce::File::getSpecialLocation (juce::File::tempDirectory)
                          .getChildFile ("spinus-problems-shot-" + juce::Uuid().toString());
    {
        EngineHost host { { .openAudioDevice = false } };
        Session session (host.getEngine(), makeDevices (host.getEngine()));
        SpinusLookAndFeel lf { Theme::dark() };

        // Three plugins that did not load, for the three common reasons.
        plugins::PluginCatalog catalog (root.getChildFile ("settings"), root);
        const auto home = juce::File ("/home/you");
        catalog.getProblems().add (
            { "CLAP",
              home.getChildFile (".clap/Big Guitar.clap").getFullPathName(),
              "does not load: /usr/lib/x86_64-linux-gnu/libc.so.6: version `GLIBC_2.43' not found",
              {} });
        catalog.getProblems().add (
            { "VST3",
              home.getChildFile (".vst3/Tape Echo.vst3").getFullPathName(),
              "does not load: libfftw3f.so.3: cannot open shared object file: No such file or directory",
              {} });
        catalog.getProblems().add (
            { "LV2", home.getChildFile (".lv2/Old Synth.lv2").getFullPathName(), "crashed while loading", {} });
        session.getDeviceList().setCatalog (&catalog);

        Browser browser (session);
        browser.setLookAndFeel (&lf);
        browser.setSize (560, 330);
        for (auto key : { "projects", "samples", "instruments", "effects", "problems" })
            browser.toggleOpen (key);
        juce::MessageManager::getInstance()->runDispatchLoopUntil (100);
        write (browser.createComponentSnapshot (browser.getLocalBounds(), true, 1.0f), "browser-problem-plugins.png");
        browser.setLookAndFeel (nullptr);
        session.getDeviceList().setCatalog (nullptr);
    }
    root.deleteRecursively();
}

TEST_CASE ("Saved analyses folders screenshot for the manual", "[.screenshot][manual]")
{
    const auto root = juce::File::getSpecialLocation (juce::File::tempDirectory)
                          .getChildFile ("spinus-folders-shot-" + juce::Uuid().toString());
    {
        // Made-up songs, sorted into folders of the user's.
        AnalysisLibrary library (root.getChildFile ("library"));
        const std::pair<const char*, const char*> songs[] = { { "Neon Highway.flac", "Synthwave" },
                                                              { "Midnight Arcade.wav", "Synthwave/Night drives" },
                                                              { "Chrome Skyline.mp3", "Synthwave/Night drives" },
                                                              { "Iron Anvil.flac", "Metal/Power" },
                                                              { "Storm Riders.flac", "Metal/Power" },
                                                              { "Ashen Halls.wav", "Metal/Doom" },
                                                              { "Low Tide.flac", "" },
                                                              { "Paper Lanterns.mp3", "" },
                                                              { "Glass Garden.ogg", "Ambient" } };
        int n = 0;
        for (const auto& [name, folder] : songs)
        {
            const auto digest =
                juce::String::toHexString (++n).paddedLeft ('0', 4) + juce::String::repeatedString ("ab", 30);
            REQUIRE (library.set (digest, name, "key", juce::JSON::parse (R"({"name": "A minor"})")));
            REQUIRE (library.moveSongs ({ AnalysisLibrary::keyOf (digest) }, folder).wasOk());
        }
        REQUIRE (library.createFolder ("Game soundtracks").wasOk());

        SpinusLookAndFeel lf { Theme::dark() };
        AnalysisLibraryView view (library);
        view.setLookAndFeel (&lf);
        view.setSize (820, 470);
        view.showFolder (juce::String ("Synthwave"));
        view.selectSongs ({ AnalysisLibrary::keyOf (juce::String::toHexString (2).paddedLeft ('0', 4) +
                                                    juce::String::repeatedString ("ab", 30)) });
        juce::MessageManager::getInstance()->runDispatchLoopUntil (100);
        write (view.createComponentSnapshot (view.getLocalBounds(), true, 1.0f), "saved-analyses-folders.png");
        view.setLookAndFeel (nullptr);
    }
    root.deleteRecursively();
}

TEST_CASE ("Compare checkpoints screenshot for the manual", "[.screenshot][manual]")
{
    const auto root = juce::File::getSpecialLocation (juce::File::tempDirectory)
                          .getChildFile ("spinus-checkpoints-shot-" + juce::Uuid().toString());
    {
        EngineHost host { { .openAudioDevice = false } };
        Session session (host.getEngine());
        session.getHistory().reset (test::makeExample());
        ProjectDocument document (session, root.getChildFile ("settings"));
        REQUIRE (document.saveAs (root.getChildFile ("Night Drive")).wasOk());
        REQUIRE (document.createCheckpoint ("Mix A").wasOk());

        auto perform = [&] (const char* name, const char* params)
        {
            juce::String error;
            auto command = commands::CommandRegistry::get().create (name, juce::JSON::parse (params), error);
            INFO (name << ": " << error);
            REQUIRE (command != nullptr);
            REQUIRE (session.getHistory().perform (std::move (command)).wasOk());
        };
        perform ("insert.set", R"({"insert": 2, "volumeDb": -2.5})");
        perform ("insert.set", R"({"insert": 4, "volumeDb": 1.5, "pan": -0.2})");
        perform ("insert.set", R"({"insert": 1, "volumeDb": -1.0})");
        perform ("channel.set", R"({"channel": 9, "volumeDb": -6.0})");
        perform ("pattern.add", R"({"length": 3840, "name": "Fill"})");
        REQUIRE (document.createCheckpoint ("Mix B, louder bass").wasOk());

        SpinusLookAndFeel lf { Theme::dark() };
        CheckpointCompare compare (document, {});
        compare.setLookAndFeel (&lf);
        compare.setSize (620, 400);
        juce::MessageManager::getInstance()->runDispatchLoopUntil (100);
        // Listening to the first: rendered (a moment), then it plays.
        compare.listenTo (0);
        for (int i = 0; i < 1200 && ! document.getCheckpointAudio().isPlaying(); ++i)
            juce::MessageManager::getInstance()->runDispatchLoopUntil (50);
        document.getCheckpointAudio().setPositionSeconds (3.0);
        juce::MessageManager::getInstance()->runDispatchLoopUntil (200);
        write (compare.createComponentSnapshot (compare.getLocalBounds(), true, 1.0f), "compare-checkpoints.png");
        compare.setLookAndFeel (nullptr);
    }
    root.deleteRecursively();
}
