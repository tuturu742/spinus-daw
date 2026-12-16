#pragma once

#include "Session.h"

namespace spinus
{

class CheckpointAudio;

/** The open project as a file: which folder it lives in, whether it has unsaved
    changes, New / Open / Save / Save As, autosave every 2 minutes, the session lock, crash recovery and
    the recent projects list.

    A project that was never saved is "Untitled". Its autosaves go to a folder of its own under
    `<settings>/Unsaved/`, which is deleted when the project is saved elsewhere or closed without saving.

    Message thread only. Sends a change message when the folder, the name or the unsaved state changes.
*/
class ProjectDocument : public juce::ChangeBroadcaster, private juce::Timer
{
public:
    static constexpr int autosaveIntervalMs = 2 * 60 * 1000;
    static constexpr int maxRecentProjects = 10;

    /** settingsFolder holds the recent projects list and the Unsaved/ folder. */
    ProjectDocument (Session&, juce::File settingsFolder);
    ~ProjectDocument() override; // a clean close: removes the lock and an untitled project's autosaves

    Session& getSession() noexcept { return session; }

    bool isUntitled() const noexcept { return folder == juce::File(); }
    juce::File getFolder() const noexcept { return folder; }

    /** "Untitled", or the folder name (without the ".spinus" of a project saved in the older format). */
    juce::String getName() const;

    /** Undo steps since the last save (cheap: used for the window title). */
    bool hasUnsavedEdits() const;

    /** Unsaved edits, or a device whose window was opened (Session::getDevicesShown) and whose settings
        changed since the last save (asks those plugins for their settings: use before closing, not on every
        repaint). */
    bool hasUnsavedChanges() const;

    //==============================================================================
    /** An empty project, untitled. Discards unsaved changes: ask first. */
    void newProject();

    /** Opens a project folder, or the .spn file in it. Discards unsaved changes: ask first. On failure
        nothing changes. */
    juce::Result open (const juce::File&);

    /** Saves to the current folder. Fails for an untitled project (use saveAs). Over a damaged project file
        (see getDamage), a copy of it is kept first as "<name>.spn.damaged". */
    juce::Result save();

    /** Saves to a new folder (a chosen "Song.spn" means the folder "Song"). The project's audio files
        come along. Refuses a folder that has other things in it and is not a project. */
    juce::Result saveAs (juce::File newFolder);

    /** Saves an autosave now if anything changed since the last save or autosave. */
    juce::Result autosave();
    const juce::String& getAutosaveError() const noexcept { return autosaveError; }
    juce::Time getLastAutosave() const noexcept { return lastAutosave; }

    /** Opening a damaged project opens what can be read of it, or its newest autosave (project::loadProject),
        with unsaved changes: the damaged file stays as it is until the user saves. What happened, until then. */
    const project::OpenReport& getDamage() const noexcept { return damage; }
    /** What to tell the user about the damage, in plain words; empty when the project was not damaged. */
    juce::String describeDamage() const;

    //==============================================================================
    /** A project whose last session crashed and whose newest autosave has work the saved project lacks. */
    struct Recovery
    {
        juce::File projectFolder; // the project, or its folder under Unsaved/ when it was untitled
        juce::File autosave;
        bool untitled = false;
        juce::String name;
        juce::Time time;
    };

    /** Looks for crashed sessions among the recent projects and the untitled projects. Newest first. */
    std::vector<Recovery> findRecoveries() const;

    /** The recovery for one project folder, if its last session crashed with unsaved work. */
    static std::optional<Recovery> findRecovery (const juce::File& projectFolder, bool untitled = false);

    /** True if a running Spinus has the project (its folder or .spn file) open: one being started for it
        says so instead of opening it a second time. */
    static bool isOpenInSpinus (const juce::File& projectFileOrFolder);

    /** Opens the autosave as the project (with unsaved changes, so the user decides whether to keep it). */
    juce::Result recover (const Recovery&);

    /** The user chose not to recover: forget the crash (an untitled project's folder is deleted). */
    static void discard (const Recovery&);

    //==============================================================================
    /** Checkpoints: named copies of the whole project, kept in its folder until the user removes them (Edit >
        Checkpoints). An untitled project has none: it must be saved first. Oldest first. */
    std::vector<project::Checkpoint> getCheckpoints() const;
    /** Reads the checkpoints folder again (getCheckpoints remembers what it read: menus ask often). For when
        the folder may have been changed outside Spinus. */
    void refreshCheckpoints() { checkpointList.reset(); }

    /** The checkpoint the project was last at: the one created or switched to last, or the one the saved
        project was equal to when it was opened. None when there is no such checkpoint (any more). */
    std::optional<project::Checkpoint> getCurrentCheckpoint() const;

    /** The checkpoint that was current before the last switch (Edit > Checkpoints > Switch back). */
    std::optional<project::Checkpoint> getPreviousCheckpoint() const;

    /** True if the project has changes that are in no checkpoint: edits since the current checkpoint, or no
        current checkpoint at all. Like hasUnsavedChanges, asks the plugins whose windows were opened. */
    bool hasChangesSinceCheckpoint() const;

    /** "Checkpoint 3": a name no checkpoint has yet. */
    juce::String suggestCheckpointName() const;

    /** Keeps the project as it is now (saved or not) as a new checkpoint, which becomes the current one. */
    juce::Result createCheckpoint (const juce::String& name);

    /** Replaces the open project with the checkpoint's, as unsaved changes: the saved project file changes only
        when the user saves. Discards what is in no checkpoint (ask first) and the undo history. Playback
        carries on from where it was, so two checkpoints can be compared by ear. */
    juce::Result switchToCheckpoint (const project::Checkpoint&);

    juce::Result removeCheckpoint (const project::Checkpoint&);
    juce::Result renameCheckpoint (const project::Checkpoint&, const juce::String& newName);

    /** The checkpoints' sound: each rendered once, two heard against each other at once (CheckpointAudio.h). */
    CheckpointAudio& getCheckpointAudio();

    /** A checkpoint's project, without opening it (for comparing). */
    static juce::Result loadCheckpoint (const project::Checkpoint&, project::ProjectData& result);

    //==============================================================================
    juce::Array<juce::File> getRecentProjects() const;
    void clearRecentProjects();

private:
    void timerCallback() override;
    juce::Result writeAutosave();
    void historyChanged();
    void addToRecent (const juce::File&);
    void closeCurrent(); // releases the lock and drops an untitled project's autosaves
    void markSaved();
    void markAtCheckpoint (const juce::String& id);
    juce::Result openFolder (const juce::File&);
    juce::Result saveHere();
    juce::Result saveIntoNewFolder (juce::File);
    juce::Result saveWithAudio (const juce::File& projectFolder);
    juce::File getUnsavedRoot() const { return settings.getChildFile ("Unsaved"); }
    juce::File getRecentListFile() const { return settings.getChildFile ("recent-projects.txt"); }

    Session& session;
    juce::File settings;
    juce::File folder;         // invalid while untitled
    juce::File untitledFolder; // where an untitled project autosaves; created on its first autosave
    std::unique_ptr<project::SessionLock> lock;
    project::OpenReport damage;
    int historyListener = 0;

    uint64_t savedStateId = 0, autosavedStateId = 0;
    std::map<model::DeviceId, juce::MemoryBlock> savedStates, autosavedStates;
    bool lastNotifiedUnsaved = false;
    juce::String autosaveError;
    juce::Time lastAutosave;

    mutable std::optional<std::vector<project::Checkpoint>> checkpointList; // as last read from the folder
    juce::String currentCheckpoint, previousCheckpoint;                     // ids; empty for none
    uint64_t checkpointStateId = 0;
    std::map<model::DeviceId, juce::MemoryBlock> checkpointStates;
    std::unique_ptr<CheckpointAudio> checkpointAudio; // made when first asked for

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (ProjectDocument)
};

} // namespace spinus
