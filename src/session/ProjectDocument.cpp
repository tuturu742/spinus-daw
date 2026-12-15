#include "ProjectDocument.h"

#include "CheckpointAudio.h"

#include "commands/CommandRegistry.h"
#include "core/Log.h"

namespace spinus
{

namespace
{
/** Notes a step with a project in the session log: what, where, how it went and how long it took. */
juce::Result noted (const juce::String& done, const juce::String& doing, const juce::File& where, double startedMs,
                    juce::Result result)
{
    const auto took =
        " (" + juce::String (juce::roundToInt (juce::Time::getMillisecondCounterHiRes() - startedMs)) + " ms)";
    if (result.wasOk())
        core::Logs::info ("project", done + " " + where.getFullPathName() + took);
    else
        core::Logs::warning ("project", "Could not " + doing + " " + where.getFullPathName() + ": " +
                                            result.getErrorMessage() + took);
    return result;
}

double now() { return juce::Time::getMillisecondCounterHiRes(); }
} // namespace

ProjectDocument::ProjectDocument (Session& s, juce::File settingsFolder)
    : session (s), settings (std::move (settingsFolder))
{
    historyListener = session.getHistory().addListener ([this] (const commands::ChangeSet&) { historyChanged(); });
    markSaved();
    startTimer (autosaveIntervalMs);
}

ProjectDocument::~ProjectDocument()
{
    checkpointAudio = nullptr; // stops its render and its sound while the session is whole
    session.getHistory().removeListener (historyListener);
    closeCurrent();
}

juce::String ProjectDocument::getName() const
{
    return isUntitled() ? juce::String ("Untitled") : project::projectName (folder);
}

bool ProjectDocument::hasUnsavedEdits() const { return session.getHistory().getStateId() != savedStateId; }

bool ProjectDocument::hasUnsavedChanges() const
{
    if (hasUnsavedEdits())
        return true;
    // Only a device whose window was opened can have been changed by the user outside Spinus's commands.
    const auto now = session.getAdapter().captureDeviceStates();
    for (const auto& device : session.getDevicesShown())
    {
        const auto current = now.find (device);
        const auto saved = savedStates.find (device);
        if (current != now.end() && (saved == savedStates.end() || saved->second != current->second))
            return true;
    }
    return false;
}

void ProjectDocument::markSaved()
{
    savedStateId = autosavedStateId = session.getHistory().getStateId();
    savedStates = autosavedStates = session.getAdapter().captureDeviceStates();
    lastNotifiedUnsaved = false;
    sendChangeMessage();
}

void ProjectDocument::historyChanged()
{
    if (hasUnsavedEdits() != lastNotifiedUnsaved)
    {
        lastNotifiedUnsaved = ! lastNotifiedUnsaved;
        sendChangeMessage();
    }
}

void ProjectDocument::closeCurrent()
{
    lock = nullptr;
    if (untitledFolder != juce::File())
        untitledFolder.deleteRecursively();
    untitledFolder = juce::File();
    currentCheckpoint.clear();
    previousCheckpoint.clear();
    checkpointList.reset();
}

//==============================================================================
void ProjectDocument::newProject()
{
    core::Logs::info ("project", "New project");
    closeCurrent();
    damage = {};
    folder = juce::File();
    session.setProjectFolder ({});
    session.loadProject ({});
    markSaved();
}

juce::Result ProjectDocument::open (const juce::File& file)
{
    const auto started = now();
    const auto projectFolder = project::projectFolderFor (file);
    return noted ("Opened", "open", projectFolder, started, openFolder (projectFolder));
}

juce::Result ProjectDocument::openFolder (const juce::File& projectFolder)
{
    if (! project::isProjectFolder (projectFolder))
        return juce::Result::fail (projectFolder.getFullPathName() + " is not a Spinus project (no " +
                                   project::projectFileExtension + " file)");

    if (projectFolder != folder &&
        project::SessionLock::getState (projectFolder) == project::SessionLock::State::openInSpinus)
        return juce::Result::fail (projectFolder.getFileName() + " is already open in another Spinus window");

    project::ProjectData data;
    project::OpenReport report;
    if (auto r = project::loadProject (projectFolder, data, report); r.failed())
        return r;

    // A crash left the lock: drop it, the caller has already offered the autosave (findRecoveries).
    project::SessionLock::clearCrashedLock (projectFolder);

    // The saved project may be exactly one of its checkpoints: that one is where the project is at.
    const auto atCheckpoint =
        report.isDamaged() ? std::nullopt : project::Checkpoints (projectFolder).findSameAs (data.project);

    closeCurrent();
    folder = projectFolder;
    lock = std::make_unique<project::SessionLock> (folder);
    session.setProjectFolder (folder);
    session.loadProject (std::move (data));
    markSaved();
    if (atCheckpoint)
        markAtCheckpoint (atCheckpoint->getId());
    addToRecent (folder);

    damage = std::move (report);
    if (damage.isDamaged())
    {
        core::Logs::warning ("project", "Damaged project file " + damage.damagedFile.getFullPathName() +
                                            (damage.autosave != juce::File()
                                                 ? ": opened the autosave " + damage.autosave.getFileName()
                                                 : ": left out " + juce::String (damage.skipped.size()) + " things"));
        // What opened is not what the file holds: unsaved, so the user saves to repair it.
        savedStateId = 0;
        savedStates.clear();
        lastNotifiedUnsaved = true;
        sendChangeMessage();
    }
    return juce::Result::ok();
}

juce::Result ProjectDocument::collectAudioFiles (const juce::File& projectFolder)
{
    // Audio clips (Playlist and Clip Launcher) that play files from elsewhere on disk: copy the files
    // into audio/ so the project keeps working when the originals move. One undo step for all of them.
    std::map<juce::String, juce::String> copied; // absolute path -> path relative to audio/
    auto collectFrom = [&] (const model::AudioClip* audio) -> juce::Result
    {
        if (audio == nullptr || ! juce::File::isAbsolutePath (audio->file) || ! juce::File (audio->file).existsAsFile())
            return juce::Result::ok();
        if (! copied.contains (audio->file))
        {
            juce::String relative;
            if (auto r = project::importAudioFile (projectFolder, juce::File (audio->file), relative); r.failed())
                return r;
            copied[audio->file] = relative;
        }
        return juce::Result::ok();
    };

    for (auto& clip : session.getProject().playlist.clips)
        if (auto r = collectFrom (std::get_if<model::AudioClip> (&clip.content)); r.failed())
            return r;
    for (auto& clip : session.getProject().launcher.clips)
        if (auto r = collectFrom (std::get_if<model::AudioClip> (&clip.content)); r.failed())
            return r;

    if (copied.empty())
        return juce::Result::ok();

    juce::Array<juce::var> files;
    for (auto& [from, to] : copied)
    {
        auto* pair = new juce::DynamicObject();
        pair->setProperty ("from", from);
        pair->setProperty ("to", to);
        files.add (juce::var (pair));
    }
    auto* params = new juce::DynamicObject();
    params->setProperty ("files", files);
    juce::String error;
    auto command = commands::CommandRegistry::get().create ("project.relocateAudio", juce::var (params), error);
    if (command == nullptr)
        return juce::Result::fail (error);

    auto transaction = std::make_unique<commands::Transaction> ("Copy audio files into the project");
    transaction->add (std::move (command));

    // The adapter must find the copies where the clips now point.
    session.setProjectFolder (projectFolder);
    return session.getHistory().perform (std::move (transaction));
}

juce::Result ProjectDocument::save()
{
    if (isUntitled())
        return saveHere();
    const auto started = now();
    return noted ("Saved", "save", folder, started, saveHere());
}

juce::Result ProjectDocument::saveHere()
{
    if (isUntitled())
        return juce::Result::fail ("The project has no folder yet: use Save As");

    if (auto r = collectAudioFiles (folder); r.failed())
        return r;

    // The damaged file is replaced only now, by the user's save, and a copy of it stays.
    const bool overDamaged =
        damage.isDamaged() && damage.damagedFile.existsAsFile() && damage.damagedFile.getParentDirectory() == folder;
    if (overDamaged && project::keepDamagedCopy (damage.damagedFile) == juce::File())
        return juce::Result::fail ("Spinus could not keep a copy of the damaged " + damage.damagedFile.getFileName() +
                                   project::describeWriteProblem (folder));

    if (auto r = project::saveProject (folder, session.captureProjectData()); r.failed())
        return r;

    damage = {};
    if (lock == nullptr)
        lock = std::make_unique<project::SessionLock> (folder);
    markSaved();
    addToRecent (folder);
    return juce::Result::ok();
}

juce::Result ProjectDocument::saveAs (juce::File newFolder)
{
    if (newFolder.hasFileExtension (project::projectFileExtension))
        newFolder = newFolder.withFileExtension ({});

    if (newFolder == folder)
        return save();

    const auto started = now();
    return noted ("Saved as", "save as", newFolder, started, saveIntoNewFolder (newFolder));
}

juce::Result ProjectDocument::saveIntoNewFolder (juce::File newFolder)
{
    if (newFolder.existsAsFile())
        return juce::Result::fail (newFolder.getFullPathName() + " is a file, not a project folder");

    // A project is a whole folder: never mix one into a folder of other things.
    if (newFolder.isDirectory() && ! project::isProjectFolder (newFolder) &&
        newFolder.getNumberOfChildFiles (juce::File::findFilesAndDirectories) > 0)
        return juce::Result::fail (newFolder.getFullPathName() +
                                   " already has other files in it. Choose a new name for the project.");

    if (project::SessionLock::getState (newFolder) == project::SessionLock::State::openInSpinus)
        return juce::Result::fail (newFolder.getFileName() + " is open in another Spinus window");

    // The audio files the project uses come along (the cache does not: it is rebuilt when needed). Saving over
    // another project (Replace), a file of the same name there is that project's, not this one's: replaced.
    if (! isUntitled())
    {
        const auto oldAudio = folder.getChildFile ("audio");
        for (auto& file : oldAudio.findChildFiles (juce::File::findFiles, true))
        {
            const auto target = newFolder.getChildFile ("audio").getChildFile (file.getRelativePathFrom (oldAudio));
            if (target.existsAsFile() && target.getSize() == file.getSize() && target.hasIdenticalContentTo (file))
                continue;
            if (! target.getParentDirectory().createDirectory() || ! file.copyFileTo (target))
                return juce::Result::fail ("cannot copy " + file.getFullPathName() + " into the new project" +
                                           project::describeWriteProblem (target));
        }
    }

    const auto oldProjectFolder = session.getProjectFolder();
    const auto stateBeforeCollect = session.getHistory().getStateId();
    if (auto r = collectAudioFiles (newFolder); r.failed())
        return r;

    if (auto r = project::saveProject (newFolder, session.captureProjectData()); r.failed())
    {
        session.setProjectFolder (oldProjectFolder);
        if (session.getHistory().getStateId() != stateBeforeCollect)
            session.getHistory().undo();
        return r;
    }

    // The checkpoints are part of the project: they come along too (those of a project saved over are replaced).
    auto current = currentCheckpoint, previous = previousCheckpoint;
    auto checkpointId = checkpointStateId;
    auto states = std::move (checkpointStates);
    const auto newCheckpoints = project::Checkpoints (newFolder).getFolder();
    newCheckpoints.deleteRecursively();
    if (! isUntitled())
        if (const auto old = project::Checkpoints (folder).getFolder(); old.isDirectory())
            if (! old.copyDirectoryTo (newCheckpoints))
            {
                core::Logs::warning ("project", "Could not copy the checkpoints to " + newFolder.getFullPathName());
                current.clear();
                previous.clear();
                checkpointId = 0;
                states.clear();
            }

    closeCurrent();
    currentCheckpoint = std::move (current);
    previousCheckpoint = std::move (previous);
    checkpointStateId = checkpointId;
    checkpointStates = std::move (states);
    damage = {}; // the damaged file stays as it was, in the old folder
    folder = std::move (newFolder);
    session.setProjectFolder (folder);
    lock = std::make_unique<project::SessionLock> (folder);
    markSaved();
    addToRecent (folder);
    return juce::Result::ok();
}

//==============================================================================
juce::Result ProjectDocument::autosave()
{
    const auto stateId = session.getHistory().getStateId();
    auto data = session.captureProjectData();
    if (stateId == autosavedStateId && data.deviceStates == autosavedStates)
        return juce::Result::ok();
    const auto started = now();

    if (isUntitled() && untitledFolder == juce::File())
    {
        const auto now = juce::Time::getCurrentTime();
        untitledFolder =
            getUnsavedRoot().getChildFile (now.formatted ("Untitled %Y%m%d-%H%M%S")).getNonexistentSibling (true);
        if (! untitledFolder.createDirectory())
            return noted ("Autosaved", "autosave", untitledFolder, started,
                          juce::Result::fail ("Spinus could not create the folder " + untitledFolder.getFullPathName() +
                                              project::describeWriteProblem (untitledFolder)));
        lock = std::make_unique<project::SessionLock> (untitledFolder);
    }

    auto states = data.deviceStates;
    const auto where = isUntitled() ? untitledFolder : folder;
    if (auto r = project::Autosaves (where).save (data); r.failed())
        return noted ("Autosaved", "autosave", where, started, r);

    autosavedStateId = stateId;
    autosavedStates = std::move (states);
    return noted ("Autosaved", "autosave", where, started, juce::Result::ok());
}

void ProjectDocument::timerCallback()
{
    // A failed autosave is retried next time; the user's own saves report their problems.
    if (const auto result = autosave(); result.failed())
        core::Logs::warning ("project", "Autosave failed: " + result.getErrorMessage());
}

juce::String ProjectDocument::describeDamage() const
{
    if (! damage.isDamaged())
        return {};

    const auto file = damage.damagedFile.getFileName();
    juce::String text;
    if (damage.autosave != juce::File())
        text << file << " was damaged and could not be read; Spinus opened the autosave from "
             << damage.autosaveTime.toString (true, true, false, true) << " instead.";
    else
    {
        text << file << " was damaged; Spinus opened everything it could read.";
        if (! damage.skipped.isEmpty())
        {
            constexpr int shown = 12;
            text << " Left out or set back:\n";
            for (int i = 0; i < juce::jmin (shown, damage.skipped.size()); ++i)
                text << "\n- " << damage.skipped[i];
            if (damage.skipped.size() > shown)
                text << "\n- and " << (damage.skipped.size() - shown) << " more";
            text << "\n";
        }
    }
    text << "\nSave to repair it. The damaged file is not changed until you save; then a copy of it stays beside the "
            "project as "
         << file << ".damaged.";
    return text;
}

//==============================================================================
std::optional<ProjectDocument::Recovery> ProjectDocument::findRecovery (const juce::File& projectFolder, bool untitled)
{
    if (! project::SessionLock::previousSessionCrashed (projectFolder))
        return std::nullopt;

    const project::Autosaves autosaves (projectFolder);
    const auto all = autosaves.list();
    const auto newest =
        untitled ? (all.isEmpty() ? std::optional<juce::File>() : all.getFirst()) : autosaves.findNewerThanSaved();
    if (! newest.has_value())
        return std::nullopt;

    return Recovery { projectFolder, *newest, untitled,
                      untitled ? juce::String ("Untitled") : project::projectName (projectFolder),
                      project::findProjectFile (*newest).getLastModificationTime() };
}

bool ProjectDocument::isOpenInSpinus (const juce::File& projectFileOrFolder)
{
    const auto folder = project::projectFolderFor (projectFileOrFolder);
    return folder.isDirectory() && project::SessionLock::getState (folder) == project::SessionLock::State::openInSpinus;
}

std::vector<ProjectDocument::Recovery> ProjectDocument::findRecoveries() const
{
    std::vector<Recovery> result;

    auto consider = [&] (const juce::File& projectFolder, bool untitled)
    {
        if (projectFolder != folder && projectFolder != untitledFolder)
            if (auto r = findRecovery (projectFolder, untitled))
                result.push_back (std::move (*r));
    };

    for (auto& recent : getRecentProjects())
        consider (recent, false);
    for (auto& unsaved : getUnsavedRoot().findChildFiles (juce::File::findDirectories, false))
        consider (unsaved, true);

    std::sort (result.begin(), result.end(), [] (auto& a, auto& b) { return a.time > b.time; });
    for (const auto& r : result)
        core::Logs::info ("project", "Crashed with unsaved work: " + r.projectFolder.getFullPathName() +
                                         " (autosaved " + r.time.formatted ("%Y-%m-%d %H:%M") + ")");
    return result;
}

juce::Result ProjectDocument::recover (const Recovery& recovery)
{
    project::ProjectData data;
    if (auto r = project::loadProject (recovery.autosave, data); r.failed())
        return noted ("Recovered", "recover", recovery.autosave, now(), r);
    core::Logs::info ("project", "Recovered " + recovery.projectFolder.getFullPathName() + " from " +
                                     recovery.autosave.getFileName());

    closeCurrent();
    damage = {};
    project::SessionLock::clearCrashedLock (recovery.projectFolder);

    if (recovery.untitled)
    {
        // Carry on in the crashed project's folder: its autosaves stay until the project is saved.
        folder = juce::File();
        untitledFolder = recovery.projectFolder;
        lock = std::make_unique<project::SessionLock> (untitledFolder);
    }
    else
    {
        folder = recovery.projectFolder;
        lock = std::make_unique<project::SessionLock> (folder);
        addToRecent (folder);
    }

    session.setProjectFolder (folder);
    session.loadProject (std::move (data));
    markSaved();

    // The recovered work is not in the saved project yet.
    savedStateId = 0;
    savedStates.clear();
    lastNotifiedUnsaved = true;
    sendChangeMessage();
    return juce::Result::ok();
}

void ProjectDocument::discard (const Recovery& recovery)
{
    core::Logs::info ("project", "Not recovered (the user chose so): " + recovery.projectFolder.getFullPathName());
    if (recovery.untitled)
        recovery.projectFolder.deleteRecursively();
    else
        project::SessionLock::clearCrashedLock (recovery.projectFolder);
}

//==============================================================================
std::vector<project::Checkpoint> ProjectDocument::getCheckpoints() const
{
    if (isUntitled())
        return {};
    if (! checkpointList.has_value())
        checkpointList = project::Checkpoints (folder).list();
    return checkpointList.value_or (std::vector<project::Checkpoint>());
}

namespace
{
std::optional<project::Checkpoint> withId (const std::vector<project::Checkpoint>& all, const juce::String& id)
{
    for (auto& c : all)
        if (id.isNotEmpty() && c.getId() == id)
            return c;
    return std::nullopt;
}
} // namespace

std::optional<project::Checkpoint> ProjectDocument::getCurrentCheckpoint() const
{
    return withId (getCheckpoints(), currentCheckpoint);
}

std::optional<project::Checkpoint> ProjectDocument::getPreviousCheckpoint() const
{
    return withId (getCheckpoints(), previousCheckpoint);
}

void ProjectDocument::markAtCheckpoint (const juce::String& id)
{
    if (id != currentCheckpoint && currentCheckpoint.isNotEmpty())
        previousCheckpoint = currentCheckpoint;
    currentCheckpoint = id;
    checkpointStateId = session.getHistory().getStateId();
    checkpointStates = session.getAdapter().captureDeviceStates();
    sendChangeMessage();
}

bool ProjectDocument::hasChangesSinceCheckpoint() const
{
    if (! getCurrentCheckpoint().has_value() || session.getHistory().getStateId() != checkpointStateId)
        return true;
    const auto now = session.getAdapter().captureDeviceStates();
    for (const auto& device : session.getDevicesShown())
    {
        const auto current = now.find (device);
        const auto kept = checkpointStates.find (device);
        if (current != now.end() && (kept == checkpointStates.end() || kept->second != current->second))
            return true;
    }
    return false;
}

juce::String ProjectDocument::suggestCheckpointName() const
{
    const auto all = getCheckpoints();
    for (int n = (int)all.size() + 1;; ++n)
    {
        const auto name = "Checkpoint " + juce::String (n);
        if (std::none_of (all.begin(), all.end(), [&] (const auto& c) { return c.name.equalsIgnoreCase (name); }))
            return name;
    }
}

juce::Result ProjectDocument::createCheckpoint (const juce::String& name)
{
    if (isUntitled())
        return juce::Result::fail ("Save the project first: checkpoints are kept in the project's folder");
    const auto started = now();
    project::Checkpoint made;
    if (auto r = project::Checkpoints (folder).create (name, session.captureProjectData(), &made); r.failed())
        return noted ("Made a checkpoint in", "make a checkpoint in", folder, started, r);
    checkpointList.reset();
    markAtCheckpoint (made.getId());
    return noted ("Made the checkpoint " + made.name + " in", "make a checkpoint in", folder, started,
                  juce::Result::ok());
}

CheckpointAudio& ProjectDocument::getCheckpointAudio()
{
    if (checkpointAudio == nullptr)
        checkpointAudio = std::make_unique<CheckpointAudio> (*this);
    return *checkpointAudio;
}

juce::Result ProjectDocument::loadCheckpoint (const project::Checkpoint& checkpoint, project::ProjectData& result)
{
    return project::Checkpoints::load (checkpoint, result);
}

juce::Result ProjectDocument::switchToCheckpoint (const project::Checkpoint& checkpoint)
{
    if (isUntitled() || checkpoint.folder.getParentDirectory() != project::Checkpoints (folder).getFolder())
        return juce::Result::fail (checkpoint.name + " is not a checkpoint of this project");
    const auto started = now();
    project::ProjectData data;
    if (auto r = loadCheckpoint (checkpoint, data); r.failed())
        return noted ("Switched to the checkpoint", "switch to the checkpoint", checkpoint.folder, started, r);

    // Heard one after the other: playback carries on where it was.
    auto& transport = session.getEdit().getTransport();
    const auto position = transport.getPosition();
    const bool wasPlaying = session.isPlaying();

    session.loadProject (std::move (data));
    autosavedStateId = session.getHistory().getStateId();
    autosavedStates = session.getAdapter().captureDeviceStates();
    markAtCheckpoint (checkpoint.getId());

    // What is open is not what the project file holds, until the user saves.
    savedStateId = 0;
    savedStates.clear();
    lastNotifiedUnsaved = true;
    sendChangeMessage();

    transport.setPosition (position);
    if (wasPlaying)
        session.play();
    return noted ("Switched to the checkpoint", "switch to the checkpoint", checkpoint.folder, started,
                  juce::Result::ok());
}

juce::Result ProjectDocument::removeCheckpoint (const project::Checkpoint& checkpoint)
{
    if (isUntitled() || checkpoint.folder.getParentDirectory() != project::Checkpoints (folder).getFolder())
        return juce::Result::fail (checkpoint.name + " is not a checkpoint of this project");
    auto removed = project::Checkpoints::remove (checkpoint);
    checkpointList.reset();
    if (removed.failed())
        return removed;
    core::Logs::info ("project", "Removed the checkpoint " + checkpoint.name + " of " + folder.getFullPathName());
    if (currentCheckpoint == checkpoint.getId())
        currentCheckpoint.clear();
    if (previousCheckpoint == checkpoint.getId())
        previousCheckpoint.clear();
    sendChangeMessage();
    return juce::Result::ok();
}

juce::Result ProjectDocument::renameCheckpoint (const project::Checkpoint& checkpoint, const juce::String& newName)
{
    if (isUntitled() || checkpoint.folder.getParentDirectory() != project::Checkpoints (folder).getFolder())
        return juce::Result::fail (checkpoint.name + " is not a checkpoint of this project");
    auto r = project::Checkpoints (folder).rename (checkpoint, newName);
    checkpointList.reset();
    if (r.wasOk())
        sendChangeMessage();
    return r;
}

//==============================================================================
juce::Array<juce::File> ProjectDocument::getRecentProjects() const
{
    juce::StringArray lines;
    getRecentListFile().readLines (lines);

    juce::Array<juce::File> result;
    for (auto& line : lines)
        if (juce::File::isAbsolutePath (line) && project::isProjectFolder (juce::File (line)))
            result.addIfNotAlreadyThere (juce::File (line));
    return result;
}

void ProjectDocument::addToRecent (const juce::File& projectFolder)
{
    auto recent = getRecentProjects();
    recent.removeAllInstancesOf (projectFolder);
    recent.insert (0, projectFolder);
    recent.resize (juce::jmin (recent.size(), maxRecentProjects));

    juce::StringArray lines;
    for (auto& f : recent)
        lines.add (f.getFullPathName());
    if (settings.createDirectory())
        getRecentListFile().replaceWithText (lines.joinIntoString ("\n") + "\n");
}

void ProjectDocument::clearRecentProjects() { getRecentListFile().deleteFile(); }

} // namespace spinus
