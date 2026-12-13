#include <catch2/catch_test_macros.hpp>

#include "session/AnalysisLibrary.h"
#include "session/SongPreparation.h"
#include "ui/AnalysisLibraryView.h"

#include <juce_audio_formats/juce_audio_formats.h>

using namespace spinus;

/* The analysis library: what Spinus learnt about songs, kept in the settings folder for the Analyzer and
   agents, with stems as FLAC, its size, and deleting. */

namespace
{
struct TempFolder
{
    TempFolder() { root.createDirectory(); }
    ~TempFolder() { root.deleteRecursively(); }
    juce::File root = juce::File::getSpecialLocation (juce::File::tempDirectory)
                          .getChildFile ("spinus-library-tests-" + juce::Uuid().toString());
};

/** A 3-second stereo 32-bit float WAV (as the AI service writes stems): a tone. */
juce::File makeStem (const juce::File& file, double frequency)
{
    const double rate = 44100.0;
    juce::AudioBuffer<float> audio (2, (int)(3.0 * rate));
    for (int i = 0; i < audio.getNumSamples(); ++i)
        for (int c = 0; c < 2; ++c)
            audio.setSample (c, i, 0.3f * (float)std::sin (juce::MathConstants<double>::twoPi * frequency * i / rate));
    file.getParentDirectory().createDirectory();
    std::unique_ptr<juce::OutputStream> stream = std::make_unique<juce::FileOutputStream> (file);
    auto writer = juce::WavAudioFormat().createWriterFor (
        stream, juce::AudioFormatWriterOptions()
                    .withSampleRate (rate)
                    .withNumChannels (2)
                    .withBitsPerSample (32)
                    .withSampleFormat (juce::AudioFormatWriterOptions::SampleFormat::floatingPoint));
    writer->writeFromAudioSampleBuffer (audio, 0, audio.getNumSamples());
    return file;
}

const juce::String digest = "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef";
const juce::String other = "fedcba9876543210fedcba9876543210fedcba9876543210fedcba9876543210";
const auto never = [] { return false; };
} // namespace

TEST_CASE ("Analysis library: entries by the song's contents, of this version only", "[session][library]")
{
    TempFolder t;
    auto library = AnalysisLibrary::inAiFolder (t.root.getChildFile ("ai"));
    CHECK (library.getFolder() == t.root.getChildFile ("ai/library"));
    CHECK (! AnalysisLibrary::inAiFolder ({}).isAvailable());
    CHECK (! library.read (digest).isObject());

    REQUIRE (library.set (digest, "Song.flac", "rhythm", juce::JSON::parse (R"({"tempo": 120.0})")));
    REQUIRE (library.setIn (digest, "Song.flac", "notes", "htdemucs/bass", juce::JSON::parse ("[1, 2]")));
    REQUIRE (library.setIn (digest, "Renamed.flac", "notes", "htdemucs/other", juce::JSON::parse ("[3]")));
    const auto entry = library.read (digest);
    CHECK (juce::approximatelyEqual ((double)entry["rhythm"]["tempo"], 120.0));
    CHECK (entry["notes"]["htdemucs/bass"].size() == 2);
    CHECK (entry["notes"]["htdemucs/other"].size() == 1);
    CHECK (entry["name"].toString() == "Renamed.flac"); // the last name it had
    CHECK ((int)entry["version"] == AnalysisLibrary::version);
    CHECK (library.getFolder().getChildFile (AnalysisLibrary::keyOf (digest) + "/song.json").existsAsFile());

    // An entry of another version is not used, but listed (to delete).
    const auto old = library.getFolder().getChildFile (AnalysisLibrary::keyOf (other));
    REQUIRE (old.createDirectory().wasOk());
    REQUIRE (old.getChildFile ("song.json").replaceWithText (R"({"version": 0, "name": "Old.wav"})"));
    CHECK (! library.read (other).isObject());
    const auto entries = library.list();
    REQUIRE (entries.size() == 2);
    const auto& stale = entries[0].key == AnalysisLibrary::keyOf (other) ? entries[0] : entries[1];
    CHECK (! stale.current);
    CHECK (ui::AnalysisLibraryView::describe (stale).contains ("another version"));
}

TEST_CASE ("Analysis library: stems kept as FLAC, given back as WAV, sizes, deleting", "[session][library]")
{
    TempFolder t;
    auto library = AnalysisLibrary::inAiFolder (t.root.getChildFile ("ai"));
    const auto song = t.root.getChildFile ("My Song.wav");
    REQUIRE (song.replaceWithText ("the user's own audio file"));
    const std::map<juce::String, juce::File> stems { { "bass", makeStem (t.root.getChildFile ("out/bass.wav"), 55.0) },
                                                     { "other",
                                                       makeStem (t.root.getChildFile ("out/other.wav"), 220.0) } };
    CHECK (library.findStems (digest, "htdemucs").empty());
    REQUIRE (library.keepStems (digest, "htdemucs", stems, never).wasOk());
    REQUIRE (library.set (digest, song.getFileName(), "key", juce::JSON::parse (R"({"name": "A minor"})")));
    const auto kept = library.findStems (digest, "htdemucs");
    REQUIRE (kept.size() == 2);
    CHECK (kept.at ("bass").hasFileExtension ("flac"));
    // 24-bit FLAC: much smaller than the 32-bit float WAV.
    CHECK (kept.at ("bass").getSize() < stems.at ("bass").getSize() * 3 / 4);
    CHECK (library.stemModels (digest) == juce::StringArray { "htdemucs" });
    CHECK (library.findStems (digest, "htdemucs_6s").empty()); // another separation: not these

    // Given back as WAV files the AI service reads, with the same length.
    std::map<juce::String, juce::File> wavs;
    REQUIRE (library.restoreStems (digest, "htdemucs", t.root.getChildFile ("cache"), wavs, never).wasOk());
    REQUIRE (wavs.size() == 2);
    {
        juce::WavAudioFormat wav;
        std::unique_ptr<juce::AudioFormatReader> reader (
            wav.createReaderFor (new juce::FileInputStream (wavs.at ("bass")), true));
        REQUIRE (reader != nullptr);
        CHECK (reader->lengthInSamples == (juce::int64)(3.0 * 44100.0));
    }

    // Sizes: the song's entry, its stems, the total.
    auto entries = library.list();
    REQUIRE (entries.size() == 1);
    CHECK (entries[0].name == "My Song.wav");
    CHECK (entries[0].stemBytes > 0);
    CHECK (entries[0].bytes > entries[0].stemBytes);
    CHECK (library.totalBytes() == entries[0].bytes);

    // The window shows it, and deletes the stems: what was measured stays.
    ui::AnalysisLibraryView view (library);
    REQUIRE (view.getEntries().size() == 1);
    CHECK (view.getTotalText().contains ("1 song"));
    CHECK (ui::AnalysisLibraryView::describe (view.getEntries()[0]).contains ("stems:"));
    REQUIRE (view.deleteStems (0));
    CHECK (library.findStems (digest, "htdemucs").empty());
    CHECK (library.read (digest)["key"]["name"].toString() == "A minor");
    CHECK (view.getEntries()[0].stemBytes == 0);

    // All stems, one song, everything; the user's own files are never touched.
    REQUIRE (library.keepStems (other, "htdemucs", stems, never).wasOk());
    REQUIRE (view.deleteAllStems());
    view.refresh();
    CHECK (library.stemModels (other).isEmpty());
    REQUIRE (view.deleteSong (0));
    CHECK (view.getEntries().size() == 1);
    REQUIRE (view.deleteEverything());
    CHECK (view.getEntries().empty());
    CHECK (view.getTotalText() == "No songs are kept.");
    CHECK (! library.getFolder().exists());
    CHECK (song.existsAsFile());
    for (const auto& [name, file] : stems)
        CHECK (file.existsAsFile());
    CHECK (! view.deleteSong (0));
}

TEST_CASE ("Analysis library: sizes in words", "[session][library]")
{
    using View = ui::AnalysisLibraryView;
    CHECK (View::sizeText (0) == "0 KB");
    CHECK (View::sizeText (1) == "1 KB");
    CHECK (View::sizeText (4500) == "5 KB");
    CHECK (View::sizeText (12'300'000) == "12.3 MB");
    CHECK (View::sizeText (2'500'000'000) == "2.5 GB");
}

TEST_CASE ("Analysis library: the user's folders, kept beside the songs", "[session][library][folders]")
{
    TempFolder t;
    auto library = AnalysisLibrary::inAiFolder (t.root.getChildFile ("ai"));
    REQUIRE (library.set (digest, "Night Drive.flac", "key", juce::JSON::parse (R"({"name": "A minor"})")));
    REQUIRE (library.set (other, "Sunny Road.wav", "key", juce::JSON::parse (R"({"name": "C major"})")));
    const auto key = AnalysisLibrary::keyOf (digest), otherKey = AnalysisLibrary::keyOf (other);

    // A library made before folders: every song is in Unsorted, and nothing is written to read it.
    CHECK (library.getFolders().isEmpty());
    for (auto& e : library.list())
        CHECK (e.folderPath.isEmpty());
    CHECK (! library.getFolder().getChildFile ("folders.json").exists());

    // Paths: names trimmed, empty ones dropped; Unsorted is no folder's name.
    CHECK (AnalysisLibrary::cleanFolder ("  Metal / Power/ ") == "Metal/Power");
    CHECK (AnalysisLibrary::cleanFolder ("unsorted").isEmpty());
    CHECK (AnalysisLibrary::isInside ("Metal/Power", "Metal"));
    CHECK_FALSE (AnalysisLibrary::isInside ("Metalcore", "Metal"));
    CHECK (library.createFolder ("Unsorted").failed());
    CHECK (library.createFolder (" / ").failed());

    // Folders (an empty one too) and their parents, each after its parent.
    REQUIRE (library.createFolder ("Metal/Power").wasOk());
    REQUIRE (library.createFolder ("Ambient").wasOk());
    REQUIRE (library.createFolder ("metal/doom").wasOk()); // into "Metal", in the case it has
    CHECK (library.getFolders() == juce::StringArray { "Ambient", "Metal", "Metal/doom", "Metal/Power" });
    CHECK (library.findFolder ("METAL/POWER") == "Metal/Power");

    // Songs into folders, several at once; back to Unsorted with "".
    REQUIRE (library.moveSongs ({ key, otherKey }, "Metal/Power").wasOk());
    CHECK (library.folderOf (digest) == "Metal/Power");
    REQUIRE (library.moveSongs ({ otherKey }, "Ambient").wasOk());
    CHECK (library.moveSongs ({ "0000000000" }, "Ambient").failed()); // no such song
    REQUIRE (library.moveSongs ({ otherKey }, "").wasOk());
    CHECK (library.folderOf (other).isEmpty());
    REQUIRE (library.moveSongs ({ otherKey }, "Ambient/Drones").wasOk()); // made when missing
    CHECK (library.getFolders().contains ("Ambient/Drones"));

    // Kept on disk, read again by another library object (as the next start of Spinus does).
    const auto again = AnalysisLibrary::inAiFolder (t.root.getChildFile ("ai"));
    for (auto& e : again.list())
        CHECK (e.folderPath == (e.key == key ? "Metal/Power" : "Ambient/Drones"));

    // Analyzing a song again keeps its folder (song.json is written anew, the folder is the library's).
    REQUIRE (library.set (digest, "Night Drive.flac", "rhythm", juce::JSON::parse (R"({"tempo": 90.0})")));
    CHECK (library.folderOf (digest) == "Metal/Power");

    // Renaming takes its folders and songs along; moving into itself or onto another is refused.
    REQUIRE (library.renameFolder ("Metal", "Heavy").wasOk());
    CHECK (library.folderOf (digest) == "Heavy/Power");
    CHECK (library.getFolders() ==
           juce::StringArray { "Ambient", "Ambient/Drones", "Heavy", "Heavy/doom", "Heavy/Power" });
    CHECK (library.renameFolder ("Heavy", "Heavy/Power/Deeper").failed());
    CHECK (library.renameFolder ("Heavy/doom", "Ambient").failed()); // there is one
    CHECK (library.renameFolder ("Nowhere", "Else").failed());
    REQUIRE (library.renameFolder ("Heavy/doom", "Heavy/Doom").wasOk()); // only its case
    CHECK (library.getFolders().contains ("Heavy/Doom"));
    REQUIRE (library.renameFolder ("Heavy/Power", "Power").wasOk()); // to the top
    CHECK (library.folderOf (digest) == "Power");

    // Deleting a folder moves what was in it up a level; no analysis is deleted.
    REQUIRE (library.moveSongs ({ key }, "Ambient/Drones/Deep").wasOk());
    REQUIRE (library.deleteFolder ("Ambient/Drones").wasOk());
    CHECK (library.folderOf (digest) == "Ambient/Deep");
    CHECK (library.folderOf (other) == "Ambient");
    REQUIRE (library.deleteFolder ("Ambient").wasOk());
    CHECK (library.folderOf (digest) == "Deep");
    CHECK (library.folderOf (other).isEmpty());
    CHECK (library.list().size() == 2);
    CHECK (library.read (digest).isObject());

    // Deleting a song forgets its folder; the folder stays.
    REQUIRE (library.removeSong (key));
    CHECK (library.folderOf (digest).isEmpty());
    CHECK (library.getFolders().contains ("Deep"));
}

TEST_CASE ("Saved analyses: a folder tree, moving songs, search across folders", "[session][library][folders]")
{
    TempFolder t;
    auto library = AnalysisLibrary::inAiFolder (t.root.getChildFile ("ai"));
    const juce::String third = "aaaabbbbccccddddeeeeffff0000111122223333444455556666777788889999";
    REQUIRE (library.set (digest, "Night Drive.flac", "key", juce::JSON::parse (R"({"name": "A minor"})")));
    REQUIRE (library.set (other, "Sunny Road.wav", "key", juce::JSON::parse (R"({"name": "C major"})")));
    REQUIRE (library.set (third, "Night Rain.mp3", "key", juce::JSON::parse (R"({"name": "D minor"})")));

    ui::AnalysisLibraryView view (library);
    CHECK (view.getTreeText() == juce::StringArray { "All songs (3)", "Unsorted (3)" });
    CHECK (view.getEntries().size() == 3);

    // New folder: at the top, then inside the folder shown.
    REQUIRE (view.newFolder ("Synthwave"));
    CHECK (view.getShownFolder() == juce::String ("Synthwave"));
    REQUIRE (view.newFolder ("Night"));
    CHECK (view.getShownFolder() == juce::String ("Synthwave/Night"));
    CHECK (! view.newFolder ("  "));
    CHECK (view.getMessage().isNotEmpty());

    // Several selected songs moved at once (Move to folder, or dropped onto a folder).
    view.showFolder (juce::String());
    REQUIRE (view.getEntries().size() == 3);
    view.selectSongs ({ AnalysisLibrary::keyOf (digest), AnalysisLibrary::keyOf (third) });
    REQUIRE (view.moveSelectedSongs ("Synthwave/Night"));
    CHECK (view.getTreeText() == juce::StringArray { "All songs (3)", "Unsorted (1)", "Synthwave (2)", "  Night (2)" });
    CHECK (library.folderOf (third) == "Synthwave/Night");

    // A folder shows its songs and its folders' songs.
    view.showFolder (juce::String ("Synthwave"));
    CHECK (view.getEntries().size() == 2);

    // Search: every folder, or only the one shown.
    view.search ("sunny");
    REQUIRE (view.getEntries().size() == 1);
    CHECK (view.getEntries()[0].folderPath.isEmpty());
    view.search ("sunny", true);
    CHECK (view.getEntries().empty());
    view.search ("night rain");
    REQUIRE (view.getEntries().size() == 1);
    CHECK (view.getEntries()[0].folderPath == "Synthwave/Night");
    view.search ({});

    // Rename and move folders; delete one: its songs move up and are kept.
    view.showFolder (juce::String ("Synthwave/Night"));
    REQUIRE (view.renameShownFolder ("After Dark"));
    CHECK (view.getShownFolder() == juce::String ("Synthwave/After Dark"));
    REQUIRE (view.moveFolder ("Synthwave/After Dark", {}));
    CHECK (view.getShownFolder() == juce::String ("After Dark"));
    CHECK (view.getTreeText() ==
           juce::StringArray { "All songs (3)", "Unsorted (1)", "After Dark (2)", "Synthwave (0)" });
    REQUIRE (view.deleteShownFolder());
    CHECK (view.getShownFolder() == juce::String());
    CHECK (view.getTreeText() == juce::StringArray { "All songs (3)", "Unsorted (3)", "Synthwave (0)" });
    CHECK (library.list().size() == 3);
}

TEST_CASE ("Analysis library: remembers where a song's file is, and finds it while it is the same song",
           "[session][library][open]")
{
    TempFolder t;
    auto library = AnalysisLibrary::inAiFolder (t.root.getChildFile ("ai"));
    const auto song = t.root.getChildFile ("music/Night Drive.wav");
    makeStem (song, 110.0);
    const auto songDigest = contentDigest (song);

    // Nothing is made for a song the library does not have.
    CHECK_FALSE (library.rememberFile (songDigest, song));
    CHECK (library.list().empty());
    CHECK (library.findSongFile (songDigest) == juce::File());

    // Given as a file: its name and where it is, in an entry of the same version as before.
    REQUIRE (library.set (songDigest, song, "key", juce::JSON::parse (R"({"name": "A minor"})")));
    auto entry = library.read (songDigest);
    CHECK (entry["name"].toString() == "Night Drive.wav");
    CHECK (entry["path"].toString() == song.getFullPathName());
    CHECK ((int)entry["version"] == 1);
    CHECK (library.findSongFile (songDigest) == song);
    CHECK (library.findSongFile (AnalysisLibrary::keyOf (songDigest)) == song); // by its key too
    REQUIRE (library.list().size() == 1);
    CHECK (library.list()[0].path == song.getFullPathName());

    // Given by its name only (as before paths were kept), the path stays.
    REQUIRE (library.setIn (songDigest, "Night Drive.wav", "notes", "htdemucs/bass", juce::JSON::parse ("[]")));
    REQUIRE (library.setIn (songDigest, {}, "notes", "htdemucs/other", juce::JSON::parse ("[]")));
    CHECK (library.findSongFile (songDigest) == song);

    // Moved: found again once the library is told where it is now.
    const auto moved = t.root.getChildFile ("elsewhere/Renamed.wav");
    REQUIRE (moved.getParentDirectory().createDirectory().wasOk());
    REQUIRE (song.moveFileTo (moved));
    CHECK (library.findSongFile (songDigest) == juce::File());
    REQUIRE (library.rememberFile (songDigest, moved));
    CHECK (library.findSongFile (songDigest) == moved);
    CHECK (library.read (songDigest)["name"].toString() == "Renamed.wav");
    CHECK (library.read (songDigest)["key"]["name"].toString() == "A minor"); // what was found stays

    // Another song at that path now: not this one's file.
    moved.deleteFile();
    makeStem (moved, 440.0);
    CHECK (library.findSongFile (songDigest) == juce::File());

    // An entry from before paths were kept is as valid, and has no file to find.
    REQUIRE (library.set (other, "Old Song.flac", "key", juce::JSON::parse (R"({"name": "C major"})")));
    CHECK (library.read (other).isObject());
    CHECK_FALSE (library.read (other).hasProperty ("path"));
    CHECK (library.findSongFile (other) == juce::File());
}

TEST_CASE ("Saved analyses: Open in Analyzer hands over one song, and says what cannot be opened",
           "[session][library][open]")
{
    TempFolder t;
    auto library = AnalysisLibrary::inAiFolder (t.root.getChildFile ("ai"));
    REQUIRE (library.set (digest, "Night Drive.flac", "key", juce::JSON::parse (R"({"name": "A minor"})")));
    REQUIRE (library.set (other, "Sunny Road.wav", "key", juce::JSON::parse (R"({"name": "C major"})")));
    const juce::String stale = "aaaabbbbccccddddeeeeffff0000111122223333444455556666777788889999";
    const auto old = library.getFolder().getChildFile (AnalysisLibrary::keyOf (stale));
    REQUIRE (old.createDirectory().wasOk());
    REQUIRE (old.getChildFile ("song.json").replaceWithText (R"({"version": 0, "name": "Old.wav"})"));

    ui::AnalysisLibraryView view (library);
    REQUIRE (view.getEntries().size() == 3);
    const auto rowOf = [&view] (const juce::String& songDigest)
    {
        for (int i = 0; i < (int)view.getEntries().size(); ++i)
            if (view.getEntries()[(size_t)i].key == AnalysisLibrary::keyOf (songDigest))
                return i;
        return -1;
    };

    // Opened from somewhere that cannot open songs: no button.
    view.selectRow (rowOf (digest));
    CHECK_FALSE (view.canOpenSelectedSong());
    CHECK_FALSE (view.openSelectedSong());

    juce::StringArray opened;
    juce::String refusal;
    view.setOnOpenSong (
        [&] (const AnalysisLibrary::Entry& entry)
        {
            opened.add (entry.key);
            return refusal.isEmpty() ? juce::Result::ok() : juce::Result::fail (refusal);
        });

    // Exactly one song selected.
    CHECK (view.canOpenSelectedSong());
    view.selectSongs ({ AnalysisLibrary::keyOf (digest), AnalysisLibrary::keyOf (other) });
    CHECK_FALSE (view.canOpenSelectedSong());
    CHECK_FALSE (view.openSelectedSong());
    view.selectSongs ({});
    CHECK_FALSE (view.canOpenSelectedSong());
    CHECK (opened.isEmpty());

    view.selectRow (rowOf (other));
    REQUIRE (view.openSelectedSong());
    CHECK (opened == juce::StringArray { AnalysisLibrary::keyOf (other) });
    CHECK (view.getMessage() == "Opened Sunny Road.wav in the Analyzer.");

    // What the Analyzer answers when it cannot (busy, nothing kept) is said here.
    refusal = "The Analyzer is busy with another song.";
    CHECK_FALSE (view.openSong (rowOf (digest)));
    CHECK (opened.size() == 2);
    CHECK (view.getMessage() == refusal);

    // A song made by another version of Spinus is not handed over.
    refusal.clear();
    CHECK_FALSE (view.openSong (rowOf (stale)));
    CHECK (opened.size() == 2);
    CHECK (view.getMessage().contains ("another version of Spinus"));
    CHECK_FALSE (view.openSong (99));
}
