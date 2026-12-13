#include "AnalysisLibraryView.h"

#include "AskForName.h"
#include "Theme.h"
#include "session/SoundIndex.h"

namespace spinus::ui
{

namespace
{
const Theme& themeOf (const juce::Component& c)
{
    static const Theme fallback = Theme::dark();
    auto* lf = dynamic_cast<SpinusLookAndFeel*> (&c.getLookAndFeel());
    return lf != nullptr ? lf->getTheme() : fallback;
}

constexpr const char* songsDrag = "analysis-songs";
constexpr const char* folderDrag = "analysis-folder:";

juce::String folderLabel (const juce::String& folder) { return folder.isEmpty() ? "Unsorted" : folder; }

juce::String joined (const juce::String& parent, const juce::String& child)
{
    return parent.isEmpty() ? child : parent + "/" + child;
}
} // namespace

//==============================================================================
/** A line of the folder tree: All songs, Unsorted or one of the user's folders. Songs and folders dropped onto
    it move into it. */
class AnalysisLibraryView::FolderItem final : public juce::TreeViewItem
{
public:
    enum class Kind
    {
        root,
        all,
        unsorted,
        folder
    };
    FolderItem (AnalysisLibraryView& v, Kind k, juce::String p = {}) : view (v), kind (k), path (std::move (p)) {}

    /** What it shows: std::nullopt for All songs, "" for Unsorted. */
    std::optional<juce::String> shows() const
    {
        if (kind == Kind::all || kind == Kind::root)
            return std::nullopt;
        return path;
    }
    juce::String getName() const
    {
        if (kind == Kind::all)
            return "All songs";
        return kind == Kind::unsorted ? juce::String ("Unsorted") : AnalysisLibrary::nameOf (path);
    }
    juce::String getCount() const { return "(" + juce::String (view.countIn (shows())) + ")"; }
    juce::String getLabel() const { return getName() + " " + getCount(); }

    bool mightContainSubItems() override { return getNumSubItems() > 0; }
    juce::String getUniqueName() const override
    {
        switch (kind)
        {
        case Kind::root:
            return "root";
        case Kind::all:
            return "*all";
        case Kind::unsorted:
            return "*unsorted";
        case Kind::folder:
            break;
        }
        return "f:" + path;
    }
    int getItemHeight() const override { return 24; }
    bool canBeSelected() const override { return kind != Kind::root; }

    void paintItem (juce::Graphics& g, int width, int height) override
    {
        const auto& theme = themeOf (view);
        if (isSelected())
            g.fillAll (theme.get ("accent").withAlpha (0.25f));
        const auto name = getName();
        juce::Font font (juce::FontOptions (14.0f));
        g.setFont (font);
        g.setColour (theme.get ("text"));
        const auto nameWidth =
            juce::jmin (width - 40, (int)std::ceil (juce::GlyphArrangement::getStringWidth (font, name)));
        g.drawText (name, 4, 0, nameWidth, height, juce::Justification::centredLeft, true);
        g.setColour (theme.get ("textDim"));
        g.drawText (getCount(), 4 + nameWidth + 4, 0, width - nameWidth - 8, height, juce::Justification::centredLeft,
                    true);
    }

    void itemSelectionChanged (bool isNowSelected) override
    {
        if (isNowSelected && ! view.rebuilding)
            view.folderChosen (shows());
    }

    void itemClicked (const juce::MouseEvent& e) override
    {
        if (e.mods.isPopupMenu() && kind != Kind::root)
        {
            setSelected (true, true);
            view.showFolderMenu (shows());
        }
    }

    juce::var getDragSourceDescription() override
    {
        return kind == Kind::folder ? juce::var (juce::String (folderDrag) + path) : juce::var();
    }

    bool isInterestedInDragSource (const juce::DragAndDropTarget::SourceDetails& details) override
    {
        const auto what = details.description.toString();
        if (what == songsDrag)
            return kind == Kind::unsorted || kind == Kind::folder;
        if (what.startsWith (folderDrag))
        {
            const auto dragged = what.fromFirstOccurrenceOf (folderDrag, false, false);
            // A folder goes into another, or to the top (onto All songs or Unsorted); never into itself.
            return kind != Kind::folder ||
                   (! AnalysisLibrary::isInside (path, dragged) && AnalysisLibrary::parentOf (dragged) != path);
        }
        return false;
    }

    void itemDropped (const juce::DragAndDropTarget::SourceDetails& details, int) override
    {
        // After the drop: moving rebuilds the tree, this item with it.
        juce::MessageManager::callAsync (
            [safe = juce::Component::SafePointer<AnalysisLibraryView> (&view), what = details.description.toString(),
             into = kind == Kind::folder ? path : juce::String()]
            {
                if (safe == nullptr)
                    return;
                if (what == songsDrag)
                    safe->moveSelectedSongs (into);
                else if (what.startsWith (folderDrag))
                    safe->moveFolder (what.fromFirstOccurrenceOf (folderDrag, false, false), into);
            });
    }

private:
    AnalysisLibraryView& view;
    Kind kind;
    juce::String path;
};

//==============================================================================
AnalysisLibraryView::AnalysisLibraryView (AnalysisLibrary l, juce::File sounds)
    : library (std::move (l)), soundsFolder (std::move (sounds))
{
    intro.setText ("What Spinus learnt about the songs you analyzed (tempo, key, notes, style) and their stems, "
                   "kept so they are not analyzed again. Deleting removes only these, never your own audio files; "
                   "a song is simply analyzed again when you use it.",
                   juce::dontSendNotification);
    intro.setJustificationType (juce::Justification::topLeft);
    total.setJustificationType (juce::Justification::centredLeft);
    message.setJustificationType (juce::Justification::centredLeft);
    list.setModel (this);
    list.setRowHeight (24);
    list.setMultipleSelectionEnabled (true);
    openButton.setTooltip ("Bring the selected song's analysis back into the Analyzer (its tempo, key, stems and "
                           "notes), without looking for the song's file again");
    openButton.onClick = [this] { openSelectedSong(); };
    addChildComponent (openButton);
    stemsButton.setTooltip ("Delete the selected songs' stems: what was measured stays");
    stemsButton.onClick = [this]
    {
        for (auto& key : selectedKeys())
            library.removeStems (key);
        refresh();
    };
    songButton.setTooltip ("Delete everything kept of the selected songs");
    songButton.onClick = [this]
    {
        const auto keys = selectedKeys();
        for (auto& key : keys)
            library.removeSong (key);
        list.deselectAllRows();
        refresh();
    };
    allStemsButton.setTooltip ("Delete every song's stems (most of the space): what was measured stays");
    allStemsButton.onClick = [this] { deleteAllStems(); };
    everythingButton.setTooltip ("Delete everything kept of every song, and your folders");
    everythingButton.onClick = [this] { deleteEverything(); };

    tree.setRootItemVisible (false);
    tree.setDefaultOpenness (true);
    tree.setIndentSize (16);
    newFolderButton.setTooltip ("Make a folder for songs (inside the folder shown)");
    newFolderButton.onClick = [this]
    {
        askForName ("New folder", "New folder",
                    [safe = juce::Component::SafePointer<AnalysisLibraryView> (this)] (const juce::String& name)
                    {
                        if (safe != nullptr)
                            safe->newFolder (name);
                    });
    };
    renameFolderButton.setTooltip ("Give the folder shown a new name");
    renameFolderButton.onClick = [this]
    {
        if (! isFolderShown())
            return;
        askForName ("Rename folder", AnalysisLibrary::nameOf (folderShown()),
                    [safe = juce::Component::SafePointer<AnalysisLibraryView> (this)] (const juce::String& name)
                    {
                        if (safe != nullptr)
                            safe->renameShownFolder (name);
                    });
    };
    deleteFolderButton.setTooltip ("Delete the folder shown: its songs are kept, in the folder above it");
    deleteFolderButton.onClick = [this] { askAndDeleteShownFolder(); };
    searchBox.setTextToShowWhenEmpty ("Search all folders", themeOf (*this).get ("textDim"));
    searchBox.onTextChange = [this] { updateShown(); };
    searchBox.onEscapeKey = [this] { searchBox.clear(); };
    onlyHere.setTooltip ("Search only the folder shown (and its folders)");
    onlyHere.onClick = [this] { updateShown(); };

    for (auto* c : std::initializer_list<juce::Component*> {
             &intro, &total, &message, &tree, &newFolderButton, &renameFolderButton, &deleteFolderButton, &searchBox,
             &onlyHere, &list, &stemsButton, &songButton, &allStemsButton, &everythingButton })
        addAndMakeVisible (c);
    soundsButton.setTooltip ("Delete what Spinus measured of your instruments and samples (never the sounds "
                             "themselves); Update sound index measures them again");
    soundsButton.onClick = [this] { askAndDeleteSoundIndex(); };
    soundsText.setJustificationType (juce::Justification::centredLeft);
    addChildComponent (soundsText);
    addChildComponent (soundsButton);
    soundsText.setVisible (soundsFolder != juce::File());
    soundsButton.setVisible (soundsFolder != juce::File());
    setSize (880, 540);
    refresh();
}

AnalysisLibraryView::~AnalysisLibraryView()
{
    tree.setRootItem (nullptr);
    list.setModel (nullptr);
}

void AnalysisLibraryView::setOnOpenSong (OpenSong open)
{
    onOpenSong = std::move (open);
    openButton.setVisible (onOpenSong != nullptr);
    updateButtons();
    resized();
}

bool AnalysisLibraryView::openSelectedSong()
{
    return list.getNumSelectedRows() == 1 && openSong (list.getSelectedRow (0));
}

bool AnalysisLibraryView::openSong (int row)
{
    if (row < 0 || row >= (int)shown.size() || ! onOpenSong)
        return false;
    const auto& entry = shown[(size_t)row];
    if (! entry.current)
    {
        say (entry.name + " was analyzed by another version of Spinus, so it cannot be opened: drop the song into "
                          "the Analyzer to analyze it again.",
             true);
        return false;
    }
    if (const auto opened = onOpenSong (entry); opened.failed())
    {
        say (opened.getErrorMessage(), true);
        return false;
    }
    say ("Opened " + entry.name + " in the Analyzer.");
    // This window is in front of the Analyzer: out of the way.
    if (auto* window = findParentComponentOfClass<juce::DialogWindow>())
        window->exitModalState (0);
    return true;
}

void AnalysisLibraryView::listBoxItemDoubleClicked (int row, const juce::MouseEvent& e)
{
    if (! e.mods.isPopupMenu() && onOpenSong)
        openSong (row);
}

void AnalysisLibraryView::show (const AnalysisLibrary& library, juce::Component* near,
                                const juce::File& soundIndexFolder, std::function<void()> onSoundIndexDeleted,
                                OpenSong onOpenSong)
{
    juce::DialogWindow::LaunchOptions options;
    auto* view = new AnalysisLibraryView (library, soundIndexFolder);
    view->onSoundIndexDeleted = std::move (onSoundIndexDeleted);
    view->setOnOpenSong (std::move (onOpenSong));
    options.content.setOwned (view);
    options.dialogTitle = "Saved analyses";
    options.componentToCentreAround = near;
    options.useNativeTitleBar = true;
    options.resizable = true;
    if (near != nullptr)
        if (auto* lf = dynamic_cast<SpinusLookAndFeel*> (&near->getLookAndFeel()))
        {
            options.dialogBackgroundColour = lf->getTheme().get ("panel");
            options.content->setLookAndFeel (lf);
        }
    options.launchAsync();
}

juce::String AnalysisLibraryView::sizeText (juce::int64 bytes)
{
    if (bytes >= 1000000000)
        return juce::String ((double)bytes / 1e9, 1) + " GB";
    if (bytes >= 1000000)
        return juce::String ((double)bytes / 1e6, 1) + " MB";
    return juce::String (juce::jmax<juce::int64> (bytes > 0 ? 1 : 0, (bytes + 999) / 1000)) + " KB";
}

juce::String AnalysisLibraryView::describe (const AnalysisLibrary::Entry& entry)
{
    auto text = entry.name + "  -  " + sizeText (entry.bytes);
    if (entry.stemBytes > 0)
        text += " (stems: " + sizeText (entry.stemBytes) + ")";
    if (! entry.current)
        text += "  -  made by another version of Spinus, not used";
    return text;
}

void AnalysisLibraryView::refresh()
{
    entries = library.list();
    folders = library.getFolders();
    juce::int64 bytes = 0, stems = 0;
    for (const auto& e : entries)
    {
        bytes += e.bytes;
        stems += e.stemBytes;
    }
    total.setText (entries.empty()
                       ? juce::String ("No songs are kept.")
                       : juce::String ((int)entries.size()) + (entries.size() == 1 ? " song, " : " songs, ") +
                             sizeText (bytes) + " in all, of which stems " + sizeText (stems) + ".",
                   juce::dontSendNotification);
    if (soundsFolder != juce::File())
    {
        const auto used = SoundIndex (soundsFolder).getDiskUse();
        soundsText.setText (used > 0
                                ? "The sound index (how your instruments and samples sound): " + sizeText (used) + "."
                                : juce::String ("The sound index: none yet."),
                            juce::dontSendNotification);
    }
    // A folder that is gone (deleted by an agent meanwhile): All songs.
    if (isFolderShown() && ! folders.contains (folderShown()))
        shownFolder = std::nullopt;
    rebuildTree();
    updateShown();
}

void AnalysisLibraryView::rebuildTree()
{
    const auto openness = tree.getOpennessState (false);
    rebuilding = true;
    tree.setRootItem (nullptr);
    treeRoot = std::make_unique<FolderItem> (*this, FolderItem::Kind::root);
    treeRoot->addSubItem (new FolderItem (*this, FolderItem::Kind::all));
    treeRoot->addSubItem (new FolderItem (*this, FolderItem::Kind::unsorted));
    std::map<juce::String, FolderItem*> made;
    for (auto& folder : folders) // each after its parent
    {
        auto* item = new FolderItem (*this, FolderItem::Kind::folder, folder);
        const auto parent = made.find (AnalysisLibrary::parentOf (folder));
        (parent != made.end() ? parent->second : treeRoot.get())->addSubItem (item);
        made[folder] = item;
    }
    tree.setRootItem (treeRoot.get());
    if (openness != nullptr)
        tree.restoreOpennessState (*openness, false);
    const auto wanted = ! shownFolder            ? juce::String ("*all")
                        : shownFolder->isEmpty() ? juce::String ("*unsorted")
                                                 : "f:" + *shownFolder;
    std::function<void (juce::TreeViewItem&)> select = [&] (juce::TreeViewItem& item)
    {
        if (item.getUniqueName() == wanted)
        {
            item.setSelected (true, true, juce::dontSendNotification);
            for (auto* p = item.getParentItem(); p != nullptr; p = p->getParentItem())
                p->setOpen (true);
        }
        for (int i = 0; i < item.getNumSubItems(); ++i)
            select (*item.getSubItem (i));
    };
    select (*treeRoot);
    rebuilding = false;
}

int AnalysisLibraryView::countIn (const std::optional<juce::String>& folder) const
{
    return (int)std::count_if (entries.begin(), entries.end(),
                               [&] (const AnalysisLibrary::Entry& e)
                               {
                                   if (! folder)
                                       return true;
                                   return folder->isEmpty() ? e.folderPath.isEmpty()
                                                            : AnalysisLibrary::isInside (e.folderPath, *folder);
                               });
}

juce::StringArray AnalysisLibraryView::getTreeText() const
{
    juce::StringArray lines;
    std::function<void (const juce::TreeViewItem&, int)> add = [&] (const juce::TreeViewItem& item, int depth)
    {
        if (auto* f = dynamic_cast<const FolderItem*> (&item); f != nullptr && &item != treeRoot.get())
            lines.add (juce::String::repeatedString ("  ", depth) + f->getLabel());
        for (int i = 0; i < item.getNumSubItems(); ++i)
            add (*item.getSubItem (i), &item == treeRoot.get() ? 0 : depth + 1);
    };
    if (treeRoot != nullptr)
        add (*treeRoot, 0);
    return lines;
}

void AnalysisLibraryView::showFolder (std::optional<juce::String> folder)
{
    if (folder && folder->isNotEmpty() && ! folders.contains (*folder))
        folder = std::nullopt;
    if (folder == shownFolder)
        return;
    folderChosen (std::move (folder));
    rebuildTree();
}

void AnalysisLibraryView::folderChosen (std::optional<juce::String> folder)
{
    if (folder == shownFolder)
        return;
    shownFolder = std::move (folder);
    list.deselectAllRows();
    say ({});
    updateShown();
}

void AnalysisLibraryView::search (const juce::String& words, bool onlyThisFolder)
{
    onlyHere.setToggleState (onlyThisFolder, juce::dontSendNotification);
    searchBox.setText (words, juce::dontSendNotification);
    updateShown();
}

void AnalysisLibraryView::updateShown()
{
    const auto words = juce::StringArray::fromTokens (searchBox.getText(), true);
    const bool searching = ! words.isEmpty();
    const auto keys = selectedKeys();
    shown.clear();
    for (const auto& e : entries)
    {
        const bool inFolder =
            ! shownFolder ||
            (shownFolder->isEmpty() ? e.folderPath.isEmpty() : AnalysisLibrary::isInside (e.folderPath, *shownFolder));
        if (searching)
        {
            if (onlyHere.getToggleState() && ! inFolder)
                continue;
            if (! std::all_of (words.begin(), words.end(), [&e] (const juce::String& w)
                               { return e.name.containsIgnoreCase (w) || e.folderPath.containsIgnoreCase (w); }))
                continue;
        }
        else if (! inFolder)
            continue;
        shown.push_back (e);
    }
    searchBox.setTextToShowWhenEmpty (shownFolder ? "Search all folders" : "Search", themeOf (*this).get ("textDim"));
    list.updateContent();
    // The songs selected before stay selected, where they are still shown.
    juce::SparseSet<int> rows;
    for (int i = 0; i < (int)shown.size(); ++i)
        if (keys.contains (shown[(size_t)i].key))
            rows.addRange ({ i, i + 1 });
    list.setSelectedRows (rows, juce::dontSendNotification);
    list.repaint();
    updateButtons();
}

void AnalysisLibraryView::selectSongs (const juce::StringArray& keys)
{
    juce::SparseSet<int> rows;
    for (int i = 0; i < (int)shown.size(); ++i)
        if (keys.contains (shown[(size_t)i].key))
            rows.addRange ({ i, i + 1 });
    list.setSelectedRows (rows);
}

juce::StringArray AnalysisLibraryView::selectedKeys() const
{
    juce::StringArray keys;
    for (int i = 0; i < list.getNumSelectedRows(); ++i)
        if (const auto row = list.getSelectedRow (i); row >= 0 && row < (int)shown.size())
            keys.add (shown[(size_t)row].key);
    return keys;
}

void AnalysisLibraryView::say (const juce::String& text, bool problem)
{
    messageIsProblem = problem;
    message.setText (text, juce::dontSendNotification);
    repaint();
}

bool AnalysisLibraryView::newFolder (const juce::String& name)
{
    const auto parent = folderShown();
    const auto path = joined (parent, name.trim());
    const bool named = AnalysisLibrary::cleanFolder (name).isNotEmpty() || name.trim().equalsIgnoreCase ("Unsorted");
    if (auto made = named ? library.createFolder (path) : juce::Result::fail ("Give the folder a name."); made.failed())
    {
        say (made.getErrorMessage(), true);
        return false;
    }
    refresh();
    showFolder (library.findFolder (path));
    say ("Made the folder " + folderLabel (folderShown()) +
         ". Drag songs onto it, or use Move to folder in their "
         "right-click menu.");
    return true;
}

bool AnalysisLibraryView::renameShownFolder (const juce::String& name)
{
    if (! isFolderShown())
        return false;
    const auto from = folderShown();
    const auto to = joined (AnalysisLibrary::parentOf (from), name.trim());
    if (auto renamed = library.renameFolder (from, to); renamed.failed())
    {
        say (renamed.getErrorMessage(), true);
        return false;
    }
    shownFolder = library.findFolder (to);
    refresh();
    say ("Renamed " + from + " to " + folderLabel (shownFolder.value_or ("")) + ".");
    return true;
}

bool AnalysisLibraryView::deleteShownFolder()
{
    if (! isFolderShown())
        return false;
    const auto folder = folderShown();
    const auto parent = AnalysisLibrary::parentOf (folder);
    if (auto deleted = library.deleteFolder (folder); deleted.failed())
    {
        say (deleted.getErrorMessage(), true);
        return false;
    }
    shownFolder = parent;
    refresh();
    say ("Deleted the folder " + folder + ". Its songs are in " + folderLabel (parent) + " now.");
    return true;
}

void AnalysisLibraryView::askAndDeleteShownFolder()
{
    if (! isFolderShown())
        return;
    const auto folder = folderShown();
    const auto songs = countIn (folder);
    const auto parent = folderLabel (AnalysisLibrary::parentOf (folder));
    juce::String what = songs == 0   ? juce::String ("It has no songs.")
                        : songs == 1 ? "Its song is kept and moves to " + parent + "."
                                     : "Its " + juce::String (songs) + " songs are kept and move to " + parent + ".";
    if (std::any_of (folders.begin(), folders.end(),
                     [&folder] (const juce::String& f) { return f.startsWith (folder + "/"); }))
        what += " The folders inside it move there too.";
    juce::AlertWindow::showAsync (juce::MessageBoxOptions()
                                      .withIconType (juce::MessageBoxIconType::QuestionIcon)
                                      .withTitle ("Delete the folder " + AnalysisLibrary::nameOf (folder))
                                      .withMessage (what + " No analysis is deleted.")
                                      .withButton ("Delete the folder")
                                      .withButton ("Cancel")
                                      .withAssociatedComponent (this),
                                  [safe = juce::Component::SafePointer<AnalysisLibraryView> (this), folder] (int result)
                                  {
                                      if (safe != nullptr && result == 1 && safe->shownFolder == folder)
                                          safe->deleteShownFolder();
                                  });
}

bool AnalysisLibraryView::moveSelectedSongs (const juce::String& folder)
{
    const auto keys = selectedKeys();
    if (keys.isEmpty())
        return false;
    if (auto moved = library.moveSongs (keys, folder); moved.failed())
    {
        say (moved.getErrorMessage(), true);
        return false;
    }
    refresh();
    say ("Moved " + (keys.size() == 1 ? juce::String ("1 song") : juce::String (keys.size()) + " songs") + " to " +
         folderLabel (library.findFolder (folder)) + ".");
    return true;
}

bool AnalysisLibraryView::moveFolder (const juce::String& folder, const juce::String& into)
{
    const auto to = joined (into, AnalysisLibrary::nameOf (folder));
    if (to == folder)
        return false;
    if (auto moved = library.renameFolder (folder, to); moved.failed())
    {
        say (moved.getErrorMessage(), true);
        return false;
    }
    if (shownFolder && AnalysisLibrary::isInside (*shownFolder, folder))
        shownFolder = to + shownFolder->substring (folder.length());
    refresh();
    say ("Moved the folder " + AnalysisLibrary::nameOf (folder) + " to " +
         (into.isEmpty() ? juce::String ("the top") : into) + ".");
    return true;
}

void AnalysisLibraryView::listBoxItemClicked (int row, const juce::MouseEvent& e)
{
    if (! e.mods.isPopupMenu() || row < 0 || row >= (int)shown.size())
        return;
    if (! list.isRowSelected (row))
        list.selectRow (row);
    showSongMenu();
}

juce::var AnalysisLibraryView::getDragSourceDescription (const juce::SparseSet<int>& rows)
{
    return rows.isEmpty() ? juce::var() : juce::var (songsDrag);
}

void AnalysisLibraryView::showSongMenu()
{
    const auto keys = selectedKeys();
    if (keys.isEmpty())
        return;
    juce::PopupMenu move;
    int id = 100;
    std::map<int, juce::String> targets;
    targets[id] = {};
    move.addItem (id++, "Unsorted");
    if (! folders.isEmpty())
        move.addSeparator();
    for (auto& folder : folders)
    {
        targets[id] = folder;
        move.addItem (id++,
                      juce::String::repeatedString ("    ", folder.length() - folder.removeCharacters ("/").length()) +
                          AnalysisLibrary::nameOf (folder));
    }
    move.addSeparator();
    move.addItem (1, "New folder...");
    juce::PopupMenu menu;
    if (onOpenSong)
    {
        menu.addItem (4, "Open in Analyzer", keys.size() == 1);
        menu.addSeparator();
    }
    menu.addSubMenu (keys.size() == 1 ? "Move to folder" : "Move " + juce::String (keys.size()) + " songs to folder",
                     move);
    menu.addSeparator();
    menu.addItem (2, keys.size() == 1 ? "Delete its stems" : "Delete their stems");
    menu.addItem (3, "Delete");
    menu.showMenuAsync (juce::PopupMenu::Options().withMousePosition(),
                        [safe = juce::Component::SafePointer<AnalysisLibraryView> (this), targets] (int chosen)
                        {
                            if (safe == nullptr || chosen == 0)
                                return;
                            if (const auto target = targets.find (chosen); target != targets.end())
                                safe->moveSelectedSongs (target->second);
                            else if (chosen == 1)
                                askForName ("New folder", "New folder",
                                            [safe] (const juce::String& name)
                                            {
                                                if (safe == nullptr)
                                                    return;
                                                const auto path = joined (safe->folderShown(), name.trim());
                                                if (auto made = safe->library.createFolder (path); made.failed())
                                                    safe->say (made.getErrorMessage(), true);
                                                else
                                                    safe->moveSelectedSongs (path);
                                            });
                            else if (chosen == 2)
                                safe->stemsButton.triggerClick();
                            else if (chosen == 3)
                                safe->songButton.triggerClick();
                            else if (chosen == 4)
                                safe->openSelectedSong();
                        });
}

void AnalysisLibraryView::showFolderMenu (const std::optional<juce::String>& folder)
{
    juce::PopupMenu menu;
    const bool userFolder = folder && folder->isNotEmpty();
    menu.addItem (1, userFolder ? "New folder inside" : "New folder");
    menu.addItem (2, "Rename...", userFolder);
    menu.addItem (3, "Delete...", userFolder);
    menu.showMenuAsync (juce::PopupMenu::Options().withMousePosition(),
                        [safe = juce::Component::SafePointer<AnalysisLibraryView> (this)] (int chosen)
                        {
                            if (safe == nullptr)
                                return;
                            if (chosen == 1)
                                safe->newFolderButton.triggerClick();
                            else if (chosen == 2)
                                safe->renameFolderButton.triggerClick();
                            else if (chosen == 3)
                                safe->askAndDeleteShownFolder();
                        });
}

void AnalysisLibraryView::askAndDeleteSoundIndex()
{
    if (soundsFolder == juce::File())
        return;
    SavedSounds saved (soundsFolder);
    saved.load();
    if (saved.all().empty())
    {
        deleteSoundIndex();
        return;
    }
    const auto count = (int)saved.all().size();
    juce::AlertWindow::showAsync (
        juce::MessageBoxOptions()
            .withIconType (juce::MessageBoxIconType::QuestionIcon)
            .withTitle ("Delete the sound index")
            .withMessage ("You have " + juce::String (count) + (count == 1 ? " saved sound" : " saved sounds") +
                          " (Save a sound). Keep them? They are measured again by the next Update sound index; "
                          "deleted, they are gone for good.")
            .withButton ("Keep my saved sounds")
            .withButton ("Delete them too")
            .withButton ("Cancel")
            .withAssociatedComponent (this),
        [safe = juce::Component::SafePointer<AnalysisLibraryView> (this)] (int result)
        {
            if (safe != nullptr && result != 0)
                safe->deleteSoundIndex (result == 2);
        });
}

bool AnalysisLibraryView::deleteSoundIndex (bool alsoSavedSounds)
{
    if (soundsFolder == juce::File() || SoundIndexer::isAnyRunning())
        return false;
    SoundIndex index (soundsFolder);
    bool done = index.removeAll();
    if (alsoSavedSounds)
        done = SavedSounds (soundsFolder).removeAll() && done;
    refresh();
    if (onSoundIndexDeleted)
        onSoundIndexDeleted();
    return done;
}

bool AnalysisLibraryView::deleteStems (int row)
{
    if (row < 0 || row >= (int)shown.size())
        return false;
    const bool done = library.removeStems (shown[(size_t)row].key);
    refresh();
    return done;
}

bool AnalysisLibraryView::deleteSong (int row)
{
    if (row < 0 || row >= (int)shown.size())
        return false;
    const bool done = library.removeSong (shown[(size_t)row].key);
    list.deselectAllRows();
    refresh();
    return done;
}

bool AnalysisLibraryView::deleteAllStems()
{
    const bool done = library.removeAllStems();
    refresh();
    return done;
}

bool AnalysisLibraryView::deleteEverything()
{
    const bool done = library.removeAll();
    list.deselectAllRows();
    shownFolder = std::nullopt;
    refresh();
    return done;
}

void AnalysisLibraryView::updateButtons()
{
    const auto keys = selectedKeys();
    openButton.setEnabled (keys.size() == 1);
    songButton.setEnabled (! keys.isEmpty());
    stemsButton.setEnabled (std::any_of (shown.begin(), shown.end(),
                                         [&keys] (auto& e) { return keys.contains (e.key) && e.stemBytes > 0; }));
    allStemsButton.setEnabled (std::any_of (entries.begin(), entries.end(), [] (auto& e) { return e.stemBytes > 0; }));
    everythingButton.setEnabled (! entries.empty());
    soundsButton.setEnabled (soundsFolder != juce::File() && soundsFolder.exists() && ! SoundIndexer::isAnyRunning());
    renameFolderButton.setEnabled (isFolderShown());
    deleteFolderButton.setEnabled (isFolderShown());
    onlyHere.setEnabled (shownFolder.has_value());
}

void AnalysisLibraryView::paintListBoxItem (int row, juce::Graphics& g, int width, int height, bool selected)
{
    if (row < 0 || row >= (int)shown.size())
        return;
    const auto& theme = themeOf (*this);
    const auto& entry = shown[(size_t)row];
    if (selected)
        g.fillAll (theme.get ("accent").withAlpha (0.25f));
    g.setFont (juce::FontOptions (14.0f));
    // Where the song is, when it is not right in the folder shown (All songs, a search, a folder's folders).
    juce::String where;
    if (! folders.isEmpty() && (! shownFolder || entry.folderPath != *shownFolder))
        where = folderLabel (entry.folderPath);
    auto area = juce::Rectangle<int> (6, 0, width - 12, height);
    if (where.isNotEmpty())
    {
        g.setColour (theme.get ("textDim"));
        g.drawFittedText (where, area.removeFromRight (juce::jmin (220, width / 3)), juce::Justification::centredRight,
                          1);
        area.removeFromRight (8);
    }
    g.setColour (entry.current ? theme.get ("text") : theme.get ("textDim"));
    g.drawFittedText (describe (entry), area, juce::Justification::centredLeft, 1);
}

void AnalysisLibraryView::paint (juce::Graphics& g)
{
    const auto& theme = themeOf (*this);
    g.fillAll (theme.get ("panel"));
    intro.setColour (juce::Label::textColourId, theme.get ("textDim"));
    total.setColour (juce::Label::textColourId, theme.get ("text"));
    message.setColour (juce::Label::textColourId, messageIsProblem ? theme.get ("dangerText") : theme.get ("textDim"));
    soundsText.setColour (juce::Label::textColourId, theme.get ("text"));
    list.setColour (juce::ListBox::backgroundColourId, theme.get ("background"));
    tree.setColour (juce::TreeView::backgroundColourId, theme.get ("background"));
    tree.setColour (juce::TreeView::linesColourId, theme.get ("textDim"));
    tree.setColour (juce::TreeView::dragAndDropIndicatorColourId, theme.get ("accent"));
    tree.setColour (juce::TreeView::selectedItemBackgroundColourId, theme.get ("accent").withAlpha (0.0f));
}

void AnalysisLibraryView::resized()
{
    auto area = getLocalBounds().reduced (10);
    intro.setBounds (area.removeFromTop (54));
    auto top = area.removeFromTop (26);
    total.setBounds (top.removeFromLeft (top.getWidth() / 2));
    message.setBounds (top);
    auto buttons = area.removeFromBottom (28);
    area.removeFromBottom (6);
    if (soundsFolder != juce::File())
    {
        auto row = area.removeFromBottom (28);
        soundsButton.setBounds (row.removeFromRight (170).reduced (0, 1));
        soundsText.setBounds (row);
        area.removeFromBottom (6);
    }

    // The folders on the left, with their buttons under them.
    auto left = area.removeFromLeft (juce::jlimit (210, 280, getWidth() * 27 / 100));
    area.removeFromLeft (8);
    auto folderButtons = left.removeFromBottom (28);
    left.removeFromBottom (6);
    tree.setBounds (left);
    const auto third = (folderButtons.getWidth() - 8) / 3;
    newFolderButton.setBounds (folderButtons.removeFromLeft (third + 14).reduced (0, 1));
    folderButtons.removeFromLeft (4);
    renameFolderButton.setBounds (folderButtons.removeFromLeft (third - 7).reduced (0, 1));
    folderButtons.removeFromLeft (4);
    deleteFolderButton.setBounds (folderButtons.reduced (0, 1));

    // The songs on the right, with the search above them.
    auto searchRow = area.removeFromTop (28);
    onlyHere.setBounds (searchRow.removeFromRight (130));
    searchRow.removeFromRight (6);
    searchBox.setBounds (searchRow.reduced (0, 2));
    area.removeFromTop (6);
    list.setBounds (area);

    buttons.removeFromLeft (left.getWidth() + 8);
    if (openButton.isVisible())
    {
        openButton.setBounds (buttons.removeFromLeft (132).reduced (0, 1));
        buttons.removeFromLeft (6);
    }
    for (auto* b : { &stemsButton, &songButton })
    {
        b->setBounds (buttons.removeFromLeft (b == &songButton ? 70 : 120).reduced (0, 1));
        buttons.removeFromLeft (6);
    }
    everythingButton.setBounds (buttons.removeFromRight (132).reduced (0, 1));
    buttons.removeFromRight (6);
    allStemsButton.setBounds (buttons.removeFromRight (122).reduced (0, 1));
}

} // namespace spinus::ui
