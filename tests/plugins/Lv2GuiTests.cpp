#include <catch2/catch_test_macros.hpp>

#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_gui_basics/juce_gui_basics.h>

#include <cmath>
#include <iostream>

// LV2 plugin windows (UIs) that misbehave as real ones do must never take Spinus down: a UI that cannot open
// leaves the plugin without an editor (Spinus then shows its generic one), and one that opens works. The UIs
// are in tests/plugins/Lv2UiTestPlugin.c; JUCE's LV2 host is patched in cmake/SpinusJuce.cmake.

#if defined(SPINUS_TEST_LV2_UI_BUNDLE)

namespace
{
std::unique_ptr<juce::AudioPluginInstance> loadLv2 (juce::LV2PluginFormat& format, const juce::String& bundle,
                                                    const juce::String& uri)
{
    juce::OwnedArray<juce::PluginDescription> found;
    format.findAllTypesForFile (found, bundle);
    for (auto* d : found)
        if (d->fileOrIdentifier == uri)
        {
            juce::String error;
            auto plugin = format.createInstanceFromDescription (*d, 48000.0, 512, error);
            INFO (error);
            return plugin;
        }
    return nullptr;
}

std::unique_ptr<juce::AudioPluginInstance> loadTest (juce::LV2PluginFormat& format, const char* kind)
{
    return loadLv2 (format, SPINUS_TEST_LV2_UI_BUNDLE, juce::String ("urn:spinus:test:lv2-ui#") + kind);
}

bool haveDisplay() { return juce::SystemStats::getEnvironmentVariable ("DISPLAY", {}).isNotEmpty(); }

/** Opens the editor on screen for a moment, as Spinus's plugin window does, then closes it. */
void showBriefly (juce::AudioPluginInstance& plugin, juce::AudioProcessorEditor& editor)
{
    {
        juce::DocumentWindow window (plugin.getName(), juce::Colours::black, 0);
        window.setUsingNativeTitleBar (true);
        window.setContentNonOwned (&editor, true);
        window.setVisible (true);
        juce::MessageManager::getInstance()->runDispatchLoopUntil (200);
        window.clearContentComponent();
    }
    plugin.editorBeingDeleted (&editor);
}
} // namespace

TEST_CASE ("An LV2 UI that needs a feature Spinus lacks is never opened", "[plugins][lv2-gui]")
{
    juce::LV2PluginFormat format;
    auto plugin = loadTest (format, "unsupported");
    REQUIRE (plugin != nullptr);
    CHECK (! plugin->hasEditor());
    std::unique_ptr<juce::AudioProcessorEditor> editor (plugin->createEditorAndMakeActive());
    CHECK (editor == nullptr); // Spinus's plugin window shows the generic editor
}

TEST_CASE ("An LV2 UI that fails to open leaves the plugin without an editor", "[plugins][lv2-gui]")
{
    if (! haveDisplay())
        SKIP ("no X display");

    juce::LV2PluginFormat format;
    auto plugin = loadTest (format, "fails");
    REQUIRE (plugin != nullptr);
    CHECK (plugin->hasEditor()); // known only on opening
    for (int attempt = 0; attempt < 2; ++attempt)
    {
        std::unique_ptr<juce::AudioProcessorEditor> editor (plugin->createEditorAndMakeActive());
        CHECK (editor == nullptr); // Spinus's plugin window shows the generic editor
        CHECK (plugin->getActiveEditor() == nullptr);
        CHECK (! plugin->hasEditor()); // from then on
    }

    // The plugin still plays.
    plugin->prepareToPlay (48000.0, 512);
    juce::AudioBuffer<float> audio (juce::jmax (1, plugin->getTotalNumOutputChannels()), 512);
    juce::MidiBuffer midi;
    plugin->processBlock (audio, midi);
    plugin->releaseResources();
}

TEST_CASE ("An LV2 UI without the extension data its .ttl lists opens (DrumGizmo's crash)", "[plugins][lv2-gui]")
{
    if (! haveDisplay())
        SKIP ("no X display");

    // Its .ttl lists ui:resize, but extension_data returns NULL for it: JUCE read through that pointer.
    juce::LV2PluginFormat format;
    auto plugin = loadTest (format, "null-resize");
    REQUIRE (plugin != nullptr);
    REQUIRE (plugin->hasEditor());
    for (int attempt = 0; attempt < 2; ++attempt) // closing and opening again works
    {
        std::unique_ptr<juce::AudioProcessorEditor> editor (plugin->createEditorAndMakeActive());
        REQUIRE (editor != nullptr);
        CHECK (editor->getWidth() == 320); // the UI's own window
        CHECK (editor->getHeight() == 200);
        showBriefly (*plugin, *editor);
    }
}

TEST_CASE ("An LV2 UI that needs instance-access gets its plugin", "[plugins][lv2-gui]")
{
    if (! haveDisplay())
        SKIP ("no X display");

    // The UI only opens when the instance-access data is its own plugin's LV2_Handle.
    juce::LV2PluginFormat format;
    auto plugin = loadTest (format, "instance-access");
    REQUIRE (plugin != nullptr);
    REQUIRE (plugin->hasEditor());
    std::unique_ptr<juce::AudioProcessorEditor> editor (plugin->createEditorAndMakeActive());
    REQUIRE (editor != nullptr);
    showBriefly (*plugin, *editor);
}

namespace
{
/** What the test plugin's external UIs were asked to do (Lv2UiTestPlugin.c), counted since the plugin library
    was loaded. */
struct ExternalUiStats
{
    int instances = 0, shows = 0, hides = 0, runs = 0, cleanups = 0, visible = 0;
    float lastGain = -1.0f;
    juce::String humanId;
};

juce::DynamicLibrary& testUiLibrary()
{
    // The library lilv loaded: opening it again gives the same one, with the same counts.
    static juce::DynamicLibrary library (juce::String (SPINUS_TEST_LV2_UI_BUNDLE) + "/test-ui.so");
    return library;
}

ExternalUiStats externalUiStats()
{
    using Get = void (*) (int*, float*, const char**);
    auto* get = reinterpret_cast<Get> (testUiLibrary().getFunction ("spinus_test_external_ui_stats"));
    REQUIRE (get != nullptr);
    int s[6] {};
    float gain = 0;
    const char* id = nullptr;
    get (s, &gain, &id);
    return { s[0], s[1], s[2], s[3], s[4], s[5], gain, juce::String::fromUTF8 (id) };
}

void callTestUi (const char* name)
{
    auto* f = reinterpret_cast<void (*)()> (testUiLibrary().getFunction (name));
    REQUIRE (f != nullptr);
    f();
}

void pump (int ms) { juce::MessageManager::getInstance()->runDispatchLoopUntil (ms); }

/** Stands in for the host's plugin window, which the editor asks to close when the user closed the UI's. */
struct CloseCatcher final : juce::Component
{
    void userTriedToCloseWindow() override { asked = true; }
    bool asked = false;
};
} // namespace

TEST_CASE ("An LV2 plugin whose only window is an external UI shows it as a window of its own", "[plugins][lv2-gui]")
{
    juce::LV2PluginFormat format;
    auto plugin = loadTest (format, "external");
    REQUIRE (plugin != nullptr);
    REQUIRE (plugin->hasEditor());

    const auto before = externalUiStats();
    std::unique_ptr<juce::AudioProcessorEditor> editor (plugin->createEditorAndMakeActive());
    REQUIRE (editor != nullptr);
    CHECK ((bool)editor->getProperties()["externalWindow"]); // Spinus keeps its own window off the screen
    CHECK (editor->getWidth() == 1);
    CHECK (externalUiStats().instances == before.instances + 1);
    CHECK (externalUiStats().shows == before.shows); // not before its first timer tick

    // The title, given before it shows: the UI opens again with it as plugin_human_id.
    editor->setName ("Spinus LV2 UI test (external) - Master");
    CHECK (externalUiStats().instances == before.instances + 2);
    CHECK (externalUiStats().cleanups == before.cleanups + 1);
    CHECK (externalUiStats().humanId == "Spinus LV2 UI test (external) - Master");

    CloseCatcher window;
    window.addAndMakeVisible (*editor);
    pump (300);
    auto now = externalUiStats();
    CHECK (now.shows == before.shows + 1);
    CHECK (now.visible == 1);
    CHECK (now.runs > before.runs + 3);              // run() about 30 times a second
    CHECK (std::abs (now.lastGain - 0.5f) < 0.001f); // the plugin's values reached the UI

    // The plugin's values go to the UI as they change...
    plugin->getParameters()[0]->setValueNotifyingHost (0.25f);
    pump (200);
    CHECK (std::abs (externalUiStats().lastGain - 0.25f) < 0.001f);

    // ...and the UI's to the plugin, also after the plugin was made again for playing (the UI opens again,
    // with the new instance, and shows again).
    plugin->prepareToPlay (48000.0, 512);
    now = externalUiStats();
    CHECK (now.hides == before.hides + 1);
    CHECK (now.instances == before.instances + 3);
    CHECK (now.visible == 1);
    using WriteGain = void (*) (float);
    auto* writeGain = reinterpret_cast<WriteGain> (testUiLibrary().getFunction ("spinus_test_external_ui_write_gain"));
    REQUIRE (writeGain != nullptr);
    writeGain (0.75f);
    pump (200);
    juce::AudioBuffer<float> audio (juce::jmax (1, plugin->getTotalNumOutputChannels()), 512);
    juce::MidiBuffer midi;
    plugin->processBlock (audio, midi);
    CHECK (std::abs (plugin->getParameters()[0]->getValue() - 0.75f) < 0.001f);

    // The user closes the UI's window: the host's window is asked to close, and the UI is not run again.
    callTestUi ("spinus_test_external_ui_close");
    pump (200);
    CHECK (window.asked);
    const auto runsAfterClose = externalUiStats().runs;
    pump (200);
    CHECK (externalUiStats().runs == runsAfterClose);

    window.removeChildComponent (editor.get());
    plugin->editorBeingDeleted (editor.get());
    editor = nullptr;
    now = externalUiStats();
    CHECK (now.hides == before.hides + 1); // it hid its window itself
    CHECK (now.cleanups == before.cleanups + 3);
    CHECK (now.instances == now.cleanups);
    plugin->releaseResources();

    // It opens again.
    editor.reset (plugin->createEditorAndMakeActive());
    REQUIRE (editor != nullptr);
    editor->setName ("Spinus LV2 UI test (external) - Master");
    pump (200);
    CHECK (externalUiStats().visible == 1);
    plugin->editorBeingDeleted (editor.get());
    editor = nullptr;
}

TEST_CASE ("Closing an LV2 external UI from the host hides it", "[plugins][lv2-gui]")
{
    juce::LV2PluginFormat format;
    auto plugin = loadTest (format, "old-external"); // the older ui:external
    REQUIRE (plugin != nullptr);
    const auto before = externalUiStats();
    {
        std::unique_ptr<juce::AudioProcessorEditor> editor (plugin->createEditorAndMakeActive());
        REQUIRE (editor != nullptr);
        CHECK ((bool)editor->getProperties()["externalWindow"]);
        CHECK (externalUiStats().humanId == plugin->getName()); // no title given: the plugin's name
        pump (800);                                             // it shows after half a second
        CHECK (externalUiStats().visible == 1);
        plugin->editorBeingDeleted (editor.get());
    }
    const auto now = externalUiStats();
    CHECK (now.visible == 0);
    CHECK (now.hides == before.hides + 1);
    CHECK (now.cleanups == before.cleanups + 1);

    // A plugin removed while its window is open closes it too.
    std::unique_ptr<juce::AudioProcessorEditor> editor (plugin->createEditorAndMakeActive());
    REQUIRE (editor != nullptr);
    pump (100);
    plugin->editorBeingDeleted (editor.get());
    editor = nullptr;
    plugin = nullptr;
    CHECK (externalUiStats().visible == 0);
    CHECK (externalUiStats().instances == externalUiStats().cleanups);
}

TEST_CASE ("An LV2 plugin with an X11 UI and an external UI embeds the X11 one", "[plugins][lv2-gui]")
{
    if (! haveDisplay())
        SKIP ("no X display");

    juce::LV2PluginFormat format;
    auto plugin = loadTest (format, "both");
    REQUIRE (plugin != nullptr);
    const auto before = externalUiStats();
    std::unique_ptr<juce::AudioProcessorEditor> editor (plugin->createEditorAndMakeActive());
    REQUIRE (editor != nullptr);
    CHECK (! (bool)editor->getProperties()["externalWindow"]);
    CHECK (editor->getWidth() == 320); // the X11 UI's window
    CHECK (externalUiStats().instances == before.instances);
    showBriefly (*plugin, *editor);
}

TEST_CASE ("An LV2 external UI that fails to open leaves the generic editor", "[plugins][lv2-gui]")
{
    juce::LV2PluginFormat format;
    auto plugin = loadTest (format, "external-fails");
    REQUIRE (plugin != nullptr);
    CHECK (plugin->hasEditor()); // known only on opening
    std::unique_ptr<juce::AudioProcessorEditor> editor (plugin->createEditorAndMakeActive());
    CHECK (editor == nullptr); // Spinus's plugin window shows the generic editor
    CHECK (! plugin->hasEditor());
}

TEST_CASE ("DrumGizmo's window opens, when DrumGizmo is installed", "[plugins][lv2-gui]")
{
    const juce::File bundle ("/usr/lib/lv2/drumgizmo.lv2");
    if (! bundle.getChildFile ("manifest.ttl").existsAsFile())
        SKIP ("DrumGizmo (LV2) is not installed");
    if (! haveDisplay())
        SKIP ("no X display");
#if defined(__SANITIZE_ADDRESS__)
    // DrumGizmo 0.9.20 itself frees with delete what it allocated with new[] (in setSamplerate). To check
    // Spinus's side by hand: ASAN_OPTIONS=alloc_dealloc_mismatch=0 SPINUS_LV2_DRUMGIZMO_ASAN=1 spinus_tests ...
    if (juce::SystemStats::getEnvironmentVariable ("SPINUS_LV2_DRUMGIZMO_ASAN", {}).isEmpty())
        SKIP ("DrumGizmo's own code fails AddressSanitizer's checks");
#endif

    juce::LV2PluginFormat format;
    auto plugin = loadLv2 (format, "http://drumgizmo.org/lv2", "http://drumgizmo.org/lv2");
    REQUIRE (plugin != nullptr);
    REQUIRE (plugin->hasEditor());
    for (int attempt = 0; attempt < 2; ++attempt)
    {
        std::unique_ptr<juce::AudioProcessorEditor> editor (plugin->createEditorAndMakeActive());
        REQUIRE (editor != nullptr);
        CHECK (editor->getWidth() > 100);
        CHECK (editor->getHeight() > 100);
        showBriefly (*plugin, *editor);
    }
}

TEST_CASE ("Every installed LV2 plugin window opens and closes", "[.manual]")
{
    // For checking this computer's LV2 plugins by hand: spinus_tests "Every installed LV2 plugin window*"
    // (SPINUS_LV2_SHOW_MS=3000 keeps each window up for a screenshot).
    const int showMs = juce::SystemStats::getEnvironmentVariable ("SPINUS_LV2_SHOW_MS", "200").getIntValue();
    juce::LV2PluginFormat format;
    juce::StringArray seen;
    const auto folders = format.getDefaultLocationsToSearch();
    for (int i = 0; i < folders.getNumPaths(); ++i)
        for (const auto& entry :
             juce::RangedDirectoryIterator (folders[i], false, "*.lv2", juce::File::findDirectories))
        {
            juce::OwnedArray<juce::PluginDescription> found;
            format.findAllTypesForFile (found, entry.getFile().getFullPathName());
            for (auto* d : found)
            {
                if (seen.contains (d->fileOrIdentifier))
                    continue;
                seen.add (d->fileOrIdentifier);
                juce::String error;
                auto plugin = format.createInstanceFromDescription (*d, 48000.0, 512, error);
                if (plugin == nullptr || ! plugin->hasEditor())
                    continue;
                std::unique_ptr<juce::AudioProcessorEditor> editor (plugin->createEditorAndMakeActive());
                std::cout << d->name << " (" << d->fileOrIdentifier << "): "
                          << (editor != nullptr
                                  ? juce::String (editor->getWidth()) + "x" + juce::String (editor->getHeight())
                                  : juce::String ("no window, generic editor"))
                          << "\n"
                          << std::flush;
                if (editor != nullptr)
                {
                    juce::DocumentWindow window (d->name, juce::Colours::black, 0);
                    window.setUsingNativeTitleBar (true);
                    window.setContentNonOwned (editor.get(), true);
                    window.setVisible (true);
                    juce::MessageManager::getInstance()->runDispatchLoopUntil (showMs);
                    window.clearContentComponent();
                    plugin->editorBeingDeleted (editor.get());
                }
            }
        }
}

#endif
