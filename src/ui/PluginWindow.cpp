#include "PluginWindow.h"
#include "Theme.h"
#include "Shortcuts.h"

#include "WindowStacking.h"
#include "engine/EngineHost.h"
#include "session/BuiltInPresets.h"
#include "session/SlicesToPattern.h"

namespace spinus::ui
{

namespace te = tracktion;

namespace
{
/** The editor is a 1 x 1 stand-in for a window the plugin shows itself (set by JUCE's patched LV2 host,
    cmake/juce/Lv2ExternalUi.inc, and by RemoteEditor for such a plugin in a separate process). */
bool isExternalWindow (const juce::Component& editor) { return (bool)editor.getProperties()["externalWindow"]; }

/** The plugin's editor, or a generic one with a slider per parameter when it has none. */
class EditorContent final : public te::Plugin::EditorComponent
{
public:
    EditorContent (te::ExternalPlugin& p, const juce::String& title) : plugin (p)
    {
        if (auto* instance = plugin.getAudioPluginInstance())
        {
            editor.reset (instance->createEditorAndMakeActive());
            // A plugin window that is a window of its own (an LV2 "external UI", also from a plugin in a separate
            // process): its title is the device's, and it opens by itself.
            if (editor != nullptr && isExternalWindow (*editor))
                editor->setName (title);
            if (editor == nullptr)
                editor = std::make_unique<juce::GenericAudioProcessorEditor> (*instance);
            addAndMakeVisible (*editor);
            setSize (juce::jmax (8, editor->getWidth()), juce::jmax (8, editor->getHeight()));
        }
    }

    ~EditorContent() override
    {
        // JUCE leaves this to the host: until told, the plugin thinks its editor is still open and
        // refuses to create another one (the next window would only show sliders).
        if (editor != nullptr)
            if (auto* instance = plugin.getAudioPluginInstance())
                instance->editorBeingDeleted (editor.get());
        editor.reset();
    }

    bool isValid() const noexcept { return editor != nullptr; }
    bool hasExternalWindow() const { return editor != nullptr && isExternalWindow (*editor); }

    bool allowWindowResizing() override { return editor != nullptr && editor->isResizable(); }
    juce::ComponentBoundsConstrainer* getBoundsConstrainer() override
    {
        return editor != nullptr ? editor->getConstrainer() : nullptr;
    }
    bool isEditorResizable() override { return allowWindowResizing(); }

    void resized() override
    {
        if (editor != nullptr && allowWindowResizing())
            editor->setBounds (getLocalBounds());
    }

    void childBoundsChanged (juce::Component* child) override
    {
        // The plugin resized its editor (e.g. a CLAP request_resize): follow it.
        if (child == editor.get())
            setSize (juce::jmax (8, editor->getWidth()), juce::jmax (8, editor->getHeight()));
    }

private:
    te::ExternalPlugin& plugin;
    std::unique_ptr<juce::AudioProcessorEditor> editor;
};
} // namespace

//==============================================================================
PluginWindow::PluginWindow (te::Plugin& p, const juce::String& title, juce::Component* owner)
    : juce::DocumentWindow (title, Theme::current().get ("background"), juce::DocumentWindow::closeButton, false),
      plugin (p)
{
    setUsingNativeTitleBar (true);

    if (auto* external = dynamic_cast<te::ExternalPlugin*> (&plugin))
    {
        if (auto content = std::make_unique<EditorContent> (*external, title); content->isValid())
        {
            externalWindow = content->hasExternalWindow();
            editor = std::move (content);
        }
    }

    if (editor == nullptr)
        return;

    setContentNonOwned (editor.get(), true);
    if (externalWindow)
    {
        // The plugin shows its own window; this one stays off the screen, holding the editor while that window
        // is open. When the user closes the plugin's window, the editor closes this one
        // (userTriedToCloseWindow), as its close button would.
        return;
    }
    setResizable (editor->allowWindowResizing(), false);
    if (editor->allowWindowResizing())
        setConstrainer (editor->getBoundsConstrainer());

    setTopLeftPosition (plugin.windowState->choosePositionForPluginWindow());
    shortcuts::addTo (*this);
    addToDesktop();
    if (owner != nullptr)
        keepAboveOwner (*this, *owner);
    trackBounds = true;
}

PluginWindow::~PluginWindow()
{
    shortcuts::removeFrom (*this);
    trackBounds = false;
    plugin.edit.flushPluginStateIfNeeded (plugin);
    clearContentComponent();
    editor.reset();
}

void PluginWindow::closeButtonPressed() { plugin.windowState->closeWindowExplicitly(); }

void PluginWindow::moved()
{
    if (trackBounds)
        plugin.windowState->lastWindowBounds = getBounds();
}

void PluginWindow::install (Session& session, juce::Component* owner)
{
    EngineHost::setPluginWindowFactory (session.getEdit().engine,
                                        [&session, owner = juce::Component::SafePointer<juce::Component> (owner)] (
                                            te::Plugin& plugin) -> std::unique_ptr<juce::Component>
                                        {
                                            auto device = session.getAdapter().findDevice (plugin);
                                            if (device)
                                                session.noteDeviceWindowShown (*device);
                                            connectSlicesToPattern (session, plugin);
                                            connectBuiltInPresets (session, plugin);
                                            auto title = device ? session.getDeviceTitle (*device) : juce::String();
                                            // Every plugin, Surge XT too, shows its own editor as its makers designed
                                            // it.
                                            auto window = std::make_unique<PluginWindow> (
                                                plugin, title.isNotEmpty() ? title : plugin.getName(),
                                                owner.getComponent());
                                            if (! window->hasEditor())
                                                return {};
                                            return window;
                                        });
}

void PluginWindow::uninstall (Session& session) { EngineHost::setPluginWindowFactory (session.getEdit().engine, {}); }

} // namespace spinus::ui
