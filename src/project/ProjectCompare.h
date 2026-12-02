#pragma once

#include "ProjectFiles.h"

namespace spinus::project
{

/** One thing that differs between two versions of a project, in plain words. */
struct Difference
{
    juce::String where; // "Song", "Channel Bass", "Pattern Verse", "Playlist", "Mixer: Drums"
    juce::String what;  // "volume -3.0 dB -> -4.5 dB"

    juce::String toString() const { return where + ": " + what; }
};

/** What changed from `a` to `b`: tempo and key, channels, patterns and their notes, the Playlist, the Launcher
    and the Mixer with its effects. Things are matched by their IDs, so this is for two versions of one project
    (two checkpoints, or a checkpoint and the project as it is now). Empty when nothing differs. */
std::vector<Difference> describeDifferences (const ProjectData& a, const ProjectData& b);

} // namespace spinus::project
