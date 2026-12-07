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

namespace
{
constexpr double tuningRate = 44100.0;
constexpr double twoPi = 2.0 * juce::MathConstants<double>::pi;

/** A tune of eight notes (half a second each, played twice) in a sound made by `voice` (frequency in Hz, seconds
    into the note -> sample), every note `cents` away from the scale's. */
template <typename Voice> std::vector<float> makeTune (double cents, Voice&& voice, int transpose = 0)
{
    const int notes[] = { 57, 60, 64, 62, 55, 59, 65, 69 };
    const int each = (int)(0.5 * tuningRate);
    std::vector<float> out;
    for (int repeat = 0; repeat < 2; ++repeat)
        for (const auto note : notes)
        {
            const auto hz = 440.0 * std::pow (2.0, (note + transpose - 69 + cents / 100.0) / 12.0);
            for (int i = 0; i < each; ++i)
            {
                const auto t = i / tuningRate;
                const auto fade = juce::jmin (1.0, t / 0.005, (0.5 - t) / 0.02);
                out.push_back ((float)(0.3 * fade * voice (hz, t)));
            }
        }
    return out;
}

double sine (double hz, double t) { return std::sin (twoPi * hz * t); }
/** A sawtooth of 20 partials. */
double saw (double hz, double t)
{
    double s = 0.0;
    for (int n = 1; n <= 20 && n * hz < 0.45 * tuningRate; ++n)
        s += std::sin (twoPi * n * hz * t) / n;
    return 0.6 * s;
}
/** A plucked string: its partials a little above whole multiples (a stiff string's), the higher fading sooner. */
double string (double hz, double t)
{
    double s = 0.0;
    for (int n = 1; n <= 12; ++n)
        s += std::sin (twoPi * n * hz * std::sqrt (1.0 + 0.0002 * n * n) * t) * std::exp (-t * (2.0 + 1.5 * n)) / n;
    return s;
}
/** A voice with a wide vibrato: 30 cents each way, six times a second. */
double vibrato (double hz, double t)
{
    const auto depth = hz * (std::pow (2.0, 30.0 / 1200.0) - 1.0);
    return std::sin (twoPi * hz * t - depth / 6.0 * std::cos (twoPi * 6.0 * t));
}
/** A chorus: three sawtooths, one in tune, one 9 cents above and one 9 below. */
double chorus (double hz, double t)
{
    return (saw (hz, t) + saw (hz * std::pow (2.0, 9.0 / 1200.0), t) + saw (hz * std::pow (2.0, -9.0 / 1200.0), t)) /
           3.0;
}

mixmeasure::Tuning tuningOf (const std::vector<float>& x)
{
    return mixmeasure::tuningOf (x.data(), (int)x.size(), tuningRate);
}
} // namespace

TEST_CASE ("Mix measure: a part's tuning is heard in its sound", "[session][mix][tuning]")
{
    // In tune: plain tones, a bright sound, a stiff string's partials, a wide vibrato and a chorus all read within
    // a few cents of the scale.
    for (const auto& [name, sound] : { std::pair<const char*, std::vector<float>> { "sine", makeTune (0.0, sine) },
                                       { "saw", makeTune (0.0, saw) },
                                       { "low saw", makeTune (0.0, saw, -24) },
                                       { "string", makeTune (0.0, string) },
                                       { "low string", makeTune (0.0, string, -12) },
                                       { "vibrato", makeTune (0.0, vibrato) },
                                       { "chorus", makeTune (0.0, chorus) } })
    {
        const auto t = tuningOf (sound);
        INFO (name << ": " << t.cents << " cents, spread " << t.spread << ", measured " << t.measured);
        // Not measured is fine (a vibrato may blur it); a tuning told must be right.
        if (t.measured)
            CHECK (std::abs (t.cents) < 4.0);
        if (juce::String (name) != "vibrato")
            CHECK (t.measured);
    }

    // 20 cents sharp, and 15 flat: found, whatever the sound.
    for (const auto cents : { 20.0, -15.0 })
    {
        const auto plain = tuningOf (makeTune (cents, sine));
        const auto bright = tuningOf (makeTune (cents, saw));
        const auto plucked = tuningOf (makeTune (cents, string));
        const auto wide = tuningOf (makeTune (cents, chorus));
        INFO (cents << ": sine " << plain.cents << ", saw " << bright.cents << ", string " << plucked.cents
                    << ", chorus " << wide.cents);
        REQUIRE (plain.measured);
        REQUIRE (bright.measured);
        REQUIRE (plucked.measured);
        REQUIRE (wide.measured);
        CHECK (std::abs (plain.cents - cents) < 2.0);
        CHECK (std::abs (bright.cents - cents) < 3.0);
        CHECK (std::abs (plucked.cents - cents) < 4.0);
        CHECK (std::abs (wide.cents - cents) < 4.0);
    }

    // Noise and drums have no tuning to tell; nor has silence, or a sound too short.
    juce::Random random (7);
    std::vector<float> noise ((size_t)(8.0 * tuningRate));
    for (auto& s : noise)
        s = 0.3f * (random.nextFloat() * 2.0f - 1.0f);
    CHECK_FALSE (tuningOf (noise).measured);
    std::vector<float> drums ((size_t)(8.0 * tuningRate), 0.0f);
    for (int hit = 0; hit < 32; ++hit) // a kick falling from 150 to 50 Hz and a noise burst, in turn
    {
        const auto start = (int)(hit * 0.25 * tuningRate);
        for (int i = 0; i < (int)(0.2 * tuningRate); ++i)
        {
            const auto t = i / tuningRate;
            drums[(size_t)start + (size_t)i] =
                hit % 2 == 0 ? (float)(0.5 * std::exp (-t * 18.0) *
                                       std::sin (twoPi * (50.0 * t + 4.0 * (1.0 - std::exp (-25.0 * t)))))
                             : 0.4f * (float)std::exp (-t * 25.0) * (random.nextFloat() * 2.0f - 1.0f);
        }
    }
    const auto kit = tuningOf (drums);
    INFO ("drums: " << kit.cents << " cents, spread " << kit.spread);
    CHECK_FALSE (kit.measured);
    CHECK_FALSE (tuningOf (std::vector<float> ((size_t)(8.0 * tuningRate), 0.0f)).measured);
    const auto tune = makeTune (20.0, saw);
    CHECK_FALSE (mixmeasure::tuningOf (tune.data(), (int)(0.5 * tuningRate), tuningRate).measured);
}

TEST_CASE ("Mix measure: a part tuned away from the others is said, with how to correct it", "[session][mix][tuning]")
{
    const auto tuned = [] (const char* name, double cents, bool measured = true, bool played = true)
    { return mixmeasure::TunedPart { name, { measured, cents, 3.0 }, played }; };
    const auto found = mixmeasure::tuningProblems ({ tuned ("Guitar", 1.2), tuned ("Bass", -0.8),
                                                     tuned ("Recorder", 21.5), tuned ("Drums", 30.0, false),
                                                     tuned ("Reverb", 14.0, true, false), tuned ("Pad", 6.0) });
    REQUIRE (found.size() == 1);
    CHECK (found[0].startsWith ("Recorder sounds 20 cents sharp of the other parts"));
    CHECK (found[0].contains ("pitchCents -20"));

    // Two parts apart: the one further from the scale's notes is the one to tune. Flat is corrected upwards.
    const auto two = mixmeasure::tuningProblems ({ tuned ("Piano", 1.0), tuned ("Flute", -17.0) });
    REQUIRE (two.size() == 1);
    CHECK (two[0].startsWith ("Flute sounds 18 cents flat"));
    CHECK (two[0].contains ("pitchCents 18"));

    // Close parts, or one part alone: nothing to say.
    CHECK (mixmeasure::tuningProblems ({ tuned ("Piano", 3.0), tuned ("Flute", -5.0) }).isEmpty());
    CHECK (mixmeasure::tuningProblems ({ tuned ("Flute", -17.0) }).isEmpty());

    // From files: a stem 20 cents sharp beside one in tune.
    TempFolder t;
    const auto sharp =
        mixmeasure::tuning (makeTone (t.root.getChildFile ("sharp.wav"), 440.0 * std::pow (2.0, 20.0 / 1200.0)));
    const auto right = mixmeasure::tuning (makeTone (t.root.getChildFile ("right.wav"), 220.0));
    REQUIRE (sharp.measured);
    REQUIRE (right.measured);
    CHECK (std::abs (sharp.cents - 20.0) < 1.5);
    CHECK (std::abs (right.cents) < 1.5);
    CHECK (mixmeasure::tuningProblems ({ { "Lead", sharp }, { "Bass", right } }).size() == 1);
    CHECK_FALSE (mixmeasure::tuning (t.root.getChildFile ("missing.wav")).measured);
}
