#pragma once

#include "core/FileDialog.h"
#include "TypingKeyboard.h"
#include "HintBar.h"
#include "LoadingOverlay.h"
#include "Theme.h"
#include "WindowLayouts.h"
#include "Workspace.h"
#include "commands/CommandHistory.h"
#include "plugins/PluginDownloads.h"
#include "plugins/windows/WindowsPlugins.h"
#include "ai/AgentInterface.h"
#include "ai/AiService.h"
#include "session/ProjectDocument.h"

#include <set>

namespace spinus::ui
{

/** The main window's content: menu bar, top bar, browser (left), workspace with the
    floating panels (centre), assistant (right), hint bar (bottom). Owns the app's keyboard commands,
    with FL Studio's default shortcuts, and the File menu's project handling when given a
    ProjectDocument (without one, e.g. for snapshots, the project commands are disabled).
*/
class Browser;
class TempoControl;

class MainView : public juce::Component,
                 public juce::ApplicationCommandTarget,
                 public juce::DragAndDropContainer,
                 private juce::MenuBarModel,
                 private juce::ChangeListener
{
public:
    enum CommandIds
    {
        showPlaylist = 0x1001,
        showChannelRack,
        showPianoRoll,
        showMixer,
        showHistory,
        showAnalyzer,
        toggleBrowser,
        toggleAssistant,
        undo,
        redo,
        playStop,
        togglePlayMode,
        toggleMetronome,
        showAudioSettings,
        exportAudio,
        newProject,
        openProject,
        saveProject,
        saveProjectAs,
        quit,
        toggleRecord,
        toggleRecordQuantize,
        getFreePlugins,
        windowsPlugins,
        aiSettings,
        toggleTypingKeyboard,
        automateLastMoved,
        showAutomixer,
        showLauncher,
        showAutomationEditor,
        showAudioTracks,
        editShortcuts,
        layout1, // the first three layouts: Compose, Arrange, Mix
        layout2,
        layout3,
        showRouting,
        toolDraw, // the Piano Roll's or Playlist's mouse tool (FL's keys: P, B, C, E)
        toolPaint,
        toolSlice,
        toolSelect,
        showManual,    // Help › Manual (F1)
        showAbout,     // Help › About Spinus
        openLogFolder, // Help › Open log folder: the session logs (core::Logs)
        layout4,       // the user's own layouts, in the order saved (Ctrl+Alt+4 to 9)
        layout5,
        layout6,
        layout7,
        layout8,
        layout9,
        reportProblem,    // Help › Report a problem: a report file and GitHub's new issue page
        unusedCommand,    // was View › Track creator (removed); kept so the later commands keep their numbers
        soundIndex,       // Options › Sound index
        findMissingAudio, // File › Find missing audio files
        createCheckpoint, // Edit › Checkpoints: named copies of the project kept in its folder
        removeCheckpoint,
        renameCheckpoint,
        compareCheckpoints,
        switchBackCheckpoint, // to the checkpoint that was current before the last switch (A/B by ear)
    };

    /** Which layout a layout command opens: 0 for Compose (layout1) to 8 (layout9); -1 for other commands. */
    static int layoutIndexOf (juce::CommandID);
    static juce::CommandID layoutCommand (int index);

    explicit MainView (Session&, ProjectDocument* document = nullptr);
    ~MainView() override;

    juce::ApplicationCommandManager& getCommandManager() noexcept { return commandManager; }
    /** Where the user's own keyboard shortcuts are kept (only those that differ from Spinus's): loaded now,
        saved whenever one changes (Options › Keyboard shortcuts). */
    void setShortcutsFile (const juce::File&);

    /** Where window layouts are kept: loaded now, and the layout Spinus had when it last closed
        comes back. The current one is kept there when Spinus closes. */
    void setLayoutsFile (const juce::File&);
    WindowLayouts& getWindowLayouts() noexcept { return *layouts; }
    /** Opens and places the panels of a layout; false if there is none of that name. */
    bool useLayout (const juce::String& name);
    /** The windows as they are now, as a layout. */
    juce::ValueTree getCurrentLayout() const;
    Workspace& getWorkspace() noexcept { return workspace; }
    HintBar& getHintBar() noexcept { return hintBar; }
    /** The top bar's tempo box. */
    TempoControl& getTempoControl() noexcept;
    Browser& getBrowser() noexcept { return *browser; }
    bool isBrowserVisible() const noexcept { return browserVisible; }
    bool isAssistantVisible() const noexcept { return assistantVisible; }
    /** The assistant's width (dragging the bar on its left), between 220 and half the window. */
    int getAssistantWidth() const noexcept { return assistantWidth; }
    void setAssistantWidth (int width)
    {
        assistantWidth = width;
        resized();
    }
    /** The Browser's width (dragging the bar on its right), between 180 and half the window; kept with the
        window layout. */
    int getBrowserWidth() const noexcept { return browserWidth; }
    void setBrowserWidth (int width)
    {
        browserWidth = width;
        resized();
    }

    void setTheme (Theme);

    /** Picks a mouse tool (0 draw, 1 paint, 2 slice, 3 select) in the Piano Roll if it is in front (or the
        Playlist isn't), otherwise in the Playlist. False if neither is open. */
    bool chooseTool (int tool);

    //==============================================================================
    // Project handling (File menu). Questions and file choices go through replaceable handlers so tests
    // can answer them.

    /** Asks to save unsaved changes (Save / Don't save / Cancel), then calls `then` unless cancelled. */
    void askToSaveChanges (const std::function<void()>& then);

    /** Edit › Checkpoints. Keeps the project as it is now under this name; false (and a message) if it can't. */
    bool createCheckpointNamed (const juce::String& name);
    /** Opens a checkpoint in the project. Changes that are in no checkpoint are asked about first: create a
        checkpoint for them, switch without keeping them, or cancel. */
    void switchToCheckpoint (const project::Checkpoint&);
    /** The compare window's content while it is open (for tests). */
    juce::Component* getCheckpointCompare() const { return checkpointCompare.getComponent(); }

    /** Asks to save changes, then closes the app (the window's close button, Ctrl+Q). */
    void quitApp();

    /** Offers the newest autosave of a project whose last session crashed, if any (on startup). A project
        already being offered (opened from the file manager or the command line) is not offered twice. */
    void offerRecovery();

    /** Spinus closed unexpectedly last time while this plugin was working: offers to run it in
        a separate process from now on. `then` runs after the answer. */
    void offerToRunSeparately (const juce::String& key, const juce::String& name, const std::function<void()>& then);

    /** What the box about a plugin that stopped working (or was left out while loading) says. */
    static juce::String getPluginFailureText (const juce::String& title, const juce::String& problem);

    /** A plugin running in its own process stopped working: says so and offers to reload it.
        Called when the Engine Adapter reports one. */
    void showPluginFailure (model::DeviceId);

    /** Without questions: used by the menus after any questions, and by tests. Problems are shown in a
        message box, or with `problem` given (coding agents) put there instead. */
    bool openProjectFile (const juce::File&, juce::String* problem = nullptr);
    bool saveProjectTo (const juce::File& folder, juce::String* problem = nullptr);
    /** File > New after any question: an empty project, untitled (unsaved changes are discarded). */
    void startNewProject();
    /** Where an untitled project is saved by default: the first folder of projects in the Browser, else next to
        the open or last project, else the Music folder. */
    juce::File getNewProjectsFolder() const;

    /** Options → Get free plugins: where the open-source plugins are downloaded to, and where the bundled
        devices look for them (PluginDownloads::getSearchFolders). Not set: the command is disabled. */
    void setPluginDownloads (const plugins::PluginDownloads*, std::vector<juce::File> searchFolders);

    /** Opens the Get free plugins window (with just `pack` ticked, if given). Downloaded plugins work at
        once: the Browser lists them and devices waiting for them are created. */
    void showPluginDownloads (const juce::String& pack = {});

    /** AI: the service behind Options > AI and the assistant panel. */
    void setAiService (ai::AiService*);
    ai::AiService* getAiService() const noexcept { return aiService; }
    /** The live interface for coding agents: while an agent is connected the top bar shows it, with Disconnect and
        Undo the agent's changes. */
    void setAgentInterface (ai::AgentInterface*);
    /** The menu of the top bar's agent button. */
    void showAgentMenu();
    void showAiSettings();

    /** Options > AI > Show experimental features (off without an AI service). While it is off the experimental
        panel (the Analyzer) is nowhere: not in the View menu, the keyboard shortcuts or a layout, and its command
        does nothing. */
    bool areExperimentalFeaturesShown() const noexcept { return experimentalShown; }
    /** False for the commands of experimental features while they are hidden. */
    bool isCommandAvailable (juce::CommandID) const;

    /** Windows plugins: the manager and the plugin scanner program it tests with. */
    void setWindowsPlugins (plugins::WindowsPlugins*, juce::File scannerExecutable);
    /** Options → Windows plugins. `retestNow`: the system's Wine changed since its last test. */
    void showWindowsPlugins (bool retestNow = false);

    /** True if some free plugin pack is neither downloaded nor installed on the system. */
    bool arePluginDownloadsMissing() const;

    /** The window title: "Song - Spinus", with "*" after the name while there are unsaved edits. */
    juce::String getWindowTitle() const;

    using MessageBoxHandler = std::function<void (const juce::MessageBoxOptions&, std::function<void (int)>)>;
    using FileChooserHandler = std::function<void (const juce::String& title, const juce::File& start, bool save,
                                                   std::function<void (juce::File)>)>;
    void setMessageBoxHandler (MessageBoxHandler h) { messageBox = std::move (h); }
    void setFileChooserHandler (FileChooserHandler h) { chooseFile = std::move (h); }
    std::function<void()> onQuit; // called when the user confirmed quitting

    /** Help › Report a problem: makes the report file (session/ProblemReport.h), says what is in it, and on OK
        opens the new issue page and shows the file, to drag into the page. */
    void makeProblemReport();
    /** Where reports go, how a page and a file are shown (tests replace them). */
    juce::File reportFolder;
    std::function<void (const juce::URL&)> openUrl = [] (const juce::URL& url) { url.launchInDefaultBrowser(); };
    std::function<void (const juce::File&)> showFile = [] (const juce::File& file) { file.revealToUser(); };

    void paint (juce::Graphics&) override;
    void resized() override;
    bool keyPressed (const juce::KeyPress&) override;
    bool keyStateChanged (bool isKeyDown) override;

    /** The hint of the top bar button with this text (tests). */
    juce::String getTopBarHelpText (const juce::String& buttonText) const;
    /** True when two top bar buttons overlap or one is squeezed out (tests). */
    bool getTopBarButtonsOverlap() const;

    /** The computer keyboard as a piano (Ctrl+T), playing the selected channel. */
    TypingKeyboard& getTypingKeyboard() noexcept { return typingKeyboard; }

    // ApplicationCommandTarget
    juce::ApplicationCommandTarget* getNextCommandTarget() override { return nullptr; }
    void getAllCommands (juce::Array<juce::CommandID>&) override;
    void getCommandInfo (juce::CommandID, juce::ApplicationCommandInfo&) override;
    bool perform (const InvocationInfo&) override;

    // MenuBarModel
    juce::StringArray getMenuBarNames() override;
    juce::PopupMenu getMenuForIndex (int, const juce::String&) override;
    void menuItemSelected (int, int) override;

    /** The Browser's "<Name> (demo)": copies that shipped demo song to the Music folder (or finds the copy made
        before) and opens the copy (src/session/DemoSong.h); the Browser asks to save changes first. False if it
        could not be copied or opened (the problem is shown). */
    bool openDemo (const juce::File& bundledSong);
    /** The same with the first demo song (Siskin). */
    bool openTheDemoSong();
    /** The shipped demo songs, Siskin first. */
    juce::Array<juce::File> getDemoSongs() const;
    /** Where the shipped demo songs are (the folder holding them) and where the user's copies go (tests); empty:
        the usual ones. */
    void setDemoFolders (juce::File demoFolder, juce::File copyParent);

    /** Help › Manual opens the manual from this folder (tests); empty: the installed one (ui::Manual::findFolder). */
    void setManualFolder (juce::File folder) { manualFolder = std::move (folder); }

    /** The current pattern's actions (new, rename, colour, delete), added to a menu: the pattern list's. */
    void addPatternActions (juce::PopupMenu&);

private:
    class TopBar;
    class Dock;

    void historyChanged();
    void addPattern();
    void useDevice (const plugins::DeviceList::Entry&);
    /** Loads one of the selected channel's instrument's presets (device.loadPreset): empty, or why not. */
    juce::String loadPresetOnSelectedChannel (const juce::String& preset);
    /** Offers the free plugins an opened project uses that are not downloaded here; true if it did. */
    bool offerMissingDownloads();
    bool offeredDownloads = false;                                   // by the last project opened
    void changeListenerCallback (juce::ChangeBroadcaster*) override; // the document
    void parentHierarchyChanged() override;
    void updateTitle();
    void showProblem (const juce::String& title, const juce::String& message);
    void askToRecover (const ProjectDocument::Recovery&, const std::function<void()>& otherwise);
    juce::File recoveryAsked; // the project folder whose "Recover your work?" is open
    void saveThen (const std::function<void()>& then);
    void saveAsThen (const std::function<void()>& then);
    void chooseProjectToOpen();
    juce::File getDefaultProjectsFolder() const;

    Session& session;
    ProjectDocument* document;
    commands::CommandHistory& history;
    int historyListener = 0;
    SpinusLookAndFeel lookAndFeel { Theme::dark() };
    juce::ApplicationCommandManager commandManager;
    struct ShortcutsSaver final : juce::ChangeListener
    {
        explicit ShortcutsSaver (MainView& v) : view (v) {}
        void changeListenerCallback (juce::ChangeBroadcaster*) override;
        MainView& view;
    };
    juce::File shortcutsFile;
    std::unique_ptr<WindowLayouts> layouts = std::make_unique<WindowLayouts>();
    bool keepLastLayout = false;
    void addLayoutsMenu (juce::PopupMenu&);
    void applyLayout (const juce::ValueTree&);
    std::unique_ptr<ShortcutsSaver> shortcutsSaver;

    const plugins::PluginDownloads* downloads = nullptr;
    plugins::WindowsPlugins* windows = nullptr;
    juce::File pluginScanner;
    std::vector<juce::File> downloadSearchFolders;
    juce::File demoBundled, demoCopyParent, manualFolder;
    juce::File listedFolder; // the project last added to the Browser's projects (opened or saved)
    void listOpenProject();

    MessageBoxHandler messageBox;
    void addCheckpointsMenu (juce::PopupMenu&);
    void askForCheckpointName (const std::function<void()>& then);
    void doSwitchToCheckpoint (const project::Checkpoint&);
    void showCheckpointCompare();
    juce::Component::SafePointer<juce::Component> checkpointCompare;
    std::unique_ptr<juce::TimedCallback> pluginWatch; // plugins in their own process that stopped working
    std::set<model::DeviceId> warnedInvalidAudio;     // devices whose invalid output the hint bar has told of
    /** Keeps the windows' layout for the next start while Spinus runs, not only when it closes: a Spinus that
        is ended (or hangs) still comes back with the windows as they were. */
    std::unique_ptr<juce::TimedCallback> layoutKeeper;
    juce::ValueTree keptLayout;
    // The last layout, put back at start, again while the window settles on its size (resized()).
    static constexpr juce::uint32 startLayoutMs = 3000;
    juce::ValueTree startLayout;
    juce::Rectangle<int> startLayoutSize;
    juce::uint32 startLayoutUntil = 0;
    FileChooserHandler chooseFile;
    std::unique_ptr<core::FileDialog> activeChooser;

    juce::MenuBarComponent menuBar;
    std::unique_ptr<TopBar> topBar;
    std::unique_ptr<Browser> browser;
    std::unique_ptr<juce::Component> assistant; // the AssistantPanel once AI is wired in, else a placeholder
    ai::AiService* aiService = nullptr;
    ai::AgentInterface* agentInterface = nullptr;
    int aiStateListener = 0;
    /** Record idea and Generate show only while AI is on. */
    void updateAiButtons();
    void updateExperimentalFeatures();
    bool experimentalShown = false;
    std::unique_ptr<class RecordIdea> recordIdea;
    std::unique_ptr<class PatternGenerator> patternGenerator;
    std::unique_ptr<juce::DocumentWindow> spinusTune;

public:
    /** Opens an audio clip in Spinus Tune's window (graphical mode). */
    void openInSpinusTune (model::ClipId);

public:
    /** Shows an automation clip in the Automation editor (and the Playlist behind it). */
    void openAutomationClip (model::ClipId);
    /** Shows what an automation target moves (the automation clip menu's "Show ..."): the Mixer with its insert
        selected, or the Channel Rack (Audio tracks for an audio track) with its channel selected, and the device's
        own window for a device's control. */
    void showAutomationTarget (const model::ParameterTarget&);

    /** Adds audio files as new audio tracks: each on the Playlist at the song's start, below the clips
        there. `fromRack`: they were dropped on the Channel Rack and are too long for a Sampler. */
    void addAudioTracks (const juce::StringArray&, bool fromRack = false);

    /** Makes a Sampler channel in the Channel Rack of an audio track's file, then removes the track and
        its clips (two undo steps). */
    bool moveAudioTrackToRack (model::ChannelId, const juce::File&);

    /** Adds a Beat Slicer channel with this file and opens it (the Browser's and Audio tracks' "Open in
        Beat Slicer"). */
    bool openInBeatSlicer (const juce::File&);

private:
private:
    Workspace workspace;
    HintBar hintBar;
    void updateAutosaveWarning();
    juce::Label autosaveWarning, autosaveReason;
    juce::TextButton retryAutosave { "Retry" }, saveElsewhere { "Save As..." };
    LoadingOverlay loadingOverlay; // while a project opens
    TypingKeyboard typingKeyboard { [this] (int note, bool down)
                                    { session.getRecorder().playComputerKey (note, down); } };
    bool browserVisible = true, assistantVisible = false;
    int assistantWidth = 300, browserWidth = 220;

    /** The bar beside the Browser or the assistant: drag it to make that panel wider or narrower. */
    struct WidthHandle final : juce::Component
    {
        WidthHandle (MainView& v, bool forBrowser) : view (v), browser (forBrowser)
        {
            setMouseCursor (juce::MouseCursor::LeftRightResizeCursor);
            setHelpText (browser ? "Drag to make the Browser wider or narrower"
                                 : "Drag to make the assistant wider or narrower");
        }
        void mouseDown (const juce::MouseEvent&) override { start = browser ? view.browserWidth : view.assistantWidth; }
        void mouseDrag (const juce::MouseEvent& e) override
        {
            if (browser)
                view.setBrowserWidth (start + e.getDistanceFromDragStartX());
            else
                view.setAssistantWidth (start - e.getDistanceFromDragStartX());
        }
        void paint (juce::Graphics& g) override
        {
            g.setColour (Theme::of (*this).get ("textDim").withAlpha (isMouseOverOrDragging() ? 0.6f : 0.2f));
            g.fillRect (getLocalBounds().reduced (1, 0));
        }
        void mouseEnter (const juce::MouseEvent&) override { repaint(); }
        void mouseExit (const juce::MouseEvent&) override { repaint(); }
        MainView& view;
        const bool browser;
        int start = 0;
    };
    WidthHandle assistantResizer { *this, false }, browserResizer { *this, true };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (MainView)
};

} // namespace spinus::ui
