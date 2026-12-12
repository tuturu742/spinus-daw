/*
    Spinus: LV2 plugin windows of the "external UI" kind, for JUCE 9's LV2 host.

    Included by the patched copy of juce_LV2PluginFormat.cpp (cmake/SpinusJuce.cmake), inside
    namespace juce::lv2_host, just before OptionalEditor. JUCE only embeds a UI of the platform's kind
    (ui:X11UI on Linux); a plugin whose only window is an external UI (the KXStudio extension,
    http://kxstudio.sf.net/ns/lv2ext/external-ui#Widget, or the older http://lv2plug.in/ns/extensions/ui#external)
    then got the host's generic editor. Such a UI opens a top-level window of its own: the host calls its
    show(), hide() and run() (regularly, on the message thread), and the UI says when the user closed it
    (ui_closed). Everything else (port events both ways, instance-access, URID map) is as for an embedded UI.

    The editor JUCE hands out for such a UI is a 1 x 1 component with the property "externalWindow" set,
    which the host keeps off the screen: Spinus's plugin window stays hidden (src/ui/PluginWindow.cpp) and
    spinus-plugin-host does not embed it (src/plugins/sandbox/SandboxHost.cpp). setName() gives the UI's
    window its title (plugin_human_id; the UI is opened again with it) and shows it at the editor's next
    timer tick; without a name it shows after half a second, titled with the plugin's name.
    When the user closes it, the editor's top-level component is asked to close (userTriedToCloseWindow),
    so the host's plugin window closes as if its own close button was pressed.

    Nothing here runs on the audio thread.
*/

/*  The external UI extension's structs (lv2_external_ui.h, public domain), declared here as the LV2 SDK in
    JUCE does not have them. The old ui:external has the same layout. */
struct SpinusExternalUiWidget
{
    void (*run)  (SpinusExternalUiWidget*);
    void (*show) (SpinusExternalUiWidget*);
    void (*hide) (SpinusExternalUiWidget*);
};

struct SpinusExternalUiHost
{
    void (*ui_closed) (LV2UI_Controller);
    const char* plugin_human_id;
};

static constexpr const char* spinusExternalUiWidgetUri    = "http://kxstudio.sf.net/ns/lv2ext/external-ui#Widget";
static constexpr const char* spinusExternalUiHostUri      = "http://kxstudio.sf.net/ns/lv2ext/external-ui#Host";
static constexpr const char* spinusOldExternalUiUri       = "http://lv2plug.in/ns/extensions/ui#external";
static constexpr const char* spinusMakeResidentUri        = "http://lv2plug.in/ns/extensions/ui#makeResident";

/*  The UI the plugin's window uses: the embeddable one JUCE chose, or else an external UI. */
struct SpinusUiChoice
{
    String bundleUri;
    UiDescriptor descriptor;
    bool external = false;
};

static bool spinusUiFeaturesAvailable (World& world, const LilvUI* ui)
{
    auto available = UiFeatureUris::getFeatureUris();

    for (const auto* uri : { spinusExternalUiWidgetUri, spinusExternalUiHostUri, spinusOldExternalUiUri, spinusMakeResidentUri })
        available.push_back (uri);

    const auto required = world.findNodes (lilv_ui_get_uri (ui), world.newUri (LV2_CORE__requiredFeature).get(), nullptr);

    for (const auto* node : required)
    {
        const auto uri = String::fromUTF8 (lilv_node_as_uri (node));

        if (std::find (available.begin(), available.end(), uri) == available.end())
            return false;
    }

    return true;
}

static SpinusUiChoice spinusChooseUi (World& world, const Plugin& plugin, String bundleUri, UiDescriptor descriptor)
{
    // JUCE's choice, an embeddable UI, comes first.
    if (descriptor.get() != nullptr)
        return { std::move (bundleUri), std::move (descriptor), false };

    const Uis uis { plugin.get() };

    for (const auto* ui : uis)
    {
        const auto isExternal = lilv_ui_is_a (ui, world.newUri (spinusExternalUiWidgetUri).get())
                                || lilv_ui_is_a (ui, world.newUri (spinusOldExternalUiUri).get());

        if (! isExternal)
            continue;

        const auto* uiUri = lilv_ui_get_uri (ui);
        lilv_world_load_resource (world.get(), uiUri);

        if (! spinusUiFeaturesAvailable (world, ui))
            continue;

        auto* libraryPath = lilv_file_uri_parse (lilv_node_as_uri (lilv_ui_get_binary_uri (ui)), nullptr);

        if (libraryPath == nullptr)
            continue;

        UiDescriptor found { UiDescriptorArgs{}.withLibraryPath (String::fromUTF8 (libraryPath))
                                               .withUiUri (lilv_node_as_uri (uiUri)) };
        lilv_free (libraryPath);

        if (found.get() == nullptr)
            continue;

        return { String::fromUTF8 (lilv_node_as_uri (lilv_ui_get_bundle_uri (ui))), std::move (found), true };
    }

    return { std::move (bundleUri), std::move (descriptor), false };
}

//==============================================================================
class SpinusExternalEditor final : public AudioProcessorEditor,
                                   public UiEventListener,
                                   private PhysicalResizeListener,
                                   private Timer
{
public:
    SpinusExternalEditor (World& worldIn,
                          AudioPluginInstance& p,
                          UiDescriptor& uiDescriptorIn,
                          TouchListener& touchListenerIn,
                          EditorListener& listenerIn,
                          ProcessorToUi& channelIn,
                          InstanceWithSupports& instanceIn,
                          const String& uiBundleUriIn)
        : AudioProcessorEditor (p),
          world (worldIn),
          uiDescriptor (&uiDescriptorIn),
          touchListener (&touchListenerIn),
          listener (&listenerIn),
          uiBundleUri (uiBundleUriIn),
          channel (channelIn),
          humanId (p.getName().toStdString())
    {
        setSize (1, 1);
        getProperties().set ("externalWindow", true);
        createView (instanceIn);
        channel.addUi (*this);
        startTimerHz (30);
    }

    ~SpinusExternalEditor() noexcept override
    {
        stopTimer();
        destroyView();
        channel.removeUi (*this);
        listener->notifyEditorBeingDeleted();
    }

    bool isOpen() const noexcept { return ui != nullptr; }

    /*  Opens the UI for this plugin instance (again, after the processor made a new one). */
    void createView (InstanceWithSupports& instance)
    {
        destroyView();
        engineInstance = &instance;

        if (closed)
            return;

        const auto opts = UiFeaturesDataOptions{}.withInitialScaleFactor (1.0f)
                                                 .withSampleRate ((float) processor.getSampleRate());
        features = std::make_unique<UiFeaturesData> (resizeListener(),
                                                     *touchListener,
                                                     instance.instance.getHandle(),
                                                     nullptr,
                                                     instance.instance.getExtensionDataCallback(),
                                                     instance.ports,
                                                     *instance.symap,
                                                     opts);

        // JUCE's features without a parent window (the UI makes its own), and the external UI host.
        featurePointers.clear();

        for (auto* const* f = features->getFeatureArray(); f != nullptr && *f != nullptr; ++f)
            if (std::strcmp ((*f)->URI, LV2_UI__parent) != 0)
                featurePointers.push_back (*f);

        externalHost = { UiInstance::externalUiClosed, humanId.c_str() };
        hostFeature = { spinusExternalUiHostUri, &externalHost };
        oldHostFeature = { spinusOldExternalUiUri, &externalHost };
        featurePointers.push_back (&hostFeature);
        featurePointers.push_back (&oldHostFeature);
        featurePointers.push_back (nullptr);

        ui = std::make_unique<UiInstance> (world,
                                           uiDescriptor,
                                           UiInstanceArgs{}.withBundlePath (bundlePathFromUri (uiBundleUri.toRawUTF8()))
                                                           .withPluginUri (URL (instance.instance.getUri())),
                                           featurePointers.data(),
                                           instance.uiToProcessor,
                                           *instance.symap,
                                           resizeListener());

        if (! ui->isOpen())
        {
            ui = nullptr;
            features = nullptr;
            return;
        }

        ui->onExternalUiClosed = [safe = Component::SafePointer<SpinusExternalEditor> (this)]
        {
            // The UI may say so from inside run() or hide(): act on it afterwards.
            MessageManager::callAsync ([safe]
            {
                if (auto* editor = safe.getComponent())
                    editor->userClosedWindow();
            });
        };

        listener->viewCreated (this);

        if (wasShown)
            show();
    }

    void destroyView()
    {
        if (ui != nullptr)
        {
            if (shown && ! closed)
                if (auto* w = getWidget(); w != nullptr && w->hide != nullptr)
                    w->hide (w);

            ui->onExternalUiClosed = nullptr;
        }

        shown = false;
        ui = nullptr;
        features = nullptr;
        engineInstance = nullptr;
    }

    /*  The window's title: the UI is opened again with it, unless it is on screen already. */
    void setName (const String& newName) override
    {
        AudioProcessorEditor::setName (newName);

        if (newName.isEmpty() || wasShown)
            return;

        titleGiven = true;

        if (newName.toStdString() == humanId)
            return;

        humanId = newName.toStdString();

        if (auto* instance = engineInstance)
            createView (*instance);
    }

    void pushMessage (MessageHeader header, uint32_t size, const void* buffer) override
    {
        if (ui != nullptr && ! closed)
            ui->pushMessage (header, size, buffer);
    }

    // The UI's own window is driven by run() (timerCallback), not by the idle interface.
    int idle() override { return 0; }

    void paint (Graphics&) override {}

private:
    PhysicalResizeListener& resizeListener() { return *this; }

    SpinusExternalUiWidget* getWidget() const
    {
        return ui != nullptr ? static_cast<SpinusExternalUiWidget*> (ui->getWidget()) : nullptr;
    }

    void show()
    {
        if (auto* w = getWidget(); w != nullptr && w->show != nullptr && ! closed)
        {
            w->show (w);
            shown = wasShown = true;
        }
    }

    void timerCallback() override
    {
        if (closed || ui == nullptr)
            return;

        if (! shown)
        {
            // A host that names the window does so at once (from another process, a moment later): wait
            // for it, half a second at most.
            if (! titleGiven && ++ticksWithoutTitle < 15)
                return;

            show();
        }

        if (auto* w = getWidget(); w != nullptr && w->run != nullptr && shown)
            w->run (w);
    }

    void userClosedWindow()
    {
        if (closed)
            return;

        // The UI has hidden its window itself: it is not shown nor run again, and is cleaned up with
        // this editor, which the host is now asked to close.
        closed = true;
        shown = false;

        if (auto* top = getTopLevelComponent(); top != nullptr && top != this)
            top->userTriedToCloseWindow();
    }

    void viewRequestedResizeInPhysicalPixels (int, int) override {}

    World& world;
    UiDescriptor* uiDescriptor;
    TouchListener* touchListener;
    EditorListener* listener;
    String uiBundleUri;
    ProcessorToUi& channel;
    std::string humanId;
    InstanceWithSupports* engineInstance = nullptr;
    SpinusExternalUiHost externalHost {};
    LV2_Feature hostFeature {}, oldHostFeature {};
    std::vector<const LV2_Feature*> featurePointers;
    std::unique_ptr<UiFeaturesData> features;
    std::unique_ptr<UiInstance> ui;
    bool shown = false, wasShown = false, closed = false, titleGiven = false;
    int ticksWithoutTitle = 0;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (SpinusExternalEditor)
};
