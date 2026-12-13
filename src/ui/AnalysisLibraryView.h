#pragma once

#include "session/AnalysisLibrary.h"

#include <juce_gui_basics/juce_gui_basics.h>

#include <optional>

namespace spinus::ui
{

/** The analysis library's window ("Saved analyses...", from the Analyzer): every song
    Spinus has analyzed, the space it takes and how much of that is stems, the total, and deleting a song's
    stems, a song, all stems or everything. Only the library's own files are deleted, never the user's
    songs; a song is analyzed again when it is needed. Open in Analyzer brings one song's analysis back into the
    Analyzer (openSong). With the sound index's folder, also the space the Track
    creator's sound index takes, and deleting it (not while it is being updated).

    Songs are sorted into the user's own folders (AnalysisLibrary): a tree on the left (All songs, Unsorted, then
    the folders, each with how many songs are in it and its folders), New folder / Rename / Delete under it,
    songs moved by dragging them onto a folder or with Move to folder in their right-click menu, several at once;
    folders moved by dragging them onto another. The search looks through every folder (or only the one shown),
    and each song found says its folder. */
class AnalysisLibraryView final : public juce::Component, public juce::DragAndDropContainer, private juce::ListBoxModel
{
public:
    explicit AnalysisLibraryView (AnalysisLibrary, juce::File soundIndexFolder = {});
    ~AnalysisLibraryView() override;

    /** Opens a song's analysis where it can be used (the Analyzer: Analyzer::openSaved), or says why it cannot. */
    using OpenSong = std::function<juce::Result (const AnalysisLibrary::Entry&)>;

    /** Opens it in a window of its own beside `near`. */
    static void show (const AnalysisLibrary&, juce::Component* near, const juce::File& soundIndexFolder = {},
                      std::function<void()> onSoundIndexDeleted = {}, OpenSong onOpenSong = {});

    /** Open in Analyzer (the button, the song's right-click menu, a double click): hands the song to onOpenSong
        and, once it is opened, closes this window (it is in front of the Analyzer). What cannot be opened is said
        here: a song made by another version of Spinus, or whatever onOpenSong answers. The button is there only
        with onOpenSong, and on with exactly one song selected. */
    bool openSong (int row);
    bool openSelectedSong();
    bool canOpenSelectedSong() const { return openButton.isVisible() && openButton.isEnabled(); }
    void setOnOpenSong (OpenSong);

    /** Reads the library again (sizes included). */
    void refresh();
    /** The list's rows: the songs of the folder shown, or those the search found. */
    const std::vector<AnalysisLibrary::Entry>& getEntries() const noexcept { return shown; }
    juce::String getTotalText() const { return total.getText(); }
    /** The text of a song's row: its name and the space it takes. */
    static juce::String describe (const AnalysisLibrary::Entry&);
    static juce::String sizeText (juce::int64 bytes);

    // The buttons (and tests): each deletes, then refreshes.
    bool deleteStems (int row);
    bool deleteSong (int row);
    bool deleteAllStems();
    bool deleteEverything();
    /** Deletes the sound index (it is made again by Update sound index); false while it is being updated. The
        user's saved sounds (Save a sound) are kept unless `alsoSavedSounds`; the button asks first when there
        are any. */
    bool deleteSoundIndex (bool alsoSavedSounds = false);
    /** The button: asks whether the saved sounds go too, when there are any, then deletes. */
    void askAndDeleteSoundIndex();
    juce::String getSoundIndexText() const { return soundsText.getText(); }
    std::function<void()> onSoundIndexDeleted;
    void selectRow (int row) { list.selectRow (row); }
    /** Selects the rows of these songs (by key), as clicking with Ctrl does. */
    void selectSongs (const juce::StringArray& keys);

    //==============================================================================
    // Folders. A folder is shown as its path ("Metal/Power"); empty is Unsorted; std::nullopt is All songs.

    /** Shows a folder's songs (with its folders'), Unsorted's or all songs. */
    void showFolder (std::optional<juce::String> folder);
    std::optional<juce::String> getShownFolder() const { return shownFolder; }
    /** Searches every folder for songs whose name or folder holds all the words, or only the folder shown. */
    void search (const juce::String& words, bool onlyThisFolder = false);
    /** New folder: a folder inside the one shown (at the top when All songs or Unsorted is shown), then shown. */
    bool newFolder (const juce::String& name);
    /** Rename: gives the folder shown a new name, where it is. */
    bool renameShownFolder (const juce::String& name);
    /** Delete, after asking: the folder shown goes, its songs and folders move up into its parent. */
    bool deleteShownFolder();
    void askAndDeleteShownFolder();
    /** Moves the selected songs (Move to folder, or dropped onto a folder); "" is Unsorted. */
    bool moveSelectedSongs (const juce::String& folder);
    /** Moves a folder (dropped onto another): into `into`, or to the top for "". */
    bool moveFolder (const juce::String& folder, const juce::String& into);
    /** The tree's lines as shown, indented two spaces a level: "All songs (3)", "Unsorted (1)", "Metal (2)". */
    juce::StringArray getTreeText() const;
    /** How many songs are in a folder and its folders ("" is Unsorted's alone; std::nullopt: all songs). */
    int countIn (const std::optional<juce::String>& folder) const;
    juce::String getMessage() const { return message.getText(); }

    void resized() override;
    void paint (juce::Graphics&) override;

private:
    class FolderItem;
    friend class FolderItem;

    int getNumRows() override { return (int)shown.size(); }
    void paintListBoxItem (int row, juce::Graphics&, int width, int height, bool selected) override;
    void selectedRowsChanged (int) override { updateButtons(); }
    void listBoxItemClicked (int row, const juce::MouseEvent&) override;
    void listBoxItemDoubleClicked (int row, const juce::MouseEvent&) override;
    juce::var getDragSourceDescription (const juce::SparseSet<int>& rows) override;
    void updateButtons();
    void updateShown();
    void rebuildTree();
    void showSongMenu();
    void showFolderMenu (const std::optional<juce::String>& folder);
    void say (const juce::String& text, bool problem = false);
    /** A line of the tree chosen: shows its songs (the tree is as it is). */
    void folderChosen (std::optional<juce::String> folder);
    juce::StringArray selectedKeys() const;
    bool isFolderShown() const { return shownFolder.has_value() && shownFolder->isNotEmpty(); }
    /** The user's folder shown; empty for Unsorted and All songs. */
    juce::String folderShown() const { return shownFolder.value_or (juce::String()); }
    /** Every folder (empty while the library has none). */
    juce::StringArray folders;

    AnalysisLibrary library;
    juce::File soundsFolder;
    std::vector<AnalysisLibrary::Entry> entries, shown;
    std::optional<juce::String> shownFolder;
    juce::Label intro, total, message;
    juce::TreeView tree;
    std::unique_ptr<FolderItem> treeRoot;
    juce::TextButton newFolderButton { "New folder" }, renameFolderButton { "Rename" }, deleteFolderButton { "Delete" };
    juce::TextEditor searchBox;
    juce::ToggleButton onlyHere { "Only this folder" };
    juce::ListBox list;
    juce::TextButton openButton { "Open in Analyzer" }, stemsButton { "Delete its stems" }, songButton { "Delete" },
        allStemsButton { "Delete all stems" }, everythingButton { "Delete everything" },
        soundsButton { "Delete the sound index" };
    OpenSong onOpenSong;
    juce::Label soundsText;
    bool messageIsProblem = false, rebuilding = false;
};

} // namespace spinus::ui
