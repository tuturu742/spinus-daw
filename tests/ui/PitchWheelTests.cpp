/*  The pitch wheel and MIDI controllers as automation targets: they are checked like other targets, saved and read
    back, and the wheel bends the instrument's pitch in its clip and lets go after it. */

#include <catch2/catch_test_macros.hpp>

#include "commands/CommandRegistry.h"
#include "engine/BundledDevices.h"
#include "engine/EngineHost.h"
#include "engine/Exporter.h"
#include "engine/MidiControlPlugin.h"
#include "model/ModelJson.h"
#include "ui/ChannelRack.h"
#include "ui/Playlist.h"

using namespace spinus;
using namespace spinus::ui;
namespace te = tracktion;

namespace
{
using Kind = model::ParameterTarget::Kind;
constexpr model::Ticks beat = model::ticksPerQuarterNote, bar = 4 * beat;

void settle (int ms = 100) { juce::MessageManager::getInstance()->runDispatchLoopUntil (ms); }

struct Fixture
{
    Fixture()
    {
        auto devices = std::make_unique<engine::DefaultDeviceFactory>();
        engine::registerSpinusDevices (*devices, host.getEngine());
        session = std::make_unique<Session> (host.getEngine(), std::move (devices));
        rack = std::make_unique<ChannelRack> (*session);
        playlist = std::make_unique<Playlist> (*session);
        playlist->setSize (900, 400);
        REQUIRE (rack->addChannel ("spinus.3x-osc", "Lead"));
        session->setMode (Session::Mode::song);
    }

    ~Fixture()
    {
        playlist = nullptr;
        rack = nullptr;
        session = nullptr;
    }

    const model::Channel& lead() const { return session->getProject().channels.front(); }

    model::ParameterTarget wheel() const
    {
        model::ParameterTarget t;
        t.kind = Kind::channelPitchWheel;
        t.channel = lead().id;
        return t;
    }

    model::ParameterTarget controller (int number) const
    {
        model::ParameterTarget t;
        t.kind = Kind::channelController;
        t.channel = lead().id;
        t.controller = number;
        return t;
    }

    juce::Result perform (const juce::String& name, const juce::String& json)
    {
        juce::String error;
        auto command = commands::CommandRegistry::get().create (name, juce::JSON::parse (json), error);
        if (command == nullptr)
            return juce::Result::fail (error);
        return session->getHistory().perform (std::move (command));
    }

    juce::Result addClip (const model::ParameterTarget& t, model::Ticks start, model::Ticks length,
                          const juce::String& points)
    {
        return perform ("clip.addAutomation",
                        "{\"start\": " + juce::String (start) + ", \"length\": " + juce::String (length) +
                            ", \"target\": " + juce::JSON::toString (model::targetToJson (t), true) +
                            ", \"points\": " + points + "}");
    }

    /** One note (A3) held over `bars` bars. */
    void holdNote (int bars)
    {
        const auto made =
            perform ("pattern.add", "{\"name\": \"Held\", \"length\": " + juce::String (bars * bar) + "}");
        INFO (made.getErrorMessage());
        REQUIRE (made.wasOk());
        const auto pattern = session->getProject().patterns.back().id;
        session->setCurrentPattern (pattern);
        const auto added =
            perform ("pattern.setNotes", "{\"pattern\": " + juce::String ((int)pattern.value) +
                                             ", \"channel\": " + juce::String ((int)lead().id.value) +
                                             ", \"notes\": [{\"start\": 0, \"length\": " + juce::String (bars * bar) +
                                             ", \"pitch\": 57}]}");
        INFO (added.getErrorMessage());
        REQUIRE (added.wasOk());
        REQUIRE (playlist->placePattern (0, 0));
    }

    /** The song exported: its left channel and sample rate. */
    std::pair<std::vector<float>, double> exported()
    {
        const auto file = host.getEngine().getTemporaryFileManager().getTempDirectory().getChildFile (
            "pitch-wheel-" + juce::Uuid().toString() + ".wav");
        engine::ExportSettings settings;
        settings.format = engine::ExportSettings::Format::wav32Float;
        std::optional<engine::ExportJob::Result> result;
        auto job = session->createExportJob (file, settings, [&] (const engine::ExportJob::Result& r) { result = r; });
        job->start();
        for (int i = 0; i < 1200 && ! result; ++i)
            settle (50);
        REQUIRE (result.has_value());
        REQUIRE (result.value_or (engine::ExportJob::Result {}).ok);

        juce::WavAudioFormat wav;
        std::unique_ptr<juce::AudioFormatReader> reader (wav.createReaderFor (new juce::FileInputStream (file), true));
        REQUIRE (reader != nullptr);
        juce::AudioBuffer<float> audio ((int)reader->numChannels, (int)reader->lengthInSamples);
        reader->read (&audio, 0, audio.getNumSamples(), 0, true, true);
        const auto sr = reader->sampleRate;
        reader.reset();
        file.deleteFile();
        return { std::vector<float> (audio.getReadPointer (0), audio.getReadPointer (0) + audio.getNumSamples()), sr };
    }

    EngineHost host { { .openAudioDevice = false } };
    std::unique_ptr<Session> session;
    std::unique_ptr<ChannelRack> rack;
    std::unique_ptr<Playlist> playlist;
};

/** The pitch (Hz) of a steady tone between two times, by the lag at which it best matches itself. */
double pitchOf (const std::vector<float>& x, double sampleRate, double from, double to)
{
    const auto begin = (size_t)(from * sampleRate), end = std::min (x.size(), (size_t)(to * sampleRate));
    const auto shortest = (int)(sampleRate / 400.0), longest = (int)(sampleRate / 150.0);
    double best = -1.0;
    int bestLag = shortest;
    for (int lag = shortest; lag <= longest; ++lag)
    {
        double sum = 0.0;
        for (size_t i = begin; i + (size_t)lag < end; ++i)
            sum += (double)x[i] * (double)x[i + (size_t)lag];
        sum /= (double)(end - begin - (size_t)lag);
        if (sum > best)
        {
            best = sum;
            bestLag = lag;
        }
    }
    return sampleRate / (double)bestLag;
}

double semitones (double hz, double reference) { return 12.0 * std::log2 (hz / reference); }
} // namespace

//==============================================================================
TEST_CASE ("A pitch wheel clip bends the instrument in its clip, and lets go after it", "[ui][pitch-wheel][audio]")
{
    Fixture f;
    f.holdNote (3);
    // All the way up in bar 2: Spinus's own instruments bend two semitones.
    REQUIRE (f.addClip (f.wheel(), bar, bar, R"([{"time": 0, "value": 1}])").wasOk());
    settle();
    REQUIRE (f.session->getAdapter().findParameter (f.wheel()) != nullptr);

    const auto [audio, sr] = f.exported();
    // 120 BPM: bar 1 is 0-2 s, bar 2 2-4 s, bar 3 4-6 s. A3 is 220 Hz.
    const auto before = pitchOf (audio, sr, 0.5, 1.5), during = pitchOf (audio, sr, 2.5, 3.5),
               after = pitchOf (audio, sr, 4.5, 5.5);
    CHECK (std::abs (semitones (before, 220.0)) < 0.15);
    CHECK (std::abs (semitones (during, 220.0) - 2.0) < 0.15);
    CHECK (std::abs (semitones (after, 220.0)) < 0.15);
}

TEST_CASE ("A pattern's pitch wheel automation plays where the pattern is placed", "[ui][pitch-wheel][audio]")
{
    Fixture f;
    f.holdNote (2);
    // Down all the way over the pattern's second bar.
    const auto pattern = (int)f.session->getCurrentPattern().value;
    REQUIRE (
        f.perform (
             "pattern.setAutomation",
             "{\"pattern\": " + juce::String (pattern) +
                 ", \"target\": " + juce::JSON::toString (model::targetToJson (f.wheel()), true) +
                 R"(, "points": [{"time": 0, "value": 0.5}, {"time": 3839, "value": 0.5}, {"time": 3840, "value": 0}]})")
            .wasOk());
    settle();

    const auto [audio, sr] = f.exported();
    CHECK (std::abs (semitones (pitchOf (audio, sr, 0.5, 1.5), 220.0)) < 0.15);
    CHECK (std::abs (semitones (pitchOf (audio, sr, 2.5, 3.5), 220.0) + 2.0) < 0.15);
}

TEST_CASE ("Pitch wheel and controller targets are checked, saved and read back", "[ui][pitch-wheel]")
{
    Fixture f;
    const juce::String flat = R"([{"time": 0, "value": 0.3}])";

    // The mod wheel and another controller, each with its own line.
    REQUIRE (f.addClip (f.controller (1), 0, bar, flat).wasOk());
    REQUIRE (f.addClip (f.controller (11), 0, bar, R"([{"time": 0, "value": 0.8}])").wasOk());
    settle();
    auto* mod = f.session->getAdapter().findParameter (f.controller (1));
    auto* expression = f.session->getAdapter().findParameter (f.controller (11));
    REQUIRE (mod != nullptr);
    REQUIRE (expression != nullptr);
    CHECK (mod != expression);
    const auto at = te::TimePosition::fromSeconds (1.0);
    CHECK (std::abs (mod->getCurve().getValueAt (at, 0.0f) - 0.3f) < 0.01f);
    CHECK (std::abs (expression->getCurve().getValueAt (at, 0.0f) - 0.8f) < 0.01f);
    CHECK (f.session->describeTargetPlace (f.controller (1)) == "Lead: Mod wheel");
    CHECK (f.session->describeTargetPlace (f.controller (11)) == "Lead: Controller 11");
    CHECK (f.session->describeTargetPlace (f.wheel()) == "Lead: Pitch wheel");
    CHECK (f.session->describeTargetValue (f.wheel(), 0.75f) == "+50%");
    CHECK (juce::approximatelyEqual (f.session->parseTargetValue (f.wheel(), "-100%").value_or (1.0f), 0.0f));

    // Numbers that are not controls, and a channel that is not there, are refused.
    CHECK (f.addClip (f.controller (0), 0, bar, flat).failed());
    CHECK (f.addClip (f.controller (120), 0, bar, flat).failed());
    auto nowhere = f.wheel();
    nowhere.channel = model::ChannelId { 9999 };
    CHECK (f.addClip (nowhere, 0, bar, flat).failed());

    // Written to the project and read back the same.
    const auto json = model::targetToJson (f.controller (11));
    CHECK (json["kind"].toString() == "channelController");
    CHECK ((int)json["controller"] == 11);
    model::ParameterTarget read;
    CHECK (model::targetFromJson (json, read).isEmpty());
    CHECK (read == f.controller (11));
    model::ParameterTarget readWheel;
    CHECK (model::targetFromJson (model::targetToJson (f.wheel()), readWheel).isEmpty());
    CHECK (readWheel == f.wheel());

    // "Create automation clip" works before anything plays the wheel: flat at its centre.
    Fixture fresh;
    const auto clip = fresh.session->createAutomationClip (fresh.wheel());
    REQUIRE (clip.isValid());
    const auto* created = fresh.session->getProject().findClip (clip);
    REQUIRE (created != nullptr);
    const auto* automation = std::get_if<model::AutomationClip> (&created->content);
    REQUIRE (automation != nullptr);
    CHECK (juce::approximatelyEqual (automation->points.front().value, 0.5f));
}

TEST_CASE ("The MIDI controls rest where instruments expect them", "[ui][pitch-wheel]")
{
    using engine::MidiControlPlugin;
    CHECK (juce::approximatelyEqual (MidiControlPlugin::restingValue (1), 0.0f));  // mod wheel down
    CHECK (juce::approximatelyEqual (MidiControlPlugin::restingValue (7), 1.0f));  // volume up
    CHECK (juce::approximatelyEqual (MidiControlPlugin::restingValue (11), 1.0f)); // expression up
    CHECK (juce::approximatelyEqual (MidiControlPlugin::restingValue (10), 0.5f)); // pan in the middle
    CHECK (juce::approximatelyEqual (MidiControlPlugin::restingValue (64), 0.0f)); // pedal up
}
