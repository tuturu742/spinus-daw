#include <juce_gui_basics/juce_gui_basics.h>

#include <SpinusVersion.h>

#if JUCE_LINUX || JUCE_BSD
#include <dlfcn.h>
#elif JUCE_WINDOWS
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif

#include "commands/CommandRegistry.h"
#include "core/FileDialog.h"
#include "core/Log.h"
#include "core/FileDialogPortal.h"
#include "engine/BundledDevices.h"
#include "engine/EngineHost.h"
#include "engine/PluginCrashGuard.h"
#include "session/ProgramFolder.h"
#include "session/AgentCommandLine.h"
#include "session/InstrumentLearning.h"
#include "session/SoundIndex.h"
#include "session/AudioDeviceLog.h"
#include "session/SelfTest.h"
#include "session/SystemInfo.h"
#include "session/TextLocale.h"
#include "plugins/SandboxList.h"
#include "plugins/sandbox/SandboxPluginFormat.h"
#include "plugins/HostLibraries.h"
#include "plugins/PluginCatalog.h"
#include "plugins/PluginDownloads.h"
#include "plugins/windows/PluginDialogs.h"
#include "plugins/windows/WindowsPlugins.h"
#include "ai/AgentInterface.h"
#include "ai/AnalysisJobs.h"
#include "ai/AiService.h"
#include "ai/SongAnalyzer.h"
#include "session/AnalysisForAgents.h"
#include "ai/ProjectContext.h"
#include "ui/About.h"
#include "ui/AiSettingsDialog.h"
#include "ui/ExportDialog.h"
#include "ui/Manual.h"
#include "project/ProjectFiles.h"
#include "session/ProjectDocument.h"
#include "ui/ChannelRack.h"
#include "ui/Logo.h"
#include "ui/Browser.h"
#include "ui/MainView.h"
#include "ui/ManualDemo.h"
#include "ui/Mixer.h"
#include "ui/PaintNow.h"
#include "ui/PianoRoll.h"
#include "ui/PluginDownloadDialog.h"
#include "ui/WindowsPluginsDialog.h"
#include "ui/Playlist.h"

namespace spinus
{

class SpinusApplication : public juce::JUCEApplication
{
public:
    const juce::String getApplicationName() override { return productName; }
    const juce::String getApplicationVersion() override { return versionString; }
    bool moreThanOneInstanceAllowed() override { return true; }

    /** For the commands that print to the terminal (--self-test, --scan-plugins): only Spinus's own lines.
        Tracktion logs its start-up steps, and JACK's library prints errors when no JACK server runs (the
        engine looks for one), which read like failures. */
    static void quietTerminal()
    {
        struct SilentLogger final : juce::Logger
        {
            void logMessage (const juce::String&) override {}
        };
        static SilentLogger silent;
        juce::Logger::setCurrentLogger (&silent);

#if JUCE_LINUX || JUCE_BSD
        // JUCE opens libjack itself; the same library's message functions are set here (kept loaded).
        if (auto* jack = dlopen ("libjack.so.0", RTLD_LAZY))
        {
            using SetFunction = void (*) (void (*) (const char*));
            for (auto* name : { "jack_set_error_function", "jack_set_info_function" })
                if (auto* set = reinterpret_cast<SetFunction> (dlsym (jack, name)))
                    set ([] (const char*) {});
        }
#endif
    }

    void initialise (const juce::String& commandLine) override
    {
        // In the Flatpak, LV2 plugins from the plugin extensions and the computer, before any LV2 host reads the
        // path: the scanner and the plugin host had it, so such plugins were listed but did not load here.
        plugins::addPluginFoldersToLv2Path();
        session::ensureUtf8ForChildProcesses();
        const auto args = juce::StringArray::fromTokens (commandLine, true);
        const auto unknown = cli::unknownOption (args);
        const bool help = args.contains ("--help") || args.contains ("-h");

#if JUCE_WINDOWS
        // A Windows program with a window has no terminal of its own: the commands that print use the one
        // Spinus was started from, unless their output already goes somewhere (a pipe, a file).
        const auto output = GetStdHandle (STD_OUTPUT_HANDLE);
        if ((commandLine.contains ("--version") || commandLine.contains ("--self-test") ||
             commandLine.contains ("--scan-plugins") || isAgentCommandLine (commandLine) || help ||
             unknown.isNotEmpty()) &&
            (output == nullptr || output == INVALID_HANDLE_VALUE))
            if (AttachConsole (ATTACH_PARENT_PROCESS))
            {
                FILE* stream = nullptr;
                freopen_s (&stream, "CONOUT$", "w", stdout);
                freopen_s (&stream, "CONOUT$", "w", stderr);
            }
#endif
        // The options never open the window: --help prints them, and an option Spinus doesn't know is refused
        // (an agent's guess must not start the whole program on someone's screen).
        if (help)
        {
            std::cout << cli::usage() << std::flush;
            quit();
            return;
        }
        if (unknown.isNotEmpty())
        {
            std::cerr << "spinus: unknown option " << unknown << "\n\n" << cli::usage() << std::flush;
            setApplicationReturnValue (1);
            quit();
            return;
        }

        if (commandLine.contains ("--version"))
        {
            std::cout << productName << ' ' << versionString << '\n';
            quit();
            return;
        }

        // Spinus from the command line, for scripts and AI agents (docs/user/command-line.md): no window and no
        // audio device; engine settings of its own, and nothing written to the user's settings or logs.
        if (args.contains ("--commands"))
        {
            std::cout << juce::JSON::toString (commands::CommandRegistry::get().getSchema()) << '\n' << std::flush;
            quit();
            return;
        }
        const bool agent = isAgentCommandLine (commandLine);
        if (agent)
        {
            quietTerminal();
            EngineHost::setSettingsName ("Spinus DAW Command Line");
        }

        if (const auto selfTest = args.indexOf ("--self-test"); selfTest >= 0)
        {
            // Packages are checked with this on other systems: no audio device, no window, and
            // engine settings of its own, apart from the user's.
            quietTerminal();
            EngineHost::setSettingsName ("Spinus DAW Self Test");
            EngineHost host ({ .openAudioDevice = false });
            const auto folder =
                args[selfTest + 1].isNotEmpty()
                    ? juce::File::getCurrentWorkingDirectory().getChildFile (args[selfTest + 1].unquoted())
                    : juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("spinus-self-test");
            const bool passed = runSelfTest (host.getEngine(), folder, [] (const juce::String& line)
                                             { std::cout << line << '\n'
                                                         << std::flush; });
            // Where a tester finds the logs to attach to a report (the self-test itself writes none).
            std::cout << "Logs of Spinus's last runs (Help > Open log folder): " << getLogFolder().getFullPathName()
                      << '\n';
            std::cout << (passed ? "Spinus works here." : "Some checks failed.") << '\n' << std::flush;
            setApplicationReturnValue (passed ? 0 : 1);
            quit();
            return;
        }

        if (args.contains ("--scan-plugins"))
        {
            quietTerminal();
            setApplicationReturnValue (scanPlugins());
            quit();
            return;
        }
        if (const auto choose = args.indexOf ("--choose-file"); choose >= 0)
        {
            chooseFileCheck (args[choose + 1].unquoted());
            return;
        }
        const auto snapshotIndex = args.indexOf ("--snapshot");

        // A second Spinus beside the user's own, for an agent: the live interface on at a port of its own for
        // this run (the option, else the variable, for where the command line is fixed). A value that is no
        // port is refused before anything opens.
        if (snapshotIndex < 0 && ! agent)
        {
            juce::String portError;
            agentPort = cli::agentPortAtStart (
                args, juce::SystemStats::getEnvironmentVariable ("SPINUS_AGENT_PORT", {}), portError);
            if (portError.isNotEmpty())
            {
                std::cerr << "spinus: " << portError << '\n' << std::flush;
                setApplicationReturnValue (1);
                quit();
                return;
            }
        }

        // This run's log (Help > Open log folder); not for snapshots, which are made by tools.
        const auto started = juce::Time::getMillisecondCounter();
        if (snapshotIndex < 0 && ! agent)
            startLog (commandLine);

        // A plugin that took Spinus down last time is named here; from now on a crash in one is noted.
        const auto crashRecord = getSettingsFolder().getChildFile ("plugin-crash.json");
        const auto crashed = agent ? std::nullopt : engine::PluginCrashGuard::takeRecorded (crashRecord);
        if (! agent)
        {
            getSettingsFolder().createDirectory();
            engine::PluginCrashGuard::install (crashRecord);
        }
        if (crashed)
            core::Logs::warning ("start", "A plugin took Spinus down last time: " + crashed->name +
                                              ". Spinus offers to run it in a separate process.");

        EngineHost::Options options;
        options.openAudioDevice = ! args.contains ("--no-audio") && snapshotIndex < 0 && ! agent;

        engineHost = std::make_unique<EngineHost> (options);
        if (snapshotIndex < 0)
        {
            core::Logs::info ("start", options.openAudioDevice
                                           ? juce::String ("Audio engine ready")
                                           : juce::String ("Audio engine ready, without a device (--no-audio)"));
            if (engineHost->getFirstStartAudioChoice().isNotEmpty())
                core::Logs::info ("audio", "First start: chose " + engineHost->getFirstStartAudioChoice());
            if (options.openAudioDevice)
                audioLog = std::make_unique<session::AudioDeviceLog> (
                    engineHost->getEngine().getDeviceManager().deviceManager);
        }

        // The free open-source plugins: downloaded on request into the user's data folder,
        // or found in a development build's plugins/ folder or the system's CLAP folders.
        downloads = std::make_unique<plugins::PluginDownloads> (getDataFolder().getChildFile ("plugins"));
        downloads->shareObxfPatches(); // for an OB-Xf downloaded before Spinus did this
        const auto bundledFolders = downloads->getSearchFolders ({ getProgramFolder().getChildFile ("plugins") });
        auto devices = std::make_unique<engine::DefaultDeviceFactory>();
        engine::registerBundledDevices (*devices, engineHost->getEngine(), bundledFolders);
        // Plugins the user runs in a separate process.
        sandboxList =
            std::make_unique<plugins::SandboxList> (getPluginListFolder().getChildFile ("plugins-run-separately.json"));
        // In the Flatpak, a plugin of the computer's that needs its newer libraries runs separately, with them.
        devices->setRunSeparately (
            [this, list = sandboxList.get()] (const juce::PluginDescription& d)
            {
                // The user's choice for the plugin; else a Windows plugin as Spinus is set to run them.
                const bool byItself = plugins::SandboxList::windowsPluginsSeparately() &&
                                      plugins::PluginDialogs::isWindowsPlugin (d.fileOrIdentifier);
                return list->runsSeparately (plugins::SandboxList::keyOf (d.pluginFormatName, d.fileOrIdentifier),
                                             byItself) ||
                       (catalog != nullptr && catalog->needsHostLibraries (d.fileOrIdentifier));
            });
        session = std::make_unique<Session> (engineHost->getEngine(), std::move (devices));
        session->setSandboxList (sandboxList.get());
        session->getDeviceList().setBundledFolders (bundledFolders);

        if (snapshotIndex >= 0)
        {
            setApplicationReturnValue (writeSnapshot (args[snapshotIndex + 1].unquoted()) ? 0 : 1);
            quit();
            return;
        }

        // Plugins found by earlier scans: listed in the Browser and loadable in projects. (Not for
        // snapshots, which look the same on every machine.)
        catalog = std::make_unique<plugins::PluginCatalog> (getPluginListFolder(), getProgramFolder());
        catalog->load();
        for (auto* format : engineHost->getEngine().getPluginManager().pluginFormatManager.getFormats())
            if (auto* sandbox = dynamic_cast<plugins::sandbox::SandboxPluginFormat*> (format))
                sandbox->setHostLibrariesLauncher (getHelperProgram ("spinus-plugin-host-system"),
                                                   [c = catalog.get()] (const juce::PluginDescription& d)
                                                   { return c->needsHostLibraries (d.fileOrIdentifier); });
        core::Logs::info ("plugins", "Plugin list: " + juce::String (catalog->getKnownPlugins().getNumTypes()) +
                                         " plugins, " + juce::String ((int)catalog->getProblems().getAll().size()) +
                                         " problem plugins (" + getPluginListFolder().getFullPathName() + ")");
#if ! JUCE_WINDOWS // Windows plugins through Wine; on Windows they are simply plugins
        windows = std::make_unique<plugins::WindowsPlugins> (getWindowsPluginsFolder(), isFlatpak());
        useWindowsPlugins (*windows, *catalog);
        // A Windows plugin asking something in a window of its own (e.g. to register) while Spinus waits for
        // it: that window is brought to the front.
        pluginDialogs = std::make_unique<plugins::PluginDialogs>();
        pluginDialogs->watchMessageThread();
#endif
        // The catalog is the plugin list; Tracktion's own saved copy may hold plugins that are gone.
        engineHost->getEngine().getPluginManager().knownPluginList.clear();
        catalog->addKnownTypesTo (engineHost->getEngine().getPluginManager().knownPluginList);
        session->getDeviceList().setPreferencesFile (getPluginListFolder().getChildFile ("plugin-formats.json"));
        session->getDeviceList().setCatalog (catalog.get());

        if (agent)
        {
            // Nobody is taken to be at the screen for a command-line run: a plugin asking something in a window of
            // its own is not waited for longer than one that says nothing.
            const plugins::sandbox::ScopedUnattended unattended;
            setApplicationReturnValue (runAgentCommandLine (args));
            quit();
            return;
        }

        // A project double-clicked in the file manager that another Spinus already has open: say so, rather than
        // start a second, empty Spinus showing an error. (Bringing the other window forward would need the two
        // programs to talk to each other.)
        const auto projectToOpen = projectArgument (args);
        if (projectToOpen != juce::File() && ProjectDocument::isOpenInSpinus (projectToOpen))
        {
            const auto name = project::projectName (project::projectFolderFor (projectToOpen));
            core::Logs::info ("start", name + " is open in another Spinus: not opened twice");
            juce::AlertWindow::showAsync (
                juce::MessageBoxOptions::makeOptionsOk (
                    juce::MessageBoxIconType::InfoIcon, "Already open",
                    name + " is already open in another Spinus window. Switch to that window (Alt+Tab, or click it in "
                           "the taskbar). This Spinus closes now."),
                [] (int) { quit(); });
            return;
        }

        document = std::make_unique<ProjectDocument> (*session, getSettingsFolder());
        mainWindow = std::make_unique<MainWindow> (getApplicationName(), *session, *document,
                                                   getSettingsFolder().getChildFile ("main-window.txt"));
        windowIcons = std::make_unique<ui::WindowIcons>();
        auto& view = mainWindow->getView();
        view.onQuit = [] { quit(); };
        view.setPluginDownloads (downloads.get(), bundledFolders);
        view.getBrowser().setSampleFoldersFile (getSettingsFolder().getChildFile ("sample-folders.txt"));
        view.getBrowser().setProjectsFile (getSettingsFolder().getChildFile ("projects.json"));
        view.setShortcutsFile (getSettingsFolder().getChildFile ("shortcuts.xml"));
        view.setLayoutsFile (getSettingsFolder().getChildFile ("layouts.xml"));
        aiService = std::make_unique<ai::AiService> (getSettingsFolder());
        view.setAiService (aiService.get());
        agentInterface = makeAgentInterface (view);
        view.setAgentInterface (agentInterface.get());
        view.setWindowsPlugins (windows.get(), getHelperProgram ("spinus-plugin-scanner"));

        // `spinus "Song/Song.spn"` (or the folder) opens that project; otherwise offer crashed work, if any.
        auto offerCrashedWork = [crashed, v = &view]
        {
            if (crashed)
                v->offerToRunSeparately (crashed->key, crashed->name, [v] { v->offerRecovery(); });
            else
                v->offerRecovery();
        };
        if (projectToOpen != juce::File())
            // Once the window is on the screen: the loading bar painted into a window not shown yet would be lost.
            ui::callWhenOnScreen (view,
                                  [v = &view, projectToOpen, offerCrashedWork]
                                  {
                                      v->openProjectFile (projectToOpen);
                                      offerCrashedWork();
                                  });
        else
            offerCrashedWork();

        // The Wine on this computer changed since Windows plugins were last tested with it: test again.
        if (windows != nullptr && windows->getChosenRuntime() == plugins::WindowsPlugins::Runtime::Kind::system &&
            windows->needsRetest())
            view.showWindowsPlugins (true);

        // No plugin list yet (a first start, or the Flatpak's first start beside a native Spinus): look for the
        // installed plugins now rather than show an empty Browser.
        if (! getPluginListFolder().getChildFile ("plugin-list.xml").existsAsFile())
            view.getBrowser().startScan();

        core::Logs::info ("start",
                          "Started in " + juce::String (juce::Time::getMillisecondCounter() - started) + " ms");

        // First launch: offer the free plugins (once; later from Options > Get free plugins).
        const auto offered = getPluginListFolder().getChildFile ("plugin-downloads-offered");
        if (! offered.exists() && view.arePluginDownloadsMissing())
        {
            getPluginListFolder().createDirectory();
            [[maybe_unused]] const auto created = offered.create();
            view.showPluginDownloads();
        }
    }

    void shutdown() override
    {
        core::Logs::info ("quit", "Quitting");
        checkDialog = nullptr;
        checkWindow = nullptr;
        ui::PluginDownloadDialog::closeWindow(); // cancels downloads
        ui::WindowsPluginsDialog::closeWindow(); // cancels a running setup or test
        ui::AiSettingsDialog::closeWindow();
        ui::ManualWindow::closeWindow();
        ui::AboutSpinus::closeWindow();
        ui::ExportDialog::closeWindow(); // cancels a running export
        windowIcons = nullptr;
        *agentJobsAlive = false;  // no AI job started for an agent calls back any more
        agentInterface = nullptr; // stops the live interface before what it reads goes
        mainWindow = nullptr;
        agentSongs = nullptr;
        if (agentSongsFolder != juce::File())
            agentSongsFolder.deleteRecursively();
        aiService = nullptr; // stops the AI service
        document = nullptr;
        session = nullptr;
        sandboxList = nullptr;
        catalog = nullptr;
        audioLog = nullptr;
        engineHost = nullptr;
        core::Logs::info ("quit", "Audio engine closed");
        downloads = nullptr;
        windows = nullptr;
        pluginDialogs = nullptr;
        core::Logs::stop();
    }

    /** An exception that reached JUCE's message loop: noted before Spinus goes on (or ends). */
    void unhandledException (const std::exception* e, const juce::String& sourceFile, int line) override
    {
        core::Logs::error ("crash", "Nothing caught " +
                                        (e != nullptr ? "a C++ exception: " + juce::String (e->what())
                                                      : juce::String ("an exception that is not a std::exception")) +
                                        (sourceFile.isNotEmpty() ? " (" + juce::File (sourceFile).getFileName() + ":" +
                                                                       juce::String (line) + ")"
                                                                 : juce::String()));
    }

    /** The window's close button, Ctrl+Q, or the desktop asking: offer to save first. */
    void systemRequestedQuit() override
    {
        if (mainWindow != nullptr)
            mainWindow->getView().quitApp();
        else
            quit();
    }

private:
    /** `spinus "Song/Song.spn"` (or the folder): the project to open, if any. */
    static juce::File projectArgument (const juce::StringArray& args)
    {
        for (auto& arg : args)
            if (! arg.startsWith ("-") &&
                juce::File::getCurrentWorkingDirectory().getChildFile (arg.unquoted()).exists())
                return juce::File::getCurrentWorkingDirectory().getChildFile (arg.unquoted());
        return {};
    }

    static bool isAgentCommandLine (const juce::String& commandLine)
    {
        const auto args = juce::StringArray::fromTokens (commandLine, true);
        return args.contains ("--run") || args.contains ("--check") || args.contains ("--render") ||
               args.contains ("--describe") || args.contains ("--commands") || args.contains ("--presets") ||
               args.contains ("--learn") || args.contains ("--analyze") || args.contains ("--songs") ||
               args.contains ("--song");
    }

    /** --run, --check, --render, --describe (session::AgentCommandLine): JSON lines on the terminal. */
    int runAgentCommandLine (const juce::StringArray& args)
    {
        const auto valueOf = [&] (const char* flag)
        {
            const auto i = args.indexOf (flag);
            return i >= 0 && i + 1 < args.size() ? args[i + 1].unquoted() : juce::String();
        };
        const auto fileOf = [&] (const char* flag)
        {
            const auto v = valueOf (flag);
            return v.isEmpty() ? juce::File() : juce::File::getCurrentWorkingDirectory().getChildFile (v);
        };
        const auto say = [] (const juce::String& text) { std::cout << text << '\n' << std::flush; };
        const auto failed = [&] (const juce::String& error)
        {
            auto* o = new juce::DynamicObject();
            o->setProperty ("ok", false);
            o->setProperty ("error", error);
            say (juce::JSON::toString (juce::var (o), true));
            return 1;
        };

        // A document of its own: the user's recent projects and Unsaved folder are left alone.
        const auto scratch = juce::File::getSpecialLocation (juce::File::tempDirectory)
                                 .getChildFile ("spinus-command-line-" + juce::Uuid().toString());
        struct Cleanup
        {
            juce::File folder;
            ~Cleanup() { folder.deleteRecursively(); }
        } cleanup { scratch };
        ProjectDocument scratchDocument (*session, scratch);

        if (const auto type = valueOf ("--describe"); args.contains ("--describe"))
        {
            if (type.isEmpty())
                return failed ("--describe needs a device type (e.g. spinus.3x-osc) or \"all\"");
            const auto types = type == "all" ? cli::describableTypes (*session) : juce::StringArray { type };
            int status = 0;
            for (auto& t : types)
            {
                const auto described = cli::describe (*session, t);
                status = described.hasProperty ("error") ? 1 : status;
                say (juce::JSON::toString (described, true));
            }
            if (type == "all")
                say (juce::JSON::toString (cli::notInstalled (*session), true));
            return status;
        }

        if (const auto project = fileOf ("--check"); args.contains ("--check"))
        {
            if (const auto opened = scratchDocument.open (project); opened.failed())
                return failed (opened.getErrorMessage());
            session->getEdit().dispatchPendingUpdatesSynchronously();
            // A script waits, not a person: the instruments' sounds are listened to (whether they play at their keys).
            auto summary = cli::summarize (*session, scratchDocument.getFolder(), {}, true);
            const bool clean = summary["problems"].size() == 0;
            summary.getDynamicObject()->setProperty ("ok", clean);
            say (juce::JSON::toString (summary, true));
            return clean ? 0 : 3;
        }

        if (const auto project = fileOf ("--presets"); args.contains ("--presets"))
        {
            if (const auto opened = scratchDocument.open (project); opened.failed())
                return failed (opened.getErrorMessage());
            session->getEdit().dispatchPendingUpdatesSynchronously();
            const auto found = cli::presets (*session, valueOf ("--device").getIntValue(), valueOf ("--find"));
            for (const auto& entry : *found.getArray())
                say (juce::JSON::toString (entry, true));
            if (found.size() == 0)
                return failed (args.contains ("--device") ? "no device " + valueOf ("--device") + " in the project"
                                                          : "no device in the project has presets");
            return 0;
        }

        // Songs analyzed as the Analyzer does (its style too), kept in the analysis library; and what was measured,
        // read.
        if (args.contains ("--analyze"))
        {
            juce::Array<juce::File> given;
            for (int i = args.indexOf ("--analyze") + 1; i < args.size() && ! args[i].startsWith ("--"); ++i)
                given.add (juce::File::getCurrentWorkingDirectory().getChildFile (args[i].unquoted()));
            const auto songs = ai::songsIn (given);
            if (songs.isEmpty())
                return failed (given.isEmpty() ? "--analyze needs a song or a folder of songs"
                                               : "no song there (WAV, FLAC, MP3, Ogg...)");
            ai::AiService service (getSettingsFolder());
            return ai::analyzeSongs (service, songs, args.contains ("--download-models"), say);
        }
        if (args.contains ("--songs") || args.contains ("--song"))
        {
            const auto aiFolder = getSettingsFolder().getChildFile ("ai");
            const auto library = AnalysisLibrary::inAiFolder (aiFolder);
            if (args.contains ("--songs"))
            {
                juce::String error;
                const auto songs = agents::listSongs (library, valueOf ("--folder"), error);
                if (error.isNotEmpty())
                    return failed (
                        error.replace ("analysis_folders lists them", "spinus --songs gives each song's folder"));
                say (juce::JSON::toString (songs, true));
                return 0;
            }
            juce::String error;
            const auto seconds = [&] (const char* flag)
            { return args.contains (flag) ? valueOf (flag).getDoubleValue() : -1.0; };
            const auto found = agents::describeSong (library, valueOf ("--song"), agents::fullDataAllowed (aiFolder),
                                                     valueOf ("--part"), seconds ("--from"), seconds ("--to"), error);
            if (error.isNotEmpty())
                return failed (error.replace ("list_analyzed_songs lists them", "spinus --songs lists them"));
            say (juce::JSON::toString (found, true));
            return 0;
        }

        // Learn this instrument without its window: its keys (and the octave they sound in) into its profile.
        if (const auto project = fileOf ("--learn"); args.contains ("--learn"))
        {
            if (! args.contains ("--device"))
                return failed ("--learn needs --device <id> (spinus --check lists the project's devices)");
            if (const auto opened = scratchDocument.open (project); opened.failed())
                return failed (opened.getErrorMessage());
            session->getEdit().dispatchPendingUpdatesSynchronously();
            const model::DeviceId id { (uint32_t)valueOf ("--device").getIntValue() };
            const auto* device = session->getProject().findDevice (id);
            const auto outcome = learning::learn (*session, id, SoundIndex::getDefaultFolder(), {},
                                                  [&] (const juce::String& progress)
                                                  {
                                                      auto* o = new juce::DynamicObject();
                                                      o->setProperty ("progress", progress);
                                                      say (juce::JSON::toString (juce::var (o), true));
                                                  });
            say (juce::JSON::toString (
                learning::toVar (outcome, device != nullptr ? model::getDeviceDisplayName (*device) : juce::String()),
                true));
            return outcome.ok() ? 0 : 1;
        }

        if (const auto project = fileOf ("--render"); args.contains ("--render"))
        {
            const auto out = fileOf ("--out");
            if (out == juce::File())
                return failed ("--render needs --out <file.wav|.flac|.opus|.mp3>");
            if (const auto opened = scratchDocument.open (project); opened.failed())
                return failed (opened.getErrorMessage());
            const auto tail = valueOf ("--tail");
            return cli::render (*session, scratchDocument.getFolder().getChildFile ("audio"), out, fileOf ("--stems"),
                                tail.isEmpty() ? 2.0 : tail.getDoubleValue(), say, args.contains ("--loop"));
        }

        // --run <script.json> [--open <project>] --save <folder>
        const auto script = fileOf ("--run");
        const auto steps = juce::JSON::parse (script.loadFileAsString());
        if (! script.existsAsFile() || ! steps.isArray())
            return failed ("--run needs a JSON file with a list of steps: " + script.getFullPathName());
        if (const auto project = fileOf ("--open"); project != juce::File())
            if (const auto opened = scratchDocument.open (project); opened.failed())
                return failed (opened.getErrorMessage());
        const auto status = cli::runSteps (
            *session, steps,
            { .scriptFolder = script.getParentDirectory(), .keepGoing = args.contains ("--keep-going") }, say);
        if (const auto save = fileOf ("--save");
            save != juce::File() && (status == 0 || args.contains ("--keep-going")))
        {
            if (const auto saved = scratchDocument.saveAs (save); saved.failed())
                return failed ("saving: " + saved.getErrorMessage());
            say ("{\"saved\": " + juce::JSON::toString (scratchDocument.getFolder().getFullPathName()) + "}");
        }
        return status;
    }

    /** Starts this run's session log (core::Logs) in the log folder, with a header describing the run. */
    static void startLog (const juce::String& commandLine)
    {
        core::Logs::Options log;
        log.folder = getLogFolder();
        log.header = session::describeRunForLog (log.startTime);
        if (! core::Logs::start (log))
            return;
        core::Logs::installTerminateHandler();
        core::Logs::info ("start", commandLine.trim().isNotEmpty() ? "Starting with: " + commandLine.trim()
                                                                   : juce::String ("Starting"));
    }

    /** Windows plugins: use the chosen Wine and yabridge, refresh the bridges, and scan them. */
    static void useWindowsPlugins (const plugins::WindowsPlugins& windows, plugins::PluginCatalog& catalog)
    {
        using Format = plugins::WindowsPlugins::Format;
        // Not set up (e.g. a Flatpak beside a native Spinus that uses the computer's Wine): the bridged plugins
        // cannot start, so they are not scanned; the Windows plugins window says what to do. Setting up adds
        // the folders (MainView::showWindowsPlugins).
        const auto runtime = windows.getRuntime();
        if (! runtime)
            return;
        plugins::WindowsPlugins::applyEnvironment (*runtime);
        windows.syncBridges (*runtime);
        catalog.addSearchFolder ("VST", windows.getBridgedFolder (Format::vst2));
        catalog.addSearchFolder ("VST3", windows.getBridgedFolder (Format::vst3));
        catalog.addSearchFolder ("CLAP", windows.getBridgedFolder (Format::clap));
    }

    /** Scans all plugin folders out of process and prints a summary (until the browser shows it). */
    static int scanPlugins()
    {
        const auto settings = getPluginListFolder();
        plugins::PluginCatalog catalog (settings, getProgramFolder());
        catalog.load();
#if ! JUCE_WINDOWS
        const plugins::WindowsPlugins windows (getWindowsPluginsFolder(), isFlatpak());
        useWindowsPlugins (windows, catalog);
#endif

        std::cout << "Scanning plugins (each in its own process)...\n";
        const auto summary = catalog.scan (
            [] (const plugins::PluginScanner::Progress& p)
            {
                if (p.currentFile.isNotEmpty())
                    std::cout << "  [" << p.done + 1 << "/" << p.total << "] " << p.currentFile << '\n';
            });

        std::cout << "\nScanned " << summary.scanned << " files, found " << summary.pluginsFound << " plugins; "
                  << summary.skippedUnchanged << " unchanged files skipped";
        if (summary.retriedProblems > 0)
            std::cout << "; " << summary.retriedProblems << " problem plugins tried again because their file changed ("
                      << summary.fixedProblems << " load now)";
        std::cout << ".\n"
                  << "Known plugins: " << catalog.getKnownPlugins().getNumTypes() << '\n';

        for (auto& type : catalog.getKnownPlugins().getTypes())
            std::cout << "  " << type.pluginFormatName << "  " << type.name << " (" << type.manufacturerName << ")\n";

        std::cout << "Problem plugins: " << catalog.getProblems().getAll().size() << '\n';
        for (auto& p : catalog.getProblems().getAll())
        {
            const auto plain = plugins::plainProblemReason (p.reason);
            std::cout << "  " << p.format << "  " << p.file << ": " << plain << '\n';
            if (plain != p.reason)
                std::cout << "      (" << p.reason << ")\n";
        }
        if (! catalog.getProblems().getAll().empty())
            std::cout << "Problem plugins are skipped until their file changes; Try again in the Browser (or remove "
                         "problem-plugins.xml) to scan them again now.\n";

        std::cout << "Saved in " << settings.getFullPathName() << '\n';
        return 0;
    }

    /** The owner check of file dialogs (tools/owner-checks/file-dialog.sh): shows a small Spinus
        window and the file dialog Spinus uses (open, save or folder) on it, then prints which dialog it
        was and what it gave. For a save, makes the project folder there, as saving a project does, and
        removes it again. */
    void chooseFileCheck (const juce::String& mode)
    {
        using Browser = juce::FileBrowserComponent;
        const bool save = mode == "save", folder = mode == "folder";
        const auto flags = save     ? (int)((unsigned)Browser::saveMode | (unsigned)Browser::canSelectFiles)
                           : folder ? (int)((unsigned)Browser::openMode | (unsigned)Browser::canSelectDirectories)
                                    : (int)((unsigned)Browser::openMode | (unsigned)Browser::canSelectFiles |
                                            (unsigned)Browser::canSelectMultipleItems);
        const auto home = juce::File::getSpecialLocation (juce::File::userHomeDirectory);

        checkWindow = std::make_unique<juce::DocumentWindow> ("Spinus file dialog check", juce::Colour (0xff1e2227),
                                                              juce::DocumentWindow::closeButton);
        auto* label = new juce::Label ({}, "Spinus is showing its file dialog. Choose something, or cancel.");
        label->setSize (520, 80);
        label->setJustificationType (juce::Justification::centred);
        checkWindow->setUsingNativeTitleBar (true);
        checkWindow->setContentOwned (label, true);
        checkWindow->centreWithSize (520, 80);
        checkWindow->setVisible (true);

        checkDialog =
            std::make_unique<core::FileDialog> (save     ? "Save a test project"
                                                : folder ? "Choose a folder"
                                                         : "Open one or more files",
                                                save ? home.getChildFile ("Spinus file dialog check") : home,
                                                save || folder ? "" : "*.wav;*.flac;*.spn", checkWindow.get());
        juce::Timer::callAfterDelay (500,
                                     [this, flags, save]
                                     {
                                         checkDialog->launchAsync (flags,
                                                                   [this, save] (const core::FileDialog& d)
                                                                   {
                                                                       printFileDialogCheck (d, save);
                                                                       checkWindow.reset();
                                                                       quit();
                                                                   });
                                     });
    }

    static void printFileDialogCheck (const core::FileDialog& d, bool save)
    {
        using Kind = core::FileDialog::Kind;
        std::cout << "Spinus " << versionString << (isFlatpak() ? " (Flatpak)" : "") << '\n';
        std::cout << "Dialog: "
                  << (d.getKind() == Kind::portal       ? "the desktop's file dialog (XDG Desktop Portal)"
                      : d.getKind() == Kind::ownBrowser ? "Spinus's own file browser"
                                                        : "the system's dialog")
                  << '\n';
        if (d.getFallbackReason().isNotEmpty())
            std::cout << "Why not the desktop's: " << d.getFallbackReason() << '\n';
        if (d.getResults().isEmpty())
            std::cout << "Chosen: nothing (cancelled)\n";
        const auto documents = core::portal::documentsRoot();
        for (auto& f : d.getResults())
        {
            std::cout << "Chosen: " << f.getFullPathName() << '\n';
            if (documents != juce::File() && f.isAChildOf (documents))
                std::cout << "  This is a document portal path (only this one file is reachable).\n";
            if (! save)
                std::cout << "  " << (f.isDirectory() ? "a folder" : f.existsAsFile() ? "a file" : "not found") << '\n';
        }
        if (save && d.getResult() != juce::File())
        {
            // As saving a project does: a folder named as chosen, holding <name>.spn.
            const auto folder = d.getResult().withFileExtension ({});
            const bool existed = folder.exists();
            const auto file = folder.getChildFile (folder.getFileName() + ".spn");
            const bool ok = folder.createDirectory().wasOk() && file.replaceWithText ("{}");
            std::cout << "Project folder " << folder.getFullPathName() << ": "
                      << (ok ? "could be written" : "could NOT be written") << '\n';
            if (! existed)
                folder.deleteRecursively();
            else if (ok)
                file.deleteFile();
        }
    }

    /** Renders the main window content to a PNG without showing a window.
        Used for screenshots of the manual and for checking UI changes. */
    bool writeSnapshot (const juce::String& path)
    {
        if (path.isEmpty())
        {
            std::cerr << "Usage: spinus --snapshot <file.png>" << '\n';
            return false;
        }

        ui::MainView content (*session);
        content.setSize (1280, 800);
        // SPINUS_SNAPSHOT_DEMO=1: the manual's demo song (ui/ManualDemo).
        if (juce::SystemStats::getEnvironmentVariable ("SPINUS_SNAPSHOT_DEMO", {}) == "1")
            ui::makeManualDemo (content, *session);

        if (juce::SystemStats::getEnvironmentVariable ("SPINUS_SNAPSHOT_DEMO", {}) != "1")
        {
            content.getWorkspace().showPanel ("mixer");
            content.getWorkspace().showPanel ("pianoRoll");
        }
        else
        {
            content.getWorkspace().showPanel ("channelRack");
            content.getWorkspace().showPanel ("pianoRoll");
            if (juce::SystemStats::getEnvironmentVariable ("SPINUS_SNAPSHOT_PANEL", {}).isNotEmpty())
                content.getWorkspace().showPanel (
                    juce::SystemStats::getEnvironmentVariable ("SPINUS_SNAPSHOT_PANEL", {}));
        }
        content.getCommandManager().commandStatusChanged();
        // Command buttons update asynchronously; let pending updates run before capturing.
        juce::MessageManager::getInstance()->runDispatchLoopUntil (200);
        auto image = content.createComponentSnapshot (content.getLocalBounds(), true, 1.0f);

        juce::File file (juce::File::getCurrentWorkingDirectory().getChildFile (path));
        file.deleteFile();
        juce::FileOutputStream out (file);
        juce::PNGImageFormat png;

        if (! out.openedOk() || ! png.writeImageToStream (image, out))
        {
            std::cerr << "Could not write " << file.getFullPathName() << '\n';
            return false;
        }

        std::cout << "Wrote " << file.getFullPathName() << '\n';
        return true;
    }

    /** The main window comes back where and as it was: its size and place, maximised or full screen (the state
        is kept in `stateFile` a few seconds after it changes, and on closing). */
    class MainWindow : public juce::DocumentWindow, private juce::Timer
    {
    public:
        MainWindow (const juce::String& name, Session& session, ProjectDocument& document, juce::File state)
            : DocumentWindow (name, juce::Colour (0xff1e2227), DocumentWindow::allButtons),
              stateFile (std::move (state))
        {
            setUsingNativeTitleBar (true);
            setContentOwned (new ui::MainView (session, &document), true);
            setResizable (true, true);
            centreWithSize (getWidth(), getHeight());
            setVisible (true);
            savedState = stateFile.loadFileAsString().trim();
            if (savedState.isNotEmpty())
                restoreWindowStateFromString (savedState);
            startTimer (3000);
        }

        ~MainWindow() override
        {
            saveState();
            clearContentComponent();
        }

        ui::MainView& getView() { return *static_cast<ui::MainView*> (getContentComponent()); }

        void closeButtonPressed() override
        {
            saveState();
            juce::JUCEApplication::getInstance()->systemRequestedQuit();
        }

    private:
        void timerCallback() override { saveState(); }

        void saveState()
        {
            if (getPeer() == nullptr || isMinimised())
                return;
            if (const auto state = getWindowStateAsString(); state != savedState && stateFile != juce::File())
            {
                stateFile.replaceWithText (state);
                savedState = state;
            }
        }

        juce::File stateFile;
        juce::String savedState;

        JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (MainWindow)
    };

    std::unique_ptr<plugins::PluginDownloads> downloads;
    std::unique_ptr<plugins::WindowsPlugins> windows;
    std::unique_ptr<plugins::PluginDialogs> pluginDialogs;
    std::unique_ptr<ai::AiService> aiService;
    std::unique_ptr<ai::SongAnalysisQueue> agentSongs; // songs agents asked to analyze (analyze_song)
    juce::File agentSongsFolder;
    std::unique_ptr<EngineHost> engineHost;
    std::unique_ptr<session::AudioDeviceLog> audioLog;
    std::unique_ptr<plugins::PluginCatalog> catalog;
    std::unique_ptr<plugins::SandboxList> sandboxList;
    std::unique_ptr<Session> session;
    std::unique_ptr<ProjectDocument> document;
    std::unique_ptr<MainWindow> mainWindow;
    std::unique_ptr<juce::DocumentWindow> checkWindow; // --choose-file
    std::unique_ptr<core::FileDialog> checkDialog;
    std::unique_ptr<ui::WindowIcons> windowIcons;
    std::unique_ptr<ai::AgentInterface> agentInterface;
    int agentPort = 0; // --agent-port or SPINUS_AGENT_PORT: the live interface's port for this run (0: as saved)
    std::shared_ptr<bool> agentJobsAlive = std::make_shared<bool> (true);

    /** The live interface for coding agents: the open project, the user's sample folders, and the project
        harness's tools through the AI service when AI is on. */
    std::unique_ptr<ai::AgentInterface> makeAgentInterface (ui::MainView& view)
    {
        ai::AgentInterface::Host host;
        if (windows != nullptr)
            host.pluginManagers = [this, &view] (const juce::var& request)
            {
                if (! request.isVoid())
                    view.showWindowsPlugins();
                return ui::WindowsPluginsDialog::managerRequest (*windows, request);
            };
        host.projectFolder = [this] { return document != nullptr ? document->getFolder() : juce::File(); };
        host.sampleFolders = [&view] { return view.getBrowser().getSampleFolders(); };
        host.context = [this] { return ai::projectContext (*session, {}); };
        host.listHarnessTools = [this] (const auto& reply)
        {
            if (aiService == nullptr || ! aiService->isEnabled())
                return reply ({}, "AI is off");
            aiService->call ("ai.v1.project.tools", juce::var (new juce::DynamicObject()),
                             [reply] (const juce::var& result, const juce::String& error)
                             { reply (result["tools"], error); });
        };
        host.callHarnessTool =
            [this] (const juce::String& tool, const juce::var& arguments, const juce::var& context, const auto& reply)
        {
            if (aiService == nullptr || ! aiService->isEnabled())
                return reply ({}, "The music tools need AI turned on in Spinus (Options > AI). Spinus's own tools "
                                  "(tools/list shows them) work without it.");
            auto* params = new juce::DynamicObject();
            params->setProperty ("tool", tool);
            params->setProperty ("arguments", arguments);
            params->setProperty ("context", context);
            aiService->call ("ai.v1.project.tool", juce::var (params), reply);
        };
        host.musicToolsOn = [this] { return aiService != nullptr && aiService->isEnabled(); };
        host.projects = [&view]
        {
            juce::Array<juce::File> all;
            for (auto& folder : view.getBrowser().getProjects().getFolders())
                for (auto& project : folder.projects)
                    all.addIfNotAlreadyThere (project.folder);
            return all;
        };
        host.unsavedChanges = [this] { return document != nullptr && document->hasUnsavedChanges(); };
        host.document = [this] { return document.get(); };
        host.newProjectsFolder = [&view] { return view.getNewProjectsFolder(); };
        host.projectFolders = [&view]
        {
            juce::Array<juce::File> all;
            for (auto& folder : view.getBrowser().getProjects().getFolders())
                if (! folder.missing)
                    all.add (folder.folder);
            return all;
        };
        host.saveProject = [&view] (const juce::File& folder)
        {
            juce::String problem;
            if (! view.saveProjectTo (folder, &problem))
                return problem.isNotEmpty() ? problem : juce::String ("Spinus could not save it.");
            return juce::String();
        };
        host.openProject = [&view] (const juce::File& folder)
        {
            juce::String problem;
            if (! view.openProjectFile (folder, &problem))
                return problem.isNotEmpty() ? problem : juce::String ("Spinus could not open it.");
            return juce::String();
        };
        host.newProject = [&view]
        {
            view.startNewProject();
            return juce::String();
        };
        host.pluginScanRunning = [&view] { return view.getBrowser().isScanning(); };
        host.retryProblemPlugins = [&view] (const juce::StringArray& files)
        { view.getBrowser().retryProblems (files); };
        host.listenToVocal = [this] (const juce::File& audio, const std::function<void (const juce::String&)>& done)
        {
            if (aiService == nullptr || ! aiService->isEnabled())
                return done ("listening to a vocal needs Spinus's AI turned on (Options > AI)");
            auto* params = new juce::DynamicObject();
            params->setProperty ("file", audio.getFullPathName());
            ai::runJob (*aiService, "ai.v1.listen.vocal", juce::var (params), agentJobsAlive, {},
                        [this, audio, done] (const juce::var& result, const juce::String& error)
                        {
                            if (error.isEmpty())
                                session->getTuner().storeAnalysis (audio, result);
                            done (error);
                        });
        };
        // Songs an agent asks to analyze: one after the other, in the background.
        const auto songQueue = [this]() -> ai::SongAnalysisQueue&
        {
            if (agentSongs == nullptr)
            {
                agentSongsFolder = juce::File::getSpecialLocation (juce::File::tempDirectory)
                                       .getChildFile ("spinus-agent-songs-" + juce::Uuid().toString());
                agentSongs = std::make_unique<ai::SongAnalysisQueue> (
                    aiService.get(), AnalysisLibrary::inAiFolder (aiService->getFolder()), agentSongsFolder);
                agentSongs->playing = [this] { return session->isPlaying(); };
            }
            return *agentSongs;
        };
        if (aiService != nullptr)
        {
            host.analyzeSong = [songQueue] (const juce::File& song)
            {
                songQueue().add (song);
                return songQueue().describe();
            };
            host.analysisProgress = [this]
            { return agentSongs != nullptr ? agentSongs->describe() : juce::var (juce::Array<juce::var>()); };
        }
        return std::make_unique<ai::AgentInterface> (*session, getSettingsFolder(), std::move (host), agentPort);
    }
};

} // namespace spinus

START_JUCE_APPLICATION (spinus::SpinusApplication)
