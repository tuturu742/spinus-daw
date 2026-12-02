#include <catch2/catch_test_macros.hpp>

#include "ai/AiService.h"
#include "commands/CommandRegistry.h"
#include "engine/EngineHost.h"
#include "plugins/PluginDownloads.h"
#include "plugins/windows/WindowsPlugins.h"
#include "ui/About.h"
#include "ui/AiSettingsDialog.h"
#include "ui/CheckpointCompare.h"
#include "ui/ExportDialog.h"
#include "ui/MainView.h"
#include "ui/Manual.h"
#include "ui/PluginDownloadDialog.h"
#include "ui/WindowsPluginsDialog.h"

#include <set>

using namespace spinus;
using namespace spinus::ui;

// Every item of the main window's menus (File, Edit, View, Options, Help) either does something, or is greyed out
// in a state where it can't: without a project document, AI, the free plugins or Windows plugins, with nothing to
// undo or redo, nothing moved to automate, no saved layouts or recent projects.

namespace
{
struct Item
{
    juce::String path; // "File > Open recent > Clear recent projects"
    int id = 0;        // the command, or the item's own number (recent projects)
    bool isCommand = false, enabled = false;
    std::function<void()> action;
};

void collect (const juce::PopupMenu& menu, const juce::String& path, std::vector<Item>& items)
{
    for (juce::PopupMenu::MenuItemIterator i (menu); i.next();)
    {
        const auto& item = i.getItem();
        if (item.isSeparator || item.isSectionHeader)
            continue;
        const auto here = path + " > " + item.text;
        if (item.subMenu != nullptr)
        {
            // A sub-menu with nothing in it is greyed out.
            if (item.isEnabled)
                CHECK (item.subMenu->getNumItems() > 0);
            collect (*item.subMenu, here, items);
            continue;
        }
        items.push_back ({ here, item.itemID, item.commandManager != nullptr, item.isEnabled, item.action });
    }
}

std::vector<Item> allItems (MainView& view)
{
    std::vector<Item> items;
    const auto names = view.getMenuBarNames();
    for (int m = 0; m < names.size(); ++m)
        collect (view.getMenuForIndex (m, names[m]), names[m], items);
    return items;
}

std::set<juce::String> disabledItems (MainView& view)
{
    std::set<juce::String> paths;
    for (auto& item : allItems (view))
        if (! item.enabled)
            paths.insert (item.path);
    return paths;
}

std::unique_ptr<commands::Command> make (const juce::String& name, const juce::String& params)
{
    juce::String error;
    auto command = commands::CommandRegistry::get().create (name, juce::JSON::parse (params), error);
    INFO (error);
    REQUIRE (command != nullptr);
    return command;
}

/** What a command might change, to tell that it did something. */
juce::String stateOf (MainView& view, Session& session, ProjectDocument* document, int questions, int quits)
{
    juce::String s;
    juce::Array<juce::CommandID> ids;
    view.getAllCommands (ids);
    for (auto id : ids)
    {
        juce::ApplicationCommandInfo info (id);
        view.getCommandInfo (id, info);
        s << (((unsigned)info.flags & (unsigned)juce::ApplicationCommandInfo::isTicked) != 0 ? "1" : "0");
    }
    s << "|" << view.getHintBar().getText() << "|" << juce::TopLevelWindow::getNumTopLevelWindows() << "|"
      << juce::ModalComponentManager::getInstance()->getNumModalComponents() << "|"
      << (document != nullptr ? document->getRecentProjects().size() : 0) << "|"
      << session.getHistory().getUndoDescriptions().size() << "|" << session.getHistory().getRedoDescriptions().size()
      << "|" << questions << "|" << quits << "|" << view.getWindowTitle() << "|" << (int)session.getMode() << "|"
      << view.getWindowLayouts().getNames().joinIntoString (",") << "|"
      << view.getCurrentLayout().toXmlString().hashCode64();
    return s;
}

juce::Array<juce::Component*> windowsNow()
{
    juce::Array<juce::Component*> list;
    for (int i = 0; i < juce::TopLevelWindow::getNumTopLevelWindows(); ++i)
        list.add (juce::TopLevelWindow::getTopLevelWindow (i));
    return list;
}

/** Closes the windows a command opened. */
void closeWindows (const juce::Array<juce::Component*>& before)
{
    ExportDialog::closeWindow();
    ManualWindow::closeWindow();
    AboutSpinus::closeWindow();
    AiSettingsDialog::closeWindow();
    WindowsPluginsDialog::closeWindow();
    PluginDownloadDialog::closeWindow();
    for (auto* window : windowsNow())
        if (! before.contains (window))
            delete window; // launchAsync's dialogs and alert windows: they own their content
    juce::MessageManager::getInstance()->runDispatchLoopUntil (20);
}

struct Fixture
{
    Fixture (bool withDocument, bool withServices)
    {
        root.createDirectory();
        if (withDocument)
            document = std::make_unique<ProjectDocument> (session, root.getChildFile ("settings"));
        view = std::make_unique<MainView> (session, document.get());
        if (withServices)
        {
            ai = std::make_unique<ai::AiService> (root.getChildFile ("ai"));
            downloads = std::make_unique<plugins::PluginDownloads> (root.getChildFile ("plugins"));
            windows = std::make_unique<plugins::WindowsPlugins> (root.getChildFile ("windows"));
            view->setAiService (ai.get());
            view->setPluginDownloads (downloads.get(), {});
            view->setWindowsPlugins (windows.get(), {});
            view->getCommandManager().commandStatusChanged();
        }
        view->setSize (1280, 800);
        view->setMessageBoxHandler (
            [this] (const juce::MessageBoxOptions& options, const std::function<void (int)>& done)
            {
                ++questions;
                titles.add (options.getTitle());
                // The last button: Cancel where there is one.
                if (done)
                    done (juce::jmax (0, options.getNumButtons() - 1));
            });
        view->setFileChooserHandler (
            [this] (const juce::String& title, const juce::File&, bool, const std::function<void (juce::File)>&)
            {
                ++questions;
                titles.add (title); // cancelled: no file chosen
            });
        view->onQuit = [this] { ++quits; };
        view->reportFolder = root.getChildFile ("reports");
        view->openUrl = [this] (const juce::URL&) { ++questions; };
        view->showFile = [this] (const juce::File&) { ++questions; };
        view->setManualFolder (juce::File (SPINUS_TEST_FILES_DIR).getSiblingFile ("docs/user"));
        view->setLayoutsFile (root.getChildFile ("layouts.json"));
    }

    ~Fixture()
    {
        view = nullptr;
        if (ai != nullptr)
            ai->setEnabled (false);
        document = nullptr;
        root.deleteRecursively();
    }

    /** Invokes every enabled item of every menu: each one must do something. Help > Open log folder is left
        out: it opens the system's file manager. */
    void invokeEveryEnabledItem (const std::set<int>& skip = {})
    {
        const auto before = windowsNow();
        for (auto& item : allItems (*view))
        {
            if (! item.enabled || skip.contains (item.id) || item.id == MainView::openLogFolder)
                continue;
            INFO (item.path);
            if (item.isCommand)
            {
                // An earlier item may have changed what this one can do (Undo removes what was moved last).
                juce::ApplicationCommandInfo info (item.id);
                view->getCommandInfo (item.id, info);
                if (((unsigned)info.flags & (unsigned)juce::ApplicationCommandInfo::isDisabled) != 0)
                    continue;
            }
            const auto was = stateOf (*view, session, document.get(), questions, quits);
            if (item.isCommand)
                CHECK (view->getCommandManager().invokeDirectly (item.id, false));
            else if (item.action)
                item.action();
            else if (auto* bar = menuBar(); bar != nullptr && bar->getModel() != nullptr)
                bar->getModel()->menuItemSelected (item.id, 0); // File > Open recent's projects
            else
                FAIL ("an enabled item with neither a command nor an action");
            // Right away too: a dialog has its window now (headless, a modal one is dismissed at once).
            const auto right = stateOf (*view, session, document.get(), questions, quits);
            juce::MessageManager::getInstance()->runDispatchLoopUntil (20);
            const auto after = stateOf (*view, session, document.get(), questions, quits);
            CHECK ((right != was || after != was));
            closeWindows (before);
        }
    }

    juce::MenuBarComponent* menuBar() const
    {
        for (auto* child : view->getChildren())
            if (auto* bar = dynamic_cast<juce::MenuBarComponent*> (child))
                return bar;
        return nullptr;
    }

    juce::File root = juce::File::getSpecialLocation (juce::File::tempDirectory)
                          .getChildFile ("spinus-menus-" + juce::Uuid().toString());
    EngineHost host { { .openAudioDevice = false } };
    Session session { host.getEngine() };
    std::unique_ptr<ProjectDocument> document;
    std::unique_ptr<ai::AiService> ai;
    std::unique_ptr<plugins::PluginDownloads> downloads;
    std::unique_ptr<plugins::WindowsPlugins> windows;
    std::unique_ptr<MainView> view;
    int questions = 0, quits = 0;
    juce::StringArray titles;
};
} // namespace

TEST_CASE ("Menus: every item works, or is greyed out when it can't (no project document, AI or plugins)",
           "[ui][menus]")
{
    Fixture f (false, false);
    const auto items = allItems (*f.view);
    REQUIRE (items.size() > 30);

    // Each item is named, and each command has its description (the hint bar shows it).
    for (auto& item : items)
    {
        INFO (item.path);
        CHECK (item.path.fromLastOccurrenceOf (" > ", false, false).trim().isNotEmpty());
        if (item.isCommand)
        {
            juce::ApplicationCommandInfo info (item.id);
            f.view->getCommandInfo (item.id, info);
            CHECK (info.shortName.isNotEmpty());
            CHECK (info.description.isNotEmpty());
        }
    }

    // Greyed out: what needs a project document, the AI service, the free plugins or Windows plugins; Undo and
    // Redo with nothing to undo; automating with nothing moved; layouts not saved yet; finding missing audio files
    // with none missing.
    const auto disabled = disabledItems (*f.view);
    std::set<juce::String> expected { "File > New",
                                      "File > Open...",
                                      "File > Open recent",
                                      "File > Save",
                                      "File > Save as...",
                                      "Edit > Undo",
                                      "Edit > Redo",
                                      "Options > Get free plugins...",
                                      "Options > AI...",
                                      "File > Find missing audio files...",
                                      "Edit > Checkpoints > Create new checkpoint...",
                                      "Edit > Checkpoints > Rename this checkpoint...",
                                      "Edit > Checkpoints > Remove this checkpoint...",
                                      "Edit > Checkpoints > Compare checkpoints...",
                                      "Edit > Checkpoints > Switch back" };
#if JUCE_LINUX || JUCE_BSD
    expected.insert ("Options > Windows plugins...");
#endif
    for (auto& path : disabled)
    {
        INFO (path);
        CHECK ((expected.contains (path) || path.startsWith ("Edit > Create automation clip") ||
                path.startsWith ("View > Layouts > Delete layout")));
    }
    for (auto& path : expected)
    {
        INFO (path);
        CHECK ((disabled.contains (path) || path == "File > Open recent")); // a sub-menu: checked in collect
    }

    // A greyed-out command does nothing from its keyboard shortcut either.
    for (auto& item : items)
        if (item.isCommand && ! item.enabled)
        {
            INFO (item.path);
            const auto was = stateOf (*f.view, f.session, nullptr, f.questions, f.quits);
            CHECK (! f.view->getCommandManager().invokeDirectly (item.id, false));
            CHECK (stateOf (*f.view, f.session, nullptr, f.questions, f.quits) == was);
        }

    // And everything else does something.
    f.invokeEveryEnabledItem();
}

TEST_CASE ("Menus: with a project, AI and plugins set up, every item works; undo, redo and automate follow the state",
           "[ui][menus]")
{
    Fixture f (true, true);

    // A recent project and a saved layout fill their sub-menus.
    REQUIRE (f.session.getHistory().perform (make ("pattern.add", R"({"length": 3840})")).wasOk());
    REQUIRE (f.view->saveProjectTo (f.root.getChildFile ("Song")));
    f.view->getWindowLayouts().save ("Mine", f.view->getCurrentLayout());
    REQUIRE (f.session.getHistory().perform (make ("pattern.add", R"({"length": 3840})")).wasOk());
    f.session.getHistory().undo(); // something to undo and to redo

    auto disabled = disabledItems (*f.view);
    for (auto& path : disabled)
    {
        INFO (path);
        // No checkpoints yet: only Create new checkpoint is there.
        CHECK ((path.startsWith ("Edit > Create automation clip") || path.startsWith ("View > Layouts > Layout ") ||
                path == "Edit > Checkpoints > Rename this checkpoint..." ||
                path == "Edit > Checkpoints > Remove this checkpoint..." ||
                path == "Edit > Checkpoints > Compare checkpoints..." || path == "Edit > Checkpoints > Switch back" ||
                path == "File > Find missing audio files...")); // none missing
    }
    CHECK (! disabled.contains ("Edit > Checkpoints > Create new checkpoint..."));
    bool recentListed = false;
    for (auto& item : allItems (*f.view))
        recentListed = recentListed || item.path.startsWith ("File > Open recent > Song");
    CHECK (recentListed);

    // A new change: nothing to redo. A fader moved: Automate is there.
    REQUIRE (f.session.getHistory().perform (make ("channel.add", R"({"name": "Lead"})")).wasOk());
    model::ParameterTarget fader;
    fader.channel = f.session.getProject().channels.back().id;
    f.session.noteMovedControl (fader);
    f.view->getCommandManager().commandStatusChanged();
    disabled = disabledItems (*f.view);
    CHECK (disabled.contains ("Edit > Redo"));
    for (auto& path : disabled)
        CHECK (! path.startsWith ("Edit > Create automation clip"));

    // Everything enabled does something. Quit is answered with Cancel when there are unsaved changes; the
    // demo's recent project is opened last (it replaces the project).
    f.invokeEveryEnabledItem();
}

TEST_CASE ("Edit > Checkpoints: the list, switching asks about changes in no checkpoint, comparing, switching back",
           "[ui][menus][checkpoints]")
{
    Fixture f (true, false);
    auto setVolume = [&] (double dB)
    {
        REQUIRE (f.session.getHistory()
                     .perform (make ("insert.set", "{\"insert\": 1, \"volumeDb\": " + juce::String (dB) + "}"))
                     .wasOk());
    };
    auto volume = [&]
    { return juce::roundToInt (f.session.getProject().mixer.master.volumeDb * 10.0f); }; // tenths of a dB
    auto listed = [&]
    {
        juce::StringArray names;
        for (auto& item : allItems (*f.view))
            if (item.path.startsWith ("Edit > Checkpoints > ") && ! item.isCommand)
                names.add (
                    (item.enabled ? "" : "(off) ") +
                    item.path.fromLastOccurrenceOf (" > ", false, false).upToFirstOccurrenceOf ("   (", false, false));
        return names;
    };

    // Untitled: creating one says to save first.
    CHECK (! f.view->createCheckpointNamed ("Mix A"));
    CHECK (f.titles.contains ("Could not create the checkpoint"));

    REQUIRE (f.view->saveProjectTo (f.root.getChildFile ("Song")));
    setVolume (-3.0);
    REQUIRE (f.view->createCheckpointNamed ("Mix A"));
    setVolume (-6.0);
    REQUIRE (f.view->createCheckpointNamed ("Mix B"));
    CHECK (listed() == juce::StringArray { "Mix B", "Mix A" }); // newest first
    CHECK (f.view->getHintBar().getText().startsWith ("Checkpoint Mix B created"));

    const auto all = f.document->getCheckpoints();
    REQUIRE (all.size() == 2);

    // Nothing changed since Mix B: switching to Mix A asks nothing.
    const auto asked = f.questions;
    f.view->switchToCheckpoint (all[0]);
    CHECK (f.questions == asked);
    CHECK (volume() == -30);
    CHECK (
        f.view->getHintBar().getText().startsWith ("Now at the checkpoint Mix A. Ctrl+Alt+B switches back to Mix B"));
    CHECK (f.view->getWindowTitle().contains ("*"));

    // With a change that is in no checkpoint, it asks; Cancel (the test's answer) leaves everything.
    setVolume (-12.0);
    f.view->switchToCheckpoint (all[1]);
    CHECK (f.questions == asked + 1);
    CHECK (f.titles[f.titles.size() - 1] == "Keep your changes in a checkpoint?");
    CHECK (volume() == -120);

    // "Switch without keeping" switches.
    f.view->setMessageBoxHandler (
        [] (const juce::MessageBoxOptions& options, const std::function<void (int)>& done)
        {
            REQUIRE (options.getNumButtons() == 3);
            CHECK (options.getButtonText (0) == "Create a checkpoint first");
            done (1);
        });
    f.view->switchToCheckpoint (all[1]);
    CHECK (volume() == -60);

    // Switch back (Ctrl+Alt+B) goes to the one before, and again returns.
    REQUIRE (f.view->getCommandManager().invokeDirectly (MainView::switchBackCheckpoint, false));
    CHECK (volume() == -30);
    REQUIRE (f.view->getCommandManager().invokeDirectly (MainView::switchBackCheckpoint, false));
    CHECK (volume() == -60);

    // Compare: the last two to start with; then one against the project as it is now.
    const auto before = windowsNow();
    REQUIRE (f.view->getCommandManager().invokeDirectly (MainView::compareCheckpoints, false));
    auto* compare = dynamic_cast<CheckpointCompare*> (f.view->getCheckpointCompare());
    REQUIRE (compare != nullptr);
    CHECK (compare->getChoices().size() == 3);
    CHECK (compare->getShownText().contains ("Mixer: Master"));
    CHECK (compare->getShownText().contains ("volume -3.0 dB -> -6.0 dB"));
    setVolume (-7.5);
    compare->choose ("Mix B", {});
    CHECK (compare->getShownText().contains ("volume -6.0 dB -> -7.5 dB"));
    compare->choose ("Mix B", "Mix B");
    CHECK (compare->getShownText() == "Choose two different versions to compare.");
    closeWindows (before);
    CHECK (f.view->getCheckpointCompare() == nullptr);

    // Removing the checkpoint the project is at: asked first, and the project stays as it is.
    f.view->setMessageBoxHandler (
        [] (const juce::MessageBoxOptions& options, const std::function<void (int)>& done)
        {
            CHECK (options.getTitle() == "Remove the checkpoint?");
            done (0);
        });
    REQUIRE (f.view->getCommandManager().invokeDirectly (MainView::removeCheckpoint, false));
    CHECK (listed() == juce::StringArray { "Mix A" });
    CHECK (volume() == -75);
    CHECK (! f.view->getCommandManager().invokeDirectly (MainView::removeCheckpoint, false)); // at none now
}
