#include "SandboxPluginFormat.h"

#include "core/Log.h"
#include "SandboxHost.h"
#include "SandboxProtocol.h"

#if JUCE_LINUX || JUCE_BSD
#include "plugins/windows/PluginDialogs.h"
#endif

#include <juce_gui_extra/juce_gui_extra.h>

#include <optional>

namespace spinus::plugins::sandbox
{

namespace
{
juce::var object (std::initializer_list<std::pair<const char*, juce::var>> items)
{
    auto* o = new juce::DynamicObject();
    for (auto& [k, v] : items)
        o->setProperty (k, v);
    return juce::var (o);
}

/** The pipe to spinus-plugin-host: requests whose answers are waited for, and messages it sends on its own.
    Its callbacks come on its own thread. */
class Connection final : public juce::ChildProcessCoordinator
{
public:
    /** A request on its way: `done` is signalled when its answer is in `result`, or when the host has gone
        (`result` is then void). */
    struct Pending
    {
        juce::WaitableEvent done { true }; // stays signalled: several may look
        juce::var result;
        int id = 0;
    };

    ~Connection() override
    {
        killWorkerProcess();
        wakeAll();
    }

    /** Sends a request; its answer is waited for on `done`. */
    std::shared_ptr<Pending> send (const juce::String& op, juce::var parameters)
    {
        auto pending = std::make_shared<Pending>();
        if (! lost)
        {
            {
                const juce::ScopedLock sl (lock);
                pending->id = ++nextId;
                pendings[pending->id] = pending;
            }
            if (! parameters.isObject())
                parameters = object ({});
            parameters.getDynamicObject()->setProperty ("op", op);
            parameters.getDynamicObject()->setProperty ("id", pending->id);
            const auto text = juce::JSON::toString (parameters, true);
            if (sendMessageToWorker (juce::MemoryBlock (text.toRawUTF8(), text.getNumBytesAsUTF8())))
                return pending;
            forget (*pending);
        }
        pending->done.signal(); // nobody to answer
        return pending;
    }

    /** No longer waits for this request's answer. */
    void forget (const Pending& pending)
    {
        const juce::ScopedLock sl (lock);
        pendings.erase (pending.id);
    }

    /** Sends without waiting for the answer. */
    void post (const juce::String& op, juce::var parameters)
    {
        if (lost)
            return;
        if (! parameters.isObject())
            parameters = object ({});
        parameters.getDynamicObject()->setProperty ("op", op);
        const auto text = juce::JSON::toString (parameters, true);
        sendMessageToWorker (juce::MemoryBlock (text.toRawUTF8(), text.getNumBytesAsUTF8()));
    }

    void setCallbacks (std::function<void (const juce::var&)> messageFn, std::function<void()> lostFn)
    {
        const juce::ScopedLock sl (callbackLock);
        onMessage = std::move (messageFn);
        onLost = std::move (lostFn);
    }

    void clearCallbacks()
    {
        const juce::ScopedLock sl (callbackLock);
        onMessage = nullptr;
        onLost = nullptr;
    }

    std::atomic<bool> lost { false };

private:
    void handleMessageFromWorker (const juce::MemoryBlock& message) override
    {
        const auto json = juce::JSON::parse (message.toString());
        if (json.hasProperty ("id"))
        {
            const juce::ScopedLock sl (lock);
            if (auto it = pendings.find ((int)json["id"]); it != pendings.end())
            {
                it->second->result = json;
                it->second->done.signal();
                pendings.erase (it);
            }
        }
        else
        {
            std::function<void (const juce::var&)> cb;
            {
                const juce::ScopedLock sl (callbackLock);
                cb = onMessage;
            }
            if (cb)
                cb (json);
        }
    }

    void handleConnectionLost() override
    {
        lost = true;
        wakeAll();
        std::function<void()> cb;
        {
            const juce::ScopedLock sl (callbackLock);
            cb = onLost;
        }
        if (cb)
            cb();
    }

    void wakeAll()
    {
        const juce::ScopedLock sl (lock);
        for (auto& [id, pending] : pendings)
            pending->done.signal();
        pendings.clear();
    }

    juce::CriticalSection lock;
    juce::CriticalSection callbackLock;
    std::function<void (const juce::var&)> onMessage; // unsolicited messages, on the connection's thread
    std::function<void()> onLost;
    int nextId = 0;
    std::map<int, std::shared_ptr<Pending>> pendings;
};

//==============================================================================
std::atomic<int> unattendedCalls { 0 };

static_assert (std::is_trivially_copyable_v<juce::AudioPlayHead::PositionInfo>);
static_assert (sizeof (juce::AudioPlayHead::PositionInfo) <= positionBytes);

/** Looks for a window of the plugin's own, for as long as one wait lasts. */
class OwnWindowLook
{
public:
    explicit OwnWindowLook (juce::int64 host) : hostProcess (host) {}

    bool shows()
    {
        if (const auto& replaced = SandboxPluginFormat::ownWindowLook())
            return replaced (hostProcess);
#if JUCE_LINUX || JUCE_BSD
        if (windows == nullptr)
            windows = std::make_unique<WineWindows> (hostProcess > 0 ? (int)hostProcess : -1);
        return windows->hasWindows();
#else
        return false;
#endif
    }

private:
    juce::int64 hostProcess;
#if JUCE_LINUX || JUCE_BSD
    std::unique_ptr<WineWindows> windows;
#endif
};

juce::int64 since (juce::uint32 then) { return (juce::int32)(juce::Time::getMillisecondCounter() - then); }

enum class Answer
{
    came,       // in the request's `result`
    lost,       // the plugin's process has gone
    silent,     // no answer in time, and no window of its own to explain it
    inOwnWindow // no answer in time while it shows a window of its own, and nobody is taken to be there
};

/** Waits for a request's answer: `timeoutMs`, and past it for as long as the plugin shows a window of its own
    that a person can answer (a registration box: the plugin does not return until it is answered), plus
    Patience::afterWindow once that window has closed. With a ScopedUnattended, such a window is not waited
    for. */
Answer waitForAnswer (Connection::Pending& pending, int timeoutMs, juce::int64 hostProcess)
{
    const auto came = [&pending] { return pending.result.isVoid() ? Answer::lost : Answer::came; };
    if (pending.done.wait (timeoutMs))
        return came();

    OwnWindowLook look (hostProcess);
    std::optional<juce::uint32> lastSeen;
    for (;;)
    {
        if (look.shows())
        {
            if (ScopedUnattended::isActive())
                return Answer::inOwnWindow;
            lastSeen = juce::Time::getMillisecondCounter();
        }
        else if (! lastSeen || since (*lastSeen) >= SandboxPluginFormat::patience().afterWindow)
            return Answer::silent;
        if (pending.done.wait (500))
            return came();
    }
}

juce::String seconds (int milliseconds) { return juce::String (juce::jmax (1, (milliseconds + 500) / 1000)) + " s"; }

class RemoteInstance;

/** A parameter of the plugin in the other process: its value is kept here, changes go across in the next
    block, and its text is asked for (on the message thread). */
class RemoteParameter final : public juce::AudioPluginInstance::HostedParameter
{
public:
    RemoteParameter (RemoteInstance& o, int i, const juce::var& info);

    float getValue() const override { return value.load(); }
    void setValue (float newValue) override;
    float getDefaultValue() const override { return defaultValue; }
    juce::String getName (int maximumLength) const override { return name.substring (0, maximumLength); }
    juce::String getLabel() const override { return label; }
    int getNumSteps() const override { return steps; }
    bool isDiscrete() const override { return discrete; }
    bool isBoolean() const override { return boolean; }
    bool isAutomatable() const override { return automatable; }
    juce::String getParameterID() const override { return id; }
    juce::String getText (float, int) const override;
    float getValueForText (const juce::String&) const override;

    /** A change from the plugin itself (its window): tells the host, without sending it back. */
    void receive (float newValue)
    {
        value = newValue;
        sendValueChangedMessageToListeners (newValue);
    }

private:
    RemoteInstance& owner;
    int index;
    juce::String id, name, label;
    float defaultValue = 0.0f;
    int steps = 0x7fffffff;
    bool discrete = false, boolean = false, automatable = true;
    std::atomic<float> value { 0.0f };
};

//==============================================================================
class RemoteInstance final : public juce::AudioPluginInstance, public SandboxedInstance, private juce::Timer
{
public:
    RemoteInstance (std::unique_ptr<Connection> c, std::unique_ptr<SharedMemory> m, juce::PluginDescription d,
                    juce::PluginDescription r, const juce::var& info)
        : juce::AudioPluginInstance (layoutFor (info)), connection (std::move (c)), memory (std::move (m)),
          description (std::move (d)), real (std::move (r)), name (info["name"].toString()),
          numIn ((int)info["inputs"]), numOut ((int)info["outputs"]), numMainOut (mainOutputOf (info).size()),
          midiIn ((bool)info["acceptsMidi"]), midiOut ((bool)info["producesMidi"]),
          pluginLatency ((int)info["latency"]), tail ((double)info["tail"]), hostProcess ((juce::int64)info["process"]),
          watch ((juce::int64)info["process"])
    {
        if (auto* list = info["parameters"].getArray())
            for (int i = 0; i < list->size(); ++i)
                addHostedParameter (std::make_unique<RemoteParameter> (*this, i, list->getReference (i)));
        changedCount = (size_t)getParameters().size();
        changed = std::make_unique<std::atomic<bool>[]> (changedCount);
        for (size_t i = 0; i < changedCount; ++i)
            changed[i] = false;
        memory->get().numChannels = juce::jlimit (1, maxChannels, juce::jmax (numIn, numOut));

        connection->setCallbacks (
            [this, token = alive] (const juce::var& message)
            {
                if (token->load (std::memory_order_acquire))
                    fromHost (message);
            },
            [this, token = alive]
            {
                if (! token->load (std::memory_order_acquire))
                    return;
                auto expected = Failure::none;
                failure.compare_exchange_strong (expected, Failure::crashed, std::memory_order_acq_rel);
            });
        startTimerHz (30);
    }

    ~RemoteInstance() override
    {
        stopTimer();
        alive->store (false, std::memory_order_release);
        connection->clearCallbacks();
        memory->get().quit = 1;
        connection = nullptr; // ends the host
    }

    //==============================================================================
    Failure getFailure() const override { return failure.load(); }
    bool isWaitingInOwnWindow() const override { return waiting.load(); }

    juce::String getProblem() const override
    {
        const juce::String off = ", so Spinus switched it off: as an instrument it is silent, as an effect it lets "
                                 "the sound through. The song keeps its settings. Reload starts it again.";
        switch (failure.load())
        {
        case Failure::hung:
            return name + " stopped answering" + off;
        case Failure::crashed:
            return name + " stopped working in its own process" + off;
        case Failure::none:
            break;
        }
        if (waiting)
            return name + " is waiting in a window of its own on the screen: it asks something there, and until "
                          "someone answers that window Spinus cannot read or change its settings.";
        return {};
    }

    void fillInPluginDescription (juce::PluginDescription& d) const override { d = description; }
    const juce::String getName() const override { return name; }

    void prepareToPlay (double rate, int block) override
    {
        // The host may still be working through blocks sent before (an export plays test notes, then prepares
        // again to render): the counters go on from where they are, and the host sets `done` to `posted` once
        // its audio thread has stopped. Resetting them here raced with that thread, whose late `done` then made
        // every later block look lost (an export of silence).
        const int extra = juce::jlimit (1, maxBlock, block);
        const auto prepared =
            ask ("prepare", object ({ { "rate", rate }, { "block", extra }, { "offline", isNonRealtime() } }),
                 SandboxPluginFormat::patience().prepare);
        // The plugin's own delay as it is now: one that changed while it played (after its sounds loaded) is
        // also sent as a message, but that one arrives later, on the message thread.
        if (prepared.hasProperty ("latency"))
            pluginLatency = (int)prepared["latency"];
        posted = collected = memory->get().posted.load (std::memory_order_acquire);
        // One block of silence ahead: the plugin has a block's time to answer (more when blocks vary).
        fifo.setSize (juce::jmax (1, numOut), 4 * maxBlock + extra);
        fifo.clear();
        fifoRead = 0;
        fifoCount = extra;
        owed = 0;
        bufferedLatency = extra;
        setLatencySamples (pluginLatency + bufferedLatency);
        stalledSamples = 0;
        hangLimit = (int64_t)(rate * 2.0);
    }

    void releaseResources() override { ask ("release", {}, SandboxPluginFormat::patience().answer); }

    /** The plugin is told too: one that streams its sounds from disk while it plays live loads them whole for a
        render, which runs faster than they could be streamed (its notes would lose their ends). */
    void setNonRealtime (bool offline) noexcept override
    {
        if (offline == isNonRealtime())
            return;
        juce::AudioPluginInstance::setNonRealtime (offline);
        if (failure == Failure::none)
            connection->post ("offline", object ({ { "offline", offline } }));
    }

    /** Goes across with the next block (this may be the audio thread): the plugin drops what still sounds, as it
        does inside Spinus (an export resets after the test notes it plays to wake an instrument). */
    void reset() override
    {
        // From the message thread (an export, after its test notes): now, once the plugin has played the
        // blocks sent so far. From the audio thread: with the next block.
        if (juce::MessageManager::existsAndIsCurrentThread())
            ask ("reset", {}, SandboxPluginFormat::patience().answer);
        else
            resetWanted.store (true, std::memory_order_release);
    }

    void processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi) override
    {
        juce::ScopedNoDenormals noDenormals;
        for (int start = 0; start < buffer.getNumSamples(); start += maxBlock)
        {
            const int n = juce::jmin (maxBlock, buffer.getNumSamples() - start);
            juce::AudioBuffer<float> part (buffer.getArrayOfWritePointers(), buffer.getNumChannels(), start, n);
            processPart (part, midi, start);
        }
        if (! midiOut)
            midi.clear();
    }

    using juce::AudioPluginInstance::processBlock;

    double getTailLengthSeconds() const override { return tail; }
    bool acceptsMidi() const override { return midiIn; }
    bool producesMidi() const override { return midiOut; }
    /** Asked of the plugin when first wanted (its window is about to open), not while it loads: finding out
        makes a VST3 create its window's view, which a plugin inside Spinus is not asked for until its window
        opens either, and a Windows plugin loading a second copy of itself was seen to never answer that. */
    bool hasEditor() const override
    {
#if JUCE_LINUX || JUCE_BSD
        if (! editor.has_value() && juce::MessageManager::existsAndIsCurrentThread())
            editor = (bool)const_cast<RemoteInstance*> (this)->ask (
                "hasEditor", {}, SandboxPluginFormat::patience().prepare)["hasEditor"];
        return editor.value_or (true);
#else
        return false;
#endif
    }
    juce::AudioProcessorEditor* createEditor() override;

    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram (int) override {}
    const juce::String getProgramName (int) override { return {}; }
    void changeProgramName (int, const juce::String&) override {}

    void getStateInformation (juce::MemoryBlock& data) override
    {
        // After a failure (or while it waits in a window of its own), the last state it had: what a reload
        // starts from.
        if (auto answer = ask ("getState", {}, SandboxPluginFormat::patience().state); answer.hasProperty ("state"))
            lastState.fromBase64Encoding (answer["state"].toString());
        data = lastState;
    }

    void setStateInformation (const void* data, int size) override
    {
        lastState = juce::MemoryBlock (data, (size_t)size);
        ask ("setState", object ({ { "state", lastState.toBase64Encoding() } }), SandboxPluginFormat::patience().state);
        showValues();
    }

    bool isBusesLayoutSupported (const BusesLayout& layout) const override
    {
        return layout.getMainInputChannels() == numIn && layout.getMainOutputChannels() == numMainOut;
    }

    //==============================================================================
    void queueChange (int index, float)
    {
        if (index >= 0 && (size_t)index < changedCount)
        {
            changed[(size_t)index].store (true, std::memory_order_release);
            anyChanged.store (true, std::memory_order_release);
        }
    }

    /** Asks the plugin's process and waits for its answer (waitForAnswer). Void when there is none: the plugin
        failed before, went silent now (it is then switched off and its process ended), or waits in a window of
        its own with nobody there (it is left alone; calls return at once until it answers). Not for the audio
        thread. */
    juce::var ask (const juce::String& op, const juce::var& parameters, int timeoutMs)
    {
        const juce::ScopedLock sl (askLock);
        if (failure != Failure::none || ! settleUnanswered())
            return {};
        // Settings changed since the plugin last played go first: they travel with the blocks it plays, and
        // while nothing plays (a script, a song being put together, no sound card) they never would, so the
        // state saved for the song, and what the plugin shows, were without them.
        if (op != "setValues" && anyChanged.exchange (false, std::memory_order_acq_rel))
        {
            juce::Array<juce::var> changes;
            const auto& all = getParameters();
            for (size_t i = 0; i < changedCount; ++i)
                if (changed[i].exchange (false, std::memory_order_acq_rel))
                    changes.add (object ({ { "index", (int)i }, { "value", all.getUnchecked ((int)i)->getValue() } }));
            if (! changes.isEmpty())
                ask ("setValues", object ({ { "changes", changes } }), SandboxPluginFormat::patience().answer);
            if (failure != Failure::none || unanswered != nullptr)
                return {};
        }
        auto pending = connection->send (op, parameters);
        switch (waitForAnswer (*pending, timeoutMs, hostProcess))
        {
        case Answer::came:
            return pending->result;
        case Answer::lost:
            noteCrash();
            break;
        case Answer::silent:
            connection->forget (*pending);
            giveUp();
            break;
        case Answer::inOwnWindow:
            unanswered = std::move (pending);
            unansweredOp = op;
            windowLastSeen = juce::Time::getMillisecondCounter();
            waiting = true;
            core::Logs::warning ("sandbox", name + " is waiting in a window of its own: Spinus goes on, and "
                                                   "its settings wait until that window is answered");
            break;
        }
        return {};
    }

    /** Asks the plugin's process for the plugin's delay as it is now (message thread). */
    void refreshLatency()
    {
        if (const auto answer = ask ("latency", {}, SandboxPluginFormat::patience().answer);
            answer.hasProperty ("latency"))
        {
            pluginLatency = (int)answer["latency"];
            setLatencySamples (pluginLatency + bufferedLatency);
        }
    }

    Connection& getConnection() { return *connection; }
    std::function<void (int, int)> onEditorSize; // the plugin's window changed size
    std::function<void()> onEditorClosed;        // the user closed a window of the plugin's own

private:
    /** The plugin's values as it has them now, shown by the parameters here (a state sets them too). */
    void showValues()
    {
        // What the plugin told of its values before this is older than the answer: not shown after it.
        auto& s = memory->get();
        const auto told = s.ringWrite.load (std::memory_order_acquire);
        if (auto answer = ask ("values", {}, SandboxPluginFormat::patience().answer); answer["values"].isArray())
        {
            for (int i = 0; i < answer["values"].size() && i < getParameters().size(); ++i)
                if (auto* p = dynamic_cast<RemoteParameter*> (getParameters()[i]))
                    p->receive ((float)(double)answer["values"][i]);
            if (juce::MessageManager::existsAndIsCurrentThread()) // the thread that reads the ring
                s.ringRead.store (told, std::memory_order_release);
        }
    }

    /** The call the plugin is still inside (it showed a window of its own, and the caller was not kept
        waiting): true once it has come back. While its window shows, the plugin is left alone; when the window
        has gone and the call still does not come back, the plugin is given up on. Holds askLock. */
    bool settleUnanswered()
    {
        if (unanswered == nullptr)
            return true;
        if (unanswered->done.wait (0))
        {
            const auto answer = unanswered->result;
            const auto op = unansweredOp;
            unanswered = nullptr;
            waiting = false;
            if (answer.isVoid())
            {
                noteCrash();
                return false;
            }
            core::Logs::info ("sandbox", name + " has come back from its own window");
            if (op == "getState" && answer.hasProperty ("state"))
                lastState.fromBase64Encoding (answer["state"].toString());
            if (op == "setState")
                showValues();
            return failure == Failure::none;
        }
        if (OwnWindowLook (hostProcess).shows())
        {
            windowLastSeen = juce::Time::getMillisecondCounter();
            return false;
        }
        if (since (windowLastSeen) < SandboxPluginFormat::patience().afterWindow)
            return false;
        connection->forget (*unanswered);
        unanswered = nullptr;
        waiting = false;
        giveUp();
        return false;
    }

    void noteCrash()
    {
        auto expected = Failure::none;
        failure.compare_exchange_strong (expected, Failure::crashed);
    }

    /** The plugin no longer answers: it is switched off and its process (with a Windows plugin's Wine side)
        ended. Not for the audio thread. */
    void giveUp()
    {
        auto expected = Failure::none;
        if (failure.compare_exchange_strong (expected, Failure::hung))
            endHost();
        report();
    }

    void endHost()
    {
        if (killed.exchange (true))
            return;
        endProcessTree (hostProcess, true);
        connection->killWorkerProcess();
    }

    /** Says the failure in the log, once. Not for the audio thread. */
    void report()
    {
        const auto f = failure.load();
        if (f == Failure::none || reportedFailure.exchange (true))
            return;
        core::Logs::error ("sandbox", name +
                                          (f == Failure::hung ? " stopped answering in its own process and was ended"
                                                              : " crashed in its own process") +
                                          "; Spinus carries on without it (" + real.pluginFormatName + " " +
                                          real.fileOrIdentifier + ")");
    }

    static BusesProperties layoutFor (const juce::var& info)
    {
        BusesProperties buses;
        if ((int)info["inputs"] > 0)
            buses = buses.withInput ("Input", juce::AudioChannelSet::canonicalChannelSet ((int)info["inputs"]), true);
        const auto outputs = (int)info["outputs"];
        const auto main = mainOutputOf (info);
        if (main.size() > 0)
            buses = buses.withOutput ("Output", main, true);
        if (outputs > main.size())
            buses = buses.withOutput ("More outputs", juce::AudioChannelSet::discreteChannels (outputs - main.size()),
                                      true);
        return buses;
    }

    /** The plugin's main output as the host reported it (its channels' kinds), or, from a host that did not
        say, all its outputs as one. */
    static juce::AudioChannelSet mainOutputOf (const juce::var& info)
    {
        const auto outputs = (int)info["outputs"];
        if (const auto* types = info["mainOutputs"].getArray();
            types != nullptr && ! types->isEmpty() && types->size() <= outputs)
        {
            juce::Array<juce::AudioChannelSet::ChannelType> kinds;
            for (const auto& type : *types)
                kinds.add ((juce::AudioChannelSet::ChannelType)(int)type);
            return juce::AudioChannelSet::channelSetWithChannels (kinds);
        }
        return outputs > 0 ? juce::AudioChannelSet::canonicalChannelSet (outputs) : juce::AudioChannelSet();
    }

    void processPart (juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi, int offset)
    {
        const int n = buffer.getNumSamples();
        auto& s = memory->get();

        if (failure != Failure::none)
        {
            // Bypassed: an effect lets its input through, an instrument is silent.
            for (int c = numIn; c < buffer.getNumChannels(); ++c)
                buffer.clear (c, 0, n);
            if (numIn == 0)
                buffer.clear();
            return;
        }

        // Send this block, unless the host is a whole ring behind (then it is dropped: silence stands for it).
        if (posted - collected >= (uint32_t)slotCount)
            owed -= n;
        else
        {
            auto& slot = s.slots[posted % slotCount];
            slot.numSamples = n;
            const int channels = juce::jlimit (1, maxChannels, s.numChannels);
            for (int c = 0; c < channels; ++c)
                if (c < numIn && c < buffer.getNumChannels())
                    std::copy_n (buffer.getReadPointer (c), n, slot.audio[c]);
                else
                    std::fill_n (slot.audio[c], n, 0.0f);

            slot.numMidi = 0;
            for (const auto event : midi)
                if (event.samplePosition >= offset && event.samplePosition < offset + n && event.numBytes <= 3 &&
                    slot.numMidi < maxMidiEvents)
                {
                    auto& m = slot.midi[slot.numMidi++];
                    m.sample = event.samplePosition - offset;
                    m.size = (uint8_t)event.numBytes;
                    std::copy_n (event.data, event.numBytes, m.bytes);
                }

            slot.reset = resetWanted.exchange (false, std::memory_order_acq_rel) ? 1 : 0;
            slot.hasPosition = 0;
            if (auto* head = getPlayHead())
                if (auto position = head->getPosition())
                {
                    // A block past the first of a long one given in parts starts later.
                    if (offset > 0 && position->getIsPlaying())
                    {
                        const auto later = (double)offset / juce::jmax (1.0, getSampleRate());
                        if (const auto samples = position->getTimeInSamples())
                            position->setTimeInSamples (*samples + offset);
                        if (const auto time = position->getTimeInSeconds())
                            position->setTimeInSeconds (*time + later);
                        if (const auto ppq = position->getPpqPosition())
                            if (const auto bpm = position->getBpm())
                                position->setPpqPosition (*ppq + later * *bpm / 60.0);
                    }
                    std::memcpy (slot.position, &*position, sizeof (*position));
                    slot.hasPosition = 1;
                }
            slot.numChanges = 0;
            if (anyChanged.exchange (false, std::memory_order_acq_rel))
            {
                const auto& parameters = getParameters();
                for (size_t i = 0; i < changedCount; ++i)
                    if (changed[i].exchange (false, std::memory_order_acq_rel))
                    {
                        if (slot.numChanges == maxParameterChanges)
                        {
                            changed[i] = true; // next block
                            anyChanged = true;
                            continue;
                        }
                        slot.changes[slot.numChanges++] = { (int32_t)i, parameters.getUnchecked ((int)i)->getValue() };
                    }
            }

            ++posted;
            s.posted.store (posted, std::memory_order_release);
            memory->postWork();
        }

        // Rendering offline: wait for this block's answer (nothing here runs in real time).
        collect();
        if (isNonRealtime())
            while (fifoCount < n && posted != collected && failure == Failure::none)
            {
                // As long as its state may take: an instrument loading its sounds holds its first blocks, and
                // inside Spinus a render simply waits for it.
                if (! memory->waitForFinished (SandboxPluginFormat::patience().state))
                    giveUp(); // a render's thread, not a sound card's
                collect();
            }

        // Out of the FIFO; what is missing is silence. The plugin's sound stays exactly `bufferedLatency` late,
        // whatever happened before: silence played for an answer that had not come is owed, and that much of
        // the late answer is skipped when it comes (collect). Keeping it instead made the plugin later for good
        // each time it was slow, by up to the FIFO's length: a drum instrument that loads its sounds while the
        // song plays ended up most of a tenth of a second behind the other instruments.
        const int padding = (int)juce::jlimit ((int64_t)0, (int64_t)n, -owed); // silence in place of lost blocks
        const int available = juce::jmin (n - padding, fifoCount);
        for (int c = 0; c < buffer.getNumChannels(); ++c)
        {
            auto* out = buffer.getWritePointer (c);
            std::fill_n (out, padding, 0.0f);
            if (c < numOut)
                for (int i = 0; i < available; ++i)
                    out[padding + i] = fifo.getSample (c, (fifoRead + i) % fifo.getNumSamples());
            else
                std::fill_n (out + padding, available, 0.0f);
            std::fill (out + padding + available, out + n, 0.0f);
        }
        fifoRead = (fifoRead + available) % fifo.getNumSamples();
        fifoCount -= available;
        owed += n - available;

        // Not answering for two seconds while blocks wait: hung. Offline, blocks come faster than real time and
        // each one waits for its answer (above), so only that wait counts.
        // Only noted here: the message thread decides (timerCallback), since a plugin asking something in a
        // window of its own may leave its audio waiting too, and is not to be ended while a person can answer.
        stalledSamples = posted != collected && ! isNonRealtime() ? stalledSamples + n : 0;
        if (stalledSamples > hangLimit)
            stalled.store (true, std::memory_order_release);
    }

    void collect()
    {
        auto& s = memory->get();
        const auto done = s.done.load (std::memory_order_acquire);
        while (collected != done)
        {
            const auto& slot = s.slots[collected % slotCount];
            const int n = slot.numSamples;
            // Too late to be heard in time: silence already played in its place.
            const int skip = (int)juce::jlimit ((int64_t)0, (int64_t)n, owed);
            const int keep = n - skip;
            owed -= skip;
            if (fifoCount + keep <= fifo.getNumSamples())
            {
                const int write = (fifoRead + fifoCount) % fifo.getNumSamples();
                // The shared memory holds the first `maxChannels`; a plugin's outputs past them are silent.
                for (int c = 0; c < fifo.getNumChannels(); ++c)
                    for (int i = 0; i < keep; ++i)
                        fifo.setSample (c, (write + i) % fifo.getNumSamples(),
                                        c < maxChannels ? slot.audio[c][skip + i] : 0.0f);
                fifoCount += keep;
            }
            else
                owed -= keep; // no room: lost, and silence stands for it
            ++collected;
            stalledSamples = 0;
            stalled.store (false, std::memory_order_release);
        }
    }

    void fromHost (const juce::var& message)
    {
        // On the connection's thread: hand over to the message thread (guarded by atomic alive token, not
        // WeakReference).
        juce::MessageManager::callAsync (
            [this, token = alive, message]
            {
                if (! token->load (std::memory_order_acquire))
                    return;
                const auto op = message["op"].toString();
                if (op == "gesture")
                {
                    if (auto* p = getParameters()[(int)message["index"]])
                        (bool)message["begin"] ? p->beginChangeGesture() : p->endChangeGesture();
                }
                else if (op == "latency")
                {
                    pluginLatency = (int)message["samples"];
                    setLatencySamples (pluginLatency + bufferedLatency);
                }
                else if (op == "editorSize" && onEditorSize)
                    onEditorSize ((int)message["width"], (int)message["height"]);
                else if (op == "editorClosed" && onEditorClosed)
                    onEditorClosed();
            });
    }

    void timerCallback() override
    {
        // Changes made in the plugin's own window.
        auto& s = memory->get();
        const auto write = s.ringWrite.load (std::memory_order_acquire);
        auto read = s.ringRead.load (std::memory_order_relaxed);
        const auto& parameters = getParameters();
        for (; read != write; ++read)
        {
            // A setting Spinus has set since and not yet sent keeps Spinus's value: what the plugin said of it
            // is older (after a preset it tells every setting, a moment later), and showing that would send
            // the old value back to the plugin in the new one's place.
            const auto change = s.ring[read % ringSize];
            if (change.index >= 0 && (size_t)change.index < changedCount &&
                changed[(size_t)change.index].load (std::memory_order_acquire))
                continue;
            if (auto* p = dynamic_cast<RemoteParameter*> (parameters[change.index]))
                p->receive (change.value);
        }
        s.ringRead.store (read, std::memory_order_release);

        // A crash: on Windows the process shows it at once, where the pipe would only time out.
        if (watch.hasEnded())
            noteCrash();

        // A plugin whose audio stopped answering (noticed on the audio thread) is given up on here, unless it
        // shows a window of its own; and a call it was left inside is looked at again. Windows are looked for
        // once a second at most.
        if (const auto now = juce::Time::getMillisecondCounter();
            failure == Failure::none && (juce::int32)(now - nextLook) >= 0)
        {
            const juce::ScopedLock sl (askLock);
            if (unanswered != nullptr)
            {
                settleUnanswered();
                nextLook = now + 1000;
            }
            else if (stalled.load (std::memory_order_acquire))
            {
                if (OwnWindowLook (hostProcess).shows())
                    nextLook = now + 1000;
                else
                    giveUp();
            }
        }

        // Noted here, on the message thread (the audio thread only sets flags).
        report();
    }

    std::unique_ptr<Connection> connection;
    std::unique_ptr<SharedMemory> memory;
    juce::PluginDescription description, real;
    juce::String name;
    int numIn = 0, numOut = 0, numMainOut = 0;
    bool midiIn = false, midiOut = false;
    mutable std::optional<bool> editor; // whether the plugin has a window of its own, once asked
    std::atomic<bool> killed { false }, reportedFailure { false };
    int pluginLatency = 0, bufferedLatency = 0;
    double tail = 0.0;
    juce::int64 hostProcess = 0;
    ProcessWatch watch;
    std::atomic<Failure> failure { Failure::none };
    juce::MemoryBlock lastState;

    // The call the plugin is still inside, showing a window of its own (askLock).
    juce::CriticalSection askLock;
    std::shared_ptr<Connection::Pending> unanswered;
    juce::String unansweredOp;
    juce::uint32 windowLastSeen = 0;
    std::atomic<bool> waiting { false };
    std::atomic<bool> stalled { false }; // set on the audio thread: blocks wait and no answer comes
    juce::uint32 nextLook = juce::Time::getMillisecondCounter(); // when a window is next looked for

    // Audio thread only.
    uint32_t posted = 0, collected = 0;
    juce::AudioBuffer<float> fifo;
    int fifoRead = 0, fifoCount = 0;
    int64_t owed = 0; // samples of silence played for answers still to come (negative: for blocks never sent)
    int64_t stalledSamples = 0, hangLimit = 96000;

    std::unique_ptr<std::atomic<bool>[]> changed; // parameters set since the last block
    size_t changedCount = 0;
    std::atomic<bool> anyChanged { false };
    std::atomic<bool> resetWanted { false }; // reset(): told with the next block
    std::shared_ptr<std::atomic<bool>> alive = std::make_shared<std::atomic<bool>> (true);

    JUCE_DECLARE_WEAK_REFERENCEABLE (RemoteInstance)
};

RemoteParameter::RemoteParameter (RemoteInstance& o, int i, const juce::var& info)
    : owner (o), index (i), id (info["id"].toString()), name (info["name"].toString()),
      label (info["label"].toString()), defaultValue ((float)(double)info["default"]), steps ((int)info["steps"]),
      discrete ((bool)info["discrete"]), boolean ((bool)info["boolean"]), automatable ((bool)info["automatable"]),
      value ((float)(double)info["value"])
{
}

void RemoteParameter::setValue (float newValue)
{
    value = newValue;
    owner.queueChange (index, newValue);
}

juce::String RemoteParameter::getText (float v, int maximumLength) const
{
    if (juce::MessageManager::existsAndIsCurrentThread())
        if (auto answer = owner.ask ("text", object ({ { "index", index }, { "value", v } }),
                                     SandboxPluginFormat::patience().answer);
            answer.hasProperty ("text"))
            return answer["text"].toString().substring (0, maximumLength);
    return juce::String (v, 2);
}

float RemoteParameter::getValueForText (const juce::String& text) const
{
    if (juce::MessageManager::existsAndIsCurrentThread())
        if (auto answer = owner.ask ("valueForText", object ({ { "index", index }, { "text", text } }),
                                     SandboxPluginFormat::patience().answer);
            answer.hasProperty ("value"))
            return (float)(double)answer["value"];
    return text.getFloatValue();
}

//==============================================================================
#if JUCE_LINUX || JUCE_BSD
/** The plugin's window from the other process, inside Spinus's window (XEmbed). A window of the plugin's own (an
    LV2 external UI) shows from the other process by itself: this editor is then a 1 x 1 stand-in with the
    "externalWindow" property, as inside Spinus (cmake/juce/Lv2ExternalUi.inc), and closes its window when the
    user closes the plugin's. */
class RemoteEditor final : public juce::AudioProcessorEditor
{
public:
    explicit RemoteEditor (RemoteInstance& i) : juce::AudioProcessorEditor (i), instance (i)
    {
        addAndMakeVisible (embed);
        setSize (400, 300);
        instance.onEditorSize = [this] (int w, int h) { setSize (w, h); };
        const auto answer = instance.ask ("createEditor", {}, SandboxPluginFormat::patience().prepare);
        if ((bool)answer["external"])
        {
            external = true;
            removeChildComponent (&embed);
            setSize (1, 1);
            getProperties().set ("externalWindow", true);
            instance.onEditorClosed = [this]
            {
                if (auto* top = getTopLevelComponent(); top != nullptr && top != this)
                    top->userTriedToCloseWindow();
            };
        }
    }

    ~RemoteEditor() override
    {
        instance.onEditorSize = nullptr;
        instance.onEditorClosed = nullptr;
        instance.getConnection().post ("closeEditor", {});
    }

    void setName (const juce::String& newName) override
    {
        juce::AudioProcessorEditor::setName (newName);
        if (external)
            instance.getConnection().post ("editorTitle", object ({ { "title", newName } }));
    }

    void parentHierarchyChanged() override
    {
        // The host window exists once this is on screen: then the plugin's window goes into it.
        if (external || opened || getPeer() == nullptr || embed.getHostWindowID() == 0)
            return;
        opened = true;
        const auto answer = instance.ask ("openEditor", object ({ { "parent", (juce::int64)embed.getHostWindowID() } }),
                                          SandboxPluginFormat::patience().prepare);
        if (answer.hasProperty ("width"))
            setSize ((int)answer["width"], (int)answer["height"]);
    }

    void resized() override { embed.setBounds (getLocalBounds()); }

private:
    RemoteInstance& instance;
    juce::XEmbedComponent embed { juce::XEmbedComponentOptions().withWantsKeyboardFocus (true) };
    bool opened = false;
    bool external = false; // a window of the plugin's own, shown by the other process
};

juce::AudioProcessorEditor* RemoteInstance::createEditor() { return hasEditor() ? new RemoteEditor (*this) : nullptr; }
#else
juce::AudioProcessorEditor* RemoteInstance::createEditor() { return nullptr; }
#endif
} // namespace

//==============================================================================
SandboxPluginFormat::SandboxPluginFormat (
    juce::File host,
    std::function<std::optional<juce::PluginDescription> (const juce::String&, const juce::String&, int)> real)
    : hostExecutable (std::move (host)), findReal (std::move (real))
{
}

juce::PluginDescription SandboxPluginFormat::describe (const juce::PluginDescription& real)
{
    auto d = real;
    d.pluginFormatName = formatName;
    d.fileOrIdentifier = real.pluginFormatName + ":" + real.fileOrIdentifier;
    return d;
}

std::pair<juce::String, juce::String> SandboxPluginFormat::realFormatAndFile (const juce::PluginDescription& d)
{
    return { d.fileOrIdentifier.upToFirstOccurrenceOf (":", false, false),
             d.fileOrIdentifier.fromFirstOccurrenceOf (":", false, false) };
}

ScopedUnattended::ScopedUnattended() noexcept { ++unattendedCalls; }
ScopedUnattended::~ScopedUnattended() { --unattendedCalls; }
bool ScopedUnattended::isActive() noexcept { return unattendedCalls.load() > 0; }

Patience& SandboxPluginFormat::patience() noexcept
{
    static Patience patience;
    return patience;
}

std::function<bool (juce::int64)>& SandboxPluginFormat::ownWindowLook() noexcept
{
    static std::function<bool (juce::int64)> look;
    return look;
}

juce::String problemOf (const juce::AudioProcessor& processor)
{
    const auto* sandboxed = dynamic_cast<const SandboxedInstance*> (&processor);
    return sandboxed != nullptr ? sandboxed->getProblem() : juce::String();
}

void SandboxPluginFormat::tryAgain (const juce::PluginDescription& d)
{
    gaveUp.erase (d.pluginFormatName == formatName ? d.fileOrIdentifier : describe (d).fileOrIdentifier);
}

bool SandboxPluginFormat::hasGivenUpOn (const juce::PluginDescription& d) const
{
    return gaveUp.contains (d.pluginFormatName == formatName ? d.fileOrIdentifier : describe (d).fileOrIdentifier);
}

void SandboxPluginFormat::refreshLatency (juce::AudioPluginInstance& instance)
{
    if (auto* remote = dynamic_cast<RemoteInstance*> (&instance))
        remote->refreshLatency();
}

void SandboxPluginFormat::createPluginInstance (const juce::PluginDescription& description, double rate, int block,
                                                PluginCreationCallback callback)
{
    const auto [format, file] = realFormatAndFile (description);
    auto fail = [&callback, name = description.name] (const juce::String& why)
    {
        core::Logs::warning ("sandbox", "Could not load " + name + " in its own process: " + why);
        callback (nullptr, why);
    };
    // It did not answer last time: every change to the song asks for a missing plugin again, and would wait
    // for it again. Reload tries (tryAgain).
    if (const auto it = gaveUp.find (description.fileOrIdentifier); it != gaveUp.end())
        return callback (nullptr, it->second);
    const auto real = findReal ? findReal (format, file, description.uniqueId) : std::nullopt;
    if (! real)
        return fail ("Spinus does not know the plugin " + description.name);
    const auto withHostLibraries = needsHostLibraries && needsHostLibraries (*real);
    const auto& host = withHostLibraries ? hostLibrariesLauncher : hostExecutable;
    if (! host.existsAsFile())
        return fail (host.getFileName() + " is missing");

    auto memory = SharedMemory::create();
    if (memory == nullptr)
        return fail ("Spinus could not share memory with the plugin's process");
    auto connection = std::make_unique<Connection>();
    // The host's process ID, known before it answers anything (it may never): the one Spinus starts here.
    const auto before = processesStartedBy (currentProcessId());
    if (! connection->launchWorkerProcess (host, processId, 5000, 0))
        return fail ("Spinus could not start the plugin's process");
    juce::int64 hostProcess = 0;
    for (auto process : processesStartedBy (currentProcessId()))
        if (hostProcess == 0 && std::find (before.begin(), before.end(), process) == before.end())
            hostProcess = process;

    auto xml = real->createXml();
    const auto wait = patience().load;
    const auto pending =
        connection->send ("load", object ({ { "description", xml->toString() }, { "memory", memory->getName() } }));
    const auto answer = waitForAnswer (*pending, wait, hostProcess);
    memory->unlink(); // both sides have it now (or the host never will)
    const auto& info = pending->result;
    if (answer == Answer::silent || answer == Answer::inOwnWindow)
    {
        // Ended with a Windows plugin's Wine side, which may be what went silent.
        endProcessTree (hostProcess, true);
        const juce::String kept = " The song keeps its settings; Reload tries it again.";
        const auto why =
            answer == Answer::silent
                ? real->name + " did not answer while it loaded (" + seconds (wait) +
                      "), so Spinus ended its process and left it out." + kept
                : real->name + " asked something in a window of its own while it loaded, and nobody answered it in " +
                      seconds (wait) +
                      ", so Spinus ended its process and left it out. Add it in Spinus's window "
                      "to answer what it asks." +
                      kept;
        gaveUp[description.fileOrIdentifier] = why;
        return fail (why);
    }
    if (! info.hasProperty ("name"))
        return fail (info.hasProperty ("error") ? info["error"].toString()
                                                : juce::String ("the plugin's process ended while it loaded"));
    core::Logs::info ("sandbox", "Loaded " + real->name + " in its own process (" +
                                     juce::String ((juce::int64)info["process"]) +
                                     (withHostLibraries ? ", with the computer's libraries)" : ")"));

    auto instance =
        std::make_unique<RemoteInstance> (std::move (connection), std::move (memory), description, *real, info);
    instance->setRateAndBufferSizeDetails (rate, block);
    callback (std::move (instance), {});
}

} // namespace spinus::plugins::sandbox
