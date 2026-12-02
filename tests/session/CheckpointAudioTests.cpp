#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "commands/CommandRegistry.h"
#include "engine/BundledDevices.h"
#include "engine/EngineHost.h"
#include "session/CheckpointAudio.h"
#include "ui/CheckpointCompare.h"

using namespace spinus;

namespace
{
/** A saved one-bar song on 3x Osc, with two checkpoints: "Loud" and "Quiet" (the Master 12 dB lower). */
struct Song
{
    juce::File root = juce::File::getSpecialLocation (juce::File::tempDirectory)
                          .getChildFile ("spinus-checkpoint-audio-" + juce::Uuid().toString());
    EngineHost host { { .openAudioDevice = false } };
    std::unique_ptr<Session> session;
    std::unique_ptr<ProjectDocument> document;

    Song()
    {
        auto devices = std::make_unique<engine::DefaultDeviceFactory>();
        engine::registerBundledDevices (*devices, host.getEngine(), {});
        session = std::make_unique<Session> (host.getEngine(), std::move (devices));
        document = std::make_unique<ProjectDocument> (*session, root.getChildFile ("settings"));

        const auto channel =
            run ("channel.add", R"({"name": "Keys", "instrument": {"kind": "stock", "stockType": "spinus.3x-osc"}})");
        const auto pattern = run ("pattern.add", R"({"name": "P", "length": 3840})")["pattern"].toString();
        run ("pattern.setNotes", R"({"pattern": )" + pattern + R"(, "channel": )" + channel["channel"].toString() +
                                     R"(, "notes": [{"start": 0, "length": 3600, "pitch": 57, "velocity": 0.8}]})");
        const auto lane = run ("lane.add", "{}")["lane"].toString();
        run ("clip.addPattern", R"({"lane": )" + lane + R"(, "pattern": )" + pattern + R"(, "start": 0})");
        REQUIRE (document->saveAs (root.getChildFile ("Song")).wasOk());
        REQUIRE (document->createCheckpoint ("Loud").wasOk());
        run ("insert.set", R"({"insert": 1, "volumeDb": -12.0})");
        REQUIRE (document->createCheckpoint ("Quiet").wasOk());
    }

    ~Song()
    {
        document = nullptr;
        session = nullptr;
        root.deleteRecursively();
    }

    juce::var run (const juce::String& name, const juce::String& json)
    {
        juce::String error;
        auto command = commands::CommandRegistry::get().create (name, juce::JSON::parse (json), error);
        INFO (name << ": " << error);
        REQUIRE (command != nullptr);
        auto* raw = command.get();
        REQUIRE (session->getHistory().perform (std::move (command)).wasOk());
        return raw->getResult();
    }

    project::Checkpoint checkpoint (const juce::String& name) const
    {
        for (auto& c : document->getCheckpoints())
            if (c.name == name)
                return c;
        FAIL ("no checkpoint " << name);
        return {};
    }

    /** Runs the message loop until `done` (a render takes a moment), a minute at most. */
    static void waitUntil (const std::function<bool()>& done)
    {
        for (int i = 0; i < 1200 && ! done(); ++i)
            juce::MessageManager::getInstance()->runDispatchLoopUntil (50);
        REQUIRE (done());
    }

    /** What the sound card would get next (there is none here): the loudest sample of half a second. */
    float heard()
    {
        juce::AudioBuffer<float> out (2, 512);
        float loudest = 0.0f;
        for (int i = 0; i < 48; ++i)
        {
            out.clear();
            session->getSamplePreview().mix (out.getArrayOfWritePointers(), 2, 512);
            loudest = std::max (loudest, out.getMagnitude (0, 512));
        }
        return loudest;
    }
};
} // namespace

TEST_CASE ("A checkpoint's sound is rendered once, and two are heard against each other at the same place",
           "[session][checkpoints]")
{
    Song song;
    auto& audio = song.document->getCheckpointAudio();
    const auto loud = song.checkpoint ("Loud"), quiet = song.checkpoint ("Quiet");
    CHECK_FALSE (CheckpointAudio::isRendered (loud));
    CHECK (audio.getStatus().isEmpty());

    // Listening renders it first (the project open is the quiet one: it is not what is rendered), then plays.
    audio.listen (loud);
    CHECK (audio.getWaiting() == loud);
    CHECK_FALSE (audio.isPlaying());
    CHECK (audio.getRendering() == loud);
    CHECK (audio.getStatus().startsWith ("Rendering Loud"));
    Song::waitUntil ([&] { return audio.isPlaying(); });
    CHECK (audio.getListening() == loud);
    CHECK (audio.getWaiting() == std::nullopt);
    CHECK (CheckpointAudio::isRendered (loud));
    CHECK (audio.getStatus().isEmpty());
    CHECK (audio.getLengthSeconds() > 2.0); // one bar at 120 BPM, and its ring-out
    CHECK (loud.folder.getNumberOfChildFiles (juce::File::findFiles, "mix*") == 1); // nothing half-made left
    const auto loudLevel = song.heard();
    CHECK (loudLevel > 0.05f);
    const auto at = audio.getPositionSeconds();
    CHECK (at == Catch::Approx (48.0 * 512.0 / song.session->getSamplePreview().getSampleRate()).margin (0.001));

    // The other: the first plays on while it is rendered, then it plays from the same place, clearly lower (12 dB at
    // the Master; the synth's oscillators start anywhere, so its peaks differ a little from render to render).
    audio.listen (quiet);
    CHECK (audio.getListening() == loud);
    CHECK (audio.getWaiting() == quiet);
    Song::waitUntil ([&] { return audio.getListening() == quiet; });
    CHECK (audio.getPositionSeconds() == Catch::Approx (at).margin (0.02));
    audio.setPositionSeconds (0.0); // the same half second as the loud one's
    const auto quietLevel = song.heard();
    CHECK (quietLevel / loudLevel > 0.12f);
    CHECK (quietLevel / loudLevel < 0.5f);

    // Back: at once now, no render.
    audio.listen (loud);
    CHECK (audio.getListening() == loud);
    CHECK (audio.getRendering() == std::nullopt);
    audio.setPositionSeconds (0.0);
    CHECK (song.heard() == Catch::Approx (loudLevel).epsilon (0.1));

    // A jump; the song's own Play stops the listening (one at a time).
    audio.setPositionSeconds (0.25);
    CHECK (audio.getPositionSeconds() == Catch::Approx (0.25).margin (0.001));
    audio.stop();
    CHECK (audio.getListening() == std::nullopt);
    song.heard(); // fades out
    CHECK (song.heard() < 1.0e-9f);

    // A checkpoint removed takes its sound along, also while it plays.
    audio.listen (quiet);
    CHECK (audio.isPlaying());
    REQUIRE (song.document->removeCheckpoint (quiet).wasOk());
    Song::waitUntil ([&] { return ! audio.isPlaying(); });
    CHECK (audio.getListening() == std::nullopt);
    CHECK_FALSE (CheckpointAudio::fileOf (quiet).existsAsFile());

    // A second render asked for while one runs waits its turn; both answer.
    song.run ("insert.set", R"({"insert": 1, "volumeDb": -6.0})");
    REQUIRE (song.document->createCheckpoint ("Middle").wasOk());
    song.run ("insert.set", R"({"insert": 1, "volumeDb": -9.0})");
    REQUIRE (song.document->createCheckpoint ("Lower").wasOk());
    juce::StringArray answers;
    audio.render (song.checkpoint ("Middle"), [&] (const juce::String& error) { answers.add ("Middle:" + error); });
    audio.render (song.checkpoint ("Lower"), [&] (const juce::String& error) { answers.add ("Lower:" + error); });
    audio.render (loud, [&] (const juce::String& error) { answers.add ("Loud:" + error); }); // there already
    CHECK (answers == juce::StringArray { "Loud:" });
    CHECK (audio.isWaitingFor (song.checkpoint ("Lower")));
    Song::waitUntil ([&] { return answers.size() == 3; });
    CHECK (answers == juce::StringArray { "Loud:", "Middle:", "Lower:" });
    CHECK (CheckpointAudio::isRendered (song.checkpoint ("Lower")));
}

TEST_CASE ("Compare checkpoints: Listen plays a side, the other side flips to it, the same one stops",
           "[ui][checkpoints]")
{
    Song song;
    ui::CheckpointCompare compare (*song.document, {});
    compare.setSize (620, 400);
    compare.choose ("Loud", "Quiet");
    CHECK (compare.canListenTo (0));
    CHECK (compare.getStatusText().startsWith ("Listen plays a checkpoint"));
    auto& audio = song.document->getCheckpointAudio();

    compare.listenTo (0);
    CHECK (compare.getStatusText().startsWith ("Rendering Loud"));
    Song::waitUntil ([&] { return audio.isPlaying(); });
    CHECK (audio.getListening() == song.checkpoint ("Loud"));

    compare.keyPressed (juce::KeyPress ('2', {}, '2'));
    CHECK (audio.getWaiting() == song.checkpoint ("Quiet"));
    Song::waitUntil ([&] { return audio.getListening() == song.checkpoint ("Quiet"); });
    compare.listenTo (1); // the one playing: stops
    CHECK (audio.getListening() == std::nullopt);

    // The project as it is now has no sound to listen to here: only checkpoints.
    compare.choose ("", "Quiet");
    CHECK_FALSE (compare.canListenTo (0));
    CHECK (compare.canListenTo (1));
}
