#pragma once

#include <juce_core/juce_core.h>
#include <juce_events/juce_events.h>

#include <functional>
#include <map>
#include <memory>
#include <vector>

namespace spinus
{

/** What Spinus has learnt about songs, kept for every project: the analysis library, shared by the Analyzer,
    `spinus --analyze` and agents, in the settings folder (settings/ai/library), never inside a project.

    One folder per song, named by its contents (the first 20 hex digits of its SHA-256), so a song renamed,
    moved or used in another project is still recognised:

    - `song.json`: `version` (an entry of another version is left out and can be deleted), the song's
      last file name and where that file was (`path`, kept since Open in Analyzer; an entry without it is as
      valid), and what was found: `rhythm` (ai.v1.analyze.tempo's result), `key`, `loudness`
      (ai.v1.mix.analyze's measurements of the whole song), `notes` and `drums` per separation
      ("<model>/<stem>": Basic Pitch's notes in seconds, the drum hits), `stems` (per separation model: its
      stems' names), and `features` (the song's style, SongAnalyzer, with their own version).
    - `stems/<model>/<stem>.flac`: the stems, as 24-bit FLAC (smaller than the 32-bit float WAV files the AI
      service writes, and exact enough to listen to and analyze again). A model names its number
      of stems (htdemucs: 4, htdemucs_6s: 6, mvsep_mega_53: many), so stems are reused only for the same
      model.

    - `folders.json` (beside the songs' folders): the user's own folders, to sort songs into: every folder
      ('/'-separated paths such as "Metal/Power", so empty ones are kept) and each sorted song's folder by its
      key. A song not in it is in Unsorted, as every song of a library made before folders. It belongs to the
      library, not to song.json, so analyzing a song again keeps its folder.

    Deleting an entry or its stems deletes only these files, never the user's own audio. Reading and
    writing song.json is quick (message thread); keeping and restoring stems takes seconds and runs on
    another thread (BackgroundTask). */
class AnalysisLibrary
{
public:
    /** Change when song.json's meaning changes: older entries are then ignored (and offered for deletion). */
    static constexpr int version = 1;

    explicit AnalysisLibrary (juce::File folder) : root (std::move (folder)) {}
    /** The library of an AI service's settings folder (`aiFolder`/library), or none for an empty folder. */
    static AnalysisLibrary inAiFolder (const juce::File& aiFolder);

    bool isAvailable() const { return root != juce::File(); }
    juce::File getFolder() const { return root; }
    /** A song's key in the library: the first 20 hex digits of its contents' SHA-256. */
    static juce::String keyOf (const juce::String& digest) { return digest.substring (0, 20); }

    /** A song as an entry remembers it: its file name and, when it is given as a file, where that file is (so
        Open in Analyzer finds it again). Empty: the entry keeps what it has. */
    struct Song
    {
        Song() = default;
        Song (const juce::String& fileName) : name (fileName) {}
        Song (const char* fileName) : name (fileName) {}
        Song (const juce::File& file)
            : name (file.getFileName()), path (file == juce::File() ? juce::String() : file.getFullPathName())
        {
        }
        juce::String name, path;
    };

    /** A song's entry (song.json), or void when there is none of this version. */
    juce::var read (const juce::String& digest) const;
    /** Changes a song's entry (made when missing), and remembers its file name (and where the file is). */
    bool update (const juce::String& digest, const Song& song,
                 const std::function<void (juce::DynamicObject&)>& change);
    /** Sets one of the entry's properties, or one inside an object property (e.g. "notes", "htdemucs/bass"). */
    bool set (const juce::String& digest, const Song& song, const juce::Identifier& property, const juce::var& value);
    bool setIn (const juce::String& digest, const Song& song, const juce::Identifier& property,
                const juce::String& name, const juce::var& value);
    /** Remembers where a song's file is, for a song that has an entry (none is made). */
    bool rememberFile (const juce::String& digest, const juce::File& song);
    /** The song's own file, where it was last seen: only if it is still there with the same contents (none for a
        song moved, deleted or changed since, or an entry from before paths were kept). Reads the whole file. */
    juce::File findSongFile (const juce::String& digest) const;

    /** The kept stems of a separation, by name: all of them, or none (some missing). */
    std::map<juce::String, juce::File> findStems (const juce::String& digest, const juce::String& model) const;
    /** The separation models whose stems are kept for a song. */
    juce::StringArray stemModels (const juce::String& digest) const;
    /** Keeps stems (any audio files Spinus reads) as FLAC. Any thread. */
    juce::Result keepStems (const juce::String& digest, const juce::String& model,
                            const std::map<juce::String, juce::File>& stems,
                            const std::function<bool()>& shouldStop) const;
    /** Decodes kept stems into WAV files in `folder` (what the AI service reads), reusing ones there. Any
        thread. */
    juce::Result restoreStems (const juce::String& digest, const juce::String& model, const juce::File& folder,
                               std::map<juce::String, juce::File>& wavs, const std::function<bool()>& shouldStop) const;

    struct Entry
    {
        juce::String key, name;
        juce::String path; // where the song's file was last seen (empty: not known)
        juce::File folder;
        juce::int64 bytes = 0, stemBytes = 0;
        juce::StringArray stemModels;
        bool current = true; // false: made by another version of Spinus
        juce::Time modified;
        juce::String folderPath; // the user's folder it is sorted into ("Metal/Power"); empty: Unsorted
    };
    /** Every song in the library, the most recent first, with the space it takes. */
    std::vector<Entry> list() const;
    juce::int64 totalBytes() const;

    //==============================================================================
    // Folders: only the user's own. A folder is a '/'-separated path ("Metal/Power"); empty is Unsorted.

    /** A folder path as kept: each name trimmed, empty names dropped ("  Metal / Power/" is "Metal/Power"). */
    static juce::String cleanFolder (const juce::String& path);
    /** The folder it is in ("Metal" for "Metal/Power"); empty at the top. */
    static juce::String parentOf (const juce::String& folder)
    {
        return folder.containsChar ('/') ? folder.upToLastOccurrenceOf ("/", false, false) : juce::String();
    }
    static juce::String nameOf (const juce::String& folder) { return folder.fromLastOccurrenceOf ("/", false, false); }
    /** Whether `folder` is `ancestor` or inside it (every folder is inside Unsorted's empty path). */
    static bool isInside (const juce::String& folder, const juce::String& ancestor);

    /** Every folder, sorted, each after its parent. */
    juce::StringArray getFolders() const;
    /** A folder as kept, found by its path in any case; empty when there is none. */
    juce::String findFolder (const juce::String& path) const;
    /** The folder a song is sorted into, by its key; empty: Unsorted. */
    juce::String folderOf (const juce::String& key) const;
    /** Makes a folder (and its parents); ok when it is there already. */
    juce::Result createFolder (const juce::String& path) const;
    /** Renames or moves a folder, with its folders and songs ("Metal/Power" to "Power" moves it to the top). */
    juce::Result renameFolder (const juce::String& from, const juce::String& to) const;
    /** Deletes a folder: its songs and folders move up into its parent (Unsorted at the top). No analysis is
        deleted. */
    juce::Result deleteFolder (const juce::String& path) const;
    /** Sorts songs (by key) into a folder, made when missing; empty: back to Unsorted. */
    juce::Result moveSongs (const juce::StringArray& keys, const juce::String& folder) const;

    bool removeSong (const juce::String& key) const;
    /** Deletes a song's stems (all models); what was measured stays. */
    bool removeStems (const juce::String& key) const;
    bool removeAllStems() const;
    bool removeAll() const;

private:
    juce::File songFolder (const juce::String& digest) const { return root.getChildFile (keyOf (digest)); }
    juce::File root;
};

/** Runs work on a thread of its own, then `done` with its result on the message thread, unless the task was
    deleted first (deleting it stops the work and waits). */
class BackgroundTask final : private juce::Thread
{
public:
    using Work = std::function<juce::Result (const std::function<bool()>& shouldStop)>;
    BackgroundTask (const juce::String& name, Work, std::function<void (const juce::Result&)> done);
    ~BackgroundTask() override;
    bool isRunning() const { return isThreadRunning(); }

private:
    void run() override;
    Work work;
    std::function<void (const juce::Result&)> done;
    std::shared_ptr<std::atomic<bool>> alive = std::make_shared<std::atomic<bool>> (true);
};

} // namespace spinus
