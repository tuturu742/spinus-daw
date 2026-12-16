#include "ProjectFiles.h"
#include "ProjectSave.h"
#include "SaveJournal.h"

#if JUCE_WINDOWS
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>
#endif

#include "model/ModelJson.h"

#include <filesystem>

namespace spinus::project
{

namespace
{

const char* const legacyProjectJson = "project.json"; // projects saved in the older project format
const char* const autosaveProjectFile = "project.spn";
const char* const statesFolder = "plugin-states";
const char* const audioFolder = "audio";
const char* const cacheFolder = "cache";
const char* const autosaveFolder = ".autosave";
const char* const lockName = ".session.lock";
const char* const checkpointsFolder = "checkpoints";
const char* const checkpointInfoFile = "checkpoint.json";

/** Files written beside their targets, put in place together once all of them are written: a save that fails
    (a full disk, a folder that is read-only) leaves every target as it was. */
class PendingFiles
{
public:
    /** Writes `data` to a temporary file next to `target`. */
    juce::Result write (const juce::File& target, const void* data, size_t size)
    {
        if (! target.getParentDirectory().createDirectory())
            return juce::Result::fail ("Spinus could not create the folder " +
                                       target.getParentDirectory().getFullPathName() +
                                       describeWriteProblem (target.getParentDirectory()));

        auto temp = std::make_unique<juce::TemporaryFile> (target, juce::TemporaryFile::useHiddenFile);
        {
            juce::FileOutputStream out (temp->getFile());
            bool written = ! out.failedToOpen() && out.write (data, size);
            if (written)
            {
                out.flush();
                written = out.getStatus().wasOk();
            }
            if (! written)
                return juce::Result::fail ("Spinus could not write " + target.getFullPathName() +
                                           describeWriteProblem (target));
        }
        files.emplace_back (std::move (temp));
        return juce::Result::ok();
    }

    juce::Result copy (const juce::File& source, const juce::File& target)
    {
        auto temp = std::make_unique<juce::TemporaryFile> (target, juce::TemporaryFile::useHiddenFile);
        if (! target.getParentDirectory().createDirectory() || target.isDirectory() ||
            ! source.copyFileTo (temp->getFile()))
            return juce::Result::fail ("Spinus could not copy " + source.getFullPathName() + " into the project" +
                                       describeWriteProblem (target));
        files.emplace_back (std::move (temp));
        return juce::Result::ok();
    }

    /** Renames every file into place, in the order written. */
    juce::Result commit (SaveJournal* journal)
    {
        if (journal != nullptr)
        {
            for (const auto& file : files)
                if (auto r = journal->protect (*file); r.failed())
                    return r;
            if (auto r = journal->begin(); r.failed())
                return r;
        }
        for (auto& temp : files)
            if (! temp->overwriteTargetFileWithTemporary())
                return juce::Result::fail ("Spinus could not replace " + temp->getTargetFile().getFullPathName() +
                                           describeWriteProblem (temp->getTargetFile()));
        files.clear();
        return journal != nullptr ? journal->finish() : juce::Result::ok();
    }

private:
    std::vector<std::unique_ptr<juce::TemporaryFile>> files; // deleted unless committed
};

juce::String stateFileName (model::DeviceId id) { return juce::String (id.value) + ".bin"; }

juce::Result writeModelAndStates (const juce::File& folder, const juce::File& modelFile, const ProjectData& data,
                                  bool removeStaleStates, PendingFiles pending = {}, SaveJournal* journal = nullptr)
{
    const auto states = folder.getChildFile (statesFolder);

    // Everything is written first, then put in place: plugin states before the .spn file, so the folder holds a
    // loadable project at every moment, and nothing is replaced if anything could not be written.
    for (auto& [id, block] : data.deviceStates)
        if (auto r = pending.write (states.getChildFile (stateFileName (id)), block.getData(), block.getSize());
            r.failed())
            return r;

    const auto json = model::toJsonText (data.project) + "\n";
    if (auto r = pending.write (modelFile, json.toRawUTF8(), json.getNumBytesAsUTF8()); r.failed())
        return r;

    if (auto r = pending.commit (journal); r.failed())
        return r;

    if (removeStaleStates)
        for (auto& file : states.findChildFiles (juce::File::findFiles, false, "*.bin"))
            if (! data.deviceStates.contains (
                    model::DeviceId { (uint32_t)file.getFileNameWithoutExtension().getIntValue() }))
                file.deleteFile();

    return juce::Result::ok();
}

void readStates (const juce::File& folder, ProjectData& data)
{
    for (auto& stateFile : folder.getChildFile (statesFolder).findChildFiles (juce::File::findFiles, false, "*.bin"))
    {
        const auto id = model::DeviceId { (uint32_t)stateFile.getFileNameWithoutExtension().getIntValue() };
        juce::MemoryBlock block;
        if (id.isValid() && stateFile.loadFileAsData (block))
            data.deviceStates[id] = std::move (block);
    }
}

juce::Result readModelAndStates (const juce::File& folder, ProjectData& result)
{
    const auto file = findProjectFile (folder);
    if (! file.existsAsFile())
        return juce::Result::fail ("no " + juce::String (projectFileExtension) + " project file in " +
                                   folder.getFullPathName());

    ProjectData data;
    const auto text = file.loadFileAsString(); // stops at a zero byte: a file of zeros reads as empty
    juce::String problem;
    if (text.trim().isEmpty())
        problem = "the file is empty. It was cut off, for example by a crash or a full disk while it was saved.";
    else if (auto r = model::fromJsonText (text, data.project); r.failed())
        problem = r.getErrorMessage();

    if (problem.isNotEmpty())
    {
        auto message = file.getFullPathName() + ": " + problem;
        // The work is not all gone: say where the autosaves are (only a project folder has them).
        if (const auto autosaves = Autosaves (folder).list(); ! autosaves.isEmpty())
            message << "\n\nAutosaved copies of this project are kept in its hidden .autosave folder; the newest is "
                    << autosaves.getFirst().getFullPathName() << ".";
        return juce::Result::fail (message);
    }

    readStates (folder, data);
    result = std::move (data);
    return juce::Result::ok();
}

} // namespace

//==============================================================================
juce::String describeWriteProblem (const juce::File& target)
{
    // The nearest folder that exists: where the file or the missing folders would be made.
    auto existing = target;
    while (! existing.exists() && existing.getParentDirectory() != existing)
        existing = existing.getParentDirectory();
    if (! existing.exists())
        return ": " + target.getFullPathName() + " is on a drive or folder that is not there (was it removed?)";

    if (existing != target && existing.existsAsFile())
        return ": " + existing.getFullPathName() + " is a file, not a folder";
    // A file is saved as a new file beside it, renamed over it: that needs the folder writable, not the file.
    if (existing == target && target.existsAsFile() && ! target.getParentDirectory().hasWriteAccess())
        return ": you have no permission to write in " + target.getParentDirectory().getFullPathName();
    if (! existing.hasWriteAccess())
        return existing == target && target.existsAsFile()
                   ? ": the file is read-only"
                   : ": you have no permission to write in " +
                         (existing.isDirectory() ? existing : existing.getParentDirectory()).getFullPathName();
    if (const auto free = existing.getBytesFreeOnVolume(); free > 0 && free < (juce::int64)1024 * 1024)
        return ": the disk is full";
    return {};
}

juce::String projectName (const juce::File& folder)
{
    const auto name = folder.getFileName();
    return name.endsWithIgnoreCase (".spinus") ? name.dropLastCharacters (7) : name;
}

juce::File findProjectFile (const juce::File& folder)
{
    auto named = folder.getChildFile (projectName (folder) + projectFileExtension);
    if (named.existsAsFile())
        return named;

    auto others = folder.findChildFiles (juce::File::findFiles, false, juce::String ("*") + projectFileExtension);
    others.sort();
    if (! others.isEmpty())
        return others.getFirst();

    return folder.getChildFile (legacyProjectJson).existsAsFile() ? folder.getChildFile (legacyProjectJson) : named;
}

juce::File projectFolderFor (const juce::File& chosen)
{
    if (chosen.existsAsFile() &&
        (chosen.hasFileExtension (projectFileExtension) || chosen.getFileName() == legacyProjectJson))
        return chosen.getParentDirectory();
    return chosen;
}

juce::Result saveProject (const juce::File& folder, const ProjectData& data)
{
    return ProjectSave (folder).write (data);
}

void ProjectSave::includeProject (const juce::File& original)
{
    if (original == juce::File())
    {
        checkpoints = juce::File();
        return;
    }
    checkpoints = original.getChildFile (checkpointsFolder);
    const auto oldAudio = original.getChildFile (audioFolder);
    for (const auto& file : oldAudio.findChildFiles (juce::File::findFiles, true))
    {
        const auto target = folder.getChildFile (audioFolder).getChildFile (file.getRelativePathFrom (oldAudio));
        if (! target.existsAsFile() || target.getSize() != file.getSize() || ! target.hasIdenticalContentTo (file))
            copies.emplace (target, file);
    }
}

juce::String ProjectSave::collect (const juce::File& source)
{
    const auto audio = folder.getChildFile (audioFolder);
    auto target = audio.getChildFile (source.getFileName());
    // Resolve collisions against both existing files and other takes in this save.
    for (int n = 2;; ++n)
    {
        const auto planned = copies.find (target);
        const auto& existing = planned == copies.end() ? target : planned->second;
        if (planned == copies.end() && ! target.exists())
        {
            copies.emplace (target, source);
            return target.getFileName();
        }
        if (existing.existsAsFile() && existing.getSize() == source.getSize() &&
            existing.hasIdenticalContentTo (source))
            return target.getFileName();
        target = audio.getChildFile (source.getFileNameWithoutExtension() + "(" + juce::String (n) + ")" +
                                     source.getFileExtension());
    }
}

juce::Result ProjectSave::write (const ProjectData& data) const
{
    // Build a new project beside its destination. On failure the user can retry with the same name.
    if (checkpoints && ! folder.exists())
    {
        const auto stage = folder.getSiblingFile (".spinus-new-" + juce::Uuid().toString());
        const juce::ScopeGuard cleanup { [&] { stage.deleteRecursively(); } };
        ProjectSave next (stage.getChildFile (folder.getFileName()));
        next.checkpoints = checkpoints;
        for (const auto& [target, source] : copies)
            next.copies.emplace (next.folder.getChildFile (target.getRelativePathFrom (folder)), source);
        if (auto r = next.writeHere (data); r.failed())
            return r;
        return SaveJournal::installNew (next.folder, folder);
    }
    const bool emptyDestination =
        checkpoints && folder.isDirectory() && folder.getNumberOfChildFiles (juce::File::findFilesAndDirectories) == 0;
    const auto result = writeHere (data);
    if (emptyDestination && result.failed())
    {
        // Leave a user-created empty folder reusable. Only remove empty directories we created.
        for (const auto* name : { audioFolder, statesFolder })
        {
            const auto directory = folder.getChildFile (name);
            if (directory.isDirectory() && ! directory.isSymbolicLink())
                directory.deleteFile();
        }
    }
    return result;
}

juce::Result ProjectSave::writeHere (const ProjectData& data) const
{
    if (! folder.createDirectory())
        return juce::Result::fail ("Spinus could not create the folder " + folder.getFullPathName() +
                                   describeWriteProblem (folder));

    if (auto r = SaveJournal::recover (folder); r.failed())
        return r;
    if (auto r = folder.getChildFile (audioFolder).createDirectory(); r.failed())
        return r;

    // Keep the .spn file's name if the folder was renamed; an older project gets a .spn in place of
    // its project.json, removed once the .spn is written.
    auto modelFile = findProjectFile (folder);
    if (! modelFile.hasFileExtension (projectFileExtension))
        modelFile = folder.getChildFile (projectName (folder) + projectFileExtension);

    SaveJournal journal (folder);
    if (checkpoints)
        if (auto r = journal.prepareCheckpoints (*checkpoints); r.failed())
            return r;
    PendingFiles pending;
    for (const auto& [target, source] : copies)
        if (auto r = pending.copy (source, target); r.failed())
            return r;
    if (auto r = writeModelAndStates (folder, modelFile, data, true, std::move (pending), &journal); r.failed())
    {
        if (auto rollback = journal.rollback(); rollback.failed())
            return juce::Result::fail (r.getErrorMessage() + ". Recovery is pending. " + rollback.getErrorMessage());
        return r;
    }

    folder.getChildFile (legacyProjectJson).deleteFile();
    return juce::Result::ok();
}

juce::Result loadProject (const juce::File& folder, ProjectData& result)
{
    if (! folder.isDirectory())
        return juce::Result::fail (folder.getFullPathName() + " is not a project folder");

    if (auto r = SaveJournal::recover (folder); r.failed())
        return r;
    return readModelAndStates (folder, result);
}

juce::Result loadProject (const juce::File& folder, ProjectData& result, OpenReport& report)
{
    report = {};
    auto strict = loadProject (folder, result);
    const auto file = findProjectFile (folder);
    if (strict.wasOk() || folder.getChildFile (".spinus-rollback").exists() || ! folder.isDirectory() ||
        ! file.existsAsFile())
        return strict;

    // Damaged. First what the file itself still holds, if it is a project at all.
    juce::var json;
    if (const auto text = file.loadFileAsString(); text.trim().isNotEmpty() && juce::JSON::parse (text, json).wasOk())
    {
        // From a newer Spinus: not damaged, and an older autosave would lose that work.
        if ((int)json.getProperty ("schemaVersion", 0) > model::Project::currentSchemaVersion)
            return strict;

        ProjectData data;
        juce::StringArray skipped;
        if (model::fromJsonSalvaging (json, data.project, skipped).wasOk())
        {
            readStates (folder, data);
            report.damagedFile = file;
            report.skipped = std::move (skipped);
            result = std::move (data);
            return juce::Result::ok();
        }
    }

    // Unreadable: the newest autosave that opens.
    for (const auto& autosave : Autosaves (folder).list())
    {
        ProjectData data;
        if (readModelAndStates (autosave, data).wasOk())
        {
            report.damagedFile = file;
            report.autosave = autosave;
            report.autosaveTime = findProjectFile (autosave).getLastModificationTime();
            result = std::move (data);
            return juce::Result::ok();
        }
    }
    return strict;
}

juce::File keepDamagedCopy (const juce::File& damagedFile)
{
    if (! damagedFile.existsAsFile())
        return {};
    auto copy = damagedFile.getSiblingFile (damagedFile.getFileName() + ".damaged");
    if (copy.exists())
        copy = copy.getNonexistentSibling (false);
    return damagedFile.copyFileTo (copy) ? copy : juce::File();
}

juce::Result importAudioFile (const juce::File& folder, const juce::File& source, juce::String& relativePath)
{
    if (! source.existsAsFile())
        return juce::Result::fail (source.getFullPathName() + " does not exist");

    const auto audio = folder.getChildFile (audioFolder);
    if (! audio.createDirectory())
        return juce::Result::fail ("Spinus could not create the folder " + audio.getFullPathName() +
                                   describeWriteProblem (audio));

    auto target = audio.getChildFile (source.getFileName());

    // Same name, different content: keep both ("kick(2).wav").
    if (target.existsAsFile() && target.getSize() == source.getSize() && target.hasIdenticalContentTo (source))
    {
        relativePath = target.getFileName();
        return juce::Result::ok();
    }

    if (target.exists())
        target = target.getNonexistentSibling (true);

    if (! source.copyFileTo (target))
        return juce::Result::fail ("Spinus could not copy " + source.getFullPathName() + " into the project" +
                                   describeWriteProblem (target));

    relativePath = target.getFileName();
    return juce::Result::ok();
}

//==============================================================================
Checkpoints::Checkpoints (juce::File projectFolder) : folder (std::move (projectFolder)) {}

juce::File Checkpoints::getFolder() const { return folder.getChildFile (checkpointsFolder); }

std::vector<Checkpoint> Checkpoints::list() const
{
    std::vector<Checkpoint> result;
    for (auto& dir : getFolder().findChildFiles (juce::File::findDirectories, false))
    {
        if (! isProjectFolder (dir))
            continue;
        const auto info = juce::JSON::parse (dir.getChildFile (checkpointInfoFile));
        Checkpoint c { dir, info.getProperty ("name", {}).toString().trim(),
                       juce::Time::fromISO8601 (info.getProperty ("created", {}).toString()) };
        // A folder without its checkpoint.json (copied in by hand, or the file was lost) is still a checkpoint.
        if (c.name.isEmpty())
            c.name = dir.getFileName();
        if (c.created == juce::Time())
            c.created = findProjectFile (dir).getLastModificationTime();
        result.push_back (std::move (c));
    }
    // Folder names sort by time.
    std::sort (result.begin(), result.end(), [] (const Checkpoint& a, const Checkpoint& b)
               { return a.folder.getFileName().compareNatural (b.folder.getFileName()) < 0; });
    return result;
}

std::optional<Checkpoint> Checkpoints::find (const juce::String& nameOrId) const
{
    const auto all = list();
    for (auto& c : all)
        if (c.name.equalsIgnoreCase (nameOrId.trim()))
            return c;
    for (auto& c : all)
        if (c.getId() == nameOrId.trim())
            return c;
    return std::nullopt;
}

std::optional<Checkpoint> Checkpoints::findSameAs (const model::Project& project) const
{
    auto all = list();
    if (all.empty())
        return std::nullopt;
    const auto text = model::toJsonText (project) + "\n";
    const auto size = (juce::int64)text.getNumBytesAsUTF8();
    for (auto it = all.rbegin(); it != all.rend(); ++it)
        if (const auto file = findProjectFile (it->folder); file.getSize() == size && file.loadFileAsString() == text)
            return *it;
    return std::nullopt;
}

namespace
{
juce::Result writeCheckpointInfo (const Checkpoint& c)
{
    auto* info = new juce::DynamicObject();
    const juce::var json (info);
    info->setProperty ("name", c.name);
    info->setProperty ("created", c.created.toISO8601 (true));
    const auto file = c.folder.getChildFile (checkpointInfoFile);
    if (! file.replaceWithText (juce::JSON::toString (json) + "\n"))
        return juce::Result::fail ("Spinus could not write " + file.getFullPathName() + describeWriteProblem (file));
    return juce::Result::ok();
}

/** A state file that another checkpoint already holds becomes one file on disk with two names. */
void shareSameStates (const Checkpoint& made, const std::vector<Checkpoint>& others)
{
    for (auto& state : made.folder.getChildFile (statesFolder).findChildFiles (juce::File::findFiles, false, "*.bin"))
        for (auto it = others.rbegin(); it != others.rend(); ++it)
        {
            const auto same = it->folder.getChildFile (statesFolder).getChildFile (state.getFileName());
            if (! same.existsAsFile() || same.getSize() != state.getSize() || ! same.hasIdenticalContentTo (state))
                continue;
            // Linked under a temporary name first: the checkpoint is whole at every moment.
            const auto temp = state.getSiblingFile (state.getFileName() + ".link");
            std::error_code error;
            const auto path = [] (const juce::File& f)
            { return std::filesystem::path (std::wstring (f.getFullPathName().toWideCharPointer())); };
            std::filesystem::create_hard_link (path (same), path (temp), error);
            if (! error && ! temp.moveFileTo (state))
                temp.deleteFile();
            break;
        }
}
} // namespace

juce::Result Checkpoints::create (const juce::String& wanted, const ProjectData& data, Checkpoint* made)
{
    const auto name = wanted.trim();
    if (name.isEmpty())
        return juce::Result::fail ("A checkpoint needs a name");
    const auto others = list();
    for (auto& c : others)
        if (c.name.equalsIgnoreCase (name))
            return juce::Result::fail ("There is already a checkpoint named " + c.name + ": choose another name");

    const auto now = juce::Time::getCurrentTime();
    Checkpoint c { getFolder()
                       .getChildFile (now.formatted ("%Y%m%d-%H%M%S-") +
                                      juce::String (now.getMilliseconds()).paddedLeft ('0', 3))
                       .getNonexistentSibling (false),
                   name, now };

    auto r = writeModelAndStates (c.folder, c.folder.getChildFile (autosaveProjectFile), data, false);
    if (r.wasOk())
        r = writeCheckpointInfo (c);
    if (r.failed())
    {
        c.folder.deleteRecursively(); // half a checkpoint is none
        return r;
    }

    shareSameStates (c, others);
    if (made != nullptr)
        *made = std::move (c);
    return juce::Result::ok();
}

juce::Result Checkpoints::rename (const Checkpoint& checkpoint, const juce::String& wanted) const
{
    const auto name = wanted.trim();
    if (name.isEmpty())
        return juce::Result::fail ("A checkpoint needs a name");
    for (auto& c : list())
        if (c.name.equalsIgnoreCase (name) && ! (c == checkpoint))
            return juce::Result::fail ("There is already a checkpoint named " + c.name + ": choose another name");
    auto renamed = checkpoint;
    renamed.name = name;
    return writeCheckpointInfo (renamed);
}

juce::Result Checkpoints::load (const Checkpoint& checkpoint, ProjectData& result)
{
    return readModelAndStates (checkpoint.folder, result);
}

juce::Result Checkpoints::remove (const Checkpoint& checkpoint)
{
    // Only ever a folder Spinus made as a checkpoint.
    if (checkpoint.folder.getParentDirectory().getFileName() != checkpointsFolder ||
        ! isProjectFolder (checkpoint.folder))
        return juce::Result::fail (checkpoint.folder.getFullPathName() + " is not a checkpoint");
    if (! checkpoint.folder.deleteRecursively())
        return juce::Result::fail ("Spinus could not remove " + checkpoint.folder.getFullPathName() +
                                   describeWriteProblem (checkpoint.folder));
    return juce::Result::ok();
}

//==============================================================================
Autosaves::Autosaves (juce::File projectFolder) : folder (std::move (projectFolder)) {}

juce::Result Autosaves::save (const ProjectData& data)
{
    // Folder names sort by time: 20261012-143005-123.
    const auto now = juce::Time::getCurrentTime();
    auto target =
        folder.getChildFile (autosaveFolder)
            .getChildFile (now.formatted ("%Y%m%d-%H%M%S-") + juce::String (now.getMilliseconds()).paddedLeft ('0', 3));
    target = target.getNonexistentSibling (false);

    if (auto r = writeModelAndStates (target, target.getChildFile (autosaveProjectFile), data, false); r.failed())
        return r;

    auto all = list();
    for (int i = keep; i < all.size(); ++i)
        all[i].deleteRecursively();

    return juce::Result::ok();
}

juce::Array<juce::File> Autosaves::list() const
{
    auto dirs = folder.getChildFile (autosaveFolder).findChildFiles (juce::File::findDirectories, false);
    dirs.removeIf ([] (const juce::File& d) { return ! isProjectFolder (d); });

    struct NewestFirst
    {
        static int compareElements (const juce::File& a, const juce::File& b)
        {
            return b.getFileName().compareNatural (a.getFileName());
        }
    } order;

    dirs.sort (order);
    return dirs;
}

std::optional<juce::File> Autosaves::findNewerThanSaved() const
{
    const auto all = list();
    if (all.isEmpty())
        return std::nullopt;

    const auto saved = findProjectFile (folder);
    auto newest = all.getFirst();

    if (! saved.existsAsFile())
        return newest;

    // File times may have one-second resolution: an autosave from the same second as the save counts
    // if its contents differ.
    const auto autosaved = findProjectFile (newest);
    if (autosaved.getLastModificationTime() < saved.getLastModificationTime())
        return std::nullopt;

    auto sameContents = [] (const juce::File& a, const juce::File& b)
    { return a.existsAsFile() == b.existsAsFile() && (! a.existsAsFile() || a.hasIdenticalContentTo (b)); };

    if (! sameContents (autosaved, saved))
        return newest;

    const auto savedStates = folder.getChildFile (statesFolder), autosavedStates = newest.getChildFile (statesFolder);
    for (auto& state : autosavedStates.findChildFiles (juce::File::findFiles, false, "*.bin"))
        if (! sameContents (state, savedStates.getChildFile (state.getFileName())))
            return newest;

    return std::nullopt;
}

//==============================================================================
namespace
{
int currentProcessId()
{
#if JUCE_WINDOWS
    return (int)GetCurrentProcessId();
#else
    return (int)getpid();
#endif
}

bool isProcessRunning (int pid)
{
#if JUCE_WINDOWS
    const auto process = OpenProcess (PROCESS_QUERY_LIMITED_INFORMATION, FALSE, (DWORD)pid);
    if (process == nullptr)
        return false;
    // Windows soon gives a finished process's number to another one: only a running Spinus counts.
    DWORD code = 0;
    wchar_t image[MAX_PATH] {};
    DWORD length = MAX_PATH;
    const bool running = GetExitCodeProcess (process, &code) != 0 && code == STILL_ACTIVE &&
                         QueryFullProcessImageNameW (process, 0, image, &length) != 0 &&
                         juce::File (juce::String (image, length)).getFileName().startsWithIgnoreCase ("spinus");
    CloseHandle (process);
    return running;
#else
    // A running process has a /proc entry (Linux).
    return juce::File ("/proc/" + juce::String (pid)).isDirectory();
#endif
}
} // namespace

SessionLock::SessionLock (const juce::File& projectFolder) : lockFile (projectFolder.getChildFile (lockName))
{
    // "flock": the lock is held as long as this Spinus runs, and the system lets it go when it ends, however
    // it ends. Process numbers cannot tell: a Flatpak has its own (its Spinus is often number 2 there).
    lockFile.replaceWithText ("pid " + juce::String (currentProcessId()) + "\nopened " +
                                  juce::Time::getCurrentTime().toISO8601 (true) + "\n" +
#if ! JUCE_WINDOWS
                                  "flock\n",
#else
                                  "",
#endif
                              false, false, "\n");
#if ! JUCE_WINDOWS
    lockDescriptor = open (lockFile.getFullPathName().toRawUTF8(), O_RDONLY | O_CLOEXEC);
    if (lockDescriptor >= 0 && flock (lockDescriptor, LOCK_EX | LOCK_NB) != 0)
    {
        close (lockDescriptor);
        lockDescriptor = -1;
    }
#endif
}

SessionLock::~SessionLock()
{
    lockFile.deleteFile();
#if ! JUCE_WINDOWS
    if (lockDescriptor >= 0)
        close (lockDescriptor);
#endif
}

SessionLock::State SessionLock::getState (const juce::File& projectFolder)
{
    const auto file = projectFolder.getChildFile (lockName);
    if (! file.existsAsFile())
        return State::none;

    juce::StringArray lines;
    file.readLines (lines);
#if ! JUCE_WINDOWS
    // A lock with an flock: open exactly while some Spinus (in a Flatpak or not) holds it.
    if (lines.contains ("flock"))
    {
        const auto descriptor = open (file.getFullPathName().toRawUTF8(), O_RDONLY | O_CLOEXEC);
        if (descriptor < 0)
            return State::leftByCrash;
        const bool held = flock (descriptor, LOCK_SH | LOCK_NB) != 0;
        close (descriptor);
        return held ? State::openInSpinus : State::leftByCrash;
    }
#endif
    for (auto& line : lines)
        if (line.startsWith ("pid "))
        {
            const auto pid = line.fromFirstOccurrenceOf ("pid ", false, false).trim().getIntValue();
            if (pid > 0 && isProcessRunning (pid))
                return State::openInSpinus;
        }

    return State::leftByCrash;
}

void SessionLock::clearCrashedLock (const juce::File& projectFolder)
{
    if (getState (projectFolder) == State::leftByCrash)
        projectFolder.getChildFile (lockName).deleteFile();
}

} // namespace spinus::project
