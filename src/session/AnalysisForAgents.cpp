#include "AnalysisForAgents.h"

namespace spinus::agents
{
namespace
{
juce::File settingsFile (const juce::File& aiFolder) { return aiFolder.getChildFile ("analyzer.json"); }

/** What was measured of a song, by name: what song_analysis can give. */
juce::StringArray measuredOf (const juce::var& entry)
{
    juce::StringArray measured;
    for (auto* name : { "rhythm", "key", "loudness", "features" })
        if (entry[name].isObject())
            measured.add (name);
    for (auto* kind : { "notes", "drums" })
        if (auto* parts = entry[kind].getDynamicObject())
            for (auto& part : parts->getProperties())
                measured.add (juce::String (kind) + ": " + part.name.toString());
    return measured;
}

juce::String withoutExtension (const juce::String& name)
{
    return name.containsChar ('.') ? name.upToLastOccurrenceOf (".", false, false) : name;
}

juce::var round2 (const juce::var& value) { return std::round ((double)value * 100.0) / 100.0; }

/** A current song, by its key or its name (whole, without the extension, or a unique part of it; any case). */
const AnalysisLibrary::Entry* findSong (const std::vector<AnalysisLibrary::Entry>& entries, const juce::String& wanted,
                                        juce::String& error)
{
    const auto query = wanted.trim();
    std::vector<const AnalysisLibrary::Entry*> partly;
    for (auto& e : entries)
    {
        if (! e.current)
            continue;
        if (e.key.equalsIgnoreCase (query) || e.name.equalsIgnoreCase (query) ||
            withoutExtension (e.name).equalsIgnoreCase (query))
            return &e;
        if (query.isNotEmpty() && e.name.containsIgnoreCase (query))
            partly.push_back (&e);
    }
    if (partly.size() == 1)
        return partly.front();
    if (partly.size() > 1)
    {
        juce::StringArray names;
        for (auto* e : partly)
            names.add (e->name);
        error = "Several analyzed songs match \"" + query + "\": " + names.joinIntoString (", ") +
                ". Name one (or give its song key from list_analyzed_songs).";
    }
    else
        error = "No analyzed song is called \"" + query + "\". list_analyzed_songs lists them.";
    return nullptr;
}

bool isUnsorted (const juce::String& folder)
{
    return folder.trim().equalsIgnoreCase ("Unsorted") || AnalysisLibrary::cleanFolder (folder).isEmpty();
}

juce::String folderName (const juce::String& folder) { return folder.isEmpty() ? "Unsorted" : folder; }
} // namespace

bool fullDataAllowed (const juce::File& aiFolder)
{
    if (aiFolder == juce::File())
        return false;
    return (bool)juce::JSON::parse (settingsFile (aiFolder))["fullDataThroughMcp"];
}

void setFullDataAllowed (const juce::File& aiFolder, bool allowed)
{
    if (aiFolder == juce::File())
        return;
    const auto file = settingsFile (aiFolder);
    auto settings = juce::JSON::parse (file);
    if (! settings.isObject())
        settings = juce::var (new juce::DynamicObject());
    settings.getDynamicObject()->setProperty ("fullDataThroughMcp", allowed);
    file.getParentDirectory().createDirectory();
    file.replaceWithText (juce::JSON::toString (settings));
}

juce::var listSongs (const AnalysisLibrary& library, const juce::String& folder, juce::String& error)
{
    error.clear();
    // Which songs: all, Unsorted's, or a folder's (with its folders).
    const bool all = folder.trim().isEmpty(), unsorted = ! all && isUnsorted (folder);
    const auto wanted = all || unsorted ? juce::String() : library.findFolder (folder);
    if (! all && ! unsorted && wanted.isEmpty())
    {
        error = "There is no folder \"" + AnalysisLibrary::cleanFolder (folder) +
                "\" of analyzed songs. analysis_folders lists them.";
        return {};
    }
    juce::Array<juce::var> songs;
    for (auto& entry : library.list())
    {
        if (! entry.current)
            continue;
        if (unsorted ? entry.folderPath.isNotEmpty() : ! AnalysisLibrary::isInside (entry.folderPath, wanted))
            continue;
        auto* song = new juce::DynamicObject();
        song->setProperty ("song", entry.key);
        song->setProperty ("name", entry.name);
        song->setProperty ("folder", entry.folderPath);
        juce::Array<juce::var> measured;
        for (auto& m : measuredOf (library.read (entry.key)))
            measured.add (m);
        song->setProperty ("measured", measured);
        song->setProperty ("analyzed", entry.modified.toISO8601 (true).substring (0, 10));
        songs.add (juce::var (song));
    }
    return songs;
}

juce::var listStems (const AnalysisLibrary& library, const juce::String& wanted, juce::String& error)
{
    error.clear();
    const auto entries = library.list();
    const auto* found = findSong (entries, wanted, error);
    if (found == nullptr)
        return {};
    auto* result = new juce::DynamicObject();
    juce::var answer (result);
    result->setProperty ("song", found->key);
    result->setProperty ("name", found->name);
    if (const auto rhythm = library.read (found->key)["rhythm"]; rhythm.isObject() && ! rhythm["tempo"].isVoid())
    {
        result->setProperty ("tempo", rhythm["tempo"]);
        result->setProperty ("firstDownbeat", round2 (rhythm["firstDownbeat"]));
    }
    juce::Array<juce::var> separations;
    for (const auto& model : found->stemModels)
    {
        juce::Array<juce::var> names;
        for (const auto& [name, file] : library.findStems (found->key, model))
            names.add (name);
        auto* separation = new juce::DynamicObject();
        separation->setProperty ("separation", model);
        separation->setProperty ("stems", names);
        separations.add (juce::var (separation));
    }
    result->setProperty ("separations", separations);
    return answer;
}

juce::String chooseSeparation (const juce::var& listed, const juce::String& wanted, juce::String& error)
{
    error.clear();
    const auto name = listed["name"].toString();
    const auto* kept = listed["separations"].getArray();
    if (kept == nullptr || kept->isEmpty())
    {
        error = "No stems are kept of " + name +
                " (they were deleted, or it was never split): the user can split it "
                "again in the Analyzer, or analyze_song does with the song's file.";
        return {};
    }
    const auto query = wanted.trim();
    juce::StringArray names;
    for (const auto& separation : *kept)
    {
        const auto model = separation["separation"].toString();
        const auto count = separation["stems"].size();
        if (query.isNotEmpty() && (model.equalsIgnoreCase (query) || juce::String (count) == query))
            return model;
        names.add (model + " (" + juce::String (count) + " stems)");
    }
    if (query.isEmpty() && kept->size() == 1)
        return (*kept)[0]["separation"].toString();
    error = (query.isEmpty() ? name + " was split in more than one way"
                             : name + " has no stems kept as \"" + query + "\"") +
            ": name one with `separation`: " + names.joinIntoString (", ") + ".";
    return {};
}

juce::var describeSong (const AnalysisLibrary& library, const juce::String& wanted, bool fullData,
                        const juce::String& part, double from, double to, juce::String& error)
{
    error.clear();
    const auto entries = library.list();
    const auto* found = findSong (entries, wanted, error);
    if (found == nullptr)
        return {};

    const auto entry = library.read (found->key);
    auto* result = new juce::DynamicObject();
    juce::var answer (result);
    result->setProperty ("song", found->key);
    result->setProperty ("name", found->name);
    result->setProperty ("folder", found->folderPath);

    // The beat: tempo, metre and where the bars start (seconds), not every beat.
    if (const auto& rhythm = entry["rhythm"]; rhythm.isObject())
    {
        juce::Array<juce::var> bars;
        if (auto* downbeats = rhythm["downbeats"].getArray())
            for (auto& d : *downbeats)
                bars.add (round2 (d));
        result->setProperty ("rhythm", juce::var (new juce::DynamicObject()));
        auto* r = result->getProperty ("rhythm").getDynamicObject();
        r->setProperty ("tempo", rhythm["tempo"]);
        r->setProperty ("beatsPerBar", rhythm["beatsPerBar"]);
        r->setProperty ("bars", bars.size());
        r->setProperty ("barStarts", bars);
    }
    for (auto* name : { "key", "loudness", "features" })
        if (entry[name].isObject())
            result->setProperty (name, entry[name]);

    juce::Array<juce::var> parts;
    for (auto* kind : { "notes", "drums" })
        if (auto* kept = entry[kind].getDynamicObject())
            for (auto& p : kept->getProperties())
                parts.add (p.name.toString() + (juce::String (kind) == "drums" ? " (drum hits)" : ""));
    result->setProperty ("parts", parts);
    result->setProperty ("fullData", fullData);

    if (part.isEmpty())
    {
        if (! parts.isEmpty())
            result->setProperty (
                "exactNotes",
                fullData ? "Ask for one part's notes or drum hits with `part` (and `from`/`to` seconds for a stretch)."
                         : "The exact notes and drum hits are not shared: the user can allow them in the Analyzer "
                           "(Provide full data through MCP).");
        return answer;
    }
    if (! fullData)
    {
        error = "The exact notes and drum hits of analyzed songs are not shared. The user can allow it in the "
                "Analyzer: \"Provide full data through MCP\". Everything else song_analysis gives without `part`.";
        return {};
    }

    // The part: "bass" (any separation's), "htdemucs/bass", or "drums" (the drum hits, kept per separation model:
    // "drums" takes the first, "drums htdemucs" or "htdemucs" that one).
    const juce::var* events = nullptr;
    juce::String partName;
    bool hits = false;
    const auto ends = [&part] (const juce::String& name)
    { return name.equalsIgnoreCase (part) || name.fromLastOccurrenceOf ("/", false, false).equalsIgnoreCase (part); };
    if (auto* kept = entry["notes"].getDynamicObject())
        for (auto& p : kept->getProperties())
            if (events == nullptr && ends (p.name.toString()))
            {
                events = &p.value;
                partName = p.name.toString();
            }
    if (auto* kept = entry["drums"].getDynamicObject(); kept != nullptr && events == nullptr)
    {
        const auto model = part.removeCharacters (" ").replace ("drums", "", true).trimCharactersAtStart ("/:");
        for (auto& p : kept->getProperties())
            if (events == nullptr && (model.isEmpty() || p.name.toString().equalsIgnoreCase (model)))
            {
                events = &p.value;
                partName = "drums (" + p.name.toString() + ")";
                hits = true;
            }
    }
    if (events == nullptr || ! events->isArray())
    {
        juce::StringArray names;
        for (auto& name : parts)
            names.add (name.toString());
        error = "This song has no part \"" + part + "\". Its parts: " + names.joinIntoString (", ") + ".";
        return {};
    }
    const juce::Identifier timeField (hits ? "time" : "start");

    juce::Array<juce::var> chosen;
    int left = 0;
    double next = -1.0;
    for (auto& e : *events->getArray())
    {
        const auto time = (double)e[timeField];
        if ((from >= 0.0 && time < from) || (to >= 0.0 && time >= to))
            continue;
        if (chosen.size() < maxEvents)
            chosen.add (e);
        else if (left++ == 0)
            next = time;
    }
    result->setProperty ("part", partName);
    result->setProperty (hits ? "hits" : "notes", chosen);
    if (left > 0)
        result->setProperty ("more", juce::String (left) + " more from " + juce::String (next, 2) +
                                         " s: ask again with from = " + juce::String (next, 2));
    return answer;
}

juce::var listFolders (const AnalysisLibrary& library)
{
    const auto entries = library.list();
    const auto count = [&entries] (const juce::String& folder, bool withSubfolders)
    {
        return (int)std::count_if (entries.begin(), entries.end(),
                                   [&] (const AnalysisLibrary::Entry& e)
                                   {
                                       return e.current && (withSubfolders && folder.isNotEmpty()
                                                                ? AnalysisLibrary::isInside (e.folderPath, folder)
                                                                : e.folderPath == folder);
                                   });
    };
    juce::Array<juce::var> folders;
    for (auto& folder : library.getFolders())
    {
        auto* f = new juce::DynamicObject();
        f->setProperty ("folder", folder);
        f->setProperty ("songs", count (folder, false));
        f->setProperty ("withSubfolders", count (folder, true));
        folders.add (juce::var (f));
    }
    auto* result = new juce::DynamicObject();
    result->setProperty ("unsorted", count ({}, false));
    result->setProperty ("folders", folders);
    return juce::var (result);
}

juce::String changeFolders (const AnalysisLibrary& library, const juce::var& arguments, juce::String& error)
{
    error.clear();
    const auto action = arguments["action"].toString().trim().toLowerCase();
    const auto folder = arguments["folder"].toString();
    const auto shown = folderName (AnalysisLibrary::cleanFolder (folder));
    const auto failed = [&error] (const juce::Result& r)
    {
        error = r.getErrorMessage();
        return juce::String();
    };
    if (action == "create")
    {
        if (auto r = library.createFolder (folder); r.failed())
            return failed (r);
        return "Made the folder \"" + library.findFolder (folder) + "\".";
    }
    if (action == "rename")
    {
        const auto to = arguments["to"].toString();
        if (to.trim().isEmpty())
            return failed (juce::Result::fail ("Give the folder's new path in `to`."));
        if (auto r = library.renameFolder (folder, to); r.failed())
            return failed (r);
        return "Renamed \"" + shown + "\" to \"" + library.findFolder (to) + "\".";
    }
    if (action == "delete")
    {
        const auto parent = folderName (AnalysisLibrary::parentOf (library.findFolder (folder)));
        if (auto r = library.deleteFolder (folder); r.failed())
            return failed (r);
        return "Deleted the folder \"" + shown + "\": what was in it is in \"" + parent +
               "\" now. No analysis was deleted.";
    }
    if (action == "move")
    {
        juce::StringArray given;
        if (auto* list = arguments["songs"].getArray())
            for (auto& song : *list)
                given.add (song.toString());
        else if (arguments["songs"].toString().isNotEmpty())
            given.add (arguments["songs"].toString());
        if (given.isEmpty())
            return failed (juce::Result::fail ("Name the songs to move in `songs`."));
        const auto entries = library.list();
        juce::StringArray keys, names;
        for (auto& song : given)
        {
            const auto* found = findSong (entries, song, error);
            if (found == nullptr)
                return {};
            keys.addIfNotAlreadyThere (found->key);
            names.addIfNotAlreadyThere (found->name);
        }
        const auto into = isUnsorted (folder) ? juce::String() : folder;
        if (auto r = library.moveSongs (keys, into); r.failed())
            return failed (r);
        return "Moved " + names.joinIntoString (", ") + " to \"" + folderName (library.findFolder (into)) + "\".";
    }
    return failed (juce::Result::fail ("`action` is list, create, rename, delete or move."));
}

} // namespace spinus::agents
