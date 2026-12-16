#include <catch2/catch_test_macros.hpp>

#include "../engine/TestDevices.h"
#include "../model/ExampleProject.h"
#include "commands/CommandRegistry.h"
#include "engine/EngineHost.h"
#include "project/SaveJournal.h"
#include "session/ProjectDocument.h"

using namespace spinus;
namespace te = tracktion;

namespace
{

std::unique_ptr<commands::Command> make (const juce::String& name, const juce::String& params)
{
    juce::String error;
    auto command = commands::CommandRegistry::get().create (name, juce::JSON::parse (params), error);
    INFO (error);
    REQUIRE (command != nullptr);
    return command;
}

void requireOk (const juce::Result& r)
{
    INFO (r.getErrorMessage());
    REQUIRE (r.wasOk());
}

struct TempFolder
{
    TempFolder()
        : root (juce::File::getSpecialLocation (juce::File::tempDirectory)
                    .getChildFile (juce::String ("spinus-doc-test") + "-" + juce::Uuid().toString()))
    {
        root.createDirectory();
    }

    ~TempFolder() { root.deleteRecursively(); }

    juce::File root;
};

/** A project with the example's content; the settings folder (recent list, Unsaved/) is temporary. */
struct Fixture
{
    Fixture()
        : host ({ .openAudioDevice = false }),
          session (host.getEngine(), std::make_unique<test::TestDevices> (host.getEngine()))
    {
        session.getHistory().reset (test::makeExample());
        document = std::make_unique<ProjectDocument> (session, temp.root.getChildFile ("settings"));
    }

    te::CompressorPlugin* compressor() // the example's drums insert compressor (device 3)
    {
        return dynamic_cast<te::CompressorPlugin*> (session.getAdapter().getDevicePlugin (model::DeviceId { 3 }));
    }

    void addPattern() { requireOk (session.getHistory().perform (make ("pattern.add", R"({"length": 3840})"))); }

    /** What a crash leaves behind: the lock of a process that is gone. */
    static void simulateCrash (const juce::File& folder)
    {
        folder.getChildFile (".session.lock").replaceWithText ("pid 999999999\nopened earlier\n");
    }

    TempFolder temp;
    EngineHost host;
    Session session;
    std::unique_ptr<ProjectDocument> document;
};

} // namespace

TEST_CASE ("Save, edit, undo back to the saved state, and open again", "[session][document]")
{
    Fixture f;
    CHECK (f.document->isUntitled());
    CHECK (f.document->getName() == "Untitled");
    CHECK (! f.document->hasUnsavedChanges());
    CHECK (f.document->save().failed()); // no folder yet

    // A plugin changing its own settings (as some do after loading) is not a change of the user's; one whose
    // window was opened may have been changed there.
    REQUIRE (f.compressor() != nullptr);
    f.compressor()->setThreshold (0.25f);
    const auto threshold = f.compressor()->getThreshold();
    CHECK (! f.document->hasUnsavedEdits());
    CHECK (! f.document->hasUnsavedChanges());
    const auto compressor = f.session.getAdapter().findDevice (*f.compressor());
    REQUIRE (compressor.has_value());
    f.session.noteDeviceWindowShown (compressor.value_or (model::DeviceId {}));
    CHECK (f.document->hasUnsavedChanges()); // a device setting changed

    const auto folder = f.temp.root.getChildFile ("Song"); // "" is added
    requireOk (f.document->saveAs (folder));
    CHECK (f.document->getFolder() == f.temp.root.getChildFile ("Song"));
    CHECK (f.document->getName() == "Song");
    CHECK (! f.document->hasUnsavedChanges());
    CHECK (project::SessionLock::getState (f.document->getFolder()) == project::SessionLock::State::openInSpinus);
    CHECK (f.document->getRecentProjects() == juce::Array<juce::File> { f.document->getFolder() });

    // An edit is unsaved; undoing it returns to the saved state.
    f.addPattern();
    CHECK (f.document->hasUnsavedEdits());
    REQUIRE (f.session.getHistory().undo());
    CHECK (! f.document->hasUnsavedEdits());
    REQUIRE (f.session.getHistory().redo());
    CHECK (f.document->hasUnsavedEdits());
    const auto edited = f.session.getProject();
    requireOk (f.document->save());
    CHECK (! f.document->hasUnsavedChanges());

    // A new project replaces everything; opening brings the saved one back, devices included.
    f.document->newProject();
    CHECK (f.document->isUntitled());
    CHECK (f.session.getProject() == model::Project());
    CHECK (! f.session.getHistory().canUndo());
    CHECK (project::SessionLock::getState (f.temp.root.getChildFile ("Song")) == project::SessionLock::State::none);

    requireOk (f.document->open (f.temp.root.getChildFile ("Song/Song.spn")));
    CHECK (f.session.getProject() == edited);
    CHECK (! f.session.getHistory().canUndo());
    CHECK (! f.document->hasUnsavedChanges());
    REQUIRE (f.compressor() != nullptr);
    CHECK (juce::approximatelyEqual (f.compressor()->getThreshold(), threshold));
    CHECK (f.session.getCurrentPattern() == edited.patterns.front().id);

    // Closing cleanly removes the lock.
    f.document = nullptr;
    CHECK (project::SessionLock::getState (f.temp.root.getChildFile ("Song")) == project::SessionLock::State::none);
}

TEST_CASE ("Opening something that is not a project changes nothing", "[session][document]")
{
    Fixture f;
    f.addPattern();
    const auto before = f.session.getProject();

    CHECK (f.document->open (f.temp.root).failed());
    f.temp.root.getChildFile ("Broken/Broken.spn").create();
    CHECK (f.document->open (f.temp.root.getChildFile ("Broken")).failed());

    CHECK (f.session.getProject() == before);
    CHECK (f.document->isUntitled());
    CHECK (f.document->hasUnsavedEdits());
}

TEST_CASE ("A project open in another window is not opened or overwritten twice", "[session][document]")
{
    Fixture f;
    const auto folder = f.temp.root.getChildFile ("Shared");
    requireOk (f.document->saveAs (folder));

    Session other (f.host.getEngine(), std::make_unique<test::TestDevices> (f.host.getEngine()));
    ProjectDocument otherDocument (other, f.temp.root.getChildFile ("settings2"));
    CHECK (otherDocument.open (folder).failed());
    CHECK (otherDocument.saveAs (folder).failed());
    CHECK (otherDocument.isUntitled());

    // Reopening one's own project is fine.
    requireOk (f.document->open (folder));
}

TEST_CASE ("First save collects Launcher and Playlist audio together", "[session][document][audio-import]")
{
    Fixture f;
    const auto loop = f.temp.root.getChildFile ("A/take.wav");
    const auto vocal = f.temp.root.getChildFile ("B/take.wav");
    REQUIRE (loop.getParentDirectory().createDirectory());
    REQUIRE (vocal.getParentDirectory().createDirectory());
    REQUIRE (loop.replaceWithText ("launcher only"));
    REQUIRE (vocal.replaceWithText ("playlist only"));
    auto song = test::makeExample();
    std::get<model::AudioClip> (song.launcher.clips.back().content).file = loop.getFullPathName();
    std::get<model::AudioClip> (song.playlist.clips[2].content).file = vocal.getFullPathName();
    auto& history = f.session.getHistory();
    history.reset (song);

    const auto folder = f.temp.root.getChildFile ("Song");
    requireOk (f.document->saveAs (folder));
    CHECK (folder.getChildFile ("audio/take.wav").hasIdenticalContentTo (loop));
    CHECK (folder.getChildFile ("audio/take(2).wav").hasIdenticalContentTo (vocal));
    REQUIRE (history.undo());
    CHECK (f.session.getProject() == song);
    REQUIRE (history.redo());
    CHECK_FALSE (f.document->hasUnsavedEdits());
    REQUIRE (loop.deleteFile());
    REQUIRE (vocal.deleteFile());
    f.document->newProject();
    requireOk (f.document->open (folder));
    const auto& saved = f.session.getProject();
    CHECK (std::get<model::AudioClip> (saved.launcher.clips.back().content).file == "take.wav");
    CHECK (std::get<model::AudioClip> (saved.playlist.clips[2].content).file == "take(2).wav");
}

TEST_CASE ("Failed Save As leaves the session and redo history where they were", "[session][document][audio-import]")
{
    Fixture f;
    const auto original = f.temp.root.getChildFile ("Original");
    requireOk (f.document->saveAs (original));
    const auto source = f.temp.root.getChildFile ("take.wav");
    REQUIRE (source.replaceWithText ("take"));
    auto song = test::makeExample();
    std::get<model::AudioClip> (song.playlist.clips[2].content).file = source.getFullPathName();
    auto& history = f.session.getHistory();
    history.reset (song);
    f.addPattern();
    REQUIRE (history.undo());
    const auto state = history.getStateId();
    const auto beforeSave = history.getProject();

    // A project whose plugin-states folder cannot be created. Audio can be staged before that fails.
    REQUIRE (original.getChildFile ("audio/drums.wav").replaceWithText ("new drums"));
    const auto blocked = f.temp.root.getChildFile ("Blocked");
    REQUIRE (blocked.getChildFile ("audio").createDirectory());
    REQUIRE (blocked.getChildFile ("audio/drums.wav").replaceWithText ("old drums"));
    REQUIRE (blocked.getChildFile ("Blocked.spn").replaceWithText ("{}"));
    REQUIRE (blocked.getChildFile ("plugin-states").replaceWithText ("in the way"));
    REQUIRE_FALSE (f.session.captureProjectData().deviceStates.empty());
    REQUIRE (f.document->saveAs (blocked).failed());
    CHECK (blocked.getChildFile ("audio/drums.wav").loadFileAsString() == "old drums");
    CHECK_FALSE (blocked.getChildFile ("audio/take.wav").exists());
    CHECK (f.document->getFolder() == original);
    CHECK (f.session.getProjectFolder() == original);
    CHECK (f.session.getProject() == beforeSave);
    CHECK (history.getStateId() == state);
    CHECK (history.canRedo());
    CHECK (f.document->hasUnsavedEdits());
    requireOk (f.document->save());
    CHECK (original.getChildFile ("audio/take.wav").hasIdenticalContentTo (source));
}

TEST_CASE ("Save As takes the project's audio files along", "[session][document]")
{
    Fixture f;
    requireOk (f.document->saveAs (f.temp.root.getChildFile ("A")));
    f.temp.root.getChildFile ("A/audio/drums/loop.wav").create();
    f.temp.root.getChildFile ("A/audio/drums/loop.wav").replaceWithText ("not really audio");

    requireOk (f.document->saveAs (f.temp.root.getChildFile ("B")));
    CHECK (f.temp.root.getChildFile ("B/audio/drums/loop.wav").loadFileAsString() == "not really audio");
    CHECK (f.document->getName() == "B");
    CHECK (f.document->getRecentProjects().getFirst() == f.temp.root.getChildFile ("B"));
    CHECK (f.document->getRecentProjects().size() == 2);
}

TEST_CASE ("Save As over another project puts this project's audio there, not the old project's", "[session][document]")
{
    Fixture f;
    // An older project with its own audio/kick.wav.
    requireOk (f.document->saveAs (f.temp.root.getChildFile ("Old")));
    REQUIRE (f.temp.root.getChildFile ("Old/audio/kick.wav").replaceWithText ("the old project's kick"));
    f.document->newProject();

    // This project, with a different kick.wav of the same name, saved over it (Save As > Replace).
    f.session.getHistory().reset (test::makeExample());
    requireOk (f.document->saveAs (f.temp.root.getChildFile ("New")));
    REQUIRE (f.temp.root.getChildFile ("New/audio/kick.wav").replaceWithText ("this project's kick"));
    requireOk (f.document->saveAs (f.temp.root.getChildFile ("Old")));
    CHECK (f.temp.root.getChildFile ("Old/audio/kick.wav").loadFileAsString() == "this project's kick");
}

TEST_CASE ("Save As makes a folder with a .spn file, never mixed into another folder", "[session][document]")
{
    Fixture f;
    requireOk (f.document->saveAs (f.temp.root.getChildFile ("Song.spn")));
    CHECK (f.document->getFolder() == f.temp.root.getChildFile ("Song"));
    CHECK (f.temp.root.getChildFile ("Song/Song.spn").existsAsFile());

    const auto music = f.temp.root.getChildFile ("Music");
    REQUIRE (music.getChildFile ("track.mp3").create());
    CHECK (f.document->saveAs (music).getErrorMessage().contains ("other files"));
    CHECK (f.document->getFolder() == f.temp.root.getChildFile ("Song"));
    CHECK (! music.getChildFile ("Music.spn").exists());

    // An older "Name.spinus" project shows its name without the ending.
    REQUIRE (f.temp.root.getChildFile ("Old.spinus").createDirectory());
    REQUIRE (f.temp.root.getChildFile ("Old.spinus/project.json")
                 .replaceWithText (f.temp.root.getChildFile ("Song/Song.spn").loadFileAsString()));
    requireOk (f.document->open (f.temp.root.getChildFile ("Old.spinus/project.json")));
    CHECK (f.document->getName() == "Old");
}

TEST_CASE ("Autosave writes only when something changed", "[session][document]")
{
    Fixture f;
    requireOk (f.document->saveAs (f.temp.root.getChildFile ("Song")));
    const project::Autosaves autosaves (f.document->getFolder());

    requireOk (f.document->autosave());
    CHECK (autosaves.list().isEmpty()); // nothing new since saving

    f.addPattern();
    requireOk (f.document->autosave());
    CHECK (autosaves.list().size() == 1);
    requireOk (f.document->autosave());
    CHECK (autosaves.list().size() == 1);

    f.compressor()->setThreshold (0.5f); // device settings count too
    requireOk (f.document->autosave());
    CHECK (autosaves.list().size() == 2);
}

TEST_CASE ("After a crash, a saved project's autosave can be recovered", "[session][document]")
{
    Fixture f;
    const auto folder = f.temp.root.getChildFile ("Song");
    requireOk (f.document->saveAs (folder));
    f.addPattern();
    const auto unsaved = f.session.getProject();
    requireOk (f.document->autosave());

    SECTION ("after replacing the project file during a save")
    {
        project::SaveJournal journal (folder);
        juce::TemporaryFile modelFile (project::findProjectFile (folder));
        // Even a save with unchanged model contents can give the file a newer timestamp.
        REQUIRE (project::findProjectFile (folder).copyFileTo (modelFile.getFile()));
        REQUIRE (
            modelFile.getFile().setLastModificationTime (juce::Time::getCurrentTime() + juce::RelativeTime::hours (1)));
        requireOk (journal.protect (modelFile));
        requireOk (journal.begin());
        REQUIRE (modelFile.overwriteTargetFileWithTemporary());
    }
    SECTION ("during editing") {}

    // The session "crashes": the lock stays behind, naming a process that is gone.
    f.document = nullptr;
    Fixture::simulateCrash (folder);

    f.session.getHistory().reset ({});
    f.document = std::make_unique<ProjectDocument> (f.session, f.temp.root.getChildFile ("settings"));
    const auto recoveries = f.document->findRecoveries();
    REQUIRE (recoveries.size() == 1);
    CHECK (recoveries[0].projectFolder == folder);
    CHECK (recoveries[0].name == "Song");
    CHECK (! recoveries[0].untitled);

    requireOk (f.document->recover (recoveries[0]));
    CHECK (f.session.getProject() == unsaved);
    CHECK (f.document->getFolder() == folder);
    CHECK (f.document->hasUnsavedEdits()); // not in the saved project yet
    CHECK (f.document->findRecoveries().empty());

    requireOk (f.document->save());
    CHECK (! f.document->hasUnsavedChanges());
}

TEST_CASE ("After a crash, an untitled project's autosave can be recovered or discarded", "[session][document]")
{
    Fixture f;
    const auto unsavedRoot = f.temp.root.getChildFile ("settings/Unsaved");
    f.addPattern();
    requireOk (f.document->autosave());
    auto folders = unsavedRoot.findChildFiles (juce::File::findDirectories, false);
    REQUIRE (folders.size() == 1);
    const auto project = f.session.getProject();

    // A clean close deletes an untitled project's autosaves.
    f.document = nullptr;
    CHECK (! folders[0].exists());

    // A crash keeps them, and the next start offers them.
    f.document = std::make_unique<ProjectDocument> (f.session, f.temp.root.getChildFile ("settings"));
    f.addPattern();
    requireOk (f.document->autosave());
    const auto crashedProject = f.session.getProject();
    folders = unsavedRoot.findChildFiles (juce::File::findDirectories, false);
    REQUIRE (folders.size() == 1);
    Fixture::simulateCrash (folders[0]);

    Session next (f.host.getEngine(), std::make_unique<test::TestDevices> (f.host.getEngine()));
    {
        ProjectDocument document (next, f.temp.root.getChildFile ("settings"));
        auto recoveries = document.findRecoveries();
        REQUIRE (recoveries.size() == 1);
        CHECK (recoveries[0].untitled);

        requireOk (document.recover (recoveries[0]));
        CHECK (next.getProject() == crashedProject);
        CHECK (document.isUntitled());
        CHECK (document.hasUnsavedEdits());

        // Saving it somewhere drops the untitled autosaves.
        requireOk (document.saveAs (f.temp.root.getChildFile ("Kept")));
        CHECK (! folders[0].exists());
    }

    // Discarding deletes an untitled project's autosaves.
    f.document = std::make_unique<ProjectDocument> (f.session, f.temp.root.getChildFile ("settings"));
    f.addPattern();
    requireOk (f.document->autosave());
    folders = unsavedRoot.findChildFiles (juce::File::findDirectories, false);
    REQUIRE (folders.size() == 1);
    Fixture::simulateCrash (folders[0]);
    const auto recovery = ProjectDocument::findRecovery (folders[0], true);
    REQUIRE (recovery.has_value());
    ProjectDocument::discard (recovery.value_or (ProjectDocument::Recovery {}));
    CHECK (! folders[0].exists());
}

namespace
{
juce::String nameOf (const std::optional<project::Checkpoint>& checkpoint)
{
    return checkpoint ? checkpoint->name : juce::String ("(none)");
}
} // namespace

TEST_CASE ("Checkpoints: create, change, switch between them and back, with the project file untouched",
           "[session][document][checkpoints]")
{
    Fixture f;
    auto volume = [&]
    { return juce::roundToInt (f.session.getProject().mixer.inserts[0].volumeDb * 10.0f); }; // tenths of a dB
    auto setVolume = [&] (double dB)
    {
        requireOk (f.session.getHistory().perform (
            make ("insert.set", "{\"insert\": 2, \"volumeDb\": " + juce::String (dB) + "}")));
    };

    // An untitled project has no folder to keep them in.
    CHECK (f.document->getCheckpoints().empty());
    CHECK (f.document->createCheckpoint ("Mix A").getErrorMessage().startsWith ("Save the project first"));
    CHECK (f.document->suggestCheckpointName() == "Checkpoint 1");

    const auto folder = f.temp.root.getChildFile ("Song");
    requireOk (f.document->saveAs (folder));
    CHECK (! f.document->getCurrentCheckpoint().has_value());
    CHECK (f.document->hasChangesSinceCheckpoint()); // in no checkpoint yet

    setVolume (-3.0);
    requireOk (f.document->createCheckpoint ("Mix A"));
    CHECK (nameOf (f.document->getCurrentCheckpoint()) == "Mix A");
    CHECK (! f.document->hasChangesSinceCheckpoint());
    CHECK (f.document->hasUnsavedEdits()); // a checkpoint is not a save
    CHECK (f.document->suggestCheckpointName() == "Checkpoint 2");

    setVolume (-9.0);
    CHECK (f.document->hasChangesSinceCheckpoint());
    REQUIRE (f.session.getHistory().undo());
    CHECK (! f.document->hasChangesSinceCheckpoint());
    REQUIRE (f.session.getHistory().redo());
    requireOk (f.document->createCheckpoint ("Mix B"));
    CHECK (nameOf (f.document->getCurrentCheckpoint()) == "Mix B");
    CHECK (nameOf (f.document->getPreviousCheckpoint()) == "Mix A");

    const auto all = f.document->getCheckpoints();
    REQUIRE (all.size() == 2);

    // Switching opens the checkpoint as unsaved changes and keeps the place in the song.
    f.session.getEdit().getTransport().setPosition (te::TimePosition::fromSeconds (1.5));
    requireOk (f.document->switchToCheckpoint (all[0]));
    CHECK (volume() == -30);
    CHECK (nameOf (f.document->getCurrentCheckpoint()) == "Mix A");
    CHECK (nameOf (f.document->getPreviousCheckpoint()) == "Mix B");
    CHECK (! f.document->hasChangesSinceCheckpoint());
    CHECK (f.document->hasUnsavedEdits());
    CHECK (juce::roundToInt (f.session.getEdit().getTransport().getPosition().inSeconds() * 1000.0) == 1500);
    CHECK (! f.session.isPlaying());

    requireOk (f.document->switchToCheckpoint (f.document->getPreviousCheckpoint().value_or (project::Checkpoint {})));
    CHECK (volume() == -90);
    CHECK (nameOf (f.document->getPreviousCheckpoint()) == "Mix A");

    // The project file still holds what was saved, until the user saves.
    project::ProjectData saved;
    requireOk (project::loadProject (folder, saved));
    CHECK (juce::exactlyEqual (saved.project.mixer.inserts[0].volumeDb, 0.0f));
    requireOk (f.document->save());
    CHECK (! f.document->hasUnsavedEdits());
    CHECK (! f.document->hasChangesSinceCheckpoint());

    // Opened again, the project knows it is at Mix B: the saved project is that checkpoint.
    f.document->newProject();
    CHECK (f.document->getCheckpoints().empty());
    requireOk (f.document->open (folder));
    REQUIRE (f.document->getCurrentCheckpoint().has_value());
    CHECK (nameOf (f.document->getCurrentCheckpoint()) == "Mix B");
    CHECK (! f.document->hasChangesSinceCheckpoint());

    // Save as takes the checkpoints along.
    const auto copy = f.temp.root.getChildFile ("Song 2");
    requireOk (f.document->saveAs (copy));
    CHECK (f.document->getCheckpoints().size() == 2);
    CHECK (nameOf (f.document->getCurrentCheckpoint()) == "Mix B");
    CHECK (f.document->getCurrentCheckpoint().value_or (project::Checkpoint {}).folder.isAChildOf (copy));
    CHECK (project::Checkpoints (folder).list().size() == 2);
    CHECK (f.document->switchToCheckpoint (all[0]).failed()); // the other project's

    // Renaming and removing; removing the current one leaves the project as it is, at no checkpoint.
    const auto current = f.document->getCurrentCheckpoint().value_or (project::Checkpoint {});
    requireOk (f.document->renameCheckpoint (current, "Final"));
    CHECK (nameOf (f.document->getCurrentCheckpoint()) == "Final");
    requireOk (f.document->removeCheckpoint (f.document->getCurrentCheckpoint().value_or (project::Checkpoint {})));
    CHECK (! f.document->getCurrentCheckpoint().has_value());
    CHECK (f.document->getCheckpoints().size() == 1);
    CHECK (volume() == -90);
    CHECK (f.document->hasChangesSinceCheckpoint());
}

TEST_CASE ("An untitled project gets a lock when its first autosave is retried", "[session][document][save-safety]")
{
    Fixture f;
    const auto settings = f.temp.root.getChildFile ("settings");
    REQUIRE (settings.createDirectory());
    const auto unsaved = settings.getChildFile ("Unsaved");
    REQUIRE (unsaved.replaceWithText ("blocked"));
    f.addPattern();
    REQUIRE (f.document->autosave().failed());
    CHECK (f.document->getAutosaveError().isNotEmpty());
    CHECK (f.document->getLastAutosave() == juce::Time());
    REQUIRE (unsaved.deleteFile());
    requireOk (f.document->autosave());
    CHECK (f.document->getAutosaveError().isEmpty());
    CHECK (f.document->getLastAutosave() != juce::Time());
    const auto folders = unsaved.findChildFiles (juce::File::findDirectories, false);
    REQUIRE (folders.size() == 1);
    CHECK (project::SessionLock::getState (folders[0]) == project::SessionLock::State::openInSpinus);
    CHECK (f.document->hasUnsavedEdits());
    f.document->newProject();
    CHECK (f.document->getLastAutosave() == juce::Time());
}

TEST_CASE ("Save As protects the old checkpoints and allows retry", "[session][document][save-safety]")
{
    Fixture f;
    const auto old = f.temp.root.getChildFile ("Old");
    const auto song = f.temp.root.getChildFile ("New");
    requireOk (f.document->saveAs (old));
    requireOk (f.document->createCheckpoint ("Original mix"));
    f.document->newProject();
    f.addPattern();
    requireOk (f.document->saveAs (song));
    const auto blocked = song.getChildFile ("checkpoints");
    REQUIRE (blocked.deleteRecursively());
    REQUIRE (blocked.replaceWithText ("cannot copy a file as a checkpoint folder"));
    const auto original = project::findProjectFile (old).loadFileAsString();
    REQUIRE (f.document->saveAs (old).failed());
    CHECK (f.document->getFolder() == song);
    CHECK (project::findProjectFile (old).loadFileAsString() == original);
    CHECK (project::Checkpoints (old).find ("Original mix").has_value());
    const auto copy = f.temp.root.getChildFile ("Copy");
    REQUIRE (f.document->saveAs (copy).failed());
    CHECK_FALSE (copy.exists());
    REQUIRE (copy.createDirectory());
    REQUIRE (f.document->saveAs (copy).failed());
    CHECK (copy.getNumberOfChildFiles (juce::File::findFilesAndDirectories) == 0);
    REQUIRE (blocked.deleteFile());
    requireOk (f.document->createCheckpoint ("New mix"));
    requireOk (f.document->saveAs (copy));
    CHECK (project::Checkpoints (copy).find ("New mix").has_value());
    requireOk (f.document->saveAs (old));
    CHECK (project::Checkpoints (old).find ("New mix").has_value());
    CHECK_FALSE (project::Checkpoints (old).find ("Original mix").has_value());
}
