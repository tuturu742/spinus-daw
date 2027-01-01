#include <catch2/catch_test_macros.hpp>

#include "commands/CommandRegistry.h"
#include "engine/EngineHost.h"
#include "project/ProjectFiles.h"
#include "ui/About.h"
#include "ui/Browser.h"
#include "ui/LoadingOverlay.h"
#include "ui/MainView.h"
#include "ui/Manual.h"
#include "ui/PaintNow.h"

#include <SpinusVersion.h>

using namespace spinus;
using namespace spinus::ui;

namespace
{
std::unique_ptr<commands::Command> make (const juce::String& name, const juce::String& params)
{
    juce::String error;
    auto command = commands::CommandRegistry::get().create (name, juce::JSON::parse (params), error);
    INFO (error);
    REQUIRE (command != nullptr);
    return command;
}

bool invoke (MainView& view, int command) { return view.getCommandManager().invokeDirectly (command, false); }

/** A main view with a project document in a temporary folder. Questions and file choices are answered
    by the test: the next answers are queued, and each question is recorded. */
struct Ui
{
    Ui()
    {
        view.setMessageBoxHandler (
            [this] (const juce::MessageBoxOptions& options, const std::function<void (int)>& done)
            {
                questions.add (options.getTitle());
                REQUIRE (! answers.empty());
                const auto answer = answers.front();
                answers.erase (answers.begin());
                REQUIRE (answer < options.getNumButtons());
                if (done)
                    done (answer);
            });
        view.setFileChooserHandler (
            [this] (const juce::String& title, const juce::File&, bool, const std::function<void (juce::File)>& done)
            {
                questions.add (title);
                if (chosenFile != juce::File())
                    done (chosenFile);
            });
        view.onQuit = [this] { ++quits; };
    }

    ~Ui() { root.deleteRecursively(); }

    void edit() { REQUIRE (history.perform (make ("pattern.add", R"({"length": 3840})")).wasOk()); }

    juce::File root { juce::File::getSpecialLocation (juce::File::tempDirectory)
                          .getChildFile (juce::String ("spinus-menu-test") + "-" + juce::Uuid().toString()) };
    EngineHost host { { .openAudioDevice = false } };
    Session session { host.getEngine() };
    ProjectDocument document { session, root.getChildFile ("settings") };
    MainView view { session, &document };
    commands::CommandHistory& history = session.getHistory();

    std::vector<int> answers; // button index: 0 is the first button
    juce::StringArray questions;
    juce::File chosenFile;
    int quits = 0;
};

enum SaveQuestion
{
    save = 0,
    dontSave = 1,
    cancel = 2
};
} // namespace

TEST_CASE ("Quitting asks to save unsaved changes", "[ui][document]")
{
    Ui ui;

    // Nothing changed: no question.
    ui.view.quitApp();
    CHECK (ui.questions.isEmpty());
    CHECK (ui.quits == 1);

    ui.edit();
    CHECK (ui.view.getWindowTitle() == "Untitled* - Spinus DAW");

    ui.answers = { cancel };
    REQUIRE (invoke (ui.view, MainView::quit));
    CHECK (ui.questions == juce::StringArray { "Save changes?" });
    CHECK (ui.quits == 1);

    ui.answers = { dontSave };
    ui.view.quitApp();
    CHECK (ui.quits == 2);

    // Save on an untitled project asks where; choosing nothing cancels the quit.
    ui.questions.clear();
    ui.answers = { save };
    ui.view.quitApp();
    CHECK (ui.questions == juce::StringArray { "Save changes?", "Save project as" });
    CHECK (ui.quits == 2);

    ui.answers = { save };
    ui.chosenFile = ui.root.getChildFile ("My Song");
    ui.view.quitApp();
    CHECK (ui.quits == 3);
    CHECK (ui.document.getFolder() == ui.root.getChildFile ("My Song"));
    CHECK (ui.view.getWindowTitle() == "My Song - Spinus DAW");
}

TEST_CASE ("File menu: save, new and open", "[ui][document]")
{
    Ui ui;
    ui.edit();
    ui.chosenFile = ui.root.getChildFile ("Beat");
    REQUIRE (invoke (ui.view, MainView::saveProject)); // untitled: Save asks where
    CHECK (ui.document.getName() == "Beat");
    CHECK (! ui.document.hasUnsavedChanges());
    const auto saved = ui.session.getProject();

    // Ctrl+S saves in place without asking.
    ui.questions.clear();
    ui.edit();
    REQUIRE (invoke (ui.view, MainView::saveProject));
    CHECK (ui.questions.isEmpty());
    CHECK (! ui.document.hasUnsavedEdits());
    const auto savedTwice = ui.session.getProject();

    // New asks about unsaved changes first.
    ui.edit();
    ui.answers = { dontSave };
    REQUIRE (invoke (ui.view, MainView::newProject));
    CHECK (ui.questions == juce::StringArray { "Save changes?" });
    CHECK (ui.document.isUntitled());
    CHECK (ui.session.getProject().patterns.empty());

    // Save As into an existing project folder asks before replacing it.
    ui.edit();
    ui.questions.clear();
    ui.answers = { 1 }; // Cancel
    REQUIRE (invoke (ui.view, MainView::saveProjectAs));
    CHECK (ui.questions == juce::StringArray { "Save project as", "Replace project?" });
    CHECK (ui.document.isUntitled());

    // Open (from the recent list, as the menu does) shows the saved project.
    ui.answers = { dontSave };
    ui.chosenFile = ui.root.getChildFile ("Beat");
    REQUIRE (invoke (ui.view, MainView::openProject));
    CHECK (ui.session.getProject() == savedTwice);
    CHECK (ui.session.getProject() != saved);
    CHECK (ui.view.getWindowTitle() == "Beat - Spinus DAW");
}

TEST_CASE ("A problem opening a project is shown, and the open project stays", "[ui][document]")
{
    Ui ui;
    ui.edit();
    const auto before = ui.session.getProject();

    ui.answers = { 0 }; // OK
    CHECK (! ui.view.openProjectFile (ui.root.getChildFile ("missing")));
    CHECK (ui.questions == juce::StringArray { "Could not open the project" });
    CHECK (ui.session.getProject() == before);
}

TEST_CASE ("A damaged project opens what can be read and says so; saving repairs it", "[ui][document]")
{
    Ui ui;
    const auto folder = ui.root.getChildFile ("Damaged");
    ui.edit();
    REQUIRE (ui.view.saveProjectTo (folder));
    ui.edit();
    const auto autosaved = ui.session.getProject();
    REQUIRE (ui.document.autosave().wasOk());
    ui.document.newProject();

    // Cut off by a crash while it was saved: the autosave opens instead, with a *.
    const auto file = folder.getChildFile ("Damaged.spn");
    REQUIRE (file.replaceWithText (file.loadFileAsString().substring (0, 40)));
    const auto damaged = file.loadFileAsString();
    ui.answers = { 0 }; // OK
    REQUIRE (ui.view.openProjectFile (folder));
    CHECK (ui.questions == juce::StringArray { "The project was damaged" });
    CHECK (ui.session.getProject() == autosaved);
    CHECK (ui.view.getWindowTitle() == "Damaged* - Spinus DAW");
    CHECK (ui.document.describeDamage().contains ("Damaged.spn was damaged and could not be read; Spinus opened "
                                                  "the autosave from"));
    CHECK (file.loadFileAsString() == damaged);

    // Saving repairs it; the damaged file is kept beside it.
    REQUIRE (invoke (ui.view, MainView::saveProject));
    CHECK (folder.getChildFile ("Damaged.spn.damaged").loadFileAsString() == damaged);
    CHECK (ui.view.getWindowTitle() == "Damaged - Spinus DAW");
    ui.document.newProject();
    ui.questions.clear();
    REQUIRE (ui.view.openProjectFile (folder));
    CHECK (ui.questions.isEmpty());
    CHECK (ui.session.getProject() == autosaved);
}

TEST_CASE ("Opening a project whose last session crashed offers the autosave", "[ui][document]")
{
    Ui ui;
    const auto folder = ui.root.getChildFile ("Crashed");
    ui.edit();
    REQUIRE (ui.view.saveProjectTo (folder));
    ui.edit();
    const auto unsaved = ui.session.getProject();
    REQUIRE (ui.document.autosave().wasOk());
    ui.document.newProject();
    folder.getChildFile (".session.lock").replaceWithText ("pid 999999999\n");

    ui.answers = { 0 }; // Recover
    REQUIRE (ui.view.openProjectFile (folder));
    CHECK (ui.questions == juce::StringArray { "Recover your work?" });
    CHECK (ui.session.getProject() == unsaved);
    CHECK (ui.view.getWindowTitle() == "Crashed* - Spinus DAW");

    // Discard opens the saved version instead.
    ui.document.newProject();
    folder.getChildFile (".session.lock").replaceWithText ("pid 999999999\n");
    ui.answers = { 1 };
    REQUIRE (ui.view.openProjectFile (folder));
    CHECK (ui.session.getProject() != unsaved);
    CHECK (ui.session.getProject().patterns.size() == 1);
    CHECK (ui.view.getWindowTitle() == "Crashed - Spinus DAW");
}

TEST_CASE ("A crashed project opened from the file manager is offered for recovery once", "[ui][document]")
{
    Ui ui;
    const auto folder = ui.root.getChildFile ("Crashed");
    ui.edit();
    REQUIRE (ui.view.saveProjectTo (folder)); // also in the recent list, where the start-up check looks
    ui.edit();
    REQUIRE (ui.document.autosave().wasOk());
    ui.document.newProject();
    folder.getChildFile (".session.lock").replaceWithText ("pid 999999999\n");

    // As at start-up: the project given to open, then the check for crashed work. The first question is still
    // open (the real window answers later) when the check runs.
    std::vector<std::function<void (int)>> open;
    ui.view.setMessageBoxHandler (
        [&] (const juce::MessageBoxOptions& options, const std::function<void (int)>& done)
        {
            ui.questions.add (options.getTitle());
            open.push_back (done);
        });
    REQUIRE (ui.view.openProjectFile (folder));
    ui.view.offerRecovery();
    CHECK (ui.questions == juce::StringArray { "Recover your work?" });

    REQUIRE (open.size() == 1);
    open.front() (0); // Recover
    CHECK (ui.view.getWindowTitle() == "Crashed* - Spinus DAW");
}

TEST_CASE ("A project open in another Spinus is known before a second one opens it", "[ui][document]")
{
    Ui ui;
    const auto folder = ui.root.getChildFile ("Open");
    REQUIRE (ui.view.saveProjectTo (folder));
    CHECK (ProjectDocument::isOpenInSpinus (folder));
    CHECK (ProjectDocument::isOpenInSpinus (folder.getChildFile ("Open.spn")));

    ui.document.newProject();
    CHECK (! ProjectDocument::isOpenInSpinus (folder));
    CHECK (! ProjectDocument::isOpenInSpinus (ui.root.getChildFile ("Missing")));
}

TEST_CASE ("A failed save says why and what to do next", "[ui][document]")
{
#if ! JUCE_WINDOWS
    Ui ui;
    const auto locked = ui.root.getChildFile ("Locked");
    REQUIRE (locked.createDirectory());
    REQUIRE (locked.setReadOnly (true));
    if (locked.hasWriteAccess())
        SKIP ("Read-only folders can be written here (running as root?)");

    juce::String message;
    ui.view.setMessageBoxHandler ([&] (const juce::MessageBoxOptions& options, const std::function<void (int)>&)
                                  { message = options.getMessage(); });
    CHECK (! ui.view.saveProjectTo (locked.getChildFile ("Song")));
    INFO (message);
    CHECK (message.contains ("no permission to write in " + locked.getFullPathName()));
    CHECK (message.contains ("Your work is still open"));
    CHECK (message.contains ("Save as..."));
    locked.setReadOnly (false);
#endif
}

TEST_CASE ("Without a project document the project commands are disabled", "[ui][document]")
{
    EngineHost host { { .openAudioDevice = false } };
    Session session { host.getEngine() };
    MainView view { session };

    juce::ApplicationCommandInfo info (0);
    for (auto id : { MainView::newProject, MainView::openProject, MainView::saveProject, MainView::saveProjectAs })
    {
        view.getCommandInfo (id, info);
        CHECK (((unsigned)info.flags & (unsigned)juce::ApplicationCommandInfo::isDisabled) != 0);
    }
    CHECK (view.getWindowTitle() == "Spinus DAW");
}

TEST_CASE ("After a plugin crash: offered to run it separately; a failed plugin can be reloaded", "[ui][sandbox]")
{
    Ui ui;
    plugins::SandboxList list (ui.root.getChildFile ("run-separately.json"));
    ui.session.setSandboxList (&list);

    // "Not now": nothing changes, and what comes next still runs.
    bool next = false;
    ui.answers = { 1 };
    ui.view.offerToRunSeparately ("CLAP:/plugins/Boom.clap", "Boom", [&] { next = true; });
    CHECK (ui.questions.strings.getLast() == "Run Boom in a separate process?");
    CHECK (next);
    CHECK (! list.contains ("CLAP:/plugins/Boom.clap"));

    // "Run separately": remembered.
    ui.answers = { 0 };
    ui.view.offerToRunSeparately ("CLAP:/plugins/Boom.clap", "Boom", {});
    CHECK (list.contains ("CLAP:/plugins/Boom.clap"));

    // A failure notice asks; "Leave it off" does nothing.
    ui.answers = { 1 };
    ui.view.showPluginFailure (model::DeviceId { 99 });
    CHECK (ui.questions.strings.getLast() == "A plugin stopped working");
    ui.session.setSandboxList (nullptr);
}

namespace
{
/** A demo folder with songs that load (empty projects), as the packages install them, and a README beside. */
juce::File makeDemoFolder (const juce::File& at)
{
    for (auto name : { "Night Drive", "Siskin", "Acid Morning" })
        REQUIRE (project::saveProject (at.getChildFile (name), {}).wasOk());
    at.getChildFile ("README.md").replaceWithText ("# Demo songs");
    return at;
}

juce::StringArray rowTexts (Browser& browser, Browser::RowKind kind, const juce::String& key = {})
{
    juce::StringArray texts;
    for (auto& r : browser.getRows())
        if (r.kind == kind && (key.isEmpty() || r.key == key))
            texts.add (r.text);
    return texts;
}

int rowOf (Browser& browser, const juce::String& text)
{
    const auto& rows = browser.getRows();
    for (size_t i = 0; i < rows.size(); ++i)
        if (rows[i].text == text)
            return (int)i;
    FAIL ("no row " << text);
    return -1;
}
} // namespace

TEST_CASE ("The Browser lists the demo songs; opening one opens a copy in the Music folder", "[ui][document][demo]")
{
    Ui ui;
    const auto demos = makeDemoFolder (ui.root.getChildFile ("share/spinus/demo"));
    const auto music = ui.root.getChildFile ("Music");
    ui.view.setDemoFolders (demos, music);
    auto& browser = ui.view.getBrowser();

    // Every song in the demo folder, Siskin first.
    CHECK (rowTexts (browser, Browser::RowKind::project, "demo") ==
           juce::StringArray { "Siskin (demo)", "Acid Morning (demo)", "Night Drive (demo)" });

    // Unsaved changes are asked about first; then the copy opens.
    ui.edit();
    ui.answers = { dontSave };
    browser.useRow (rowOf (browser, "Night Drive (demo)"));
    CHECK (ui.questions == juce::StringArray { "Save changes?" });
    CHECK (ui.document.getFolder() == music.getChildFile ("Night Drive"));
    CHECK (ui.view.getWindowTitle() == "Night Drive - Spinus DAW");
    CHECK (ui.view.getHintBar().getText().contains ("your own copy"));
    ui.document.dispatchPendingMessages(); // the Browser lists what was opened

    // Again: the same copy, said so. The first song by itself.
    ui.document.newProject();
    REQUIRE (ui.view.openDemo (demos.getChildFile ("Night Drive")));
    CHECK (ui.document.getFolder() == music.getChildFile ("Night Drive"));
    CHECK (ui.view.getHintBar().getText().contains ("your copy"));
    REQUIRE (ui.view.openTheDemoSong());
    CHECK (ui.document.getFolder() == music.getChildFile ("Siskin"));

    // The copies are the user's own projects, in Music: listed there once Music is a folder of projects.
    REQUIRE (ui.view.getBrowser().addProjectFolder (music));
    ui.view.getBrowser().getProjects().waitForScan();
    CHECK (ui.view.getBrowser().getProjects().getAllProjects().size() == 2);

    // No demo songs: none listed, and the problem is shown.
    ui.document.newProject();
    ui.view.setDemoFolders (ui.root.getChildFile ("missing"), music);
    CHECK (rowTexts (browser, Browser::RowKind::project, "demo").isEmpty());
    ui.answers = { 0 };
    CHECK (! ui.view.openTheDemoSong());
    CHECK (ui.questions[ui.questions.size() - 1] == "Could not open the demo song");
}

TEST_CASE ("Projects in the Browser's folders open from there", "[ui][document][projects]")
{
    Ui ui;
    ui.view.setDemoFolders (ui.root.getChildFile ("no demos"), ui.root.getChildFile ("Music"));
    auto& browser = ui.view.getBrowser();
    browser.setProjectsFile (ui.root.getChildFile ("settings/projects.json"));
    const auto songs = ui.root.getChildFile ("Songs");
    REQUIRE (songs.createDirectory());
    REQUIRE (browser.addProjectFolder (songs));
    browser.getProjects().waitForScan();

    // Saved into a folder of projects: listed there at once. Elsewhere: not listed (Open recent has it).
    ui.edit();
    REQUIRE (ui.view.saveProjectTo (songs.getChildFile ("Beat")));
    ui.document.dispatchPendingMessages();
    ui.document.newProject();
    ui.edit();
    REQUIRE (ui.view.saveProjectTo (songs.getChildFile ("Ballad")));
    ui.document.dispatchPendingMessages();
    ui.document.newProject();
    ui.edit();
    REQUIRE (ui.view.saveProjectTo (ui.root.getChildFile ("Elsewhere/Sketch")));
    ui.document.dispatchPendingMessages();
    CHECK (rowTexts (browser, Browser::RowKind::project) == juce::StringArray { "Ballad", "Beat" });
    CHECK (rowTexts (browser, Browser::RowKind::group).contains ("Songs  (2)"));

    // Double-click opens it, after asking about unsaved changes.
    ui.edit();
    ui.answers = { dontSave };
    browser.useRow (rowOf (browser, "Ballad"));
    CHECK (ui.questions == juce::StringArray { "Save changes?" });
    CHECK (ui.document.getName() == "Ballad");

    // Searching finds projects by name.
    browser.setSearchText ("bal");
    CHECK (rowTexts (browser, Browser::RowKind::project) == juce::StringArray { "Ballad" });
    browser.setSearchText ({});

    // One that is gone drops out; one removed from the list stays hidden.
    ui.document.newProject();
    songs.getChildFile ("Beat").deleteRecursively();
    browser.getProjects().rescan();
    browser.getProjects().waitForScan();
    CHECK (rowTexts (browser, Browser::RowKind::project) == juce::StringArray { "Ballad" });
    browser.getProjects().remove (songs.getChildFile ("Ballad"));
    browser.getProjects().rescan();
    browser.getProjects().waitForScan();
    CHECK (rowTexts (browser, Browser::RowKind::project).isEmpty());
    CHECK (songs.getChildFile ("Ballad").isDirectory());

    // Another folder of projects: its subfolders as a tree, closed at first; a project's own folder is only a
    // project, never a subfolder.
    const auto library = ui.root.getChildFile ("Library");
    REQUIRE (project::saveProject (library.getChildFile ("2024/Summer"), {}).wasOk());
    REQUIRE (project::saveProject (library.getChildFile ("2024/Live/Encore"), {}).wasOk());
    REQUIRE (project::saveProject (library.getChildFile ("Winter"), {}).wasOk());
    REQUIRE (library.getChildFile ("Empty").createDirectory());
    REQUIRE (browser.addProjectFolder (library));
    browser.getProjects().waitForScan();
    CHECK (rowTexts (browser, Browser::RowKind::group).contains ("Library  (3)"));
    CHECK (rowTexts (browser, Browser::RowKind::projectFolder) == juce::StringArray { "2024  (2)" });
    CHECK (rowTexts (browser, Browser::RowKind::project) == juce::StringArray { "Winter" });
    browser.toggleProjectFolder (library.getChildFile ("2024"));
    CHECK (rowTexts (browser, Browser::RowKind::projectFolder) == juce::StringArray { "2024  (2)", "Live  (1)" });
    CHECK (rowTexts (browser, Browser::RowKind::project) == juce::StringArray { "Summer", "Winter" });
    browser.toggleProjectFolder (library.getChildFile ("2024/Live"));
    CHECK (rowTexts (browser, Browser::RowKind::project) == juce::StringArray { "Encore", "Summer", "Winter" });
    CHECK (browser.getRows()[(size_t)rowOf (browser, "Encore")].depth == 3);
    CHECK (browser.getRows()[(size_t)rowOf (browser, "Summer")].depth == 2);
    CHECK (browser.getRows()[(size_t)rowOf (browser, "Winter")].depth == 1);
    CHECK (rowTexts (browser, Browser::RowKind::action).contains ("+ Add a folder of projects..."));

    // Searching opens the subfolders the projects found are in, and leaves out the others.
    browser.toggleProjectFolder (library.getChildFile ("2024"));
    browser.setSearchText ("enc");
    CHECK (rowTexts (browser, Browser::RowKind::projectFolder) == juce::StringArray { "2024  (1)", "Live  (1)" });
    CHECK (rowTexts (browser, Browser::RowKind::project) == juce::StringArray { "Encore" });
    browser.setSearchText ({});
    browser.toggleOpen ("projects.folder:" + library.getFullPathName());
    CHECK (! rowTexts (browser, Browser::RowKind::project).contains ("Summer"));
}

TEST_CASE ("Help: the Manual (F1), the log folder and About Spinus", "[ui][help]")
{
    Ui ui;
    const auto help = ui.view.getMenuBarNames().indexOf ("Help");
    REQUIRE (help >= 0);
    juce::Array<int> items;
    const auto menu = ui.view.getMenuForIndex (help, "Help");
    for (juce::PopupMenu::MenuItemIterator i (menu); i.next();)
        if (i.getItem().itemID != 0)
            items.add (i.getItem().itemID);
    CHECK (items == juce::Array<int> { MainView::showManual, MainView::reportProblem, MainView::openLogFolder,
                                       MainView::showAbout });

    // F1 opens the manual (no other command has it).
    auto* mappings = ui.view.getCommandManager().getKeyMappings();
    CHECK (mappings->getKeyPressesAssignedToCommand (MainView::showManual)
               .contains (juce::KeyPress (juce::KeyPress::F1Key)));
    CHECK (mappings->findCommandForKeyPress (juce::KeyPress (juce::KeyPress::F1Key)) == MainView::showManual);

    // Both open, without AI.
    ui.view.setManualFolder (juce::File (SPINUS_TEST_FILES_DIR).getSiblingFile ("docs/user"));
    REQUIRE (invoke (ui.view, MainView::showManual));
    REQUIRE (ManualWindow::getOpen() != nullptr);
    CHECK (ManualWindow::getOpen()->getManual().getPages().size() > 30);
    REQUIRE (invoke (ui.view, MainView::showAbout));
    REQUIRE (AboutSpinus::getOpen() != nullptr);
    CHECK (AboutSpinus::getOpen()->getText().contains (versionString));
    ManualWindow::closeWindow();
    AboutSpinus::closeWindow();
    CHECK (ManualWindow::getOpen() == nullptr);
}

TEST_CASE ("Help > Report a problem makes the report file, then opens the bug page and shows the file on OK",
           "[ui][help][report]")
{
    Ui ui;
    ui.view.reportFolder = ui.root.getChildFile ("reports");
    juce::StringArray opened;
    juce::Array<juce::File> shown;
    ui.view.openUrl = [&] (const juce::URL& url) { opened.add (url.toString (true)); };
    ui.view.showFile = [&] (const juce::File& file) { shown.add (file); };

    // Cancel: the file is made (it says where), nothing opens.
    ui.answers = { 1 };
    REQUIRE (invoke (ui.view, MainView::reportProblem));
    CHECK (ui.questions.strings.getLast() == "Report a problem");
    CHECK (ui.view.reportFolder.findChildFiles (juce::File::findFiles, false, "spinus-report-*.zip").size() == 1);
    CHECK (opened.isEmpty());

    // Open the page: GitHub's bug form with the version, and the newest report file.
    ui.answers = { 0 };
    REQUIRE (invoke (ui.view, MainView::reportProblem));
    REQUIRE (opened.size() == 1);
    CHECK (opened[0].contains ("template=bug.yml"));
    CHECK (opened[0].contains (juce::URL::addEscapeChars (versionString, true)));
    REQUIRE (shown.size() == 1);
    CHECK (shown[0].existsAsFile());
    CHECK (shown[0].getParentDirectory() == ui.view.reportFolder);
}

TEST_CASE ("Opening a project shows a small card with a bar until it is open", "[ui][document]")
{
    Ui ui;
    ui.view.setSize (1000, 700);
    REQUIRE (ui.history
                 .perform (make ("channel.add",
                                 R"({"name": "Keys", "instrument": {"kind": "stock", "stockType": "spinus.sampler"}})"))
                 .wasOk());
    ui.chosenFile = ui.root.getChildFile ("Song");
    REQUIRE (invoke (ui.view, MainView::saveProject));

    auto overlay = [&ui]() -> juce::Component*
    {
        for (auto* child : ui.view.getChildren())
            if (dynamic_cast<LoadingOverlay*> (child) != nullptr)
                return child;
        return nullptr;
    };
    REQUIRE (overlay() != nullptr);
    CHECK (! overlay()->isVisible());

    // While each plugin loads, the overlay is up, over the whole window (showing it as it was, with a small card).
    juce::StringArray seen;
    auto shown = ui.session.onLoadProgress;
    ui.session.onLoadProgress = [&] (int done, int total, const juce::String& what)
    {
        shown (done, total, what);
        seen.add (what);
        CHECK (overlay()->isVisible());
        CHECK (overlay()->getBounds() == ui.view.getLocalBounds());
        // The bar shows the count straight away, with no timer (the message loop is busy).
        auto* bar = dynamic_cast<LoadingOverlay*> (overlay());
        REQUIRE (bar != nullptr);
        CHECK (bar->getFilledPart().getWidth() == juce::roundToInt (312.0 * done / total));
    };
    REQUIRE (ui.view.openProjectFile (ui.root.getChildFile ("Song")));
    CHECK (seen.contains ("Sampler on Keys"));
    CHECK (! overlay()->isVisible());
}

TEST_CASE ("The loading bar draws the count it is given, without waiting for a timer", "[ui][document]")
{
    struct Window : juce::Component
    {
        void paint (juce::Graphics& g) override { g.fillAll (juce::Colours::red); }
    } window;
    LoadingOverlay overlay;
    window.setSize (800, 600);
    window.addChildComponent (overlay);

    overlay.start ("Song");
    CHECK (overlay.isVisible());
    CHECK (overlay.getBounds() == window.getLocalBounds());
    // No count yet: a quarter-width block somewhere in the bar, which sits in the bottom right corner.
    CHECK (overlay.getFilledPart().getWidth() == 78);
    CHECK (overlay.getFilledPart().getX() >= 800 - 16 - 340);
    CHECK (overlay.getFilledPart().getY() > 600 - 140);

    overlay.setProgress (1, 4, "Sampler on Keys");
    const auto filled = overlay.getFilledPart();
    CHECK (filled.getWidth() == 78); // a quarter of the 312 pixel bar

    // Painted (as paintNow paints it) the filled part has the bar colour and the rest does not.
    const auto image = overlay.createComponentSnapshot (overlay.getLocalBounds());
    const auto y = filled.getCentreY();
    CHECK (image.getPixelAt (filled.getX() + 50, y) != image.getPixelAt (filled.getRight() + 150, y));
    CHECK (image.getPixelAt (filled.getX() + 50, y) == image.getPixelAt (filled.getX() + 20, y));
    // Around the card, the window as it looked when opening began.
    CHECK (image.getPixelAt (100, 100) == juce::Colours::red);

    overlay.finish();
    CHECK (! overlay.isVisible());
    paintNow (overlay); // no window: nothing to do, and no crash
}

TEST_CASE ("Work that waits for a window to be on the screen still runs without one", "[ui][document]")
{
    // A test has no screen: the wait ends at its time limit.
    juce::Component component;
    CHECK (! isOnScreen (component));
    bool ran = false;
    callWhenOnScreen (component, [&ran] { ran = true; }, 100);
    CHECK (! ran);
    juce::MessageManager::getInstance()->runDispatchLoopUntil (400);
    CHECK (ran);

    // Not at all once the component is gone.
    auto gone = std::make_unique<juce::Component>();
    bool ranForGone = false;
    callWhenOnScreen (*gone, [&ranForGone] { ranForGone = true; }, 100);
    gone = nullptr;
    juce::MessageManager::getInstance()->runDispatchLoopUntil (400);
    CHECK (! ranForGone);
}

TEST_CASE ("An autosave warning stays until Retry or Save As succeeds", "[ui][document][save-safety]")
{
    Ui ui;
    ui.view.setSize (1100, 690);
    const auto folder = ui.root.getChildFile ("Song");
    REQUIRE (ui.document.saveAs (folder).wasOk());
    ui.edit();
    REQUIRE (ui.document.autosave().wasOk());
    const auto previous = ui.document.getLastAutosave();
    const auto blocked = folder.getChildFile (".autosave");
    REQUIRE (blocked.moveFileTo (folder.getChildFile ("earlier")));
    REQUIRE (blocked.replaceWithText ("blocked"));
    ui.edit();
    REQUIRE (ui.document.autosave().failed());
    ui.document.dispatchPendingMessages();
    auto* warning = dynamic_cast<juce::Label*> (ui.view.findChildWithID ("autosaveWarning"));
    REQUIRE (warning != nullptr);
    CHECK (warning->isVisible());
    CHECK (warning->getText().contains (previous.formatted ("%H:%M:%S")));
    ui.view.getHintBar().showMessage ("Hover over the warning for the full file path.");
    CHECK (warning->isVisible());
    SECTION ("retry")
    {
        auto* button = dynamic_cast<juce::TextButton*> (ui.view.findChildWithID ("retryAutosave"));
        REQUIRE (button != nullptr);
        button->onClick();
        CHECK (warning->isVisible());
        REQUIRE (blocked.deleteFile());
        button->onClick();
        CHECK (ui.document.hasUnsavedEdits());
    }
    SECTION ("save elsewhere")
    {
        auto* button = dynamic_cast<juce::TextButton*> (ui.view.findChildWithID ("autosaveSaveAs"));
        REQUIRE (button != nullptr);
        ui.chosenFile = ui.root.getChildFile ("Elsewhere");
        button->onClick();
        CHECK (ui.document.getFolder() == ui.chosenFile);
        CHECK_FALSE (ui.document.hasUnsavedEdits());
    }
    ui.document.dispatchPendingMessages();
    CHECK_FALSE (warning->isVisible());
    CHECK (ui.document.getAutosaveError().isEmpty());
}

TEST_CASE ("Switching a playing project leaves the toolbar and Space in control of the new song",
           "[ui][document][transport]")
{
    Ui ui;
    ui.view.setSize (1280, 800);
    ui.view.setVisible (true);
    ui.edit();
    REQUIRE (ui.document.saveAs (ui.root.getChildFile ("First")).wasOk());
    ui.edit();
    REQUIRE (ui.document.saveAs (ui.root.getChildFile ("Second")).wasOk());
    ui.session.setMode (Session::Mode::song);

    juce::Button* play = nullptr;
    for (auto* panel : ui.view.getChildren())
        for (auto* child : panel->getChildren())
            if (auto* button = dynamic_cast<juce::Button*> (child);
                button != nullptr && button->getCommandID() == MainView::playStop)
                play = button;
    REQUIRE (play != nullptr);
    auto click = [&]
    {
        const auto centre = ui.view.getLocalPoint (play, play->getLocalBounds().getCentre());
        REQUIRE (ui.view.getComponentAt (centre) == play);
        REQUIRE (play->isEnabled());
        const auto wasPlaying = ui.session.isPlaying();
        play->triggerClick();
        // JUCE posts the click behind pending layout work, which can take longer under ASan.
        const auto deadline = juce::Time::getMillisecondCounterHiRes() + 3000.0;
        while (ui.session.isPlaying() == wasPlaying && juce::Time::getMillisecondCounterHiRes() < deadline)
            juce::MessageManager::getInstance()->runDispatchLoopUntil (20);
    };
    auto space = [&]
    {
        auto* keys = ui.view.getCommandManager().getKeyMappings();
        REQUIRE (keys->keyPressed (juce::KeyPress (juce::KeyPress::spaceKey), &ui.view));
    };
    for (const auto* name : { "First", "Second" })
    {
        ui.session.play();
        REQUIRE (ui.session.isPlaying());
        REQUIRE (ui.view.openProjectFile (ui.root.getChildFile (name)));
        REQUIRE_FALSE (ui.session.isPlaying());
        click();
        REQUIRE (ui.session.isPlaying());
        space();
        REQUIRE_FALSE (ui.session.isPlaying());
        space();
        REQUIRE (ui.session.isPlaying());
        click();
        REQUIRE_FALSE (ui.session.isPlaying());
    }
}
