#pragma once

#include "session/ProgramFolder.h"

#include <juce_core/juce_core.h>

namespace spinus::plugins
{

/** Plugins Spinus runs in a separate process: offered after a plugin took Spinus down, and
    switched per plugin from its menu (or by an agent's reload_device). A setting of this computer, not of
    projects, kept in a JSON file ({"plugins": [{"key", "name"}], "inside": [{"key", "name"}]}): the plugins
    switched to a separate process, and those switched to stay inside Spinus (which matters for a kind of
    plugin that runs separately unless told otherwise, see windowsPluginsSeparately). Message thread only. */
class SandboxList
{
public:
    explicit SandboxList (juce::File file);

    /** "CLAP:/usr/lib/clap/Foo.clap": the plugin's format and file (or identifier), as the computer's path
        (the same for the Flatpak's /run/host/usr/...). */
    static juce::String keyOf (const juce::String& format, const juce::String& fileOrIdentifier)
    {
        return format + ":" + toPortablePluginPath (fileOrIdentifier);
    }

    /** True if the plugin was switched to a separate process. */
    bool contains (const juce::String& key) const { return names.find (key) != names.end(); }
    /** True if the plugin was switched to stay inside Spinus. */
    bool isKeptInside (const juce::String& key) const { return inside.find (key) != inside.end(); }
    /** The plugin's choice if one was made, else `otherwise` (what its kind of plugin does by itself). */
    bool runsSeparately (const juce::String& key, bool otherwise) const
    {
        return contains (key) || (otherwise && ! isKeptInside (key));
    }
    /** Switches a plugin to a separate process or to inside Spinus, and saves the file. */
    void set (const juce::String& key, bool runSeparately, const juce::String& name);

    /** Whether Windows plugins (through Wine) run in a separate process unless switched otherwise. There, one
        that stops answering is only switched off, where inside Spinus it freezes Spinus for good; it costs a
        block of delay when playing live, and sidechain input and MIDI output (DESIGN.md §10.2, §10.3). Off
        until the owner decides; SPINUS_WINDOWS_PLUGINS_SEPARATE=1 (or =0) in the environment says otherwise,
        for trying it. */
    static bool windowsPluginsSeparately();
    std::vector<std::pair<juce::String, juce::String>> getPlugins() const; // key, name

private:
    void save() const;

    juce::File file;
    std::map<juce::String, juce::String> names, inside;
};

} // namespace spinus::plugins
