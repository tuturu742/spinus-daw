#include "SandboxHost.h"
#include "SandboxProtocol.h"

#include "core/Log.h"
#include "plugins/PluginCatalog.h"

#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_events/juce_events.h>

#include <chrono>
#include <mutex>
#include <thread>

namespace spinus::plugins::sandbox
{

namespace
{
/** What each channel of the plugin's main output is (left, right, a numbered one...), as JUCE's channel types:
    Spinus gives its side of the plugin the same layout, so it mixes many outputs as it would the plugin's own. */
juce::var mainOutputTypes (const juce::AudioProcessor& plugin)
{
    juce::Array<juce::var> types;
    if (plugin.getBusCount (false) > 0)
    {
        const auto set = plugin.getChannelLayoutOfBus (false, 0);
        for (int c = 0; c < set.size(); ++c)
            types.add ((int)set.getTypeOfChannel (c));
    }
    return types;
}

juce::var object (std::initializer_list<std::pair<const char*, juce::var>> items)
{
    auto* o = new juce::DynamicObject();
    for (auto& [k, v] : items)
        o->setProperty (k, v);
    return juce::var (o);
}

/** The plugin's window, inside the window Spinus made for it (XEmbed's host-initiated way). */
class EditorHolder final : private juce::ComponentListener
{
public:
    EditorHolder (std::unique_ptr<juce::AudioProcessorEditor> e, unsigned long parentWindow,
                  std::function<void (int, int)> resized)
        : editor (std::move (e)), onResize (std::move (resized))
    {
        // An X11 window ID, as JUCE takes a native parent window.
        editor->addToDesktop (0, (void*)(juce::pointer_sized_int)parentWindow); // NOLINT(performance-no-int-to-ptr)
        editor->setTopLeftPosition (0, 0);
        editor->setVisible (true);
        editor->addComponentListener (this);
    }

    ~EditorHolder() override
    {
        editor->removeComponentListener (this);
        editor = nullptr;
    }

    juce::AudioProcessorEditor& get() { return *editor; }

private:
    void componentMovedOrResized (juce::Component& c, bool, bool wasResized) override
    {
        if (wasResized)
            onResize (c.getWidth(), c.getHeight());
    }

    std::unique_ptr<juce::AudioProcessorEditor> editor;
    std::function<void (int, int)> onResize;
};

/** A plugin window that is a window of its own (an LV2 "external UI", cmake/juce/Lv2ExternalUi.inc): the editor
    is a stand-in kept off the screen, and the plugin's window shows by itself. When the user closes that window,
    the editor asks its top-level component, this, to close: Spinus is told, and closes its plugin window. */
class ExternalEditorHolder final : public juce::Component
{
public:
    ExternalEditorHolder (std::unique_ptr<juce::AudioProcessorEditor> e, std::function<void()> closed)
        : editor (std::move (e)), onClosed (std::move (closed))
    {
        addAndMakeVisible (*editor);
    }

    ~ExternalEditorHolder() override
    {
        removeChildComponent (editor.get());
        editor = nullptr;
    }

    juce::AudioProcessorEditor& get() { return *editor; }

    void userTriedToCloseWindow() override { onClosed(); }

private:
    std::unique_ptr<juce::AudioProcessorEditor> editor;
    std::function<void()> onClosed;
};

static_assert (std::is_trivially_copyable_v<juce::AudioPlayHead::PositionInfo>);
static_assert (sizeof (juce::AudioPlayHead::PositionInfo) <= positionBytes);

/** The play head the plugin asks: where Spinus's song is at the block being processed, as Spinus sent it with
    the block. Set and read on the host's audio thread. */
class BlockPlayHead final : public juce::AudioPlayHead
{
public:
    juce::Optional<PositionInfo> getPosition() const override { return position; }

    void set (const Slot& slot)
    {
        if (slot.hasPosition == 0)
        {
            position = juce::nullopt;
            return;
        }
        PositionInfo info;
        std::memcpy (&info, slot.position, sizeof (info));
        position = info;
    }

private:
    juce::Optional<PositionInfo> position;
};

class Host final : public juce::ChildProcessWorker,
                   private juce::Thread,
                   private juce::AudioProcessorParameter::Listener,
                   private juce::AudioProcessorListener
{
public:
    Host() : juce::Thread ("Sandboxed plugin audio") { PluginCatalog::addFormats (formats); }

    ~Host() override
    {
        stopProcessing();
        editor = nullptr;
        externalEditor = nullptr;
        unshownEditor = nullptr;
        if (instance != nullptr)
        {
            instance->removeListener (this);
            for (auto* p : instance->getParameters())
                p->removeListener (this);
        }
        instance = nullptr;
    }

    void handleMessageFromCoordinator (const juce::MemoryBlock& message) override
    {
        // Plugins expect the message thread for loading, state and windows.
        const auto request = juce::JSON::parse (message.toString());
        juce::MessageManager::callAsync (
            [this, request]
            {
                auto result = handle (request);
                if (! result.isObject())
                    result = object ({});
                result.getDynamicObject()->setProperty ("id", request["id"]);
                send (result);
            });
    }

    void handleConnectionLost() override
    {
        juce::MessageManager::callAsync ([] { juce::MessageManager::getInstance()->stopDispatchLoop(); });
        // Spinus has gone, or given up on the plugin: a plugin that holds the message thread (it stopped
        // answering) never lets the line above run, and this process would stay for ever, with whatever it
        // inherited from Spinus still open. It gets ten seconds to close in good order.
        std::thread (
            []
            {
                std::this_thread::sleep_for (std::chrono::seconds (10));
                endThisProcess();
            })
            .detach();
    }

private:
    void send (const juce::var& message)
    {
        const auto text = juce::JSON::toString (message, true);
        sendMessageToCoordinator (juce::MemoryBlock (text.toRawUTF8(), text.getNumBytesAsUTF8()));
    }

    juce::var handle (const juce::var& request)
    {
        const auto op = request["op"].toString();
        if (op == "load")
            return load (request);
        if (instance == nullptr)
            return object ({ { "error", "no plugin loaded" } });

        if (op == "prepare")
        {
            finishPendingBlocks(); // none is skipped: one may hold a note-off
            stopProcessing();
            const double rate = request["rate"];
            const int block = request["block"];
            instance->setRateAndBufferSizeDetails (rate, block);
            if (request.hasProperty ("offline"))
                instance->setNonRealtime ((bool)request["offline"]);
            instance->prepareToPlay (rate, block);
            processed = shared->get().posted.load();
            shared->get().done.store (processed, std::memory_order_release); // nothing older is still coming
            midi.ensureSize ((size_t)maxMidiEvents * 8);
            const int numChannels = juce::jlimit (1, maxChannels, shared->get().numChannels);
            const int wanted =
                juce::jmax (numChannels, instance->getTotalNumInputChannels(), instance->getTotalNumOutputChannels());
            if (wanted > numChannels)
                spare.setSize (wanted - numChannels, maxBlock, false, true, false);
            channels.resize ((size_t)wanted);
            startThread (juce::Thread::Priority::highest);
            return object ({ { "latency", instance->getLatencySamples() } });
        }
        if (op == "latency")
            return object ({ { "latency", instance->getLatencySamples() } });
        if (op == "hasEditor")
            return object ({ { "hasEditor", instance->hasEditor() } });
        if (op == "reset")
        {
            // After the blocks sent before it: Spinus does not wait for a block's answer before it sends the
            // next thing (a block is answered one block late), so the last one, with the note-offs of an
            // export's test note, may still be waiting. Reset before it, the plugin played that note's end
            // into the start of the export.
            finishPendingBlocks();
            const bool wasRunning = isThreadRunning();
            stopProcessing();
            instance->reset();
            if (wasRunning)
                startThread (juce::Thread::Priority::highest);
            return object ({});
        }
        if (op == "offline")
        {
            finishPendingBlocks();
            const bool wasRunning = isThreadRunning();
            stopProcessing();
            instance->setNonRealtime ((bool)request["offline"]);
            if (wasRunning)
                startThread (juce::Thread::Priority::highest);
            return object ({});
        }
        if (op == "release")
        {
            stopProcessing();
            instance->releaseResources();
            return object ({});
        }
        if (op == "getState")
        {
            juce::MemoryBlock state;
            instance->getStateInformation (state);
            return object ({ { "state", state.toBase64Encoding() } });
        }
        if (op == "setState")
        {
            juce::MemoryBlock state;
            state.fromBase64Encoding (request["state"].toString());
            instance->setStateInformation (state.getData(), (int)state.getSize());
            return object ({});
        }
        if (op == "setValues")
        {
            // Settings changed while Spinus sends no blocks to play: set here, as Spinus's message thread sets
            // them on a plugin inside it.
            if (const auto* changes = request["changes"].getArray())
                for (const auto& change : *changes)
                    if (auto* p = instance->getParameters()[(int)change["index"]])
                    {
                        p->setValue ((float)(double)change["value"]);
                        // Told back, after whatever the plugin said of this setting before: Spinus shows the
                        // values in the order they were told, and ends with this one.
                        parameterValueChanged ((int)change["index"], (float)(double)change["value"]);
                    }
            return object ({});
        }
        if (op == "values")
        {
            juce::Array<juce::var> values;
            for (auto* p : instance->getParameters())
                values.add (p->getValue());
            return object ({ { "values", values } });
        }
        if (op == "text" || op == "valueForText")
        {
            auto* parameter = instance->getParameters()[(int)request["index"]];
            if (parameter == nullptr)
                return object ({ { "error", "no such parameter" } });
            if (op == "text")
                return object ({ { "text", parameter->getText ((float)(double)request["value"], 256) } });
            return object ({ { "value", parameter->getValueForText (request["text"].toString()) } });
        }
        if (op == "createEditor")
        {
            // Before Spinus's window for it is on screen: an LV2 plugin's window may be a window of its own (an
            // external UI), which is then shown here and not embedded. Other editors wait for openEditor.
            editor = nullptr;
            externalEditor = nullptr;
            unshownEditor = nullptr;
            if (instance->getPluginDescription().pluginFormatName != "LV2")
                return object ({});
            std::unique_ptr<juce::AudioProcessorEditor> made (instance->createEditorAndMakeActive());
            if (made == nullptr)
                return object ({ { "error", "the plugin has no window" } });
            if (! (bool)made->getProperties()["externalWindow"])
            {
                unshownEditor = std::move (made);
                return object ({});
            }
            externalEditor = std::make_unique<ExternalEditorHolder> (std::move (made), [this]
                                                                     { send (object ({ { "op", "editorClosed" } })); });
            return object ({ { "external", true } });
        }
        if (op == "editorTitle")
        {
            // The title of a window of the plugin's own: it shows once it has one (or after half a second).
            if (externalEditor != nullptr)
                externalEditor->get().setName (request["title"].toString());
            return object ({});
        }
        if (op == "openEditor")
        {
            editor = nullptr;
            externalEditor = nullptr;
            std::unique_ptr<juce::AudioProcessorEditor> made (
                unshownEditor != nullptr ? unshownEditor.release() : instance->createEditorAndMakeActive());
            if (made == nullptr)
                return object ({ { "error", "the plugin has no window" } });
            const auto parent = (unsigned long)(juce::int64)request["parent"];
            editor = std::make_unique<EditorHolder> (
                std::move (made), parent,
                [this] (int w, int h) { send (object ({ { "op", "editorSize" }, { "width", w }, { "height", h } })); });
            return object ({ { "width", editor->get().getWidth() }, { "height", editor->get().getHeight() } });
        }
        if (op == "closeEditor")
        {
            editor = nullptr;
            externalEditor = nullptr;
            unshownEditor = nullptr;
            return object ({});
        }
        return object ({ { "error", "unknown request " + op } });
    }

    juce::var load (const juce::var& request)
    {
        auto xml = juce::parseXML (request["description"].toString());
        juce::PluginDescription description;
        if (xml == nullptr || ! description.loadFromXml (*xml))
            return object ({ { "error", "bad plugin description" } });
        shared = SharedMemory::open (request["memory"].toString());
        if (shared == nullptr)
            return object ({ { "error", "cannot open the shared memory" } });

        juce::String error;
        instance = formats.createPluginInstance (description, 48000.0, 512, error);
        if (instance == nullptr)
            return object ({ { "error", error.isNotEmpty() ? error : juce::String ("the plugin did not load") } });
        // As inside Spinus, where Tracktion does this for every plugin it makes: a VST3 may leave its buses off
        // until its host turns them on (its main output too), and then has no channels and never plays.
        instance->enableAllBuses();
        instance->setPlayHead (&playHead);

        juce::Array<juce::var> parameters;
        int index = 0;
        for (auto* p : instance->getParameters())
        {
            auto* hosted = dynamic_cast<juce::AudioPluginInstance::HostedParameter*> (p);
            parameters.add (object ({ { "id", hosted != nullptr ? hosted->getParameterID() : juce::String (index) },
                                      { "name", p->getName (256) },
                                      { "label", p->getLabel() },
                                      { "default", p->getDefaultValue() },
                                      { "steps", p->getNumSteps() },
                                      { "discrete", p->isDiscrete() },
                                      { "boolean", p->isBoolean() },
                                      { "automatable", p->isAutomatable() },
                                      { "value", p->getValue() } }));
            p->addListener (this);
            ++index;
        }
        instance->addListener (this);
        return object ({ { "name", instance->getName() },
                         { "inputs", instance->getTotalNumInputChannels() },
                         { "outputs", instance->getTotalNumOutputChannels() },
                         { "mainOutputs", mainOutputTypes (*instance) },
                         { "acceptsMidi", instance->acceptsMidi() },
                         { "producesMidi", instance->producesMidi() },
                         { "latency", instance->getLatencySamples() },
                         { "tail", instance->getTailLengthSeconds() },
                         { "process", (juce::int64)currentProcessId() },
                         { "parameters", parameters } });
    }

    //==============================================================================
    /** Lets the audio thread finish the blocks Spinus has sent, for a second at most (while Spinus plays live,
        more keep coming). Message thread. */
    void finishPendingBlocks()
    {
        if (shared == nullptr || ! isThreadRunning())
            return;
        const auto& s = shared->get();
        const auto start = juce::Time::getMillisecondCounter();
        while (s.done.load (std::memory_order_acquire) != s.posted.load (std::memory_order_acquire) &&
               juce::Time::getMillisecondCounter() - start < 1000)
            juce::Thread::sleep (1);
    }

    void stopProcessing()
    {
        signalThreadShouldExit();
        if (shared != nullptr)
            shared->postWork();
        stopThread (4000);
    }

    void run() override
    {
        juce::ScopedNoDenormals noDenormals;
        auto& s = shared->get();
        juce::AudioBuffer<float> buffer;
        const auto params = instance->getParameters();

        while (! threadShouldExit() && s.quit.load (std::memory_order_acquire) == 0)
        {
            shared->waitForWork (100);

            while (! threadShouldExit() && s.quit.load (std::memory_order_acquire) == 0 &&
                   processed != s.posted.load (std::memory_order_acquire))
            {
                auto& slot = s.slots[processed % slotCount];
                if (slot.reset != 0)
                    instance->reset();
                playHead.set (slot);
                for (int i = 0; i < slot.numChanges; ++i)
                    if (auto* p = params[slot.changes[i].index])
                    {
                        p->setValue (slot.changes[i].value);
                        tellBack (slot.changes[i].index, slot.changes[i].value);
                    }

                midi.clear();
                for (int i = 0; i < slot.numMidi; ++i)
                    midi.addEvent (slot.midi[i].bytes, slot.midi[i].size, slot.midi[i].sample);

                const int numChannels = juce::jlimit (1, maxChannels, s.numChannels);
                const int wanted =
                    juce::jmin ((int)channels.size(), juce::jmax (numChannels, instance->getTotalNumInputChannels(),
                                                                  instance->getTotalNumOutputChannels()));
                for (int c = 0; c < wanted; ++c)
                    channels[(size_t)c] = c < numChannels ? slot.audio[c] : spare.getWritePointer (c - numChannels);
                for (int c = numChannels; c < wanted; ++c)
                    juce::FloatVectorOperations::clear (channels[(size_t)c], slot.numSamples);
                buffer.setDataToReferTo (channels.data(), wanted, slot.numSamples);
                instance->processBlock (buffer, midi);

                ++processed;
                s.done.store (processed, std::memory_order_release);
                shared->postFinished();
            }
        }
    }

    //==============================================================================
    void parameterValueChanged (int index, float value) override
    {
        // From the plugin's own window (or the plugin itself): Spinus collects these on its message thread.
        // Never block the audio thread on ringLock.
        std::unique_lock lock (ringLock, std::defer_lock);
        if (juce::Thread::getCurrentThread() == this)
        {
            if (! lock.try_lock())
                return;
        }
        else
            lock.lock();
        auto& s = shared->get();
        const auto write = s.ringWrite.load (std::memory_order_relaxed);
        if (write - s.ringRead.load (std::memory_order_acquire) >= (uint32_t)ringSize)
            return; // Spinus is not collecting: drop it
        s.ring[write % ringSize] = { index, value };
        s.ringWrite.store (write + 1, std::memory_order_release);
    }

    /** A value Spinus sent with a block, told back in its turn (see setValues) unless the message thread is
        telling something right now: this thread does not wait for it. */
    void tellBack (int index, float value)
    {
        const std::unique_lock lock (ringLock, std::try_to_lock);
        if (! lock.owns_lock())
            return;
        auto& s = shared->get();
        const auto write = s.ringWrite.load (std::memory_order_relaxed);
        if (write - s.ringRead.load (std::memory_order_acquire) >= (uint32_t)ringSize)
            return;
        s.ring[write % ringSize] = { index, value };
        s.ringWrite.store (write + 1, std::memory_order_release);
    }

    void parameterGestureChanged (int index, bool starting) override
    {
        send (object ({ { "op", "gesture" }, { "index", index }, { "begin", starting } }));
    }

    void audioProcessorParameterChanged (juce::AudioProcessor*, int, float) override {}

    void audioProcessorChanged (juce::AudioProcessor* p, const ChangeDetails& details) override
    {
        if (details.latencyChanged)
            send (object ({ { "op", "latency" }, { "samples", p->getLatencySamples() } }));
    }

    juce::AudioPluginFormatManager formats;
    BlockPlayHead playHead; // outlives the instance that asks it
    std::unique_ptr<juce::AudioPluginInstance> instance;
    std::unique_ptr<SharedMemory> shared;
    std::unique_ptr<EditorHolder> editor;
    std::unique_ptr<ExternalEditorHolder> externalEditor;      // a window of the plugin's own
    std::unique_ptr<juce::AudioProcessorEditor> unshownEditor; // made by createEditor, for openEditor to embed
    juce::MidiBuffer midi;
    juce::AudioBuffer<float> spare; // preallocated in prepare() for channels beyond shared memory
    std::vector<float*> channels;
    uint32_t processed = 0;
    std::mutex ringLock;
};
} // namespace

int runSandboxHost (const juce::String& commandLine)
{
    auto host = std::make_unique<Host>();
    if (! host->initialiseFromCommandLine (commandLine, processId, 10000))
    {
        core::Logs::error ("sandbox", "Could not connect to Spinus (started with: " + commandLine + ")");
        return 1;
    }
    juce::MessageManager::getInstance()->runDispatchLoop();
    host = nullptr;
    return 0;
}

} // namespace spinus::plugins::sandbox
