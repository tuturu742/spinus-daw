#include <catch2/catch_test_macros.hpp>

#include "../model/ExampleProject.h"
#include "project/ProjectCompare.h"
#include "project/ProjectFiles.h"

#include <filesystem>

using namespace spinus;

namespace
{
struct TempFolder
{
    TempFolder()
        : root (juce::File::getSpecialLocation (juce::File::tempDirectory)
                    .getChildFile ("spinus-checkpoint-test-" + juce::Uuid().toString()))
    {
        root.createDirectory();
    }
    ~TempFolder() { root.deleteRecursively(); }
    juce::File root;
};

void requireOk (const juce::Result& r)
{
    INFO (r.getErrorMessage());
    REQUIRE (r.wasOk());
}

project::ProjectData example()
{
    project::ProjectData data;
    data.project = test::makeExample();
    data.deviceStates[model::DeviceId { 3 }] = juce::MemoryBlock ("compressor settings", 19);
    data.deviceStates[model::DeviceId { 5 }] = juce::MemoryBlock ("reverb settings", 15);
    return data;
}

juce::StringArray lines (const std::vector<project::Difference>& differences)
{
    juce::StringArray result;
    for (auto& d : differences)
        result.add (d.toString());
    return result;
}
} // namespace

TEST_CASE ("Checkpoints: kept in the project's folder, listed, found, renamed and removed", "[project][checkpoints]")
{
    TempFolder temp;
    const auto folder = temp.root.getChildFile ("Song");
    auto data = example();
    requireOk (project::saveProject (folder, data));

    project::Checkpoints checkpoints (folder);
    CHECK (checkpoints.list().empty());
    CHECK (! checkpoints.findSameAs (data.project).has_value());

    project::Checkpoint first;
    requireOk (checkpoints.create ("  Mix A ", data, &first));
    CHECK (first.name == "Mix A");
    CHECK (first.folder.getParentDirectory() == folder.getChildFile ("checkpoints"));

    // No name, and a name another checkpoint has (letter case aside), are refused; nothing is left behind.
    CHECK (checkpoints.create ("  ", data).failed());
    CHECK (checkpoints.create ("mix a", data).getErrorMessage().contains ("already a checkpoint named Mix A"));
    CHECK (checkpoints.list().size() == 1);

    data.project.mixer.inserts[0].volumeDb = -4.5f;
    data.deviceStates[model::DeviceId { 3 }] = juce::MemoryBlock ("other settings", 14);
    project::Checkpoint second;
    requireOk (checkpoints.create ("Mix B", data, &second));

    const auto all = checkpoints.list();
    REQUIRE (all.size() == 2);
    CHECK (all[0].name == "Mix A"); // oldest first
    CHECK (all[1].name == "Mix B");
    CHECK (all[1].created.toMilliseconds() > 0);
    CHECK (checkpoints.find ("MIX B") == second);
    CHECK (checkpoints.find (first.getId()) == first);
    CHECK (! checkpoints.find ("Mix C").has_value());

    // Each holds its own project and device states; the saved project is not touched.
    project::ProjectData a, b, saved;
    requireOk (project::Checkpoints::load (first, a));
    requireOk (project::Checkpoints::load (second, b));
    requireOk (project::loadProject (folder, saved));
    CHECK (a.project == example().project);
    CHECK (a.deviceStates == example().deviceStates);
    CHECK (b.project == data.project);
    CHECK (b.deviceStates == data.deviceStates);
    CHECK (saved.project == example().project);
    CHECK (checkpoints.findSameAs (data.project) == second);
    CHECK (checkpoints.findSameAs (example().project) == first);

    // The reverb's state is the same in both: one file on disk. The compressor's differs: two files.
    const auto states = [] (const project::Checkpoint& c, int id)
    {
        return std::filesystem::path (
            c.folder.getChildFile ("plugin-states/" + juce::String (id) + ".bin").getFullPathName().toStdString());
    };
    CHECK (std::filesystem::equivalent (states (first, 5), states (second, 5)));
    CHECK (! std::filesystem::equivalent (states (first, 3), states (second, 3)));

    requireOk (checkpoints.rename (second, "Louder drums"));
    CHECK (checkpoints.rename (second, "Mix A").failed());
    CHECK (checkpoints.find (second.getId()).value_or (project::Checkpoint {}).name == "Louder drums");

    // Removing one leaves the other whole, shared state files too.
    requireOk (project::Checkpoints::remove (first));
    REQUIRE (checkpoints.list().size() == 1);
    project::ProjectData again;
    requireOk (project::Checkpoints::load (second, again));
    CHECK (again.deviceStates == data.deviceStates);

    // Never anything but a checkpoint's folder.
    CHECK (project::Checkpoints::remove ({ folder, "Song", {} }).failed());
    CHECK (folder.isDirectory());
}

TEST_CASE ("Comparing two versions of a project says what changed, in plain words", "[project][checkpoints]")
{
    const auto a = example();
    CHECK (project::describeDifferences (a, a).empty());

    auto b = a;
    b.project.settings.tempoBpm = 128.0;
    b.project.settings.key = model::Key { 2, "minor" };
    b.project.channels[1].volumeDb = -6.0f;
    b.project.channels[1].pan = -0.3f;
    b.project.channels[0].muted = true;
    b.project.channels[1].targetInsert = model::masterInsertId;

    auto& pattern = b.project.patterns[0];
    auto& kick = pattern.notes[b.project.channels[0].id];
    kick[1].velocity = 0.4f;                                  // one changed
    kick.push_back ({ 3000, 240, 38, 1.0f, 0.5f, 0, 0, {} }); // one added
    pattern.notes[b.project.channels[1].id].clear();          // one removed

    b.project.playlist.clips.erase (b.project.playlist.clips.begin());
    b.project.playlist.clips[0].start += 960;

    auto& drums = b.project.mixer.inserts[0];
    drums.volumeDb = -4.5f;
    drums.sends[0].levelDb = -9.0f;
    drums.effects[0].device.parameters["threshold"] = 0.5f;
    drums.effects.push_back (
        { model::Device { model::DeviceId { 900 }, model::Device::Kind::stock, "spinus.eq" }, 1.0f });
    b.project.mixer.inserts[1].effects[0].mix = 0.25f;
    b.project.mixer.inserts[1].effects[0].device.bypassed = true;
    b.project.mixer.inserts.erase (b.project.mixer.inserts.begin() + 2); // Bass
    b.project.mixer.master.volumeDb = -1.0f;

    const auto text = lines (project::describeDifferences (a, b));
    INFO (text.joinIntoString ("\n"));
    CHECK (text.contains ("Song: tempo 140.0 BPM -> 128.0 BPM"));
    CHECK (text.contains ("Song: key A minor -> D minor"));
    CHECK (text.contains ("Channel Kick: mute off -> on"));
    CHECK (text.contains ("Channel Surge: volume -3.0 dB -> -6.0 dB"));
    CHECK (text.contains ("Channel Surge: pan right 25 -> left 30"));
    CHECK (text.contains ("Channel Surge: goes to Bass -> Master"));
    CHECK (text.contains ("Pattern Beat: Kick: 1 note changed, 1 note added"));
    CHECK (text.contains ("Pattern Beat: Surge: 1 note removed"));
    CHECK (text.contains ("Playlist: 1 clip removed, 1 clip moved or changed"));
    CHECK (text.contains ("Mixer: Master: volume 0.0 dB -> -1.0 dB"));
    CHECK (text.contains ("Mixer: Drums: volume 0.0 dB -> -4.5 dB"));
    CHECK (text.contains ("Mixer: Drums: send to Reverb -12.0 dB -> -9.0 dB"));
    CHECK (text.contains ("Mixer: Bass: removed"));
    bool compressor = false, added = false, reverb = false;
    for (auto& line : text)
    {
        compressor = compressor || (line.startsWith ("Mixer: Drums: ") && line.contains ("threshold as loaded -> 50%"));
        added = added || (line.startsWith ("Mixer: Drums: ") && line.endsWith (" added"));
        reverb = reverb || (line.startsWith ("Mixer: Reverb: Dragonfly Hall Reverb mix 50% -> 25%") &&
                            line.endsWith ("; bypassed"));
    }
    CHECK (compressor);
    CHECK (added);
    CHECK (reverb);

    // A setting changed in a plugin's own window shows only in its saved state.
    auto c = a;
    c.deviceStates[model::DeviceId { 5 }] = juce::MemoryBlock ("bigger room", 11);
    CHECK (lines (project::describeDifferences (a, c)) ==
           juce::StringArray { "Mixer: Reverb: Dragonfly Hall Reverb settings changed" });

    // The other way round, what was added is removed.
    CHECK (lines (project::describeDifferences (b, a)).contains ("Mixer: Bass: added"));
}
