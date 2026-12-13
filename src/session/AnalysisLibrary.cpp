#include "AnalysisLibrary.h"

#include "SongPreparation.h"
#include "dsp/sampler/SampleStorage.h"

#include <juce_audio_formats/juce_audio_formats.h>

namespace spinus
{

namespace
{
constexpr const char* entryFile = "song.json";
constexpr const char* stemsListFile = "stems.json"; // written last: the stems are all there
constexpr const char* foldersFile = "folders.json";
constexpr const char* unsortedName = "Unsorted";

/** folders.json: the user's folders (parents included) and the folder of each song sorted into one. */
struct Folders
{
    juce::StringArray folders;
    std::map<juce::String, juce::String> songs; // key: folder
};

juce::StringArray namesIn (const juce::String& folder) { return juce::StringArray::fromTokens (folder, "/", {}); }

juce::String joined (const juce::String& parent, const juce::String& child)
{
    if (parent.isEmpty())
        return child;
    return child.isEmpty() ? parent : parent + "/" + child;
}

void addWithParents (juce::StringArray& folders, const juce::String& folder)
{
    for (auto f = folder; f.isNotEmpty(); f = AnalysisLibrary::parentOf (f))
        folders.addIfNotAlreadyThere (f);
}

/** Name by name, so a folder's folders come right after it. */
bool folderBefore (const juce::String& a, const juce::String& b)
{
    const auto x = namesIn (a), y = namesIn (b);
    for (int i = 0; i < juce::jmin (x.size(), y.size()); ++i)
        if (const auto c = x[i].compareNatural (y[i]); c != 0)
            return c < 0;
    return x.size() < y.size();
}

void sortFolders (juce::StringArray& folders)
{
    std::vector<juce::String> sorted (folders.begin(), folders.end());
    std::sort (sorted.begin(), sorted.end(), folderBefore);
    folders.clear();
    for (auto& f : sorted)
        folders.add (f);
}

Folders readFolders (const juce::File& root)
{
    Folders f;
    const auto json = juce::JSON::parse (root.getChildFile (foldersFile));
    if (auto* list = json["folders"].getArray())
        for (const auto& folder : *list)
            addWithParents (f.folders, AnalysisLibrary::cleanFolder (folder.toString()));
    if (auto* songs = json["songs"].getDynamicObject())
        for (const auto& song : songs->getProperties())
            if (const auto folder = AnalysisLibrary::cleanFolder (song.value.toString()); folder.isNotEmpty())
            {
                f.songs[song.name.toString()] = folder;
                addWithParents (f.folders, folder);
            }
    sortFolders (f.folders);
    return f;
}

juce::Result writeFolders (const juce::File& root, Folders f)
{
    sortFolders (f.folders);
    juce::Array<juce::var> folders;
    for (auto& folder : f.folders)
        folders.add (folder);
    auto* songs = new juce::DynamicObject();
    for (auto& [key, folder] : f.songs)
        songs->setProperty (key, folder);
    auto* json = new juce::DynamicObject();
    json->setProperty ("kind", "spinus.analysis-folders");
    json->setProperty ("version", 1);
    json->setProperty ("folders", folders);
    json->setProperty ("songs", juce::var (songs));
    if (root.createDirectory().wasOk() &&
        root.getChildFile (foldersFile).replaceWithText (juce::JSON::toString (juce::var (json)) + "\n"))
        return juce::Result::ok();
    return juce::Result::fail ("Spinus cannot write in " + root.getFullPathName());
}

juce::String existing (const Folders& f, const juce::String& folder)
{
    for (auto& kept : f.folders)
        if (kept.equalsIgnoreCase (folder))
            return kept;
    return {};
}

/** A new folder's path in the case of the folders already there: "metal/new" goes into "Metal". */
juce::String inKeptCase (const Folders& f, const juce::String& folder)
{
    juce::String path;
    for (auto& name : namesIn (folder))
    {
        const auto next = joined (path, name);
        const auto kept = existing (f, next);
        path = kept.isNotEmpty() ? kept : next;
    }
    return path;
}

juce::Result checkName (const juce::String& folder)
{
    if (folder.isEmpty())
        return juce::Result::fail ("Give the folder a name.");
    if (namesIn (folder)[0].equalsIgnoreCase (unsortedName))
        return juce::Result::fail ("Unsorted is where the songs without a folder are: choose another name.");
    return juce::Result::ok();
}

juce::int64 sizeOf (const juce::File& folder)
{
    juce::int64 total = 0;
    if (folder.isDirectory())
        for (const auto& file : folder.findChildFiles (juce::File::findFiles, true))
            total += file.getSize();
    return total;
}

juce::Result encodeFlac (const juce::File& source, const juce::File& target, const std::function<bool()>& shouldStop)
{
    std::unique_ptr<juce::AudioFormatReader> reader (dsp::getAudioFormats().createReaderFor (source));
    if (reader == nullptr || reader->lengthInSamples <= 0)
        return juce::Result::fail ("Spinus cannot read " + source.getFullPathName());
    const auto partial = target.withFileExtension ("partial");
    partial.deleteFile();
    {
        std::unique_ptr<juce::OutputStream> stream = std::make_unique<juce::FileOutputStream> (partial);
        auto writer = juce::FlacAudioFormat().createWriterFor (stream, juce::AudioFormatWriterOptions()
                                                                           .withSampleRate (reader->sampleRate)
                                                                           .withNumChannels ((int)reader->numChannels)
                                                                           .withBitsPerSample (24));
        if (writer == nullptr)
            return juce::Result::fail ("Spinus cannot write " + partial.getFullPathName());
        juce::AudioBuffer<float> buffer ((int)reader->numChannels, 65536);
        for (juce::int64 at = 0; at < reader->lengthInSamples; at += buffer.getNumSamples())
        {
            if (shouldStop())
            {
                writer = nullptr;
                partial.deleteFile();
                return juce::Result::fail ("Stopped.");
            }
            const auto count = (int)std::min<juce::int64> (buffer.getNumSamples(), reader->lengthInSamples - at);
            reader->read (&buffer, 0, count, at, true, true);
            writer->writeFromAudioSampleBuffer (buffer, 0, count);
        }
    }
    if (! partial.moveFileTo (target))
        return juce::Result::fail ("Spinus cannot write " + target.getFullPathName());
    return juce::Result::ok();
}
} // namespace

AnalysisLibrary AnalysisLibrary::inAiFolder (const juce::File& aiFolder)
{
    return AnalysisLibrary (aiFolder == juce::File() ? juce::File() : aiFolder.getChildFile ("library"));
}

juce::var AnalysisLibrary::read (const juce::String& digest) const
{
    if (! isAvailable() || digest.isEmpty())
        return {};
    const auto file = songFolder (digest).getChildFile (entryFile);
    if (! file.existsAsFile())
        return {};
    auto entry = juce::JSON::parse (file);
    return entry.isObject() && (int)entry["version"] == version ? entry : juce::var();
}

bool AnalysisLibrary::update (const juce::String& digest, const Song& song,
                              const std::function<void (juce::DynamicObject&)>& change)
{
    if (! isAvailable() || digest.isEmpty())
        return false;
    auto entry = read (digest);
    if (! entry.isObject())
        entry = juce::var (new juce::DynamicObject());
    auto* o = entry.getDynamicObject();
    o->setProperty ("version", version);
    o->setProperty ("digest", digest);
    if (song.name.isNotEmpty())
        o->setProperty ("name", song.name);
    if (song.path.isNotEmpty())
        o->setProperty ("path", song.path);
    change (*o);
    const auto folder = songFolder (digest);
    return folder.createDirectory().wasOk() &&
           folder.getChildFile (entryFile).replaceWithText (juce::JSON::toString (entry) + "\n");
}

bool AnalysisLibrary::set (const juce::String& digest, const Song& song, const juce::Identifier& property,
                           const juce::var& value)
{
    return update (digest, song, [&] (juce::DynamicObject& o) { o.setProperty (property, value); });
}

bool AnalysisLibrary::rememberFile (const juce::String& digest, const juce::File& song)
{
    return read (digest).isObject() && update (digest, song, [] (juce::DynamicObject&) {});
}

juce::File AnalysisLibrary::findSongFile (const juce::String& digest) const
{
    const auto path = read (digest)["path"].toString();
    if (! juce::File::isAbsolutePath (path))
        return {};
    const juce::File file (path);
    return file.existsAsFile() && keyOf (contentDigest (file)) == keyOf (digest) ? file : juce::File();
}

bool AnalysisLibrary::setIn (const juce::String& digest, const Song& song, const juce::Identifier& property,
                             const juce::String& name, const juce::var& value)
{
    return update (digest, song,
                   [&] (juce::DynamicObject& o)
                   {
                       auto inner = o.getProperty (property);
                       if (! inner.isObject())
                           inner = juce::var (new juce::DynamicObject());
                       inner.getDynamicObject()->setProperty (name, value);
                       o.setProperty (property, inner);
                   });
}

std::map<juce::String, juce::File> AnalysisLibrary::findStems (const juce::String& digest,
                                                               const juce::String& model) const
{
    std::map<juce::String, juce::File> found;
    if (! isAvailable() || digest.isEmpty() || model.isEmpty())
        return found;
    const auto folder = songFolder (digest).getChildFile ("stems").getChildFile (model);
    const auto names = juce::JSON::parse (folder.getChildFile (stemsListFile));
    if (auto* list = names.getArray())
        for (const auto& name : *list)
        {
            const auto file = folder.getChildFile (name.toString() + ".flac");
            if (! file.existsAsFile())
                return {};
            found[name.toString()] = file;
        }
    return found;
}

juce::StringArray AnalysisLibrary::stemModels (const juce::String& digest) const
{
    juce::StringArray models;
    if (! isAvailable() || digest.isEmpty())
        return models;
    for (const auto& folder :
         songFolder (digest).getChildFile ("stems").findChildFiles (juce::File::findDirectories, false))
        if (! findStems (digest, folder.getFileName()).empty())
            models.add (folder.getFileName());
    models.sort (true);
    return models;
}

juce::Result AnalysisLibrary::keepStems (const juce::String& digest, const juce::String& model,
                                         const std::map<juce::String, juce::File>& stems,
                                         const std::function<bool()>& shouldStop) const
{
    if (! isAvailable() || digest.isEmpty() || stems.empty())
        return juce::Result::fail ("There is nothing to keep.");
    const auto folder = songFolder (digest).getChildFile ("stems").getChildFile (model);
    folder.getChildFile (stemsListFile).deleteFile(); // incomplete until written again
    if (auto made = folder.createDirectory(); made.failed())
        return made;
    juce::Array<juce::var> names;
    for (const auto& [name, file] : stems)
    {
        if (auto encoded = encodeFlac (file, folder.getChildFile (name + ".flac"), shouldStop); encoded.failed())
            return encoded;
        names.add (name);
    }
    if (! folder.getChildFile (stemsListFile).replaceWithText (juce::JSON::toString (juce::var (names))))
        return juce::Result::fail ("Spinus cannot write in " + folder.getFullPathName());
    return juce::Result::ok();
}

juce::Result AnalysisLibrary::restoreStems (const juce::String& digest, const juce::String& model,
                                            const juce::File& folder, std::map<juce::String, juce::File>& wavs,
                                            const std::function<bool()>& shouldStop) const
{
    const auto kept = findStems (digest, model);
    if (kept.empty())
        return juce::Result::fail ("The stems are no longer kept.");
    const auto into = folder.getChildFile (keyOf (digest) + "-" + model);
    std::atomic<double> progress { 0.0 };
    std::map<juce::String, juce::File> restored;
    for (const auto& [name, flac] : kept)
    {
        const auto wav = into.getChildFile (name + ".wav");
        if (auto decoded = prepareSong (flac, wav, shouldStop, progress); decoded.failed())
            return decoded;
        restored[name] = wav;
    }
    wavs = std::move (restored);
    return juce::Result::ok();
}

std::vector<AnalysisLibrary::Entry> AnalysisLibrary::list() const
{
    std::vector<Entry> entries;
    if (! isAvailable() || ! root.isDirectory())
        return entries;
    const auto folders = readFolders (root);
    for (const auto& folder : root.findChildFiles (juce::File::findDirectories, false))
    {
        Entry entry;
        entry.key = folder.getFileName();
        entry.folder = folder;
        const auto json = juce::JSON::parse (folder.getChildFile (entryFile));
        entry.current = json.isObject() && (int)json["version"] == version;
        entry.name = json["name"].toString();
        if (entry.name.isEmpty())
            entry.name = entry.key;
        entry.path = json["path"].toString();
        entry.bytes = sizeOf (folder);
        entry.stemBytes = sizeOf (folder.getChildFile ("stems"));
        entry.stemModels = stemModels (entry.key);
        entry.modified = folder.getChildFile (entryFile).getLastModificationTime();
        if (const auto sorted = folders.songs.find (entry.key); sorted != folders.songs.end())
            entry.folderPath = sorted->second;
        entries.push_back (std::move (entry));
    }
    std::sort (entries.begin(), entries.end(), [] (const Entry& a, const Entry& b) { return a.modified > b.modified; });
    return entries;
}

juce::int64 AnalysisLibrary::totalBytes() const { return isAvailable() ? sizeOf (root) : 0; }

bool AnalysisLibrary::removeSong (const juce::String& key) const
{
    const auto folder = root.getChildFile (keyOf (key));
    if (! isAvailable() || key.isEmpty() || ! folder.isAChildOf (root) || ! folder.deleteRecursively())
        return false;
    if (auto f = readFolders (root); f.songs.erase (keyOf (key)) > 0)
        return writeFolders (root, std::move (f)).wasOk();
    return true;
}

//==============================================================================
juce::String AnalysisLibrary::cleanFolder (const juce::String& path)
{
    juce::StringArray names;
    for (auto& name : namesIn (path))
        if (name.trim().isNotEmpty())
            names.add (name.trim());
    const auto folder = names.joinIntoString ("/");
    return folder.equalsIgnoreCase (unsortedName) ? juce::String() : folder;
}

bool AnalysisLibrary::isInside (const juce::String& folder, const juce::String& ancestor)
{
    return ancestor.isEmpty() || folder == ancestor || folder.startsWith (ancestor + "/");
}

juce::StringArray AnalysisLibrary::getFolders() const
{
    return isAvailable() ? readFolders (root).folders : juce::StringArray();
}

juce::String AnalysisLibrary::findFolder (const juce::String& path) const
{
    return isAvailable() ? existing (readFolders (root), cleanFolder (path)) : juce::String();
}

juce::String AnalysisLibrary::folderOf (const juce::String& key) const
{
    if (! isAvailable())
        return {};
    const auto f = readFolders (root);
    const auto found = f.songs.find (keyOf (key));
    return found != f.songs.end() ? found->second : juce::String();
}

juce::Result AnalysisLibrary::createFolder (const juce::String& path) const
{
    if (! isAvailable())
        return juce::Result::fail ("There is no analysis library here.");
    const auto folder = cleanFolder (path);
    if (auto named = checkName (folder); named.failed())
        return named;
    auto f = readFolders (root);
    addWithParents (f.folders, inKeptCase (f, folder));
    return writeFolders (root, std::move (f));
}

juce::Result AnalysisLibrary::renameFolder (const juce::String& from, const juce::String& to) const
{
    if (! isAvailable())
        return juce::Result::fail ("There is no analysis library here.");
    auto f = readFolders (root);
    const auto source = existing (f, cleanFolder (from));
    if (source.isEmpty())
        return juce::Result::fail ("There is no folder \"" + cleanFolder (from) + "\".");
    auto target = cleanFolder (to);
    if (auto named = checkName (target); named.failed())
        return named;
    if (target == source)
        return juce::Result::ok();
    if (! target.equalsIgnoreCase (source)) // otherwise only its case changes
    {
        target = joined (inKeptCase (f, parentOf (target)), nameOf (target));
        if (target.startsWithIgnoreCase (source + "/"))
            return juce::Result::fail ("A folder cannot go inside itself.");
        if (const auto there = existing (f, target); there.isNotEmpty())
            return juce::Result::fail ("There is a folder \"" + there + "\" already.");
    }
    const auto moved = [&] (const juce::String& folder)
    { return isInside (folder, source) ? target + folder.substring (source.length()) : folder; };
    juce::StringArray folders;
    for (auto& folder : f.folders)
        addWithParents (folders, moved (folder));
    f.folders = folders;
    for (auto& song : f.songs)
        song.second = moved (song.second);
    return writeFolders (root, std::move (f));
}

juce::Result AnalysisLibrary::deleteFolder (const juce::String& path) const
{
    if (! isAvailable())
        return juce::Result::fail ("There is no analysis library here.");
    auto f = readFolders (root);
    const auto source = existing (f, cleanFolder (path));
    if (source.isEmpty())
        return juce::Result::fail ("There is no folder \"" + cleanFolder (path) + "\".");
    // What was in it moves up a level: "Metal/Power/Fast" to "Metal/Fast", a song in "Metal/Power" to "Metal".
    const auto parent = parentOf (source);
    const auto moved = [&] (const juce::String& folder)
    {
        if (folder == source)
            return juce::String (parent);
        return isInside (folder, source) ? joined (parent, folder.substring (source.length() + 1)) : folder;
    };
    juce::StringArray folders;
    for (auto& folder : f.folders)
        addWithParents (folders, moved (folder));
    f.folders = folders;
    for (auto it = f.songs.begin(); it != f.songs.end();)
    {
        it->second = moved (it->second);
        it = it->second.isEmpty() ? f.songs.erase (it) : std::next (it);
    }
    return writeFolders (root, std::move (f));
}

juce::Result AnalysisLibrary::moveSongs (const juce::StringArray& keys, const juce::String& folder) const
{
    if (! isAvailable())
        return juce::Result::fail ("There is no analysis library here.");
    auto f = readFolders (root);
    auto target = cleanFolder (folder);
    if (target.isNotEmpty())
    {
        if (auto named = checkName (target); named.failed())
            return named;
        target = inKeptCase (f, target);
        addWithParents (f.folders, target);
    }
    for (auto& given : keys)
    {
        const auto key = keyOf (given);
        if (key.isEmpty() || ! root.getChildFile (key).isDirectory())
            return juce::Result::fail ("No analyzed song has the key \"" + given + "\".");
        if (target.isEmpty())
            f.songs.erase (key);
        else
            f.songs[key] = target;
    }
    return writeFolders (root, std::move (f));
}

bool AnalysisLibrary::removeStems (const juce::String& key) const
{
    const auto folder = root.getChildFile (keyOf (key)).getChildFile ("stems");
    return isAvailable() && key.isNotEmpty() && folder.isAChildOf (root) && folder.deleteRecursively();
}

bool AnalysisLibrary::removeAllStems() const
{
    bool ok = true;
    for (const auto& entry : list())
        ok = removeStems (entry.key) && ok;
    return ok;
}

bool AnalysisLibrary::removeAll() const { return isAvailable() && root.deleteRecursively(); }

//==============================================================================
BackgroundTask::BackgroundTask (const juce::String& name, Work w, std::function<void (const juce::Result&)> d)
    : juce::Thread (name), work (std::move (w)), done (std::move (d))
{
    startThread();
}

BackgroundTask::~BackgroundTask()
{
    *alive = false;
    stopThread (30000);
}

void BackgroundTask::run()
{
    auto result = work ([this] { return threadShouldExit(); });
    if (threadShouldExit())
        return;
    juce::MessageManager::callAsync (
        [flag = alive, then = done, result]
        {
            if (*flag && then)
                then (result);
        });
}

} // namespace spinus
