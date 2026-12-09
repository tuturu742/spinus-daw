#pragma once

#include "HostLibraries.h"

#include <juce_audio_processors/juce_audio_processors.h>

#include <atomic>
#include <functional>
#include <map>

namespace spinus::plugins
{

/** Plugin files that crashed, hung or did not load while being scanned. Later scans skip them until the user
    tries them again, or until the file changes (a plugin rebuilt or updated is tried again). */
class ProblemPlugins
{
public:
    struct Problem
    {
        juce::String format, file, reason;
        juce::Time when;
        /** The file's modification time when it failed (pluginFileTime); zero in lists from before it was kept. */
        juce::Time fileTime;
    };

    void add (Problem);
    void remove (const juce::String& format, const juce::String& file);
    bool contains (const juce::String& format, const juce::String& file) const;
    const Problem* find (const juce::String& format, const juce::String& file) const;
    const std::vector<Problem>& getAll() const noexcept { return problems; }

    std::unique_ptr<juce::XmlElement> toXml() const;
    void loadFromXml (const juce::XmlElement&);

private:
    std::vector<Problem> problems;
};

/** When a plugin file last changed: a single file's modification time, or for a bundle (a folder such as a
    .vst3) that of the newest file inside it. Zero for an identifier that is not a file (an LV2 URI) or a file
    that is not there. */
juce::Time pluginFileTime (const juce::String& fileOrIdentifier);

/** Whether a known problem's file changed since it failed, so a scan tries it again: its modification time
    differs from the one kept, or (an entry without one) is later than when it failed. */
bool problemFileChanged (const ProblemPlugins::Problem&);

/** A problem's reason in plain words for the user: the common loader messages (a system library too old, a
    library missing, a plugin for another system) said simply; others as they are, without "does not load:". */
juce::String plainProblemReason (const juce::String& reason);

/** Scans plugins out of process: each plugin file is opened by the separate
    `spinus-plugin-scanner` program, so a plugin that crashes or hangs while loading cannot take
    Spinus down; it lands in ProblemPlugins instead.
*/
class PluginScanner
{
public:
    struct Options
    {
        juce::File scannerExecutable;  // spinus-plugin-scanner
        int timeoutMs = 60000;         // per plugin file
        juce::StringArray environment; // for the scanner process, as env(1) takes it ("NAME=value", "-u", "NAME")
        /** In the Flatpak, the computer's libraries: a plugin of the computer's that does not load with the
            Flatpak's is scanned again with them (getHostLibraries). */
        std::optional<HostLibraries> hostLibraries;
    };

    explicit PluginScanner (Options);

    /** Scans one file in a fresh scanner process. Fails with a readable reason ("crashed while
        scanning", "did not finish within 60 s", …). */
    juce::Result scanFile (const juce::String& formatName, const juce::String& fileOrIdentifier,
                           juce::OwnedArray<juce::PluginDescription>& found, bool withHostLibraries = false) const;

    struct Progress
    {
        int done = 0, total = 0;
        juce::String currentFile;
    };

    struct Summary
    {
        int scanned = 0, skippedUnchanged = 0, skippedProblems = 0, newProblems = 0, pluginsFound = 0;
        int retriedProblems = 0; // known problems whose file changed, tried again
        int fixedProblems = 0;   // of those, the ones that load now
    };

    /** Scans every plugin file of the given formats: new and changed files are scanned, unchanged ones
        (already in `known` with the same modification time) and known problems are skipped, unless their file
        changed since they failed (problemFileChanged): those are tried again. Paths not
        given use each format's default locations. Runs on the calling thread; `cancel` stops it early.
        With Options::hostLibraries, a plugin of the computer's that loads only with them is noted in
        `hostLibraryPlugins` (and one that loads without them taken out). */
    Summary scanAll (juce::AudioPluginFormatManager&, juce::KnownPluginList& known, ProblemPlugins& problems,
                     const std::map<juce::String, juce::FileSearchPath>& searchPaths = {},
                     const std::function<void (const Progress&)>& onProgress = {},
                     const std::atomic<bool>* cancel = nullptr, HostLibraryPlugins* hostLibraryPlugins = nullptr) const;

private:
    Options options;
};

/** The scanner program's side (app/PluginScannerMain.cpp): scans one file and writes the plugin
    descriptions to `output` as XML. Returns the process exit code. */
int runScannerProcess (const juce::String& formatName, const juce::String& fileOrIdentifier, const juce::File& output);

/** Removes plugins whose file is gone (uninstalled, or a Windows plugin removed in Spinus) from a plugin
    list, and from the problem list if given. Identifiers that are not files (LV2 URIs) stay. Returns how
    many were removed. */
int forgetVanishedPlugins (juce::KnownPluginList&, ProblemPlugins* = nullptr);

/** Why the plugin's program file does not load, in plain words, or empty if it loads (or this cannot be
    told: LV2, Windows). Uses the system's own loader (e.g. "libfoo.so.1: cannot open shared object file").
    In the Flatpak, a plugin of the computer's own system (under /run/host) says so and points to the
    native version. */
juce::String whyPluginDoesNotLoad (const juce::String& formatName, const juce::String& fileOrIdentifier);

/** The program file of the LV2 plugin `uri` among the system's plugins seen from the Flatpak (read from
    the bundles' manifest.ttl: `<uri> a lv2:Plugin ; lv2:binary <file.so>`), or none. LV2 plugins are
    listed from their description files alone, so their program is only loaded when used. */
juce::File findHostLv2Binary (const juce::String& uri);

} // namespace spinus::plugins
