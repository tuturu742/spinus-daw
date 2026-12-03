#include <catch2/catch_test_macros.hpp>

#include "plugins/clap/ClapPluginFormat.h"
#include "plugins/sandbox/SandboxPluginFormat.h"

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
    REQUIRE (parameters.size() == 5);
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
                if (std::abs (heard - value (at - d + 8192 * 4)) < 1.0e-6f && heard > 0.0f)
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
