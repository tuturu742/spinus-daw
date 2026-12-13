#pragma once

#include "AnalysisLibrary.h"

namespace spinus::agents
{

/** What the analysis library tells agents (the MCP tools list_analyzed_songs and song_analysis). It works
    without the AI service: it only reads song.json.

    Songs are named by their file name and library key, never by where they are on this computer. By default
    an agent gets what was measured about a song (tempo, bars, key, loudness, and the song's
    structure, chords, groove, ranges and parts); the exact notes and drum hits only when the user allows it in
    the Analyzer ("Provide full data through MCP", off by default), since they can copy a song's melodies and
    go to the agent's provider. */

/** Whether the user allows the exact notes and drum hits (analyzer.json in the AI settings folder). */
bool fullDataAllowed (const juce::File& aiFolder);
void setFullDataAllowed (const juce::File& aiFolder, bool allowed);

/** Every current song in the library: [{song (its key), name, folder, measured: [...], analyzed (ISO date)}],
    `folder` being the user's folder it is sorted into ("" for Unsorted). With `folder`, only the songs in that
    folder and its folders ("Unsorted": the songs in none); `error` when there is no such folder. */
juce::var listSongs (const AnalysisLibrary&, const juce::String& folder, juce::String& error);
inline juce::var listSongs (const AnalysisLibrary& library)
{
    juce::String error;
    return listSongs (library, {}, error);
}

/** The user's folders of analyzed songs (the tool analysis_folders): {unsorted (how many songs are in none),
    folders: [{folder, songs (in it), withSubfolders (in it and its folders)}]}. Songs of another version of
    Spinus are not counted, as list_analyzed_songs leaves them out. */
juce::var listFolders (const AnalysisLibrary&);

/** Changes the folders as analysis_folders asks: `action` "create" (`folder`), "rename" (`folder` to `to`),
    "delete" (`folder`: its songs and folders move up, no analysis is deleted) or "move" (`songs`, names or keys
    as song_analysis takes them, into `folder`; "Unsorted" or "" takes them out of folders). Gives what was done
    in words, or `error`. */
juce::String changeFolders (const AnalysisLibrary&, const juce::var& arguments, juce::String& error);

/** One song, found by its key or its name (whole, without the extension, or a unique part of it; any case).
    `part` asks for one part's exact notes ("bass", "htdemucs/vocals", "drums"), between `from` and `to`
    seconds (negative: no limit); refused unless `fullData`. Empty `error` when found. */
juce::var describeSong (const AnalysisLibrary&, const juce::String& song, bool fullData, const juce::String& part,
                        double from, double to, juce::String& error);

/** The stems the library keeps of a song (the tool song_stems; the song found as describeSong finds it), so an
    agent can use a saved analysis without the song's file, as Open in Analyzer does for the user: {song (its key),
    name, tempo and firstDownbeat (seconds) when its beat was found, separations: [{separation ("htdemucs_6s"),
    stems: [names]}]}. No paths: the stems are the library's own files, copied into a project on request
    (AgentInterface). */
juce::var listStems (const AnalysisLibrary&, const juce::String& song, juce::String& error);

/** Which of listStems' separations is meant: the one named (its name in any case, or how many stems it has, as
    "4" or "6"), or the only one kept when none is named. `error` otherwise, naming those kept. */
juce::String chooseSeparation (const juce::var& listedStems, const juce::String& wanted, juce::String& error);

/** The most notes or hits one answer carries; asking for a stretch of time gives the rest. */
constexpr int maxEvents = 3000;

} // namespace spinus::agents
