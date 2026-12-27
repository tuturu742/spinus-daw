#pragma once

#include "core/FileDialog.h"
#include "plugins/DeviceList.h"
#include "session/ProjectList.h"
#include "session/Session.h"

#include <map>

namespace spinus::ui
{

/** The Browser (left dock, F8): Spinus's instruments and effects and the installed
    plugins, each with its format (VST3, CLAP, LV2, VST2, WIN), the user's sample folders, and the
    plugins that failed to scan.

    Double-click an instrument to add a channel playing it, or an effect to add it to the selected mixer
    insert (MainView decides, through onUse). Or drag it onto the Channel Rack or a mixer strip or slot.
    "Scan plugins" looks for installed plugins, each file in a separate process.

    Samples: the Spinus Starter Pack first (installed with Spinus, read-only: it cannot be removed, only
    hidden; dsp/drums/StarterPack.h), then folders the user adds ("+ Add a folder of samples"), remembered in
    the settings. Folders
    open to their subfolders and audio files; the search finds files in them too. Click a sample to
    hear it (Session::getSamplePreview), double-click to add it to the Channel Rack (onUseSample), or
    drag it onto the Channel Rack, the Playlist or Audio tracks (sampleFromDrag reads the drag).

    Projects (the ProjectList, kept in the settings): the demo songs (when they are installed) and the projects
    in folders the user adds ("+ Add a folder of projects"), searched in the background. Each folder shows its
    subfolders as a tree (only those with projects in them; a project's own folder is the project, not a
    subfolder), closed until clicked. Double-click a project to open it (onOpenProject, onOpenDemo: MainView
    asks to save changes first).

    Presets (closed at first): each instrument that can be added with presets Spinus loads (3x Osc's, and the
    plugins': their programs, the presets they list, Surge XT's patches, OB-Xf's and Odin 2's), closed until
    clicked; opening one reads its presets (pluginPresets::find, which loads the plugin hidden the first
    time). A search lists the presets of the instruments already opened. Double-click a preset to add a channel
    playing it (onUsePreset), or load it on the selected channel from its right-click menu (onLoadPreset).
*/
class Browser final : public juce::Component,
                      private juce::ListBoxModel,
                      private juce::ChangeListener,
                      private juce::Timer
{
public:
    explicit Browser (Session&);
    ~Browser() override;

    /** Double-click or "Add" in the right-click menu. */
    std::function<void (const plugins::DeviceList::Entry&)> onUse;
    /** Double-click on a preset: a channel with the instrument, playing the preset. */
    std::function<void (const plugins::DeviceList::Entry&, const juce::String& preset)> onUsePreset;
    /** "Load on the selected channel" on a preset (offered when that channel plays the same instrument). */
    std::function<void (const juce::String& preset)> onLoadPreset;

    /** The same on a free open-source plugin that is not downloaded yet: the pack to offer (e.g. "surge-xt"). */
    std::function<void (const juce::String& pack)> onDownload;

    //==============================================================================
    // Projects.
    /** Where the project list is kept (Spinus's settings); loads it and searches its folders again. */
    void setProjectsFile (const juce::File&);
    ProjectList& getProjects() noexcept { return projects; }
    /** The demo songs to list first, each as "<Name> (demo)" (the shipped ones: demo::findBundledDemos). */
    void setDemos (juce::Array<juce::File> songs);
    bool addProjectFolder (const juce::File&);

    /** Double-click or "Open" on a project: its folder. */
    std::function<void (const juce::File&)> onOpenProject;
    /** Double-click or "Open" on a demo song: its shipped folder. */
    std::function<void (const juce::File&)> onOpenDemo;

    //==============================================================================
    // Samples.
    /** Where the sample folders are remembered (one path a line); loads it. Without it they are not kept. */
    void setSampleFoldersFile (const juce::File&);
    const juce::Array<juce::File>& getSampleFolders() const noexcept { return sampleFolders; }
    /** The starter pack's installed folder, listed first (none: not installed). Never written to. */
    void setStarterPack (const juce::File&);
    const juce::File& getStarterPack() const noexcept { return starterPack; }
    /** Hides or shows the starter pack in the list (remembered with the sample folders). */
    void setStarterPackHidden (bool);
    bool isStarterPackHidden() const noexcept { return starterHidden; }
    /** Every folder the Browser lists and searches: the starter pack (unless hidden), then the user's. */
    juce::Array<juce::File> getAllSampleFolders() const;
    bool addSampleFolder (const juce::File&);
    void removeSampleFolder (const juce::File&);
    /** Opens or closes a folder in the list (a sample folder, or a subfolder of a folder of projects). */
    void toggleFolder (const juce::File&);
    void toggleProjectFolder (const juce::File&);

    /** Double-click or "Add to the Channel Rack" on a sample. */
    std::function<void (const juce::File&)> onUseSample;
    /** "Add as an audio track" on a sample. */
    std::function<void (const juce::File&)> onAddSampleAsTrack;
    /** "Open in Beat Slicer" on a sample. */
    std::function<void (const juce::File&)> onSliceSample;
    /** "Refresh sound index" on an instrument (its sound index key) or on samples (a file, or a folder). */
    std::function<void (const juce::String& instrument, const juce::Array<juce::File>& samples)> onRefreshSoundIndex;

    /** The sample a Browser drag carries, if it carries one. */
    static std::optional<juce::File> sampleFromDrag (const juce::var& description);
    /** Most samples a search lists; the folders are searched up to `maxIndexedFiles` files. */
    static constexpr int maxSearchResults = 300, maxIndexedFiles = 50000;

    void setSearchText (const juce::String&);

    /** Starts scanning for plugins in the background (no-op without a catalog). Asked while a scan runs, it
        scans again when that one ends: plugins installed meanwhile (e.g. a Windows plugin) are not missed. */
    void startScan();
    /** Refresh managed Windows bridges for plugins installed outside the dialog. */
    std::function<void()> beforeScan;
    bool isRescanPending() const noexcept { return rescanPending; }
    void cancelScan();
    bool isScanning() const;
    /** "Try again" on problem plugins (by file; every one when empty): takes them off the problem list and scans,
        which reads them again (and anything new or changed). Nothing while a scan runs. */
    void retryProblems (const juce::StringArray& files = {});

    /** Waits for a running scan and applies its result (tests). */
    void finishScanForTests();

    //==============================================================================
    // What the list shows (tests).
    enum class RowKind
    {
        section, // Instruments, Effects, Samples, Problem plugins
        group,   // Installed plugins, Spinus, Free open source
        device,
        problem,
        message,
        folder,  // a sample folder (`path`), indented by `depth`; the starter pack's has key "starter"
        sample,  // an audio file (`path`)
        action,  // "+ Add a folder of samples" (key "addSamples"), "+ Add a folder of projects" ("addProjects"),
                 // "Try all again" under Problem plugins ("retryProblems")
        project, // a project folder (`path`), indented by `depth`; a demo song (its shipped folder) has key "demo"
        projectFolder, // a subfolder of a folder of projects that has projects in it (`path`), indented by `depth`
        preset         // an instrument's preset (`text`, its category as `note`, the instrument as `entry`)
    };

    struct Row
    {
        RowKind kind;
        juce::String text, badge, key; // key: the section or group a header opens and closes
        int entry = -1;                // device rows: index into the device list
        int problem = -1;              // problem rows: index into the problem list
        juce::String note;             // device rows: shown dimmed, e.g. the open-source project; problem rows:
                                       // why it failed, in plain words
        bool available = true;         // device rows: false for a free plugin not downloaded yet; project
                                       // rows: false for one that is missing
        juce::String path;             // folder, sample and project rows; a project folder's group
        int depth = 0;                 // folder, sample and project rows: how far inside the folder added
    };

    const std::vector<Row>& getRows() const noexcept { return rows; }
    /** How wide a row is drawn in full; the list scrolls sideways to the widest. */
    static int getRowContentWidth (const Row&);
    int getListContentWidth() const noexcept { return list.getViewport()->getViewedComponent()->getWidth(); }
    void toggleOpen (const juce::String& key);
    /** Whether a section or group shows its rows (a search opens them all, but an instrument's presets show only
        once read). */
    bool isOpen (const juce::String& key) const;
    /** The presets the Browser read for a device list entry ({name, category}); read now if not read yet. */
    const std::vector<std::pair<juce::String, juce::String>>& getPresets (int entry);
    void useRow (int row);
    juce::String getStatusText() const { return status.getText(); }

    void paint (juce::Graphics&) override;
    void resized() override;
    void mouseMove (const juce::MouseEvent&) override;

private:
    class ScanThread;

    void rebuildRows();
    void addSampleRows (const juce::String& query);
    void addProjectRows (const juce::String& query);
    void chooseProjectFolder();
    void addFolderRows (const juce::File& folder, int depth, const juce::String& key = {});
    void saveSampleFolders() const;
    void chooseSampleFolder();
    const std::vector<juce::File>& getSampleIndex();
    int countInstalled() const; // installed plugins, as the list shows them
    void scanFinished();
    void showRowMenu (int row);

    // ListBoxModel
    int getNumRows() override { return (int)rows.size(); }
    void paintListBoxItem (int row, juce::Graphics&, int width, int height, bool selected) override;
    void listBoxItemClicked (int row, const juce::MouseEvent&) override;
    void listBoxItemDoubleClicked (int row, const juce::MouseEvent&) override;
    juce::var getDragSourceDescription (const juce::SparseSet<int>& rows) override;

    void changeListenerCallback (juce::ChangeBroadcaster*) override { rebuildRows(); } // devices, projects
    void timerCallback() override;

    Session& session;
    plugins::DeviceList& devices;
    juce::TextEditor search;
    juce::ListBox list { "Browser", this };
    juce::Label status;
    juce::TextButton scanButton { "Scan plugins" };
    std::vector<Row> rows;
    std::set<juce::String> closed { "problems", "presets" };
    std::set<juce::String> openPresetGroups; // "presets/<entry>": closed until clicked
    std::map<juce::String, std::vector<std::pair<juce::String, juce::String>>> presetsRead; // by entry key
    juce::String presetKey (int entry) const;
    juce::Array<juce::File> sampleFolders;
    juce::File sampleFoldersFile;
    juce::File starterPack;
    bool starterHidden = false;
    std::set<juce::String> openFolders, openProjectFolders;
    std::vector<juce::File> sampleIndex;
    bool sampleIndexValid = false;
    std::unique_ptr<core::FileDialog> folderChooser;
    ProjectList projects;
    juce::Array<juce::File> demos;
    std::unique_ptr<ScanThread> scan;
    bool rescanPending = false;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (Browser)
};

} // namespace spinus::ui
