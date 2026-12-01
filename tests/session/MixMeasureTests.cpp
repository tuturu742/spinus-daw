#include <catch2/catch_test_macros.hpp>

#include "session/MixMeasure.h"

#include <juce_audio_formats/juce_audio_formats.h>

#include <cmath>

using namespace spinus;

namespace
{
struct TempFolder
{
    juce::File root = juce::File::getSpecialLocation (juce::File::tempDirectory)
                          .getChildFile ("spinus-mixmeasure-" + juce::Uuid().toString());
    TempFolder() { root.createDirectory(); }
    ~TempFolder() { root.deleteRecursively(); }
};

/** A stereo WAV of a sine: `seconds` long at `gain`, the right channel at `rightGain` times the left (1: mono in
    both, -1: only at the sides); the first `quietSeconds` 20 dB down. */
juce::File makeTone (const juce::File& file, double frequency, float gain = 0.25f, float rightGain = 1.0f,
                     double seconds = 6.0, double quietSeconds = 0.0)
{
    const double rate = 44100.0;
    juce::AudioBuffer<float> buffer (2, (int)(rate * seconds));
    for (int i = 0; i < buffer.getNumSamples(); ++i)
    {
        const auto level = (double)i / rate < quietSeconds ? gain * 0.1f : gain;
        const auto s = level * (float)std::sin (2.0 * juce::MathConstants<double>::pi * frequency * i / rate);
        buffer.setSample (0, i, s);
        buffer.setSample (1, i, s * rightGain);
    }
    file.getParentDirectory().createDirectory();
    file.deleteFile();
    std::unique_ptr<juce::OutputStream> stream = std::make_unique<juce::FileOutputStream> (file);
    auto writer = juce::WavAudioFormat().createWriterFor (
        stream, juce::AudioFormatWriterOptions().withSampleRate (rate).withNumChannels (2).withBitsPerSample (24));
    REQUIRE (writer != nullptr);
    REQUIRE (writer->writeFromAudioSampleBuffer (buffer, 0, buffer.getNumSamples()));
    return file;
}
} // namespace

TEST_CASE ("Mix measure: where a file's energy is, how wide it is and how much its loudness changes", "[session][mix]")
{
    TempFolder t;
    const auto low = mixmeasure::measure ({ makeTone (t.root.getChildFile ("low.wav"), 45.0) });
    REQUIRE (low.ok);
    CHECK (std::abs (low.seconds - 6.0) < 0.01);
    CHECK (low.bands[0] > -1.0);  // nearly all of it under 60 Hz
    CHECK (low.bands[3] < -30.0); // and next to nothing in the mids
    CHECK (low.width < 0.01);     // the same in both speakers
    CHECK (low.rangeLu < 1.0);    // one level throughout

    const auto high = mixmeasure::measure ({ makeTone (t.root.getChildFile ("high.wav"), 3000.0, 0.25f, -1.0f) });
    CHECK (high.bands[4] > -1.0); // from 2 to 6 kHz
    CHECK (high.width > 0.99);    // only at the sides

    // A quiet first half and a loud second: a range near the 20 dB between them.
    const auto moving =
        mixmeasure::measure ({ makeTone (t.root.getChildFile ("moving.wav"), 440.0, 0.25f, 1.0f, 30.0, 15.0) });
    CHECK (moving.rangeLu > 10.0);

    // Two files played together: the reference's stems summed are its mix.
    const auto both = mixmeasure::measure ({ t.root.getChildFile ("low.wav"), t.root.getChildFile ("high.wav") });
    REQUIRE (both.ok);
    CHECK (both.lufs > high.lufs);
    CHECK (both.bands[0] > -20.0);
    CHECK (both.bands[4] > -20.0);

    const auto told = mixmeasure::toVar (low);
    CHECK ((double)told["tone"]["sub"] > -1.0);
    CHECK (told.hasProperty ("rangeLu"));
    CHECK (told.hasProperty ("width"));
    CHECK_FALSE (mixmeasure::measure ({ t.root.getChildFile ("missing.wav") }).ok);
}

TEST_CASE ("Mix measure: parts strong in the same band, and a mix against its reference", "[session][mix]")
{
    TempFolder t;
    const auto kick = mixmeasure::measure ({ makeTone (t.root.getChildFile ("kick.wav"), 50.0) });
    const auto bass = mixmeasure::measure ({ makeTone (t.root.getChildFile ("bass.wav"), 55.0, 0.2f) });
    const auto lead = mixmeasure::measure ({ makeTone (t.root.getChildFile ("lead.wav"), 1000.0, 0.05f) });
    const auto mix = mixmeasure::measure (
        { t.root.getChildFile ("kick.wav"), t.root.getChildFile ("bass.wav"), t.root.getChildFile ("lead.wav") });
    const std::vector<mixmeasure::Part> parts { { "Kick", "Drums", kick },
                                                { "Bass", "Bass", bass },
                                                { "Lead", "Leads", lead } };

    const auto clashing = mixmeasure::clashes (mix, parts);
    REQUIRE (clashing.size() == 1);
    CHECK (clashing[0].startsWith ("Kick and Bass are both strong under 60 Hz"));
    // Apart by an octave and more, nothing clashes.
    CHECK (mixmeasure::clashes (mix, { { "Kick", "Drums", kick }, { "Lead", "Leads", lead } }).isEmpty());

    // A reference that is quieter, brighter and wider, with louder vocals: the lead stands for them.
    const auto reference = juce::JSON::parse (R"({
        "song": "Reference.flac",
        "mix": {"lufs": -30.0, "rangeLu": 9.0, "width": 0.3,
                "tone": {"sub": -20.0, "bass": -6.0, "lowMid": -8.0, "mid": -6.0, "presence": -9.0, "air": -14.0}},
        "parts": {"drums": {"level": -4.0}, "bass": {"level": -7.0}, "vocals": {"level": -3.0}, "other": {"level": -9.0}}
    })");
    const auto differs = mixmeasure::compare (mix, parts, reference).joinIntoString ("\n");
    CHECK (differs.contains ("louder than the reference"));
    CHECK (differs.contains ("more under 60 Hz than the reference"));
    CHECK (differs.contains ("less above 6 kHz than the reference"));
    CHECK (differs.contains ("it is narrower than the reference"));
    CHECK (differs.contains ("differ less than the reference's"));
    CHECK (differs.contains ("Leads together are"));
    CHECK (differs.contains ("quieter in the mix than the reference's vocals"));
    // Against itself there is nothing to say.
    auto same = juce::JSON::parse (R"({"parts": {}})");
    same.getDynamicObject()->setProperty ("mix", mixmeasure::toVar (mix));
    CHECK (mixmeasure::compare (mix, {}, same).isEmpty());
}

TEST_CASE ("Mix measure: a reference song's mix from its kept stems, measured once", "[session][mix]")
{
    TempFolder t;
    auto library = AnalysisLibrary::inAiFolder (t.root.getChildFile ("ai"));
    const juce::String digest ("0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef");
    CHECK (mixmeasure::referenceProfile (library, AnalysisLibrary::keyOf (digest)).isVoid()); // no stems kept
    const std::map<juce::String, juce::File> stems { { "bass", makeTone (t.root.getChildFile ("out/bass.wav"), 55.0) },
                                                     { "vocals", makeTone (t.root.getChildFile ("out/vocals.wav"),
                                                                           880.0, 0.1f) } };
    REQUIRE (library.keepStems (digest, "htdemucs", stems, [] { return false; }).wasOk());
    REQUIRE (library.set (digest, "Reference.flac", "key", juce::JSON::parse (R"({"name": "A minor"})")));

    const auto profile = mixmeasure::referenceProfile (library, AnalysisLibrary::keyOf (digest));
    REQUIRE (profile.isObject());
    CHECK (profile["song"].toString() == "Reference.flac");
    CHECK ((double)profile["mix"]["tone"]["sub"] > -3.0);
    CHECK ((double)profile["parts"]["bass"]["level"] > (double)profile["parts"]["vocals"]["level"]);
    CHECK ((double)profile["parts"]["bass"]["level"] < 0.0); // each part under the mix
    // Kept in the song's entry, so it is not measured again.
    CHECK ((int)library.read (digest)["mixProfile"]["version"] == mixmeasure::profileVersion);
}
