#include <catch2/catch_test_macros.hpp>

#include "plugins/clap/ClapPluginFormat.h"
#include "plugins/sandbox/SandboxPluginFormat.h"

#include "plugins/sandbox/SandboxProtocol.h"

#include <cstdlib>
#include <thread>

using namespace spinus::plugins;
using sandbox::SandboxPluginFormat;
using Failure = sandbox::SandboxedInstance::Failure;

namespace
{
juce::PluginDescription crashTest()
{
    ClapPluginFormat clap;
    juce::OwnedArray<juce::PluginDescription> found;
    clap.findAllTypesForFile (
        found, juce::File (SPINUS_BROKEN_PLUGINS_DIR).getChildFile ("crash-test.clap").getFullPathName());
    REQUIRE (found.size() == 1);
    return *found[0];
}

struct Fixture
{
    Fixture()
        : real (crashTest()), format (juce::File (SPINUS_PLUGIN_HOST),
                                      [this] (const juce::String& f, const juce::String& file,
                                              int) -> std::optional<juce::PluginDescription>
                                      {
                                          if (f == real.pluginFormatName && file == real.fileOrIdentifier)
                                              return real;
                                          return std::nullopt;
                                      })
    {
    }

    std::unique_ptr<juce::AudioPluginInstance> load()
    {
        juce::String error;
        auto instance =
            format.createInstanceFromDescription (SandboxPluginFormat::describe (real), 48000.0, block, error);
        INFO (error);
        REQUIRE (instance != nullptr);
        return instance;
    }

    /** Plays blocks of a 1 kHz sine (amplitude 0.5) and keeps the left output. Paced: like an audio
        device, a block every block's time, with the message loop running between. */
    std::vector<float> play (juce::AudioPluginInstance& instance, int blocks, bool paced)
    {
        std::vector<float> out;
        juce::AudioBuffer<float> buffer (2, block);
        juce::MidiBuffer midi;
        for (int b = 0; b < blocks; ++b)
        {
            for (int i = 0; i < block; ++i)
                for (int c = 0; c < 2; ++c)
                    buffer.setSample (c, i,
                                      0.5f * (float)std::sin (2.0 * M_PI * 1000.0 * (double)(phase + i) / 48000.0));
            phase += block;
            instance.processBlock (buffer, midi);
            out.insert (out.end(), buffer.getReadPointer (0), buffer.getReadPointer (0) + block);
            if (paced)
                juce::MessageManager::getInstance()->runDispatchLoopUntil (1000 * block / 48000);
        }
        return out;
    }

    static float peak (const std::vector<float>& x, size_t from, size_t to)
    {
        float p = 0.0f;
        for (auto i = from; i < std::min (to, x.size()); ++i)
            p = std::max (p, std::abs (x[i]));
        return p;
    }

    static constexpr int block = 256;
    juce::PluginDescription real;
    SandboxPluginFormat format;
    int64_t phase = 0;
};

/** An environment variable for the plugin's process (the test plugin reads it), for as long as this lives. */
struct ScopedEnvironment
{
    ScopedEnvironment (const char* n, const char* value) : name (n) { set (value); }
    ~ScopedEnvironment() { set (""); }
    ScopedEnvironment (const ScopedEnvironment&) = delete;
    ScopedEnvironment& operator= (const ScopedEnvironment&) = delete;

    void set (const char* value) const
    {
#if JUCE_WINDOWS
        _putenv_s (name, value);
#else
        setenv (name, value, 1); // NOLINT(concurrency-mt-unsafe): the tests' only thread that touches it
#endif
    }
    const char* name;
};

/** Short waits for a plugin's process, and (tests set it) whether it shows a window of its own. */
struct ShortPatience
{
    ShortPatience()
    {
        auto& p = SandboxPluginFormat::patience();
        p.load = 1500;
        p.state = p.prepare = p.answer = 700;
        p.afterWindow = 500;
    }
    ~ShortPatience()
    {
        SandboxPluginFormat::patience() = saved;
        SandboxPluginFormat::ownWindowLook() = nullptr;
    }
    ShortPatience (const ShortPatience&) = delete;
    ShortPatience& operator= (const ShortPatience&) = delete;

    sandbox::Patience saved = SandboxPluginFormat::patience();
};

/** How long `work` took, in milliseconds. */
int timed (const std::function<void()>& work)
{
    const auto start = juce::Time::getMillisecondCounterHiRes();
    work();
    return (int)(juce::Time::getMillisecondCounterHiRes() - start);
}

bool waitFor (const std::function<bool()>& done, int ms = 5000)
{
    const auto end = juce::Time::getMillisecondCounter() + (juce::uint32)ms;
    while (! done() && juce::Time::getMillisecondCounter() < end)
        juce::MessageManager::getInstance()->runDispatchLoopUntil (20);
    return done();
}
} // namespace

TEST_CASE ("A plugin in its own process: audio, parameters, text and state", "[plugins][sandbox]")
{
    Fixture f;
    auto instance = f.load();
    CHECK (instance->getName() == "Crash Test");
    CHECK (instance->getTotalNumInputChannels() == 2);
    CHECK (instance->getTotalNumOutputChannels() == 2);
    const auto& parameters = instance->getParameters();
    REQUIRE (parameters.size() == 6);
    CHECK (parameters[0]->getName (100) == "Gain");
    CHECK (juce::approximatelyEqual (parameters[0]->getValue(), 1.0f));
    CHECK (parameters[0]->getText (0.5f, 100) == "50 %");
    CHECK (juce::approximatelyEqual (parameters[0]->getValueForText ("25 %"), 0.25f));
    juce::PluginDescription described;
    instance->fillInPluginDescription (described);
    CHECK (described.pluginFormatName == "Spinus Sandbox");

    // Offline: each block waits for its answer, one block late (the reported latency).
    instance->setNonRealtime (true);
    instance->prepareToPlay (48000.0, Fixture::block);
    CHECK (instance->getLatencySamples() == Fixture::block);
    auto out = f.play (*instance, 8, false);
    CHECK (Fixture::peak (out, 0, Fixture::block) < 1.0e-6f);
    CHECK (std::abs (Fixture::peak (out, (size_t)Fixture::block * 2, (size_t)Fixture::block * 8) - 0.5f) < 0.01f);

    // A parameter set here reaches the plugin.
    parameters[0]->setValue (0.5f);
    out = f.play (*instance, 4, false);
    CHECK (std::abs (Fixture::peak (out, (size_t)Fixture::block * 2, (size_t)Fixture::block * 4) - 0.25f) < 0.01f);

    // In real time, paced like an audio device.
    instance->releaseResources();
    instance->setNonRealtime (false);
    instance->prepareToPlay (48000.0, Fixture::block);
    out = f.play (*instance, 60, true);
    CHECK (std::abs (Fixture::peak (out, (size_t)Fixture::block * 20, (size_t)Fixture::block * 60) - 0.25f) < 0.01f);

    // State: another instance gets the gain, and shows it.
    juce::MemoryBlock state;
    instance->getStateInformation (state);
    auto second = f.load();
    second->setStateInformation (state.getData(), (int)state.getSize());
    CHECK (juce::approximatelyEqual (second->getParameters()[0]->getValue(), 0.5f));
}

TEST_CASE ("A plugin that crashes or hangs in its own process leaves Spinus running", "[plugins][sandbox]")
{
    Fixture f;
    auto sandboxed = [] (juce::AudioPluginInstance& i) { return dynamic_cast<sandbox::SandboxedInstance*> (&i); };

    // Crash: the process goes, the instance says so and lets its input through.
    {
        auto instance = f.load();
        REQUIRE (sandboxed (*instance) != nullptr);
        instance->prepareToPlay (48000.0, Fixture::block);
        f.play (*instance, 20, true);
        CHECK (sandboxed (*instance)->getFailure() == Failure::none);
        instance->getParameters()[1]->setValue (1.0f); // Crash
        f.play (*instance, 20, true);
        CHECK (waitFor ([&] { return sandboxed (*instance)->getFailure() == Failure::crashed; }));
        const auto out = f.play (*instance, 4, true);
        CHECK (std::abs (Fixture::peak (out, 0, out.size()) - 0.5f) < 0.01f); // bypassed
        juce::MemoryBlock state;
        instance->getStateInformation (state); // the last state it had, for reloading
    }

    // Hang: after two seconds without answers it is called hung, and its process is ended.
    {
        auto instance = f.load();
        instance->prepareToPlay (48000.0, Fixture::block);
        f.play (*instance, 10, true);
        instance->getParameters()[2]->setValue (1.0f); // Hang
        f.play (*instance, 48000 * 5 / 2 / Fixture::block, true);
        CHECK (sandboxed (*instance)->getFailure() == Failure::hung);
    }
}

TEST_CASE ("A plugin in its own process stays as late as it says after it was slow", "[plugins][sandbox]")
{
    Fixture f;
    auto instance = f.load();
    instance->prepareToPlay (48000.0, Fixture::block);
    REQUIRE (instance->getLatencySamples() == Fixture::block);

    // A ramp through the plugin (gain 1), paced like a sound card: where a sample comes out tells how late it is.
    int64_t at = 0;
    const auto value = [] (int64_t i) { return (float)(i % 8192) / 8192.0f; };
    const auto playAndMeasure = [&] (int blocks)
    {
        juce::AudioBuffer<float> buffer (2, Fixture::block);
        juce::MidiBuffer midi;
        int late = -1;
        for (int b = 0; b < blocks; ++b)
        {
            for (int i = 0; i < Fixture::block; ++i)
                for (int c = 0; c < 2; ++c)
                    buffer.setSample (c, i, value (at + i));
            instance->processBlock (buffer, midi);
            const auto heard = buffer.getSample (0, 0); // the block's first sample: which one of the ramp is it?
            late = -1;
            for (int d = 0; d < 8192 && late < 0; ++d)
                if (std::abs (heard - value (at - d + 32768)) < 1.0e-6f && heard > 0.0f)
                    late = d;
            at += Fixture::block;
            juce::MessageManager::getInstance()->runDispatchLoopUntil (1000 * Fixture::block / 48000);
        }
        return late; // of the last block
    };
    CHECK (playAndMeasure (40) == Fixture::block);

    // One block takes 60 ms (about eleven blocks' time): silence plays meanwhile, and then the plugin is back
    // where it was, not later by what it missed.
    instance->getParameters()[3]->setValue (1.0f); // Stall
    playAndMeasure (30);
    CHECK (playAndMeasure (40) == Fixture::block);
    instance->getParameters()[3]->setValue (0.0f);
    playAndMeasure (10);
    instance->getParameters()[3]->setValue (1.0f);
    playAndMeasure (30);
    CHECK (playAndMeasure (40) == Fixture::block);
}

TEST_CASE ("A plugin in its own process: a delay it tells only once it has played is known at once",
           "[plugins][sandbox]")
{
    Fixture f;
    auto instance = f.load();
    instance->getParameters()[4]->setValue (1.0f); // Late: 480 samples, said after its first block
    instance->setNonRealtime (true);
    instance->prepareToPlay (48000.0, Fixture::block);
    CHECK (instance->getLatencySamples() == Fixture::block);
    f.play (*instance, 4, false); // no messages are handled here: as an export's test notes
    std::this_thread::sleep_for (std::chrono::milliseconds (200));
    CHECK (instance->getLatencySamples() == Fixture::block); // its message has not arrived yet

    SECTION ("asked for")
    {
        SandboxPluginFormat::refreshLatency (*instance);
        CHECK (instance->getLatencySamples() == 480 + Fixture::block);
    }
    SECTION ("preparing again")
    {
        instance->prepareToPlay (48000.0, Fixture::block);
        CHECK (instance->getLatencySamples() == 480 + Fixture::block);
    }
}

TEST_CASE ("A separated plugin's window shows inside a Spinus window", "[plugins][sandbox][clap-gui]")
{
#if defined(SPINUS_PLUGINS_DIR)
    const auto surge = juce::File (SPINUS_PLUGINS_DIR).getChildFile ("Surge XT.clap");
#else
    const juce::File surge;
#endif
    if (! surge.existsAsFile())
        SKIP ("bundled plugins not built");

    ClapPluginFormat clap;
    juce::OwnedArray<juce::PluginDescription> found;
    clap.findAllTypesForFile (found, surge.getFullPathName());
    const juce::PluginDescription* real = nullptr;
    for (auto* d : found)
        if (d->name == "Surge XT")
            real = d;
    REQUIRE (real != nullptr);
    SandboxPluginFormat format (juce::File (SPINUS_PLUGIN_HOST),
                                [real] (const juce::String&, const juce::String&,
                                        int) -> std::optional<juce::PluginDescription> { return *real; });
    juce::String error;
    auto instance = format.createInstanceFromDescription (SandboxPluginFormat::describe (*real), 48000.0, 512, error);
    INFO (error);
    REQUIRE (instance != nullptr);
    REQUIRE (instance->hasEditor());

    std::unique_ptr<juce::AudioProcessorEditor> editor (instance->createEditorAndMakeActive());
    REQUIRE (editor != nullptr);
    {
        juce::DocumentWindow window ("Surge XT (separate process)", juce::Colours::black, 0);
        window.setUsingNativeTitleBar (true);
        window.setContentNonOwned (editor.get(), true);
        window.setVisible (true);
        // The plugin's own window opens in the other process and takes its size here.
        CHECK (waitFor ([&] { return editor->getWidth() > 500 && editor->getHeight() > 300; }, 15000));
        INFO (editor->getWidth() << " x " << editor->getHeight());
        if (juce::SystemStats::getEnvironmentVariable ("SPINUS_KEEP_WINDOW", {}).isNotEmpty())
            juce::MessageManager::getInstance()->runDispatchLoopUntil (8000); // to look at it
        window.clearContentComponent();
    }
    editor = nullptr;
    juce::MessageManager::getInstance()->runDispatchLoopUntil (100);
}

//==============================================================================
// A plugin that goes silent on its main thread, as a Windows plugin does whose Wine side died or deadlocked:
// inside Spinus that froze Spinus for good; in its own process each wait ends.

TEST_CASE ("A plugin in its own process that stops answering a call is switched off after one wait",
           "[plugins][sandbox][silent]")
{
    const ShortPatience patience;
    Fixture f;
    auto sandboxed = [] (juce::AudioPluginInstance& i) { return dynamic_cast<sandbox::SandboxedInstance*> (&i); };
    const ScopedEnvironment silent ("SPINUS_CRASH_TEST_TEXT", "silent");
    auto instance = f.load();
#if JUCE_LINUX
    const auto started = sandbox::processesStartedBy (sandbox::currentProcessId());
    REQUIRE (! started.empty());
#endif
    CHECK (sandbox::problemOf (*instance).isEmpty());

    // The first call waits, once: no text comes, so the plain number stands for it.
    juce::String text;
    const auto first = timed ([&] { text = instance->getParameters()[0]->getText (0.5f, 100); });
    CHECK (text == "0.50");
    CHECK (first >= 600);
    CHECK (first < 4000);
    CHECK (sandboxed (*instance)->getFailure() == Failure::hung);
    CHECK_FALSE (sandboxed (*instance)->isWaitingInOwnWindow());
    CHECK (sandbox::problemOf (*instance).contains ("Crash Test stopped answering, so Spinus switched it off"));
    CHECK (sandbox::problemOf (*instance).contains ("Reload"));

    // Every later call comes back at once, whatever it asks.
    juce::MemoryBlock state;
    const auto later = timed (
        [&]
        {
            for (auto* parameter : instance->getParameters())
                parameter->getText (0.25f, 100);
            instance->getStateInformation (state);
            instance->prepareToPlay (48000.0, Fixture::block);
            instance->releaseResources();
        });
    CHECK (later < 300);

    // Switched off: as an effect it lets its input through.
    instance->prepareToPlay (48000.0, Fixture::block);
    const auto out = f.play (*instance, 4, false);
    CHECK (std::abs (Fixture::peak (out, 0, out.size()) - 0.5f) < 0.01f);

#if JUCE_LINUX
    // Its process was ended, not left waiting.
    CHECK (waitFor (
        [&]
        {
            const auto now = sandbox::processesStartedBy (sandbox::currentProcessId());
            return std::none_of (started.begin(), started.end(),
                                 [&] (auto process)
                                 {
                                     return std::find (now.begin(), now.end(), process) != now.end() &&
                                            juce::File ("/proc/" + juce::String (process) + "/stat")
                                                    .loadFileAsString()
                                                    .fromLastOccurrenceOf (")", false, false)
                                                    .trim()[0] != 'Z';
                                 });
        }));
#endif
}

TEST_CASE ("A plugin that does not answer while it loads in its own process is left out, until asked for again",
           "[plugins][sandbox][silent]")
{
    const ShortPatience patience;
    Fixture f;
    const auto description = SandboxPluginFormat::describe (f.real);
    juce::String error;
    {
        const ScopedEnvironment silent ("SPINUS_CRASH_TEST_LOAD", "silent");
        std::unique_ptr<juce::AudioPluginInstance> instance;
        const auto first =
            timed ([&] { instance = f.format.createInstanceFromDescription (description, 48000.0, 256, error); });
        CHECK (instance == nullptr);
        CHECK (first >= 1400);
        // A slow machine (CI on Windows took 6.6 s) still shows the wait is bounded: the real limit is 60 s.
        CHECK (first < 20000);
        CHECK (error.contains ("Crash Test did not answer while it loaded"));
        CHECK (error.contains ("left it out"));
        CHECK (error.contains ("Reload"));
        CHECK (f.format.hasGivenUpOn (f.real));
    }

    // Not tried again by itself (every change to a song asks for its missing plugins): the same answer, at once,
    // though the plugin would load now.
    juce::String again;
    std::unique_ptr<juce::AudioPluginInstance> instance;
    const auto second =
        timed ([&] { instance = f.format.createInstanceFromDescription (description, 48000.0, 256, again); });
    CHECK (instance == nullptr);
    CHECK (second < 300);
    CHECK (again == error);

    // Reload asks for it.
    f.format.tryAgain (f.real);
    CHECK_FALSE (f.format.hasGivenUpOn (f.real));
    instance = f.load();
    CHECK (instance->getParameters()[0]->getText (0.5f, 100) == "50 %");
}

TEST_CASE ("A plugin in its own process that shows a window of its own is waited for while a person can answer",
           "[plugins][sandbox][silent]")
{
    const ShortPatience patience;
    Fixture f;
    auto sandboxed = [] (juce::AudioPluginInstance& i) { return dynamic_cast<sandbox::SandboxedInstance*> (&i); };

    SECTION ("the user's own call waits until the plugin answers")
    {
        SandboxPluginFormat::ownWindowLook() = [] (juce::int64) { return true; };
        const ScopedEnvironment slow ("SPINUS_CRASH_TEST_TEXT", "slow"); // two seconds: longer than the wait
        auto instance = f.load();
        juce::String text;
        const auto took = timed ([&] { text = instance->getParameters()[0]->getText (0.5f, 100); });
        CHECK (text == "50 %");
        CHECK (took >= 1800);
        CHECK (sandboxed (*instance)->getFailure() == Failure::none);
        CHECK (sandbox::problemOf (*instance).isEmpty());
    }

    SECTION ("an agent's call comes back and says so, and the plugin is left alone")
    {
        SandboxPluginFormat::ownWindowLook() = [] (juce::int64) { return true; };
        const ScopedEnvironment slow ("SPINUS_CRASH_TEST_TEXT", "slow");
        auto instance = f.load();
        juce::String text;
        int took = 0;
        {
            const sandbox::ScopedUnattended unattended;
            CHECK (sandbox::ScopedUnattended::isActive());
            took = timed ([&] { text = instance->getParameters()[0]->getText (0.5f, 100); });
        }
        CHECK_FALSE (sandbox::ScopedUnattended::isActive());
        CHECK (text == "0.50");
        CHECK (took >= 600);
        CHECK (took < 1700);
        CHECK (sandboxed (*instance)->getFailure() == Failure::none);
        CHECK (sandboxed (*instance)->isWaitingInOwnWindow());
        CHECK (sandbox::problemOf (*instance).contains ("Crash Test is waiting in a window of its own"));
        // Until it answers, calls come back at once.
        CHECK (timed ([&] { instance->getParameters()[0]->getText (0.25f, 100); }) < 300);

        // Its window answered, the plugin comes back by itself and works as before.
        CHECK (waitFor ([&] { return ! sandboxed (*instance)->isWaitingInOwnWindow(); }));
        CHECK (sandboxed (*instance)->getFailure() == Failure::none);
        CHECK (sandbox::problemOf (*instance).isEmpty());
        CHECK (instance->getParameters()[0]->getText (0.25f, 100) == "25 %");
    }

    SECTION ("once the window has closed and no answer comes, the plugin is given up on")
    {
        const auto closesAt = juce::Time::getMillisecondCounter() + 60000;
        auto closes = std::make_shared<std::atomic<juce::uint32>> (closesAt);
        SandboxPluginFormat::ownWindowLook() = [closes] (juce::int64)
        { return (juce::int32)(closes->load() - juce::Time::getMillisecondCounter()) > 0; };
        const ScopedEnvironment silent ("SPINUS_CRASH_TEST_TEXT", "silent");
        auto instance = f.load();
        closes->store (juce::Time::getMillisecondCounter() + 1500); // the window stays for a second and a half
        const auto took = timed ([&] { instance->getParameters()[0]->getText (0.5f, 100); });
        CHECK (took >= 1500); // while the window showed, then the wait after it was last seen
        CHECK (took < 6000);
        CHECK (sandboxed (*instance)->getFailure() == Failure::hung);
    }
}

//==============================================================================
namespace
{
/** A song at 137 BPM, playing, a given number of beats in. */
struct TestPlayHead final : juce::AudioPlayHead
{
    juce::Optional<PositionInfo> getPosition() const override
    {
        PositionInfo info;
        info.setBpm (137.0);
        info.setIsPlaying (playing);
        info.setPpqPosition (beats);
        info.setTimeInSamples ((int64_t)(beats * 60.0 / 137.0 * 48000.0));
        info.setTimeSignature (juce::AudioPlayHead::TimeSignature { 3, 4 });
        return info;
    }
    bool playing = true;
    double beats = 0.0;
};
} // namespace

TEST_CASE ("A plugin in its own process is told where the song is and how fast", "[plugins][sandbox]")
{
    // Without it a plugin's tempo-synced parts stay off: a sampled guitar's echo did, so its notes ended
    // 13 dB quieter in a separate process than inside Spinus.
    const ScopedEnvironment transport ("SPINUS_CRASH_TEST_PLAYS", "transport");
    Fixture f;
    auto instance = f.load();
    instance->setNonRealtime (true);
    instance->prepareToPlay (48000.0, Fixture::block);

    juce::AudioBuffer<float> buffer (2, Fixture::block);
    juce::MidiBuffer midi;
    const auto playBlocks = [&] (int blocks)
    {
        for (int b = 0; b < blocks; ++b)
        {
            buffer.clear();
            instance->processBlock (buffer, midi);
        }
        return std::pair { buffer.getSample (0, Fixture::block - 1), buffer.getSample (1, Fixture::block - 1) };
    };

    // No play head: the plugin is told nothing.
    CHECK (std::abs (playBlocks (4).first) < 1.0e-9f);

    TestPlayHead head;
    head.beats = 12.5;
    instance->setPlayHead (&head);
    auto heard = playBlocks (4);
    CHECK (std::abs (heard.first - 0.137f) < 1.0e-6f);   // the tempo, playing
    CHECK (std::abs (heard.second - 0.0125f) < 1.0e-6f); // where the song is

    // Each block carries the position of its own start (answers come one block late).
    head.beats = 40.0;
    playBlocks (1);
    head.beats = 41.0;
    heard = playBlocks (1);
    CHECK (std::abs (heard.second - 0.040f) < 1.0e-6f);
    heard = playBlocks (1);
    CHECK (std::abs (heard.second - 0.041f) < 1.0e-6f);

    head.playing = false;
    CHECK (std::abs (playBlocks (4).first - 0.0685f) < 1.0e-6f); // stopped
    instance->setPlayHead (nullptr);
}

TEST_CASE ("A setting changed while a plugin in its own process plays nothing is in its state and its texts",
           "[plugins][sandbox]")
{
    // Changes travel with the blocks a plugin plays. With nothing playing (a script, a song being put together)
    // they never arrived: the song was saved with the plugin's state as it was before them.
    Fixture f;
    auto instance = f.load();
    instance->getParameters()[0]->setValue (0.25f); // Gain, never played
    juce::MemoryBlock state;
    instance->getStateInformation (state);

    auto second = f.load();
    second->setStateInformation (state.getData(), (int)state.getSize());
    CHECK (std::abs (second->getParameters()[0]->getValue() - 0.25f) < 1.0e-6f);

    // Set again right after a state was loaded: what the plugin tells of its values for that state (a moment
    // later, as some do for a preset) does not take the newer value's place.
    second->getParameters()[0]->setValue (0.75f);
    juce::MessageManager::getInstance()->runDispatchLoopUntil (300);
    CHECK (std::abs (second->getParameters()[0]->getValue() - 0.75f) < 1.0e-6f);
    second->getStateInformation (state);
    auto third = f.load();
    third->setStateInformation (state.getData(), (int)state.getSize());
    juce::MessageManager::getInstance()->runDispatchLoopUntil (300);
    CHECK (std::abs (third->getParameters()[0]->getValue() - 0.75f) < 1.0e-6f);
    second->getParameters()[0]->setValue (0.25f);

    // And it plays with it.
    second->setNonRealtime (true);
    second->prepareToPlay (48000.0, Fixture::block);
    const auto out = f.play (*second, 8, false);
    CHECK (std::abs (Fixture::peak (out, (size_t)Fixture::block * 2, (size_t)Fixture::block * 8) - 0.125f) < 0.01f);
}

#if defined(SPINUS_TEST_LV2_UI_BUNDLE)
TEST_CASE ("A separated LV2 plugin's window of its own shows from its process and closes Spinus's",
           "[plugins][sandbox][lv2-gui]")
{
    // The test plugin's external UI (tests/plugins/Lv2UiTestPlugin.c) closes itself, as a user closing its
    // window, after a few runs when its title ends in "[close]": so it was given the title, shown and run there.
    const auto bundle = juce::File (SPINUS_TEST_LV2_UI_BUNDLE);
    const auto lv2Path = juce::SystemStats::getEnvironmentVariable ("LV2_PATH", {});
    // The host process finds it on LV2_PATH: a folder holding only this bundle.
    const auto lv2Folder =
        juce::File::getSpecialLocation (juce::File::tempDirectory).getNonexistentChildFile ("spinus-test-lv2-path", {});
    REQUIRE (lv2Folder.createDirectory());
    const struct Remove
    {
        juce::File folder;
        ~Remove() { folder.deleteRecursively (false); }
    } removeFolder { lv2Folder };
    REQUIRE (bundle.createSymbolicLink (lv2Folder.getChildFile (bundle.getFileName()), true));
    ::setenv ("LV2_PATH", lv2Folder.getFullPathName().toRawUTF8(), 1);
    juce::LV2PluginFormat lv2;
    juce::OwnedArray<juce::PluginDescription> found;
    lv2.findAllTypesForFile (found, lv2Folder.getChildFile (bundle.getFileName()).getFullPathName());
    const juce::PluginDescription* real = nullptr;
    for (auto* d : found)
        if (d->fileOrIdentifier == "urn:spinus:test:lv2-ui#external")
            real = d;
    REQUIRE (real != nullptr);
    SandboxPluginFormat format (juce::File (SPINUS_PLUGIN_HOST),
                                [real] (const juce::String&, const juce::String&,
                                        int) -> std::optional<juce::PluginDescription> { return *real; });
    juce::String error;
    auto instance = format.createInstanceFromDescription (SandboxPluginFormat::describe (*real), 48000.0, 512, error);
    if (lv2Path.isEmpty())
        ::unsetenv ("LV2_PATH");
    else
        ::setenv ("LV2_PATH", lv2Path.toRawUTF8(), 1);
    INFO (error);
    REQUIRE (instance != nullptr);
    REQUIRE (instance->hasEditor());

    struct CloseCatcher final : juce::Component
    {
        void userTriedToCloseWindow() override { asked = true; }
        bool asked = false;
    } window;
    std::unique_ptr<juce::AudioProcessorEditor> editor (instance->createEditorAndMakeActive());
    REQUIRE (editor != nullptr);
    CHECK ((bool)editor->getProperties()["externalWindow"]);
    editor->setName ("Spinus LV2 UI test - Master [close]");
    window.addAndMakeVisible (*editor);
    CHECK (waitFor ([&] { return window.asked; }));
    window.removeChildComponent (editor.get());
    instance->editorBeingDeleted (editor.get());
    editor = nullptr;

    // It opens again, and closing it from Spinus works too.
    editor.reset (instance->createEditorAndMakeActive());
    REQUIRE (editor != nullptr);
    CHECK ((bool)editor->getProperties()["externalWindow"]);
    juce::MessageManager::getInstance()->runDispatchLoopUntil (200);
    instance->editorBeingDeleted (editor.get());
    editor = nullptr;
    juce::MessageManager::getInstance()->runDispatchLoopUntil (100);
    auto* separated = dynamic_cast<sandbox::SandboxedInstance*> (instance.get());
    REQUIRE (separated != nullptr);
    CHECK (separated->getFailure() == Failure::none);
}
#endif
