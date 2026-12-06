/* A test CLAP effect for the plugin sandbox: stereo in, stereo out = in x Gain. Its "Crash"
   switch makes processing crash (SIGSEGV) and its "Hang" switch makes it stop answering, so tests can check
   that Spinus survives both. Its own window crashes as it opens. All three are saved in its state, as a real
   plugin saves its settings. Never installed or shipped.

   Two environment variables make it go silent on the main thread, as a Windows plugin whose Wine side died or
   deadlocked does: SPINUS_CRASH_TEST_LOAD=silent (it never finishes being made) and SPINUS_CRASH_TEST_TEXT=silent
   (asked for a setting's text, it never answers) or =slow (the first such answer takes two seconds: a plugin
   that asked something in a window of its own, and was answered). SPINUS_CRASH_TEST_PLAYS=transport makes it
   play the song's tempo and position as its host tells them, instead of its input. */

#include <clap/clap.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
    #include <windows.h>
    #define sleep(seconds) Sleep ((seconds) * 1000)
    /* A real access violation: what a crashing plugin does on Windows (raise() would not reach Spinus's guard). */
    #define CRASH() (*(volatile int*) 0 = 0)
#else
    #include <unistd.h>
    #define CRASH() raise (SIGSEGV)
#endif

enum { paramGain, paramCrash, paramHang, paramStall, paramLate, paramWarm, paramCount };
enum { lateBy = 480 };

typedef struct
{
    clap_plugin_t plugin;
    const clap_host_t* host;
    double values[paramCount];
    int stalled, played;
    double rate;
    uint64_t processed; /* frames since it was made */
} CrashTest;

static const char* const features[] = { CLAP_PLUGIN_FEATURE_AUDIO_EFFECT, NULL };

static const clap_plugin_descriptor_t descriptor = {
    CLAP_VERSION_INIT, "io.github.tuturu742.spinus.test.crash-test", "Crash Test", "Spinus tests", "", "", "", "1.0",
    "Gain, and switches that crash, hang, stall or delay it", features
};

static CrashTest* self (const clap_plugin_t* p) { return (CrashTest*) p->plugin_data; }

//==============================================================================
static uint32_t ports_count (const clap_plugin_t* p, bool is_input) { (void) p; (void) is_input; return 1; }

static bool ports_get (const clap_plugin_t* p, uint32_t index, bool is_input, clap_audio_port_info_t* info)
{
    (void) p;
    (void) is_input;
    if (index != 0)
        return false;
    memset (info, 0, sizeof (*info));
    strcpy (info->name, "Main");
    info->flags = CLAP_AUDIO_PORT_IS_MAIN;
    info->channel_count = 2;
    info->port_type = CLAP_PORT_STEREO;
    info->in_place_pair = CLAP_INVALID_ID;
    return true;
}

static const clap_plugin_audio_ports_t audio_ports = { ports_count, ports_get };

//==============================================================================
static uint32_t params_count (const clap_plugin_t* p) { (void) p; return paramCount; }

static bool params_info (const clap_plugin_t* p, uint32_t index, clap_param_info_t* info)
{
    (void) p;
    if (index >= paramCount)
        return false;
    memset (info, 0, sizeof (*info));
    info->id = index;
    info->flags = CLAP_PARAM_IS_AUTOMATABLE | (index == paramGain ? 0 : CLAP_PARAM_IS_STEPPED);
    strcpy (info->name, index == paramGain    ? "Gain"
                        : index == paramCrash ? "Crash"
                        : index == paramHang  ? "Hang"
                        : index == paramStall ? "Stall"
                        : index == paramLate  ? "Late"
                                              : "Warm");
    info->min_value = 0.0;
    info->max_value = 1.0;
    info->default_value = index == paramGain ? 1.0 : 0.0;
    return true;
}

static bool params_value (const clap_plugin_t* p, clap_id id, double* value)
{
    if (id >= paramCount)
        return false;
    *value = self (p)->values[id];
    return true;
}

static int asked_to (const char* variable, const char* what)
{
    const char* value = getenv (variable);
    return value != NULL && strcmp (value, what) == 0;
}

static bool params_value_to_text (const clap_plugin_t* p, clap_id id, double value, char* text, uint32_t size)
{
    static int slow_once = 0;
    (void) p;
    if (id >= paramCount)
        return false;
    while (asked_to ("SPINUS_CRASH_TEST_TEXT", "silent"))
        sleep (1);
    if (asked_to ("SPINUS_CRASH_TEST_TEXT", "slow") && ! slow_once)
    {
        slow_once = 1;
        sleep (2);
    }
    if (id == paramGain)
        snprintf (text, size, "%.0f %%", value * 100.0);
    else
        snprintf (text, size, "%s", value > 0.5 ? "On" : "Off");
    return true;
}

static bool params_text_to_value (const clap_plugin_t* p, clap_id id, const char* text, double* value)
{
    (void) p;
    if (id >= paramCount)
        return false;
    *value = id == paramGain ? atof (text) / 100.0 : (strcmp (text, "On") == 0 ? 1.0 : 0.0);
    return true;
}

static void apply_events (CrashTest* t, const clap_input_events_t* events)
{
    for (uint32_t i = 0; events != NULL && i < events->size (events); ++i)
    {
        const clap_event_header_t* header = events->get (events, i);
        if (header->space_id == CLAP_CORE_EVENT_SPACE_ID && header->type == CLAP_EVENT_PARAM_VALUE)
        {
            const clap_event_param_value_t* change = (const clap_event_param_value_t*) header;
            if (change->param_id < paramCount)
                t->values[change->param_id] = change->value;
        }
    }
}

static void params_flush (const clap_plugin_t* p, const clap_input_events_t* in, const clap_output_events_t* out)
{
    (void) out;
    apply_events (self (p), in);
}

static const clap_plugin_params_t params = { params_count, params_info, params_value, params_value_to_text,
                                             params_text_to_value, params_flush };

//==============================================================================
static bool state_save (const clap_plugin_t* p, const clap_ostream_t* stream)
{
    float values[paramCount];
    for (int i = 0; i < paramCount; ++i)
        values[i] = (float) self (p)->values[i];
    return stream->write (stream, values, sizeof (values)) == (int64_t) sizeof (values);
}

static bool state_load (const clap_plugin_t* p, const clap_istream_t* stream)
{
    /* Gain first; the switches after it (a state saved before they were saved holds only the gain). */
    float values[paramCount] = { 1.0f, 0.0f, 0.0f, 0.0f, 0.0f };
    const int64_t got = stream->read (stream, values, sizeof (values));
    if (got < (int64_t) sizeof (float))
        return false;
    for (int i = 0; i < paramCount; ++i)
        self (p)->values[i] = values[i];
    return true;
}

static const clap_plugin_state_t state = { state_save, state_load };

//==============================================================================
static bool init (const clap_plugin_t* p)
{
    (void) p;
    while (asked_to ("SPINUS_CRASH_TEST_LOAD", "silent"))
        sleep (1);
    return true;
}
static void destroy (const clap_plugin_t* p) { free (self (p)); }
static bool activate (const clap_plugin_t* p, double sr, uint32_t min, uint32_t max) { self (p)->rate = sr; (void) min; (void) max; return true; }
static void deactivate (const clap_plugin_t* p) { (void) p; }
static bool start_processing (const clap_plugin_t* p) { (void) p; return true; }
static void stop_processing (const clap_plugin_t* p) { (void) p; }
static void reset (const clap_plugin_t* p) { (void) p; }
static void on_main_thread (const clap_plugin_t* p) { (void) p; }

static clap_process_status process (const clap_plugin_t* p, const clap_process_t* process)
{
    CrashTest* t = self (p);
    apply_events (t, process->in_events);
    if (t->values[paramCrash] > 0.5)
        CRASH();
    while (t->values[paramHang] > 0.5)
        sleep (1);
    /* Stall: one block takes 60 ms, each time the switch goes on (a plugin loading its sounds as it plays). */
    if (t->values[paramStall] > 0.5 && ! t->stalled)
    {
        t->stalled = 1;
#if defined(_WIN32)
        Sleep (60);
#else
        usleep (60000);
#endif
    }
    if (t->values[paramStall] <= 0.5)
        t->stalled = 0;
    /* Late: its delay is known only once it has played (it says so then; the sound itself is not delayed). */
    if (t->values[paramLate] > 0.5 && ! t->played)
    {
        t->played = 1;
        const clap_host_latency_t* latency =
            (const clap_host_latency_t*) t->host->get_extension (t->host, CLAP_EXT_LATENCY);
        if (latency != NULL)
            latency->changed (t->host);
    }

    if (process->audio_inputs_count < 1 || process->audio_outputs_count < 1)
        return CLAP_PROCESS_ERROR;
    const clap_audio_buffer_t* in = &process->audio_inputs[0];
    const clap_audio_buffer_t* out = &process->audio_outputs[0];
    /* Warm: silent until it has played for 1.5 s (an effect whose settings glide into place when it starts). */
    const int cold = t->values[paramWarm] > 0.5 && (double) t->processed < 1.5 * (t->rate > 0.0 ? t->rate : 48000.0);
    t->processed += process->frames_count;
    const float gain = cold ? 0.0f : (float) t->values[paramGain];
    /* Transport: instead of its input it plays what its host tells it of the song: the tempo / 1000 on the left
       (half of that while the song is stopped), the position in beats / 1000 on the right; silence when the host
       tells it nothing. */
    if (asked_to ("SPINUS_CRASH_TEST_PLAYS", "transport"))
    {
        const clap_event_transport_t* transport = process->transport;
        const int tempo = transport != NULL && (transport->flags & CLAP_TRANSPORT_HAS_TEMPO) != 0;
        const int playing = transport != NULL && (transport->flags & CLAP_TRANSPORT_IS_PLAYING) != 0;
        const int beats = transport != NULL && (transport->flags & CLAP_TRANSPORT_HAS_BEATS_TIMELINE) != 0;
        const float left = tempo ? (float) (transport->tempo / (playing ? 1000.0 : 2000.0)) : 0.0f;
        const float right = beats ? (float) ((double) transport->song_pos_beats / (double) CLAP_BEATTIME_FACTOR / 1000.0) : 0.0f;
        for (uint32_t ch = 0; ch < out->channel_count; ++ch)
            for (uint32_t i = 0; i < process->frames_count; ++i)
                out->data32[ch][i] = ch == 0 ? left : right;
        return CLAP_PROCESS_CONTINUE;
    }
    for (uint32_t ch = 0; ch < out->channel_count; ++ch)
        for (uint32_t i = 0; i < process->frames_count; ++i)
            out->data32[ch][i] = in->data32[ch < in->channel_count ? ch : 0][i] * gain;
    return CLAP_PROCESS_CONTINUE;
}

//==============================================================================
/* Its window: any window system; creating it crashes. */
static bool gui_is_api_supported (const clap_plugin_t* p, const char* api, bool floating) { (void) p; (void) api; return ! floating; }
static bool gui_get_preferred_api (const clap_plugin_t* p, const char** api, bool* floating) { (void) p; (void) api; (void) floating; return false; }
static bool gui_create (const clap_plugin_t* p, const char* api, bool floating)
{
    (void) p;
    (void) api;
    (void) floating;
    CRASH();
    return false;
}
static void gui_destroy (const clap_plugin_t* p) { (void) p; }
static bool gui_set_scale (const clap_plugin_t* p, double scale) { (void) p; (void) scale; return false; }
static bool gui_get_size (const clap_plugin_t* p, uint32_t* w, uint32_t* h) { (void) p; *w = 300; *h = 200; return true; }
static bool gui_can_resize (const clap_plugin_t* p) { (void) p; return false; }
static bool gui_get_resize_hints (const clap_plugin_t* p, clap_gui_resize_hints_t* hints) { (void) p; (void) hints; return false; }
static bool gui_adjust_size (const clap_plugin_t* p, uint32_t* w, uint32_t* h) { (void) p; (void) w; (void) h; return false; }
static bool gui_set_size (const clap_plugin_t* p, uint32_t w, uint32_t h) { (void) p; (void) w; (void) h; return false; }
static bool gui_set_parent (const clap_plugin_t* p, const clap_window_t* window) { (void) p; (void) window; return false; }
static bool gui_set_transient (const clap_plugin_t* p, const clap_window_t* window) { (void) p; (void) window; return false; }
static void gui_suggest_title (const clap_plugin_t* p, const char* title) { (void) p; (void) title; }
static bool gui_show (const clap_plugin_t* p) { (void) p; return false; }
static bool gui_hide (const clap_plugin_t* p) { (void) p; return false; }

static const clap_plugin_gui_t gui = { gui_is_api_supported, gui_get_preferred_api, gui_create, gui_destroy,
                                       gui_set_scale, gui_get_size, gui_can_resize, gui_get_resize_hints,
                                       gui_adjust_size, gui_set_size, gui_set_parent, gui_set_transient,
                                       gui_suggest_title, gui_show, gui_hide };

static uint32_t latency_get (const clap_plugin_t* p) { return self (p)->played ? lateBy : 0; }
static const clap_plugin_latency_t latency = { latency_get };

static const void* get_extension (const clap_plugin_t* p, const char* id)
{
    (void) p;
    if (strcmp (id, CLAP_EXT_LATENCY) == 0)
        return &latency;
    if (strcmp (id, CLAP_EXT_GUI) == 0)
        return &gui;
    if (strcmp (id, CLAP_EXT_AUDIO_PORTS) == 0)
        return &audio_ports;
    if (strcmp (id, CLAP_EXT_PARAMS) == 0)
        return &params;
    if (strcmp (id, CLAP_EXT_STATE) == 0)
        return &state;
    return NULL;
}

//==============================================================================
static uint32_t factory_count (const clap_plugin_factory_t* f) { (void) f; return 1; }
static const clap_plugin_descriptor_t* factory_descriptor (const clap_plugin_factory_t* f, uint32_t i) { (void) f; return i == 0 ? &descriptor : NULL; }

static const clap_plugin_t* factory_create (const clap_plugin_factory_t* f, const clap_host_t* host, const char* id)
{
    (void) f;
    if (strcmp (id, descriptor.id) != 0)
        return NULL;
    CrashTest* t = calloc (1, sizeof (CrashTest));
    t->plugin = (clap_plugin_t) { &descriptor, t, init, destroy, activate, deactivate, start_processing,
                                  stop_processing, reset, process, get_extension, on_main_thread };
    t->host = host;
    t->values[paramGain] = 1.0;
    return &t->plugin;
}

static const clap_plugin_factory_t factory = { factory_count, factory_descriptor, factory_create };

static bool entry_init (const char* path) { (void) path; return true; }
static void entry_deinit (void) {}
static const void* entry_get_factory (const char* id) { return strcmp (id, CLAP_PLUGIN_FACTORY_ID) == 0 ? &factory : NULL; }

CLAP_EXPORT const clap_plugin_entry_t clap_entry = { CLAP_VERSION_INIT, entry_init, entry_deinit, entry_get_factory };
