#pragma once

#include <juce_audio_processors/juce_audio_processors.h>

#include <map>

namespace spinus::plugins::sandbox
{

/** How long Spinus waits for a plugin's process to answer before it gives up on the plugin, in milliseconds.
    Each is one wait of Spinus's message thread at most: a plugin that let one pass is switched off, and every
    later call returns at once. */
struct Patience
{
    int load = 60000;        // making the plugin (its sounds; a Windows plugin's Wine side starting)
    int state = 30000;       // giving or taking its state (a saved song, a preset)
    int prepare = 20000;     // getting ready to play; opening its window
    int answer = 10000;      // anything small: a setting's text, its delay
    int afterWindow = 10000; // a window of its own has closed: no answer for this long after it
};

/** While one is alive, nobody is taken to be at the screen for the calls Spinus makes into plugins' processes:
    an agent or a script is calling. A plugin that asks something in a window of its own is then waited for no
    longer than a plugin that says nothing (the call comes back, and says the plugin waits in its window);
    without one, Spinus waits for as long as that window shows, since a person can answer it. Any thread;
    nests. */
class ScopedUnattended
{
public:
    ScopedUnattended() noexcept;
    ~ScopedUnattended();
    ScopedUnattended (const ScopedUnattended&) = delete;
    ScopedUnattended& operator= (const ScopedUnattended&) = delete;

    static bool isActive() noexcept;
};

/** Plugins run in a separate process: a plugin format whose instances forward everything to
    spinus-plugin-host, which runs the real plugin. A crash or hang there cannot take Spinus down: the
    instance then passes its input through (an effect) or stays silent (an instrument), and says so.

    A sandboxed plugin's description is the real one with this format's name, and the real format and
    file in `fileOrIdentifier` ("CLAP:/path/to/plugin.clap"); describe() makes one. */
class SandboxPluginFormat final : public juce::AudioPluginFormat
{
public:
    static constexpr const char* formatName = "Spinus Sandbox";

    /** `host` is spinus-plugin-host; `real` finds the real plugin's description (the engine's known
        plugins). */
    SandboxPluginFormat (juce::File host,
                         std::function<std::optional<juce::PluginDescription> (const juce::String& format,
                                                                               const juce::String& file, int uniqueId)>
                             real);

    /** In the Flatpak: `launcher` (spinus-plugin-host-system) starts spinus-plugin-host with the computer's own
        libraries, for the plugins `withHostLibraries` says need them (plugins::HostLibraries). */
    void setHostLibrariesLauncher (juce::File launcher,
                                   std::function<bool (const juce::PluginDescription&)> withHostLibraries)
    {
        hostLibrariesLauncher = std::move (launcher);
        needsHostLibraries = std::move (withHostLibraries);
    }

    /** The sandboxed twin of a plugin's description. */
    static juce::PluginDescription describe (const juce::PluginDescription& real);
    /** The real plugin's format and file, from a sandboxed description. */
    static std::pair<juce::String, juce::String> realFormatAndFile (const juce::PluginDescription&);
    /** For a plugin in its own process: asks that process for the plugin's delay as it is now, so that
        getLatencySamples() is right at once (a change is otherwise told in a message that arrives later).
        Nothing for any other plugin. Message thread. */
    static void refreshLatency (juce::AudioPluginInstance&);

    /** The waits (tests shorten them). Set on the message thread while no plugin is being called. */
    static Patience& patience() noexcept;
    /** Says whether a plugin's process (by its process ID; 0: any of Spinus's) shows a window of its own that a
        person could answer. Empty (the default): Wine's windows of the processes it started, on X11. Tests
        replace it. */
    static std::function<bool (juce::int64 hostProcess)>& ownWindowLook() noexcept;

    /** A plugin that did not answer while it loaded is not tried again by itself (every change to the song
        would wait for it again): this lets the next load of it try. Message thread. */
    void tryAgain (const juce::PluginDescription& sandboxedOrReal);
    /** True if the plugin did not answer while it loaded, and has not been let try again since. */
    bool hasGivenUpOn (const juce::PluginDescription& sandboxedOrReal) const;

    juce::String getName() const override { return formatName; }
    void findAllTypesForFile (juce::OwnedArray<juce::PluginDescription>&, const juce::String&) override {}
    bool fileMightContainThisPluginType (const juce::String& file) override { return file.contains (":"); }
    juce::String getNameOfPluginFromIdentifier (const juce::String& id) override { return id; }
    bool pluginNeedsRescanning (const juce::PluginDescription&) override { return false; }
    bool doesPluginStillExist (const juce::PluginDescription&) override { return true; }
    bool canScanForPlugins() const override { return false; }
    bool isTrivialToScan() const override { return true; }
    juce::StringArray searchPathsForPlugins (const juce::FileSearchPath&, bool, bool) override { return {}; }
    juce::FileSearchPath getDefaultLocationsToSearch() override { return {}; }
    bool requiresUnblockedMessageThreadDuringCreation (const juce::PluginDescription&) const override { return false; }

private:
    void createPluginInstance (const juce::PluginDescription&, double rate, int block, PluginCreationCallback) override;

    juce::File hostExecutable, hostLibrariesLauncher;
    std::function<bool (const juce::PluginDescription&)> needsHostLibraries;
    std::function<std::optional<juce::PluginDescription> (const juce::String&, const juce::String&, int)> findReal;
    std::map<juce::String, juce::String> gaveUp; // "FORMAT:file" of plugins that did not answer while loading: why
};

/** What a sandboxed plugin instance can report (found through the instance Tracktion holds). */
class SandboxedInstance
{
public:
    virtual ~SandboxedInstance() = default;

    enum class Failure
    {
        none,
        crashed, // the plugin's process went away
        hung     // it stopped answering
    };
    virtual Failure getFailure() const = 0;

    /** True while the plugin is inside a call Spinus made, showing a window of its own and waiting for a
        person: it still plays, but its settings and state cannot be read or changed until the window is
        answered. */
    virtual bool isWaitingInOwnWindow() const = 0;

    /** What is wrong, as a sentence for the user (with the plugin's name): it stopped answering or working and
        was switched off, or it waits in a window of its own. Empty while nothing is. */
    virtual juce::String getProblem() const = 0;
};

/** The instance's problem (SandboxedInstance::getProblem), or nothing for a plugin in Spinus's own process or
    one that is fine. */
juce::String problemOf (const juce::AudioProcessor&);

} // namespace spinus::plugins::sandbox
