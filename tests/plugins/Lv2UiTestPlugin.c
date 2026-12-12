/* A tiny LV2 plugin with X11 UIs that behave like real ones Spinus must survive (tests/plugins/Lv2GuiTests.cpp).
   One plugin per UI, all in this one library (the bundle's .ttl files are written by tests/CMakeLists.txt):

   - "unsupported": the UI requires a host feature no host has, so it must never be instantiated.
   - "null-resize": the manifest lists ui:resize as extension data, but extension_data returns NULL for it,
     as DrumGizmo 0.9.20 does. Unpatched JUCE reads through that NULL pointer (SIGSEGV).
   - "fails": instantiate returns NULL.
   - "instance-access": the UI requires instance-access and only opens when the feature's data is this
     plugin's own LV2_Handle (as DrumGizmo's UI does).
   - "external": the only UI is an external UI (kx:Widget, as x42's meters have): a top-level window of its own,
     shown, hidden and run by the host. It counts what the host does (spinus_test_external_ui_stats) and
     can be told to close itself (as the user closing its window) or to write the gain; given a title ending
     in "[close]", it closes itself after five runs.
   - "old-external": the same with the older ui:external.
   - "both": an X11 UI and an external UI; the host must embed the X11 one.
   - "external-fails": an external UI whose instantiate returns NULL.

   The plugin itself is one gain control and one audio output (silence). */

#include <lv2/core/lv2.h>
#include <lv2/instance-access/instance-access.h>
#include <lv2/ui/ui.h>

#include <X11/Xlib.h>

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define TEST_URI "urn:spinus:test:lv2-ui#"
#define PLUGIN_MAGIC 0x53504c56u /* "SPLV" */

typedef struct
{
    uint32_t magic;
    const float* gain;
    float* out;
} Plugin;

static LV2_Handle instantiate (const LV2_Descriptor* d, double rate, const char* path, const LV2_Feature* const* f)
{
    (void)d;
    (void)rate;
    (void)path;
    (void)f;
    Plugin* p = (Plugin*)calloc (1, sizeof (Plugin));
    if (p != NULL)
        p->magic = PLUGIN_MAGIC;
    return p;
}

static void connectPort (LV2_Handle h, uint32_t port, void* data)
{
    Plugin* p = (Plugin*)h;
    if (port == 0)
        p->gain = (const float*)data;
    else if (port == 1)
        p->out = (float*)data;
}

static void run (LV2_Handle h, uint32_t frames)
{
    Plugin* p = (Plugin*)h;
    if (p->out != NULL)
        memset (p->out, 0, frames * sizeof (float));
}

static void cleanup (LV2_Handle h)
{
    ((Plugin*)h)->magic = 0;
    free (h);
}

static const void* noExtensionData (const char* uri)
{
    (void)uri;
    return NULL;
}

#define PLUGIN(name) { TEST_URI name, instantiate, connectPort, NULL, run, NULL, cleanup, noExtensionData }

static const LV2_Descriptor plugins[] = { PLUGIN ("unsupported"),    PLUGIN ("null-resize"), PLUGIN ("fails"),
                                          PLUGIN ("instance-access"), PLUGIN ("external"),    PLUGIN ("old-external"),
                                          PLUGIN ("both"),            PLUGIN ("external-fails") };

LV2_SYMBOL_EXPORT const LV2_Descriptor* lv2_descriptor (uint32_t index)
{
    return index < sizeof (plugins) / sizeof (plugins[0]) ? &plugins[index] : NULL;
}

/*==============================================================================================================*/
typedef struct
{
    Display* display;
    Window window;
} Ui;

static const void* findFeature (const LV2_Feature* const* features, const char* uri)
{
    for (; features != NULL && *features != NULL; ++features)
        if (strcmp ((*features)->URI, uri) == 0)
            return (*features)->data;
    return NULL;
}

static LV2UI_Handle uiInstantiate (const LV2UI_Descriptor* d, const char* pluginUri, const char* bundlePath,
                                   LV2UI_Write_Function write, LV2UI_Controller controller, LV2UI_Widget* widget,
                                   const LV2_Feature* const* features)
{
    (void)pluginUri;
    (void)bundlePath;
    (void)write;
    (void)controller;

    if (strcmp (d->URI, TEST_URI "fails-ui") == 0)
        return NULL;

    if (strcmp (d->URI, TEST_URI "instance-access-ui") == 0)
    {
        const Plugin* plugin = (const Plugin*)findFeature (features, LV2_INSTANCE_ACCESS_URI);
        if (plugin == NULL || plugin->magic != PLUGIN_MAGIC)
            return NULL;
    }

    const Window parent = (Window)(uintptr_t)findFeature (features, LV2_UI__parent);
    Display* display = XOpenDisplay (NULL);
    if (parent == 0 || display == NULL)
    {
        if (display != NULL)
            XCloseDisplay (display);
        return NULL;
    }

    Ui* ui = (Ui*)calloc (1, sizeof (Ui));
    if (ui == NULL)
    {
        XCloseDisplay (display);
        return NULL;
    }
    ui->display = display;
    ui->window = XCreateSimpleWindow (display, parent, 0, 0, 320, 200, 0, 0, 0x2a7ab0);
    XMapWindow (display, ui->window);
    XSync (display, False); /* the host asks for its size at once, on its own connection */
    *widget = (LV2UI_Widget)(uintptr_t)ui->window;
    return ui;
}

static void uiCleanup (LV2UI_Handle h)
{
    Ui* ui = (Ui*)h;
    XDestroyWindow (ui->display, ui->window);
    XCloseDisplay (ui->display);
    free (ui);
}

static void uiPortEvent (LV2UI_Handle h, uint32_t port, uint32_t size, uint32_t format, const void* buffer)
{
    (void)h;
    (void)port;
    (void)size;
    (void)format;
    (void)buffer;
}

static int uiIdle (LV2UI_Handle h)
{
    Ui* ui = (Ui*)h;
    while (XPending (ui->display) > 0)
    {
        XEvent event;
        XNextEvent (ui->display, &event);
    }
    return 0;
}

static const void* uiExtensionData (const char* uri)
{
    static const LV2UI_Idle_Interface idle = { uiIdle };
    if (strcmp (uri, LV2_UI__idleInterface) == 0)
        return &idle;
    return NULL; /* ui:resize too, although the manifest lists it (DrumGizmo does the same) */
}

/*==============================================================================================================*/
/* External UIs (lv2_external_ui.h's structs; the old ui:external has the same layout). */
typedef struct ExternalWidget
{
    void (*run) (struct ExternalWidget*);
    void (*show) (struct ExternalWidget*);
    void (*hide) (struct ExternalWidget*);
} ExternalWidget;

typedef struct
{
    void (*ui_closed) (LV2UI_Controller);
    const char* plugin_human_id;
} ExternalHost;

typedef struct
{
    ExternalWidget widget; /* first: the host gets this as the LV2UI_Widget */
    const ExternalHost* host;
    LV2UI_Controller controller;
    LV2UI_Write_Function write;
    int runs;
} ExternalUi;

/* What the host did, for the tests (one external UI at a time). */
static int externalInstances, externalShows, externalHides, externalRuns, externalCleanups, externalVisible;
static int externalCloseOnRun, externalWriteOnRun;
static float externalLastGain = -1.0f, externalGainToWrite;
static char externalHumanId[256];

LV2_SYMBOL_EXPORT void spinus_test_external_ui_stats (int* stats, float* lastGain, const char** humanId)
{
    stats[0] = externalInstances;
    stats[1] = externalShows;
    stats[2] = externalHides;
    stats[3] = externalRuns;
    stats[4] = externalCleanups;
    stats[5] = externalVisible;
    *lastGain = externalLastGain;
    *humanId = externalHumanId;
}

/* The next run() acts as a user closing the window (hides it and calls ui_closed). */
LV2_SYMBOL_EXPORT void spinus_test_external_ui_close (void) { externalCloseOnRun = 1; }

/* The next run() writes the gain, as a user moving the UI's knob. */
LV2_SYMBOL_EXPORT void spinus_test_external_ui_write_gain (float gain)
{
    externalGainToWrite = gain;
    externalWriteOnRun = 1;
}

static void externalRun (ExternalWidget* w)
{
    ExternalUi* ui = (ExternalUi*)w;
    ++externalRuns;
    /* A title ending in "[close]" closes the window after a few runs (for a host in another process). */
    const size_t idLength = strlen (externalHumanId);
    if (++ui->runs == 5 && idLength >= 7 && strcmp (externalHumanId + idLength - 7, "[close]") == 0)
        externalCloseOnRun = 1;
    if (externalWriteOnRun)
    {
        externalWriteOnRun = 0;
        ui->write (ui->controller, 0, sizeof (float), 0, &externalGainToWrite);
    }
    if (externalCloseOnRun)
    {
        externalCloseOnRun = 0;
        externalVisible = 0;
        ui->host->ui_closed (ui->controller);
    }
}

static void externalShow (ExternalWidget* w)
{
    (void)w;
    ++externalShows;
    externalVisible = 1;
}

static void externalHide (ExternalWidget* w)
{
    (void)w;
    ++externalHides;
    externalVisible = 0;
}

static LV2UI_Handle externalInstantiate (const LV2UI_Descriptor* d, const char* pluginUri, const char* bundlePath,
                                         LV2UI_Write_Function write, LV2UI_Controller controller,
                                         LV2UI_Widget* widget, const LV2_Feature* const* features)
{
    (void)pluginUri;
    (void)bundlePath;
    if (strstr (d->URI, "external-fails") != NULL)
        return NULL;

    const ExternalHost* host =
        (const ExternalHost*)findFeature (features, "http://kxstudio.sf.net/ns/lv2ext/external-ui#Host");
    if (host == NULL)
        host = (const ExternalHost*)findFeature (features, "http://lv2plug.in/ns/extensions/ui#external");
    if (host == NULL || host->ui_closed == NULL || findFeature (features, LV2_UI__parent) != NULL)
        return NULL;

    ExternalUi* ui = (ExternalUi*)calloc (1, sizeof (ExternalUi));
    if (ui == NULL)
        return NULL;
    ui->widget.run = externalRun;
    ui->widget.show = externalShow;
    ui->widget.hide = externalHide;
    ui->host = host;
    ui->controller = controller;
    ui->write = write;
    strncpy (externalHumanId, host->plugin_human_id != NULL ? host->plugin_human_id : "", sizeof (externalHumanId) - 1);
    ++externalInstances;
    *widget = (LV2UI_Widget)&ui->widget;
    return ui;
}

static void externalCleanup (LV2UI_Handle h)
{
    ++externalCleanups;
    free (h);
}

static void externalPortEvent (LV2UI_Handle h, uint32_t port, uint32_t size, uint32_t format, const void* buffer)
{
    (void)h;
    if (port == 0 && format == 0 && size == sizeof (float))
        externalLastGain = *(const float*)buffer;
}

static const void* externalExtensionData (const char* uri)
{
    (void)uri;
    return NULL;
}

#define UI(name) { TEST_URI name "-ui", uiInstantiate, uiCleanup, uiPortEvent, uiExtensionData }
#define EXTERNAL_UI(name)                                                                                          \
    { TEST_URI name "-ui", externalInstantiate, externalCleanup, externalPortEvent, externalExtensionData }

static const LV2UI_Descriptor uis[] = { UI ("unsupported"),          UI ("null-resize"),
                                        UI ("fails"),                UI ("instance-access"),
                                        EXTERNAL_UI ("external"),    EXTERNAL_UI ("old-external"),
                                        UI ("both"),                 EXTERNAL_UI ("both-external"),
                                        EXTERNAL_UI ("external-fails") };

LV2_SYMBOL_EXPORT const LV2UI_Descriptor* lv2ui_descriptor (uint32_t index)
{
    return index < sizeof (uis) / sizeof (uis[0]) ? &uis[index] : NULL;
}
