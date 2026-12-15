#pragma once

#include "ProjectFiles.h"

namespace spinus::project
{

/** Plans audio copies alongside the model and device states, so a failed write cannot replace a recording
    in the destination project. All paths are decided before any copies are made. */
class ProjectSave
{
public:
    explicit ProjectSave (juce::File destination) : folder (std::move (destination)) {}

    /** Save As carries along the whole audio folder, including files used only by checkpoints. */
    void includeAudioFrom (const juce::File& original);

    /** Reserves a name for an external file and returns its path relative to audio/. */
    juce::String collect (const juce::File& source);

    juce::Result write (const ProjectData&) const;

private:
    juce::File folder;
    std::map<juce::File, juce::File> copies; // destination -> source
};

} // namespace spinus::project
