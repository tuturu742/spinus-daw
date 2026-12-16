#include "SaveJournal.h"

#include "ProjectFiles.h"

#include <filesystem>

namespace spinus::project
{
namespace
{
constexpr auto journalName = ".spinus-rollback";

std::filesystem::path path (const juce::File& file)
{
#if JUCE_WINDOWS
    return std::filesystem::path (std::wstring (file.getFullPathName().toWideCharPointer()));
#else
    return std::filesystem::path (file.getFullPathName().toRawUTF8());
#endif
}

juce::Result problem (const juce::File& file)
{
    return juce::Result::fail ("Spinus could not protect " + file.getFullPathName() + describeWriteProblem (file));
}

// Never fall back to a recursive copy or remove the destination before a directory rename.
bool moveDirectory (const juce::File& from, const juce::File& to)
{
    if (to.exists() || to.isSymbolicLink())
        return false;
    std::error_code error;
    std::filesystem::rename (path (from), path (to), error);
    return ! error;
}

bool linkOrCopy (const juce::File& source, const juce::File& backup)
{
    std::error_code error;
    std::filesystem::create_hard_link (path (source), path (backup), error);
    // Crash recovery compares the saved project's timestamp with the newest autosave.
    return ! error || (source.copyFileTo (backup) && backup.setLastModificationTime (source.getLastModificationTime()));
}

juce::Result retire (const juce::File& journal)
{
    // One rename ends the transaction. An interruption during cleanup cannot reactivate it.
    const auto done = journal.getSiblingFile (".spinus-done-" + juce::Uuid().toString());
    if (! moveDirectory (journal, done))
        return problem (journal);
    done.deleteRecursively();
    return juce::Result::ok();
}

// Derive targets from the backup tree, never from paths supplied in a project file.
juce::Result restore (const juce::File& backup, const juce::File& destination, bool added, bool root)
{
    if (backup.isSymbolicLink() || destination.isSymbolicLink() || ! backup.isDirectory())
        return problem (backup);
    std::error_code error;
    std::filesystem::directory_iterator it (path (backup), error);
    for (; ! error && it != std::filesystem::directory_iterator(); it.increment (error))
    {
        const auto name = it->path().filename().u8string();
        const auto source = backup.getChildFile (juce::String::fromUTF8 (reinterpret_cast<const char*> (name.c_str())));
        const auto target = destination.getChildFile (source.getFileName());
        if (source.isSymbolicLink() || target.isSymbolicLink() || target.getParentDirectory() != destination)
            return problem (target);
        if (source.isDirectory())
        {
            if (root && source.getFileName() != "audio" && source.getFileName() != "plugin-states")
                return problem (source);
            if (auto r = restore (source, target, added, false); r.failed())
                return r;
            continue;
        }
        if (root && ! source.hasFileExtension (projectFileExtension))
            return problem (source);
        if (added)
        {
            // A new file has no previous version. Never remove a file that has since changed.
            if (target.exists() && (! target.hasIdenticalContentTo (source) || ! target.deleteFile()))
                return problem (target);
        }
        else
        {
            if (target.existsAsFile() && target.getLastModificationTime() == source.getLastModificationTime() &&
                target.hasIdenticalContentTo (source))
                continue;
            juce::TemporaryFile temp (target, juce::TemporaryFile::useHiddenFile);
            if (! linkOrCopy (source, temp.getFile()) || ! temp.overwriteTargetFileWithTemporary())
                return problem (target);
        }
    }
    return error ? problem (backup) : juce::Result::ok();
}
} // namespace

SaveJournal::SaveJournal (juce::File projectFolder)
    : folder (std::move (projectFolder)), staging (folder.getChildFile (".spinus-stage-" + juce::Uuid().toString())),
      active (folder.getChildFile (journalName))
{
}

SaveJournal::~SaveJournal() { staging.deleteRecursively(); }

juce::Result SaveJournal::installNew (const juce::File& staged, const juce::File& destination)
{
    if (moveDirectory (staged, destination))
        return juce::Result::ok();
    return juce::Result::fail ("Spinus could not put the project in " + destination.getFullPathName() +
                               describeWriteProblem (destination));
}

juce::Result SaveJournal::prepareCheckpoints (const juce::File& source)
{
    const auto target = folder.getChildFile ("checkpoints");
    if (target.isSymbolicLink() || (target.exists() && ! target.isDirectory()))
        return problem (target);
    if (source != juce::File() && (source.isSymbolicLink() || (source.exists() && ! source.isDirectory())))
        return problem (source);
    const auto next = staging.getChildFile ("next");
    if (! next.createDirectory())
        return problem (next);
    if (source != juce::File() && source.isDirectory())
    {
        // JUCE's recursive copy silently skips unreadable directories. Fail the save instead.
        std::error_code error;
        std::filesystem::copy (path (source), path (next),
                               std::filesystem::copy_options::recursive | std::filesystem::copy_options::copy_symlinks,
                               error);
        if (error)
            return juce::Result::fail ("Spinus could not copy the checkpoints from " + source.getFullPathName() + " (" +
                                       juce::String (error.message()) + ")");
    }
    if (! target.exists() && ! staging.getChildFile ("no-checkpoints").create())
        return problem (staging);
    checkpoints = true;
    return juce::Result::ok();
}

juce::Result SaveJournal::protect (const juce::TemporaryFile& file)
{
    const auto& target = file.getTargetFile();
    if (target.isSymbolicLink() || target.isDirectory() || ! target.isAChildOf (folder))
        return problem (target);
    for (auto parent = target.getParentDirectory(); parent != folder; parent = parent.getParentDirectory())
        if (parent.isSymbolicLink())
            return problem (parent);
    const bool exists = target.existsAsFile();
    const auto backup =
        staging.getChildFile (exists ? "old" : "added").getChildFile (target.getRelativePathFrom (folder));
    if (! backup.getParentDirectory().createDirectory() || ! linkOrCopy (exists ? target : file.getFile(), backup))
        return problem (target);
    return juce::Result::ok();
}

juce::Result SaveJournal::begin()
{
    if (! staging.getChildFile ("version").replaceWithText ("1") || ! moveDirectory (staging, active))
        return problem (active);
    published = true;
    if (checkpoints)
    {
        const auto current = folder.getChildFile ("checkpoints");
        if ((current.exists() && ! moveDirectory (current, active.getChildFile ("previous"))) ||
            ! moveDirectory (active.getChildFile ("next"), current))
            return problem (current);
    }
    return juce::Result::ok();
}

juce::Result SaveJournal::rollback() { return published ? recover (folder) : juce::Result::ok(); }

juce::Result SaveJournal::finish() { return retire (active); }

juce::Result SaveJournal::recover (const juce::File& folder)
{
    const auto journal = folder.getChildFile (journalName);
    if (! journal.exists() && ! journal.isSymbolicLink())
        return juce::Result::ok();
    const auto version = journal.getChildFile ("version");
    if (journal.isSymbolicLink() || version.isSymbolicLink() || version.loadFileAsString() != "1")
        return problem (journal);
    if (! journal.getChildFile ("old").isDirectory() && ! journal.getChildFile ("added").isDirectory())
        return problem (journal);
    for (const auto& name : { "old", "added" })
    {
        const auto tree = journal.getChildFile (name);
        if (tree.exists())
            if (auto r = restore (tree, folder, tree.getFileName() == "added", true); r.failed())
                return r;
    }
    const auto previous = journal.getChildFile ("previous");
    const auto current = folder.getChildFile ("checkpoints");
    if (previous.exists() || journal.getChildFile ("no-checkpoints").existsAsFile())
    {
        if (previous.isSymbolicLink() || current.isSymbolicLink() ||
            (current.exists() && ! moveDirectory (current, journal.getChildFile ("discard"))) ||
            (previous.exists() && ! moveDirectory (previous, current)))
            return problem (current);
    }
    return retire (journal);
}

} // namespace spinus::project
