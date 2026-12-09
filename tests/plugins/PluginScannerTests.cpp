#include <catch2/catch_test_macros.hpp>

#include "engine/EngineHost.h"
#include "plugins/PluginCatalog.h"
#include "plugins/PluginScanner.h"
#include "plugins/clap/ClapPluginFormat.h"

using namespace spinus::plugins;

namespace
{

PluginScanner scanner (int timeoutMs = 30000)
{
    return PluginScanner ({ juce::File (SPINUS_PLUGIN_SCANNER), timeoutMs });
}

juce::File brokenDir() { return juce::File (SPINUS_BROKEN_PLUGINS_DIR); }

juce::File realClapPlugin()
{
#if defined(SPINUS_PLUGINS_DIR)
    return juce::File (SPINUS_PLUGINS_DIR).getChildFile ("DragonflyRoomReverb.clap");
#else
    return {};
#endif
}

struct TempFolder
{
    TempFolder()
        : root (juce::File::getSpecialLocation (juce::File::tempDirectory)
                    .getChildFile (juce::String ("spinus-scan") + "-" + juce::Uuid().toString()))
    {
        root.createDirectory();
    }
    ~TempFolder() { root.deleteRecursively(); }
    juce::File root;
};

} // namespace

TEST_CASE ("A plugin is scanned in a separate process", "[plugins][scanner]")
{
    if (! realClapPlugin().existsAsFile())
        SKIP ("bundled plugins not built");

    juce::OwnedArray<juce::PluginDescription> found;
    const auto result = scanner().scanFile ("CLAP", realClapPlugin().getFullPathName(), found);
    INFO (result.getErrorMessage());
    REQUIRE (result.wasOk());
    REQUIRE (found.size() == 1);
    CHECK (found[0]->name == "Dragonfly Room Reverb");
    CHECK (found[0]->pluginFormatName == "CLAP");
}

TEST_CASE ("A plugin that crashes or hangs while loading is reported, not fatal", "[plugins][scanner]")
{
    juce::OwnedArray<juce::PluginDescription> found;

    const auto crashed = scanner().scanFile ("CLAP", brokenDir().getChildFile ("crash.clap").getFullPathName(), found);
    CHECK (crashed.getErrorMessage() == "crashed while loading");

    const auto start = juce::Time::getMillisecondCounter();
    const auto hung = scanner (2000).scanFile ("CLAP", brokenDir().getChildFile ("hang.clap").getFullPathName(), found);
    CHECK (hung.getErrorMessage() == "did not finish loading within 2 s");
    CHECK (juce::Time::getMillisecondCounter() - start < 10000);
    CHECK (found.isEmpty());

    CHECK (PluginScanner ({ juce::File ("/nonexistent/scanner"), 1000 })
               .scanFile ("CLAP", "x.clap", found)
               .getErrorMessage()
               .contains ("missing"));
}

TEST_CASE ("A full scan skips unchanged files and known problems; retry rescans", "[plugins][scanner][serial]")
{
    TempFolder temp;
    REQUIRE (brokenDir().getChildFile ("crash.clap").copyFileTo (temp.root.getChildFile ("crash.clap")));
    REQUIRE (brokenDir().getChildFile ("hang.clap").copyFileTo (temp.root.getChildFile ("hang.clap")));
    const bool haveReal = realClapPlugin().existsAsFile();
    if (haveReal)
        REQUIRE (realClapPlugin().copyFileTo (temp.root.getChildFile ("room.clap")));

    juce::AudioPluginFormatManager formats;
    formats.addFormat (std::make_unique<ClapPluginFormat>());
    juce::KnownPluginList known;
    ProblemPlugins problems;
    const std::map<juce::String, juce::FileSearchPath> paths { { "CLAP",
                                                                 juce::FileSearchPath (temp.root.getFullPathName()) } };

    std::vector<int> progress;
    auto first = scanner (2000).scanAll (formats, known, problems, paths,
                                         [&] (const PluginScanner::Progress& p) { progress.push_back (p.done); });
    CHECK (first.scanned == (haveReal ? 3 : 2));
    CHECK (first.newProblems == 2);
    CHECK (first.pluginsFound == (haveReal ? 1 : 0));
    CHECK (known.getNumTypes() == (haveReal ? 1 : 0));
    CHECK (problems.getAll().size() == 2);
    CHECK (problems.contains ("CLAP", temp.root.getChildFile ("hang.clap").getFullPathName()));
    CHECK (progress.back() == first.scanned);

    // Nothing changed: nothing is scanned again.
    auto second = scanner (2000).scanAll (formats, known, problems, paths);
    CHECK (second.scanned == 0);
    CHECK (second.skippedProblems == 2);
    CHECK (second.skippedUnchanged == (haveReal ? 1 : 0));

    // "Retry" on a problem plugin: remove it from the list and scan again (it still crashes).
    const auto crashFile = temp.root.getChildFile ("crash.clap").getFullPathName();
    problems.remove ("CLAP", crashFile);
    auto third = scanner (2000).scanAll (formats, known, problems, paths);
    CHECK (third.scanned == 1);
    CHECK (problems.contains ("CLAP", crashFile));

    // Cancelling stops before scanning anything.
    problems.remove ("CLAP", crashFile);
    std::atomic<bool> cancel { true };
    CHECK (scanner (2000).scanAll (formats, known, problems, paths, {}, &cancel).scanned == 0);
}

TEST_CASE ("The problem list is saved and loaded", "[plugins][scanner]")
{
    ProblemPlugins problems;
    problems.add ({ "VST3", "/a/b.vst3", "crashed while loading", juce::Time (2026, 9, 12, 10, 30) });
    problems.add ({ "CLAP", "/c.clap", "did not finish loading within 60 s", juce::Time (2026, 9, 12, 10, 31) });

    ProblemPlugins loaded;
    loaded.loadFromXml (*problems.toXml());
    REQUIRE (loaded.getAll().size() == 2);
    CHECK (loaded.getAll()[1].reason == "did not finish loading within 60 s");
    CHECK (loaded.contains ("VST3", "/a/b.vst3"));
    CHECK (loaded.getAll()[0].when == problems.getAll()[0].when);
    CHECK (loaded.getAll()[0].fileTime == juce::Time()); // not kept: an old list

    // The file's time, to the millisecond.
    ProblemPlugins timed;
    timed.add (
        { "CLAP", "/d.clap", "crashed while loading", juce::Time (2026, 11, 9, 8, 0), juce::Time (1765267200123) });
    ProblemPlugins timedLoaded;
    timedLoaded.loadFromXml (*timed.toXml());
    CHECK (timedLoaded.getAll()[0].fileTime.toMilliseconds() == 1765267200123);
}

TEST_CASE ("A problem plugin whose file changed is tried again; an unchanged one is skipped",
           "[plugins][scanner][serial]")
{
    TempFolder temp;
    const auto file = temp.root.getChildFile ("Echo.clap");
    const auto hourAgo = juce::Time::getCurrentTime() - juce::RelativeTime::hours (1);
    REQUIRE (file.replaceWithText ("not a library"));
    REQUIRE (file.setLastModificationTime (hourAgo));

    juce::AudioPluginFormatManager formats;
    formats.addFormat (std::make_unique<ClapPluginFormat>());
    juce::KnownPluginList known;
    ProblemPlugins problems;
    const std::map<juce::String, juce::FileSearchPath> paths { { "CLAP",
                                                                 juce::FileSearchPath (temp.root.getFullPathName()) } };

    // It fails: listed with the file's time.
    auto first = scanner().scanAll (formats, known, problems, paths);
    CHECK (first.newProblems == 1);
    const auto* problem = problems.find ("CLAP", file.getFullPathName());
    REQUIRE (problem != nullptr);
    CHECK (problem->fileTime == pluginFileTime (file.getFullPathName()));
    CHECK (problem->reason.startsWith ("does not load: "));

    // Unchanged: skipped, as before.
    auto second = scanner().scanAll (formats, known, problems, paths);
    CHECK (second.scanned == 0);
    CHECK (second.skippedProblems == 1);
    CHECK (second.retriedProblems == 0);

    // Rebuilt and installed again (a real plugin now): tried again, it leaves the problem list and is listed.
    REQUIRE (brokenDir().getChildFile ("sidechain-echo.clap").copyFileTo (file));
    REQUIRE (file.setLastModificationTime (juce::Time::getCurrentTime()));
    auto third = scanner().scanAll (formats, known, problems, paths);
    CHECK (third.retriedProblems == 1);
    CHECK (third.fixedProblems == 1);
    CHECK (third.newProblems == 0);
    CHECK (problems.getAll().empty());
    CHECK (known.getNumTypes() == 1);
}

TEST_CASE ("A problem from a list without file times is tried again when the file is newer than the failure",
           "[plugins][scanner][serial]")
{
    TempFolder temp;
    const auto file = temp.root.getChildFile ("Broken.clap");
    REQUIRE (file.replaceWithText ("still not a library"));
    const auto fileTime = juce::Time::getCurrentTime() - juce::RelativeTime::hours (2);
    REQUIRE (file.setLastModificationTime (fileTime));

    juce::AudioPluginFormatManager formats;
    formats.addFormat (std::make_unique<ClapPluginFormat>());
    juce::KnownPluginList known;
    const std::map<juce::String, juce::FileSearchPath> paths { { "CLAP",
                                                                 juce::FileSearchPath (temp.root.getFullPathName()) } };

    // Failed after the file was made (an old list: no file time): skipped.
    ProblemPlugins problems;
    problems.add (
        { "CLAP", file.getFullPathName(), "crashed while loading", fileTime + juce::RelativeTime::hours (1) });
    CHECK_FALSE (problemFileChanged (problems.getAll()[0]));
    CHECK (scanner().scanAll (formats, known, problems, paths).skippedProblems == 1);
    CHECK (problems.getAll()[0].reason == "crashed while loading");

    // The file is newer than the failure: tried again; it fails again, so it is listed with the new reason and time.
    problems.add (
        { "CLAP", file.getFullPathName(), "crashed while loading", fileTime - juce::RelativeTime::hours (1) });
    CHECK (problemFileChanged (problems.getAll()[0]));
    const auto summary = scanner().scanAll (formats, known, problems, paths);
    CHECK (summary.retriedProblems == 1);
    CHECK (summary.fixedProblems == 0);
    CHECK (summary.newProblems == 1);
    REQUIRE (problems.getAll().size() == 1);
    CHECK (problems.getAll()[0].reason.startsWith ("does not load: "));
    CHECK (problems.getAll()[0].fileTime == pluginFileTime (file.getFullPathName()));

    // Not a file (an LV2 URI) or gone: never counted as changed.
    CHECK_FALSE (problemFileChanged ({ "LV2", "urn:example:plugin", "x", {}, {} }));
    CHECK_FALSE (problemFileChanged ({ "CLAP", temp.root.getChildFile ("Gone.clap").getFullPathName(), "x", {}, {} }));
}

TEST_CASE ("A bundle's time is its newest file's", "[plugins][scanner]")
{
    TempFolder temp;
    const auto bundle = temp.root.getChildFile ("Synth.vst3");
    const auto binary = bundle.getChildFile ("Contents/x86_64-linux/Synth.so");
    const auto info = bundle.getChildFile ("Contents/Resources/moduleinfo.json");
    REQUIRE (binary.create().wasOk());
    REQUIRE (info.create().wasOk());
    const auto old = juce::Time (2026, 0, 1, 12, 0);
    REQUIRE (info.setLastModificationTime (old));
    REQUIRE (bundle.setLastModificationTime (old));
    const auto rebuilt = juce::Time (2026, 11, 9, 7, 0);
    REQUIRE (binary.setLastModificationTime (rebuilt));
    CHECK (pluginFileTime (bundle.getFullPathName()) == rebuilt);
    CHECK (pluginFileTime (info.getFullPathName()) == old);
    CHECK (pluginFileTime ("urn:example:plugin") == juce::Time());
}

TEST_CASE ("A problem's reason in plain words", "[plugins][scanner]")
{
    CHECK (plainProblemReason ("does not load: /usr/lib/libc.so.6: version `GLIBC_2.43' not found (required by "
                               "/home/me/.clap/Guitar.clap)") ==
           "needs a newer system library (GLIBC_2.43) than this Spinus has");
    CHECK (plainProblemReason ("does not load: libstdc++.so.6: version `GLIBCXX_3.4.34' not found") ==
           "needs a newer system library (GLIBCXX_3.4.34) than this Spinus has");
    CHECK (plainProblemReason ("does not load: libfftw3f.so.3: cannot open shared object file: No such file or "
                               "directory") == "needs a library that isn't available: libfftw3f.so.3");
    CHECK (plainProblemReason ("X was installed by your system and cannot run inside the Flatpak version of Spinus "
                               "(libfoo.so.1: cannot open shared object file: No such file or directory). Use the "
                               "native version of Spinus for it.")
               .startsWith ("needs a library that isn't available: libfoo.so.1"));
    CHECK (plainProblemReason ("does not load: /a/X.so: undefined symbol: _ZN3fooEv") ==
           "was made for another version of a library it uses (undefined symbol: _ZN3fooEv)");
    CHECK (
        plainProblemReason ("does not load: /a/X.so: invalid ELF header").startsWith ("is not a plugin this computer"));
    // A crash or a timeout as it is.
    CHECK (plainProblemReason ("crashed while loading") == "crashed while loading");
    CHECK (plainProblemReason ("did not finish loading within 60 s") == "did not finish loading within 60 s");
    CHECK (plainProblemReason ("does not load: something else") == "something else");
    CHECK (plainProblemReason ({}) == "could not be loaded");
}

TEST_CASE ("A plugin file that does not load is a problem with the loader's reason", "[plugins][scanner]")
{
    // Not a library at all: the loader says why, and the scan lists it under Problem plugins with that
    // reason (in the Flatpak: a system plugin built against newer libraries, or missing one).
    TempFolder temp;
    const auto file = temp.root.getChildFile ("Broken.clap");
    REQUIRE (file.replaceWithText ("not a library"));

    CHECK (whyPluginDoesNotLoad ("CLAP", file.getFullPathName()).startsWith ("does not load: "));
    CHECK (whyPluginDoesNotLoad ("LV2", "urn:example:plugin").isEmpty());

    juce::OwnedArray<juce::PluginDescription> found;
    const auto result = scanner().scanFile ("CLAP", file.getFullPathName(), found);
    CHECK (result.failed());
    CHECK (result.getErrorMessage().startsWith ("does not load: "));
    CHECK (found.isEmpty());
}

TEST_CASE ("Plugins whose files are gone leave the plugin and problem lists", "[plugins][scanner]")
{
    TempFolder temp;
    const auto kept = temp.root.getChildFile ("Kept.clap"), gone = temp.root.getChildFile ("Gone.clap");
    REQUIRE (kept.replaceWithText ("x"));

    juce::KnownPluginList known;
    for (const auto* f : { &kept, &gone })
    {
        juce::PluginDescription d;
        d.pluginFormatName = "CLAP";
        d.name = f->getFileNameWithoutExtension();
        d.fileOrIdentifier = f->getFullPathName();
        known.addType (d);
    }
    juce::PluginDescription lv2;
    lv2.pluginFormatName = "LV2";
    lv2.name = "An LV2 plugin";
    lv2.fileOrIdentifier = "urn:example:lv2"; // not a file: stays
    known.addType (lv2);

    ProblemPlugins problems;
    problems.add ({ "CLAP", gone.getFullPathName() + "x", "crashed while loading", juce::Time::getCurrentTime() });
    problems.add ({ "CLAP", kept.getFullPathName(), "crashed while loading", juce::Time::getCurrentTime() });

    CHECK (forgetVanishedPlugins (known, &problems) == 1);
    CHECK (known.getNumTypes() == 2);
    CHECK (problems.getAll().size() == 1);
    CHECK (problems.contains ("CLAP", kept.getFullPathName()));
}

#if defined(SPINUS_OWN_LV2)
TEST_CASE ("An LV2 plugin installed while Spinus runs loads after a scan", "[plugins][lv2]")
{
    spinus::EngineHost host { { .openAudioDevice = false } };
    auto& manager = host.getEngine().getPluginManager();

    // "Installed" now: in a folder on LV2_PATH, described by a scan (here: another format instance).
    const juce::File bundle (SPINUS_OWN_LV2);
    setenv ("LV2_PATH", bundle.getParentDirectory().getFullPathName().toRawUTF8(), 1);
    const juce::ScopeGuard unset { [] { unsetenv ("LV2_PATH"); } };
    juce::LV2PluginFormat scanner;
    juce::OwnedArray<juce::PluginDescription> found;
    scanner.findAllTypesForFile (found, bundle.getFullPathName());
    REQUIRE (found.size() == 1);

    auto create = [&]
    {
        juce::String error;
        return manager.pluginFormatManager.createPluginInstance (*found[0], 48000.0, 512, error);
    };
    CHECK (create() == nullptr); // the engine's LV2 host has not seen it yet
    PluginCatalog::refreshFormats (manager.pluginFormatManager);
    CHECK (create() != nullptr);
}
#endif
