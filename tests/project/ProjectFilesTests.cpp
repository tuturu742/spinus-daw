#include <catch2/catch_test_macros.hpp>

#include "../engine/TestDevices.h"
#include "../model/ExampleProject.h"
#include "commands/CommandHistory.h"
#include "commands/CommandRegistry.h"
#include "engine/EngineAdapter.h"
#include "engine/EngineHost.h"
#include "model/ModelJson.h"
#include "model/Validation.h"
#include "project/AudioImport.h"
#include "project/ProjectFiles.h"
#include "project/SaveJournal.h"
#if ! JUCE_WINDOWS
#include <csignal>
#include <sys/resource.h>
#include <unistd.h>
#endif

using namespace spinus;
using namespace spinus::project;
using spinus::test::makeExample;
namespace te = tracktion;

namespace
{

/** A fresh folder under the system temp directory, deleted afterwards. */
struct TempFolder
{
    TempFolder()
        : root (juce::File::getSpecialLocation (juce::File::tempDirectory)
                    .getChildFile (juce::String ("spinus-test") + "-" + juce::Uuid().toString()))
    {
        root.createDirectory();
    }

    ~TempFolder() { root.deleteRecursively(); }

    juce::File root;
};

juce::MemoryBlock blob (const juce::String& text)
{
    return juce::MemoryBlock (text.toRawUTF8(), text.getNumBytesAsUTF8());
}

ProjectData exampleData()
{
    ProjectData data;
    data.project = makeExample();
    data.deviceStates[model::DeviceId { 3 }] = blob ("compressor state");
    data.deviceStates[model::DeviceId { 5 }] = blob ("reverb plugin state");
    return data;
}

void requireOk (const juce::Result& r)
{
    INFO (r.getErrorMessage());
    REQUIRE (r.wasOk());
}

juce::File writeWav (const juce::File& file, float frequency)
{
    juce::AudioBuffer<float> buffer (1, 4800);
    for (int i = 0; i < buffer.getNumSamples(); ++i)
        buffer.setSample (0, i, 0.5f * std::sin (juce::MathConstants<float>::twoPi * frequency * (float)i / 48000.0f));

    juce::WavAudioFormat wav;
    std::unique_ptr<juce::OutputStream> out = std::make_unique<juce::FileOutputStream> (file);
    auto writer = wav.createWriterFor (
        out, juce::AudioFormatWriterOptions().withSampleRate (48000.0).withNumChannels (1).withBitsPerSample (16));
    REQUIRE (writer != nullptr);
    writer->writeFromAudioSampleBuffer (buffer, 0, buffer.getNumSamples());
    return file;
}

std::unique_ptr<commands::Command> make (const juce::String& name, const juce::String& params)
{
    juce::String error;
    auto command = commands::CommandRegistry::get().create (name, juce::JSON::parse (params), error);
    INFO (error);
    REQUIRE (command != nullptr);
    return command;
}

} // namespace

//==============================================================================
TEST_CASE ("A project folder saves and loads with its device states", "[project]")
{
    TempFolder temp;
    const auto folder = temp.root.getChildFile ("Song");
    const auto data = exampleData();

    requireOk (saveProject (folder, data));
    CHECK (folder.getChildFile ("Song.spn").existsAsFile());
    CHECK (folder.getChildFile ("plugin-states/3.bin").existsAsFile());
    CHECK (folder.getChildFile ("audio").isDirectory());
    // No temporary files are left behind.
    CHECK (folder.findChildFiles (juce::File::findFiles, true, "*.tmp").isEmpty());
    CHECK (folder.findChildFiles (juce::File::findFiles, true, ".*temp*").isEmpty());

    ProjectData loaded;
    requireOk (loadProject (folder, loaded));
    CHECK (loaded.project == data.project);
    CHECK (loaded.deviceStates == data.deviceStates);

    // Saving again after removing a device drops its stale state file.
    auto changed = data;
    changed.deviceStates.erase (model::DeviceId { 5 });
    requireOk (saveProject (folder, changed));
    CHECK (! folder.getChildFile ("plugin-states/5.bin").exists());
    requireOk (loadProject (folder, loaded));
    CHECK (loaded.deviceStates == changed.deviceStates);
}

TEST_CASE ("Loading reports what is wrong", "[project]")
{
    TempFolder temp;
    ProjectData loaded;
    CHECK (
        loadProject (temp.root.getChildFile ("Missing"), loaded).getErrorMessage().contains ("not a project folder"));
    CHECK (loadProject (temp.root, loaded).getErrorMessage().contains ("no .spn project file"));

    temp.root.getChildFile ("Song.spn").replaceWithText ("{ broken");
    const auto error = loadProject (temp.root, loaded).getErrorMessage();
    CHECK (error.contains ("Song.spn"));
    CHECK (error.contains ("not valid JSON"));
}

TEST_CASE ("A damaged project file says it is damaged, and where its newest autosave is", "[project]")
{
    TempFolder temp;
    const auto folder = temp.root.getChildFile ("Song");
    requireOk (saveProject (folder, exampleData()));
    const auto file = folder.getChildFile ("Song.spn");
    ProjectData loaded;

    // Cut off while saving: empty, or zeros (what a crash can leave on some disks), or half of the text.
    const auto good = file.loadFileAsString();
    const char zeros[1024] {};
    REQUIRE (file.replaceWithData (zeros, sizeof (zeros)));
    auto error = loadProject (folder, loaded).getErrorMessage();
    CHECK (error.startsWith (file.getFullPathName() + ": the file is empty"));
    REQUIRE (file.deleteFile());
    REQUIRE (file.create());
    error = loadProject (folder, loaded).getErrorMessage();
    CHECK (error.startsWith (file.getFullPathName() + ": the file is empty"));
    CHECK (! error.contains ("autosave")); // none yet

    REQUIRE (file.replaceWithText (good.substring (0, good.length() / 2)));
    error = loadProject (folder, loaded).getErrorMessage();
    CHECK (error.contains ("the project file is damaged (not valid JSON)"));
    CHECK (! error.contains ("project.json"));

    // With autosaves, the message says where the newest one is.
    Autosaves autosaves (folder);
    requireOk (autosaves.save (exampleData()));
    error = loadProject (folder, loaded).getErrorMessage();
    INFO (error);
    CHECK (error.contains ("the newest is " + autosaves.list().getFirst().getFullPathName()));
}

TEST_CASE ("A damaged project file opens with what can be read, and says what was left out", "[project]")
{
    TempFolder temp;
    const auto folder = temp.root.getChildFile ("Song");
    requireOk (saveProject (folder, exampleData()));
    const auto file = folder.getChildFile ("Song.spn");

    // Damage in several places; the rest of the file is fine.
    auto json = juce::JSON::parse (file.loadFileAsString());
    auto at = [] (const juce::var& array, int index) -> juce::DynamicObject&
    {
        REQUIRE (array.isArray());
        REQUIRE (index < array.size());
        auto* object = array[index].getDynamicObject();
        REQUIRE (object != nullptr);
        return *object;
    };
    at (json["playlist"]["clips"], 2).setProperty ("type", "mystery"); // the audio clip
    at (json["channels"], 1).setProperty ("targetInsert", 999);        // Surge: a missing insert
    at (at (json["patterns"], 0).getProperty ("channels")[0]["notes"], 0).setProperty ("pitch", "C");
    at (json["mixer"]["inserts"], 0).getProperty ("sends")[0].getDynamicObject()->setProperty ("target", 999);
    json["channels"].getArray()->add (json["channels"][0].clone()); // the Kick twice
    const auto damagedText = juce::JSON::toString (json);
    REQUIRE (file.replaceWithText (damagedText));

    // The strict reading refuses it; the other one opens it without the damaged parts.
    ProjectData loaded;
    CHECK (loadProject (folder, loaded).failed());
    OpenReport report;
    requireOk (loadProject (folder, loaded, report));
    CHECK (report.isDamaged());
    CHECK (report.damagedFile == file);
    CHECK (report.autosave == juce::File());
    INFO (report.skipped.joinIntoString ("\n"));
    CHECK (report.skipped.size() == 3);
    CHECK (report.skipped.joinIntoString ("\n").contains ("a clip in the Playlist (clip "));
    CHECK (report.skipped.joinIntoString ("\n").contains ("a note in pattern 'Beat'"));
    CHECK (report.skipped.joinIntoString ("\n").contains ("channel 'Kick'"));

    const auto example = exampleData();
    const auto& p = loaded.project;
    CHECK (p.channels.size() == 2);
    CHECK (p.channels[1].targetInsert == model::masterInsertId);
    CHECK (p.playlist.clips.size() == example.project.playlist.clips.size() - 1);
    CHECK (p.patterns[0].notes.at (p.channels[0].id).size() == 3);
    CHECK (p.mixer.inserts[0].sends.empty());
    CHECK (p.settings == example.project.settings);
    CHECK (p.launcher == example.project.launcher);
    CHECK (loaded.deviceStates == example.deviceStates);
    CHECK (model::validate (p).isEmpty());
    CHECK (file.loadFileAsString() == damagedText); // opening changes nothing on disk

    // A fine project: nothing to report.
    requireOk (saveProject (folder, exampleData()));
    requireOk (loadProject (folder, loaded, report));
    CHECK (! report.isDamaged());
    CHECK (report.skipped.isEmpty());
}

TEST_CASE ("An unreadable project file opens its newest readable autosave", "[project]")
{
    TempFolder temp;
    const auto folder = temp.root.getChildFile ("Song");
    requireOk (saveProject (folder, exampleData()));
    const auto file = folder.getChildFile ("Song.spn");
    REQUIRE (file.replaceWithText (file.loadFileAsString().substring (0, 100)));

    ProjectData loaded;
    OpenReport report;
    CHECK (loadProject (folder, loaded, report).failed()); // no autosave yet

    Autosaves autosaves (folder);
    auto older = exampleData();
    older.project.settings.tempoBpm = 99.0;
    requireOk (autosaves.save (older));
    juce::Thread::sleep (5);
    requireOk (autosaves.save (exampleData()));
    // The newest one is damaged too: the one before it opens.
    const auto newest = autosaves.list().getFirst();
    REQUIRE (findProjectFile (newest).replaceWithText ("{"));

    requireOk (loadProject (folder, loaded, report));
    CHECK (report.isDamaged());
    CHECK (report.autosave == autosaves.list()[1]);
    CHECK (report.autosaveTime == findProjectFile (autosaves.list()[1]).getLastModificationTime());
    CHECK (juce::exactlyEqual (loaded.project.settings.tempoBpm, 99.0));
    CHECK (loaded.deviceStates == older.deviceStates);
}

TEST_CASE ("Saving reports why it could not write", "[project]")
{
    TempFolder temp;
    const auto file = temp.root.getChildFile ("notes.txt");
    REQUIRE (file.replaceWithText ("a file where a folder should be"));
    const auto error = saveProject (file.getChildFile ("Song"), { makeExample(), {} }).getErrorMessage();
    INFO (error);
    CHECK (error.contains ("Spinus could not create the folder"));
    CHECK (error.contains (file.getFullPathName() + " is a file, not a folder"));

#if ! JUCE_WINDOWS
    const auto locked = temp.root.getChildFile ("Locked");
    REQUIRE (locked.createDirectory());
    REQUIRE (locked.setReadOnly (true));
    if (! locked.hasWriteAccess())
        CHECK (describeWriteProblem (locked.getChildFile ("Song")) ==
               ": you have no permission to write in " + locked.getFullPathName());
    locked.setReadOnly (false);
#endif
    CHECK (describeWriteProblem (temp.root.getChildFile ("Fine")).isEmpty());
}

#if ! JUCE_WINDOWS
TEST_CASE ("A save into a read-only folder fails, says why, and leaves the saved project as it was", "[project]")
{
    TempFolder temp;
    const auto folder = temp.root.getChildFile ("Song");
    auto data = exampleData();
    requireOk (saveProject (folder, data));
    const auto savedText = folder.getChildFile ("Song.spn").loadFileAsString();

    auto changed = data;
    changed.project.settings.tempoBpm = 99.0;
    changed.deviceStates[model::DeviceId { 3 }] = blob ("compressor, changed");

    // The project's folder, or only its plugin-states folder, read-only.
    for (const auto& readOnly : { folder, folder.getChildFile ("plugin-states") })
    {
        INFO (readOnly.getFullPathName());
        REQUIRE (readOnly.setReadOnly (true));
        if (readOnly.hasWriteAccess())
        {
            readOnly.setReadOnly (false);
            SKIP ("this user can write anywhere (root)");
        }
        const auto result = saveProject (folder, changed);
        readOnly.setReadOnly (false);

        CHECK (result.failed());
        INFO (result.getErrorMessage());
        CHECK (result.getErrorMessage().contains ("no permission to write in " + readOnly.getFullPathName()));
        // Neither the .spn file nor the device states changed: the settings still belong to the saved project.
        CHECK (folder.getChildFile ("Song.spn").loadFileAsString() == savedText);
        CHECK (folder.getChildFile ("plugin-states/3.bin").loadFileAsString() == "compressor state");
        CHECK (folder.findChildFiles (juce::File::findFiles, true, "*temp*").isEmpty());
    }
}

TEST_CASE ("A save the disk cannot hold fails and leaves the saved project as it was", "[project]")
{
    // A full disk, as near as a test gets: no file may grow past a size, and writing past it fails.
    TempFolder temp;
    const auto folder = temp.root.getChildFile ("Song");
    const auto data = exampleData();
    requireOk (saveProject (folder, data));
    const auto savedText = folder.getChildFile ("Song.spn").loadFileAsString();

    // A bigger song (many channels): its .spn file outgrows the limit, while each device state fits.
    auto bigger = data;
    for (int i = 0; i < 400; ++i)
    {
        model::Channel channel;
        channel.id = bigger.project.allocateId<model::ChannelId>();
        channel.name = "Channel " + juce::String (i);
        bigger.project.channels.push_back (channel);
    }
    bigger.deviceStates[model::DeviceId { 3 }] = blob ("compressor, changed");
    REQUIRE (model::toJsonText (bigger.project).getNumBytesAsUTF8() > 64 * 1024);

    struct rlimit old {};
    REQUIRE (getrlimit (RLIMIT_FSIZE, &old) == 0);
    const auto oldHandler = std::signal (SIGXFSZ, SIG_IGN);
    struct rlimit limited = old;
    limited.rlim_cur = rlim_t { 32 } * 1024;
    REQUIRE (setrlimit (RLIMIT_FSIZE, &limited) == 0);

    const auto result = saveProject (folder, bigger);

    setrlimit (RLIMIT_FSIZE, &old);
    std::signal (SIGXFSZ, oldHandler);

    CHECK (result.failed());
    INFO (result.getErrorMessage());
    CHECK (result.getErrorMessage().contains ("Spinus could not write " +
                                              folder.getChildFile ("Song.spn").getFullPathName()));
    CHECK (folder.getChildFile ("Song.spn").loadFileAsString() == savedText);
    CHECK (folder.getChildFile ("plugin-states/3.bin").loadFileAsString() == "compressor state");
    CHECK (folder.findChildFiles (juce::File::findFiles, true, "*temp*").isEmpty());

    ProjectData reread;
    requireOk (loadProject (folder, reread));
    CHECK (reread.project == data.project);
    CHECK (reread.deviceStates == data.deviceStates);
}
#endif

TEST_CASE ("A renamed folder keeps its .spn file, and an older project.json becomes a .spn", "[project]")
{
    TempFolder temp;
    const auto data = exampleData();
    const auto renamed = temp.root.getChildFile ("Renamed");
    requireOk (saveProject (temp.root.getChildFile ("Song"), data));
    REQUIRE (temp.root.getChildFile ("Song").moveFileTo (renamed));

    CHECK (findProjectFile (renamed) == renamed.getChildFile ("Song.spn"));
    CHECK (projectFolderFor (renamed.getChildFile ("Song.spn")) == renamed);
    CHECK (projectFolderFor (renamed) == renamed);
    requireOk (saveProject (renamed, data));
    CHECK (! renamed.getChildFile ("Renamed.spn").exists());

    // A project saved in the older format: project.json in a "Name.spinus" folder.
    const auto old = temp.root.getChildFile ("Old.spinus");
    requireOk (saveProject (old, data));
    REQUIRE (old.getChildFile ("Old.spn").moveFileTo (old.getChildFile ("project.json")));
    CHECK (findProjectFile (old) == old.getChildFile ("project.json"));
    CHECK (projectFolderFor (old.getChildFile ("project.json")) == old);
    ProjectData loaded;
    requireOk (loadProject (old, loaded));
    CHECK (loaded.project == data.project);

    requireOk (saveProject (old, data));
    CHECK (old.getChildFile ("Old.spn").existsAsFile());
    CHECK (! old.getChildFile ("project.json").exists());
}

TEST_CASE ("A background copy respects files created before it finishes", "[project][audio-import]")
{
    TempFolder temp;
    const auto folder = temp.root.getChildFile ("Song");
    REQUIRE (folder.createDirectory());
    const auto source = writeWav (temp.root.getChildFile ("kick.wav"), 100.0f);
    PendingAudio pending;
    requireOk (pending.prepare (source, folder));
    const auto destination = folder.getChildFile ("audio/kick.wav");
    CHECK_FALSE (destination.exists());
    writeWav (destination, 200.0f);
    juce::MemoryBlock before, after;
    REQUIRE (destination.loadFileAsData (before));
    juce::String path;
    CHECK (pending.finish (path).failed());
    REQUIRE (destination.loadFileAsData (after));
    CHECK (after == before);
}

TEST_CASE ("Import keeps the path of a file already under audio", "[project][audio-import]")
{
    TempFolder temp;
    const auto folder = temp.root.getChildFile ("Song");
    const auto drums = folder.getChildFile ("audio/drums");
    REQUIRE (drums.createDirectory());
    const auto kick = writeWav (drums.getChildFile ("kick.wav"), 100.0f);
    writeWav (folder.getChildFile ("audio/kick.wav"), 200.0f);
    juce::String path;
    requireOk (importAudio (kick, folder, path));
    CHECK (path == "drums/kick.wav");
    CHECK (folder.getChildFile ("audio").getChildFile (path) == kick);
}

TEST_CASE ("Decoded takes with identical names, sizes and times stay distinct", "[project][audio-import]")
{
    TempFolder temp;
    auto take = [&] (const juce::String& name, float level)
    {
        const auto dir = temp.root.getChildFile (name);
        REQUIRE (dir.createDirectory());
        const auto file = dir.getChildFile ("take.ogg");
        juce::OggVorbisAudioFormat ogg;
        std::unique_ptr<juce::OutputStream> out = std::make_unique<juce::FileOutputStream> (file);
        auto writer = ogg.createWriterFor (
            out, juce::AudioFormatWriterOptions().withSampleRate (48000.0).withNumChannels (1).withBitsPerSample (16));
        REQUIRE (writer != nullptr);
        juce::AudioBuffer<float> buffer (1, 4800);
        for (int i = 0; i < buffer.getNumSamples(); ++i)
            buffer.setSample (0, i, level * std::sin (0.1f * (float)i));
        REQUIRE (writer->writeFromAudioSampleBuffer (buffer, 0, buffer.getNumSamples()));
        return file;
    };
    const auto a = take ("A", 0.1f), b = take ("B", 0.8f);
    const auto size = juce::jmax (a.getSize(), b.getSize());
    const auto time = juce::Time::getCurrentTime();
    for (const auto& file : { a, b })
    {
        const juce::MemoryBlock padding ((size_t)(size - file.getSize()), true);
        if (padding.getSize() > 0)
            REQUIRE (file.appendData (padding.getData(), padding.getSize()));
        REQUIRE (file.setLastModificationTime (time));
    }
    REQUIRE (a.getSize() == b.getSize());
    REQUIRE (a.getLastModificationTime() == b.getLastModificationTime());

    const auto folder = temp.root.getChildFile ("decoded");
    juce::File first, second, again;
    requireOk (makePlayable (a, folder, first));
    requireOk (makePlayable (b, folder, second));
    REQUIRE (first != second);
    CHECK_FALSE (first.hasIdenticalContentTo (second));
    requireOk (makePlayable (b, folder, again));
    CHECK (again == second);
    requireOk (makePlayable (a, folder, again));
    CHECK (again == first);

    REQUIRE (second.copyFileTo (first));
    requireOk (makePlayable (a, folder, again));
    CHECK_FALSE (again.hasIdenticalContentTo (second));
}

TEST_CASE ("Audio files are copied into the project", "[project]")
{
    TempFolder temp;
    const auto folder = temp.root.getChildFile ("Song");
    requireOk (saveProject (folder, exampleData()));

    const auto source = writeWav (temp.root.getChildFile ("kick.wav"), 60.0f);
    juce::String path;
    requireOk (importAudioFile (folder, source, path));
    CHECK (path == "kick.wav");
    CHECK (folder.getChildFile ("audio/kick.wav").hasIdenticalContentTo (source));

    // The same file again is not duplicated; a different file with the same name gets a new name.
    requireOk (importAudioFile (folder, source, path));
    CHECK (path == "kick.wav");

    REQUIRE (temp.root.getChildFile ("other").createDirectory());
    const auto otherKick = writeWav (temp.root.getChildFile ("other/kick.wav"), 90.0f);
    requireOk (importAudioFile (folder, otherKick, path));
    CHECK (path == "kick(2).wav");

    CHECK (importAudioFile (folder, temp.root.getChildFile ("nope.wav"), path).failed());
}

TEST_CASE ("Autosaves keep the newest 10 and are offered when newer than the saved project", "[project]")
{
    TempFolder temp;
    const auto folder = temp.root.getChildFile ("Song");
    requireOk (saveProject (folder, exampleData()));
    folder.getChildFile ("Song.spn")
        .setLastModificationTime (juce::Time::getCurrentTime() - juce::RelativeTime::hours (1));

    Autosaves autosaves (folder);
    CHECK (! autosaves.findNewerThanSaved().has_value());

    auto data = exampleData();
    for (int i = 0; i < 12; ++i)
    {
        data.project.settings.tempoBpm = 100.0 + i;
        requireOk (autosaves.save (data));
    }

    const auto all = autosaves.list();
    CHECK (all.size() == Autosaves::keep);

    const auto newest = autosaves.findNewerThanSaved();
    REQUIRE (newest.has_value());
    ProjectData recovered;
    requireOk (loadProject (newest.value_or (juce::File()), recovered));
    CHECK (juce::approximatelyEqual (recovered.project.settings.tempoBpm, 111.0));
    CHECK (recovered.deviceStates == data.deviceStates);

    // Saved with the same contents (file times may not tell them apart): nothing to offer.
    requireOk (saveProject (folder, data));
    CHECK (! autosaves.findNewerThanSaved().has_value());

    // After a normal save the autosaves are older: nothing to offer.
    data.project.settings.tempoBpm = 90.0;
    requireOk (saveProject (folder, data));
    folder.getChildFile ("Song.spn")
        .setLastModificationTime (juce::Time::getCurrentTime() + juce::RelativeTime::minutes (1));
    CHECK (! autosaves.findNewerThanSaved().has_value());
}

TEST_CASE ("A session lock left behind means the last session crashed", "[project]")
{
    TempFolder temp;
    CHECK (! SessionLock::previousSessionCrashed (temp.root));

    {
        const SessionLock lock (temp.root);
        CHECK (SessionLock::getState (temp.root) == SessionLock::State::openInSpinus);
        CHECK (! SessionLock::previousSessionCrashed (temp.root)); // still open, not crashed
    }

    CHECK (SessionLock::getState (temp.root) == SessionLock::State::none); // closed cleanly

#if ! JUCE_WINDOWS
    // A lock no Spinus holds any more, whatever process number it names (a Flatpak's Spinus is often number
    // 2 in its own sandbox, and a live process here): left by a crash.
    temp.root.getChildFile (".session.lock").replaceWithText ("pid " + juce::String (getpid()) + "\nflock\n");
    CHECK (SessionLock::previousSessionCrashed (temp.root));
#endif

    // A lock whose process is gone was left by a crash.
    temp.root.getChildFile (".session.lock").replaceWithText ("pid 999999999\nopened earlier\n");
    CHECK (SessionLock::previousSessionCrashed (temp.root));
    SessionLock::clearCrashedLock (temp.root);
    CHECK (SessionLock::getState (temp.root) == SessionLock::State::none);
}

//==============================================================================
TEST_CASE ("Device settings survive save, load and undo", "[project][engine]")
{
    EngineHost host ({ .openAudioDevice = false });
    test::TestDevices devices (host.getEngine());
    TempFolder temp;
    const auto folder = temp.root.getChildFile ("Song");

    float tweaked = 0.0f;
    {
        auto edit = te::Edit::createSingleTrackEdit (host.getEngine());
        engine::EngineAdapter adapter (*edit, devices);
        commands::CommandHistory history (makeExample());
        history.addListener ([&] (const commands::ChangeSet&) { adapter.sync (history.getProject()); });
        adapter.sync (history.getProject());

        // The drums insert's compressor (device 3) is a Tracktion built-in; the reverb (device 5) is a
        // third-party plugin that is not installed here.
        auto* compressor = dynamic_cast<te::CompressorPlugin*> (adapter.getDevicePlugin (model::DeviceId { 3 }));
        REQUIRE (compressor != nullptr);
        compressor->setThreshold (0.123f);
        tweaked = compressor->getThreshold();

        // Removing the insert and undoing brings the compressor back with its setting.
        REQUIRE (history.perform (make ("insert.remove", R"({"insert": 2})")).wasOk());
        REQUIRE (history.undo());
        compressor = dynamic_cast<te::CompressorPlugin*> (adapter.getDevicePlugin (model::DeviceId { 3 }));
        REQUIRE (compressor != nullptr);
        CHECK (juce::approximatelyEqual (compressor->getThreshold(), tweaked));

        // The missing reverb keeps the state it was loaded with.
        adapter.setSavedDeviceStates ({ { model::DeviceId { 5 }, blob ("from another machine") } });
        ProjectData data { history.getProject(), adapter.captureDeviceStates() };
        CHECK (data.deviceStates.at (model::DeviceId { 5 }) == blob ("from another machine"));
        requireOk (saveProject (folder, data));
    }

    ProjectData loaded;
    requireOk (loadProject (folder, loaded));

    auto edit = te::Edit::createSingleTrackEdit (host.getEngine());
    engine::EngineAdapter adapter (*edit, devices);
    adapter.setSavedDeviceStates (loaded.deviceStates);
    adapter.sync (loaded.project);

    auto* compressor = dynamic_cast<te::CompressorPlugin*> (adapter.getDevicePlugin (model::DeviceId { 3 }));
    REQUIRE (compressor != nullptr);
    CHECK (juce::approximatelyEqual (compressor->getThreshold(), tweaked));
    CHECK (adapter.captureDeviceStates().at (model::DeviceId { 5 }) == blob ("from another machine"));
}

#if defined(SPINUS_PLUGINS_DIR)
TEST_CASE ("A third-party plugin's settings survive save and load", "[project][engine]")
{
    const auto clap = juce::File (SPINUS_PLUGINS_DIR).getChildFile ("DragonflyRoomReverb.clap");
    if (! clap.existsAsFile())
        SKIP ("bundled plugins not built");

    EngineHost host ({ .openAudioDevice = false });
    auto& pluginManager = host.getEngine().getPluginManager();
    juce::OwnedArray<juce::PluginDescription> found;
    for (auto* format : pluginManager.pluginFormatManager.getFormats())
        if (format->getName() == "CLAP")
            format->findAllTypesForFile (found, clap.getFullPathName());
    REQUIRE (found.size() == 1);
    pluginManager.knownPluginList.addType (*found[0]);

    engine::DefaultDeviceFactory devices;
    model::Project project;
    model::Insert insert;
    insert.id = project.allocateId<model::InsertId>();
    model::Device reverb { project.allocateId<model::DeviceId>(),
                           model::Device::Kind::plugin,
                           {},
                           { "CLAP", found[0]->name, found[0]->manufacturerName, found[0]->fileOrIdentifier,
                             found[0]->uniqueId },
                           false };
    insert.effects.push_back ({ reverb, 1.0f });
    project.mixer.inserts.push_back (insert);

    juce::MemoryBlock saved;
    float value = 0.0f;
    {
        auto edit = te::Edit::createSingleTrackEdit (host.getEngine());
        engine::EngineAdapter adapter (*edit, devices);
        adapter.sync (project);
        auto* plugin = dynamic_cast<te::ExternalPlugin*> (adapter.getDevicePlugin (reverb.id));
        REQUIRE (plugin != nullptr);
        auto* parameter = plugin->getAudioPluginInstance()->getParameters()[2];
        parameter->setValueNotifyingHost (0.37f);
        value = parameter->getValue();
        saved = adapter.captureDeviceStates().at (reverb.id);
    }

    auto edit = te::Edit::createSingleTrackEdit (host.getEngine());
    engine::EngineAdapter adapter (*edit, devices);
    adapter.setSavedDeviceStates ({ { reverb.id, saved } });
    adapter.sync (project);
    auto* plugin = dynamic_cast<te::ExternalPlugin*> (adapter.getDevicePlugin (reverb.id));
    REQUIRE (plugin != nullptr);
    CHECK (std::abs (plugin->getAudioPluginInstance()->getParameters()[2]->getValue() - value) < 1.0e-3f);
}
#endif

TEST_CASE ("Opening after interrupted replacements restores the previous save", "[project][save-safety]")
{
    TempFolder temp;
    const auto folder = temp.root.getChildFile ("Song");
    const auto data = exampleData();
    requireOk (saveProject (folder, data));
    const auto original = folder.getChildFile ("audio/old.wav");
    REQUIRE (original.replaceWithText ("previous take"));
    requireOk (Checkpoints (folder).create ("Keep this", data));
    const auto added = folder.getChildFile ("audio/new.wav");
    {
        SaveJournal journal (folder);
        requireOk (journal.prepareCheckpoints ({}));
        juce::TemporaryFile state (folder.getChildFile ("plugin-states/3.bin")), take (original), extra (added),
            modelFile (findProjectFile (folder));
        for (auto* file : { &state, &take, &extra, &modelFile })
        {
            REQUIRE (file->getFile().replaceWithText ("replacement"));
            requireOk (journal.protect (*file));
        }
        requireOk (journal.begin());
        REQUIRE (take.overwriteTargetFileWithTemporary());
        REQUIRE (extra.overwriteTargetFileWithTemporary());
        REQUIRE (state.overwriteTargetFileWithTemporary());
        REQUIRE (modelFile.overwriteTargetFileWithTemporary());
        // The process ends after the final rename but before the journal has been retired.
    }
    REQUIRE (Checkpoints (folder).list().empty());
    ProjectData loaded;
    requireOk (loadProject (folder, loaded));
    CHECK (loaded.project == data.project);
    CHECK (loaded.deviceStates == data.deviceStates);
    CHECK (original.loadFileAsString() == "previous take");
    CHECK_FALSE (added.exists());
    CHECK (Checkpoints (folder).find ("Keep this").has_value());
    CHECK_FALSE (folder.getChildFile (".spinus-rollback").exists());
    requireOk (loadProject (folder, loaded));
    CHECK (loaded.deviceStates == data.deviceStates);
}

TEST_CASE ("An unreadable save journal never falls through to salvage", "[project][save-safety]")
{
    TempFolder temp;
    const auto data = exampleData();
    requireOk (saveProject (temp.root, data));
    REQUIRE (temp.root.getChildFile (".spinus-rollback").replaceWithText ("foreign file"));
    OpenReport report;
    ProjectData result;
    REQUIRE (loadProject (temp.root, result, report).failed());
    REQUIRE (saveProject (temp.root, data).failed());
    CHECK (temp.root.getChildFile (".spinus-rollback").loadFileAsString() == "foreign file");
}
