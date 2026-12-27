#pragma once

#include "WindowsPlugins.h"

namespace spinus::plugins
{
/** A small catalogue of standalone applications in the managed prefix. No arbitrary command lines
    from project data, agents or registry entries. Settings affect one launch, never the bridge. */
struct PluginManager
{
    juce::String name;
    juce::File application;
    juce::File serviceInstaller;
    juce::String graphics;

    static std::vector<PluginManager> list (const WindowsPlugins&);
    static juce::StringArray actions (const juce::String& name);
    juce::StringArray command (const WindowsPlugins&, const WindowsPlugins::Runtime&, const juce::String& action,
                               const juce::File& installer, bool compatibility) const;
    /** Inspect only new lines from this launch. Never return the vendor's private log content. */
    static juce::String startupProblem (const juce::File& log, juce::int64 offset);
    juce::Result run (const WindowsPlugins&, const WindowsPlugins::Runtime&, const juce::String& action,
                      const juce::File& installer, bool compatibility, const std::atomic<bool>& stopWatching,
                      juce::String& message, const WindowsPlugins::Progress& progress = {}) const;
};
} // namespace spinus::plugins
