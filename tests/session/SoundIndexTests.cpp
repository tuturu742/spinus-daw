#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "dsp/SpinusPluginFormat.h"
#include "dsp/threeosc/ThreeOscPresets.h"
#include "session/SoundDescriptors.h"
#include "session/ProgramFolder.h"
#include "session/OfflineInstrument.h"
#include "session/PartSounds.h"
#include "session/SoundIndex.h"
#include "session/PresetFolders.h"

#include <juce_audio_formats/juce_audio_formats.h>

#include <cmath>
#include <iostream>
#include <random>
#include <thread>

using namespace spinus;

namespace
{
constexpr double pi = 3.14159265358979323846;

juce::var object (std::initializer_list<std::pair<const char*, juce::var>> properties)
{
    auto* o = new juce::DynamicObject();
    for (auto& [name, value] : properties)
        o->setProperty (name, value);
    return juce::var (o);
}

struct TempFolder
{
    TempFolder() { folder.createDirectory(); }
    ~TempFolder() { folder.deleteRecursively(); }
    juce::File folder = juce::File::getSpecialLocation (juce::File::tempDirectory)
                            .getChildFile ("spinus-sound-index-" + juce::Uuid().toString());
};

bool writeWav (const juce::File& file, const std::function<double (double)>& f, double seconds, double rate = 44100.0)
{
    file.getParentDirectory().createDirectory();
    file.deleteFile();
    juce::AudioBuffer<float> b (1, (int)(seconds * rate));
    for (int i = 0; i < b.getNumSamples(); ++i)
        b.setSample (0, i, (float)f (i / rate));
    std::unique_ptr<juce::OutputStream> stream = std::make_unique<juce::FileOutputStream> (file);
    auto writer = juce::WavAudioFormat().createWriterFor (
        stream, juce::AudioFormatWriterOptions().withSampleRate (rate).withNumChannels (1).withBitsPerSample (16));
    return writer != nullptr && writer->writeFromAudioSampleBuffer (b, 0, b.getNumSamples());
}

void writeKick (const juce::File& file)
{
    double phase = 0.0;
    writeWav (
        file,
        [&] (double t)
        {
            phase += (50.0 + 100.0 * std::exp (-t / 0.03)) / 44100.0;
            return 0.9 * std::sin (2 * pi * phase) * std::exp (-t / 0.15);
        },
        0.8);
}

void writeHat (const juce::File& file, unsigned seed = 7)
{
    std::mt19937 random (seed); // the same noise every time
    std::uniform_real_distribution<double> u (-1.0, 1.0);
    juce::IIRFilter hp1, hp2;
    hp1.setCoefficients (juce::IIRCoefficients::makeHighPass (44100.0, 7000.0));
    hp2.setCoefficients (juce::IIRCoefficients::makeHighPass (44100.0, 7000.0));
    writeWav (
        file,
        [&] (double t)
        {
            const auto v = hp2.processSingleSampleRaw (hp1.processSingleSampleRaw ((float)u (random)));
            return 1.5 * v * std::exp (-t / 0.03);
        },
        0.3);
}

void writeBass (const juce::File& file)
{
    writeWav (
        file, [] (double t) { return 0.5 * (2.0 * (55.0 * t - std::floor (55.0 * t)) - 1.0) * (t < 1.0 ? 1.0 : 0.0); },
        1.2);
}

SoundSource testSynth (const juce::String& file = "test-synth.clap", const juce::String& name = "Spinus Test Synth")
{
    SoundSource s;
#if defined(SPINUS_BROKEN_PLUGINS_DIR)
    s.file = juce::File (SPINUS_BROKEN_PLUGINS_DIR).getChildFile (file).getFullPathName();
#endif
    s.key = "plugin-" + file;
    s.name = name;
    s.format = "CLAP";
    s.pluginName = name;
    s.badge = "CLAP";
    s.fingerprint = "1";
    return s;
}

SoundSource threeOsc()
{
    SoundSource s;
    s.key = "stock-spinus.3x-osc";
    s.name = "3x Osc";
    s.format = "Spinus";
    s.file = "spinus:3x-osc";
    s.stockType = "spinus.3x-osc";
    s.badge = "Spinus";
    s.fingerprint = "Spinus test";
    return s;
}

// Short limits only where a test waits for a hang; a Debug + AddressSanitizer build needs well over 4 s
// to render some presets.
SoundIndexer::Options helperOptions (int timeoutMs = 60000)
{
    SoundIndexer::Options o;
#if defined(SPINUS_PLUGIN_SCANNER)
    o.helper = juce::File (SPINUS_PLUGIN_SCANNER);
#endif
    o.soundTimeoutMs = timeoutMs;
    o.loadTimeoutMs = timeoutMs;
    return o;
}

const juce::var* findSound (const SoundIndex::Instrument& i, const juce::String& name)
{
    for (const auto& s : i.sounds)
        if (s["name"].toString() == name)
            return &s;
    return nullptr;
}
} // namespace

//==============================================================================
TEST_CASE ("Sound index: the format on disk, with versions", "[sounds][index]")
{
    TempFolder temp;
    SoundIndex index (temp.folder);
    SoundIndex::Instrument i;
    i.source = threeOsc();
    i.complete = true;
    i.problemPresets.add ("program:3:Broken");
    auto* sound = new juce::DynamicObject();
    sound->setProperty ("id", "program:1:Bass");
    sound->setProperty ("version", "v1");
    sound->setProperty ("name", "Bass");
    sound->setProperty ("role", "bass");
    i.sounds.add (juce::var (sound));
    index.instruments[i.source.key] = i;
    auto* info = new juce::DynamicObject();
    info->setProperty ("kind", "one-shot");
    info->setProperty ("class", "kick");
    index.samples.push_back ({ "/x/kick.wav", 1234, 5678, juce::var (info) });
    index.sampleFolders.add ("/x");
    index.updated = juce::Time (2026, 9, 26, 12, 0);
    REQUIRE (index.saveInstrument (index.instruments.begin()->second));
    REQUIRE (index.saveSamples());
    REQUIRE (index.saveIndex());

    const auto json = juce::JSON::parse (temp.folder.getChildFile ("index.json"));
    CHECK (json["kind"].toString() == "spinus.sound-index");
    CHECK ((int)json["version"] == SoundIndex::version);
    CHECK ((int)json["descriptorsVersion"] == sounds::descriptorsVersion);
    CHECK (temp.folder.getChildFile ("instruments/stock-spinus.3x-osc.json").existsAsFile());

    SoundIndex again (temp.folder);
    again.load();
    REQUIRE (again.instruments.size() == 1);
    const auto& back = again.instruments.begin()->second;
    CHECK (back.source.name == "3x Osc");
    CHECK (back.source.format == "Spinus");
    CHECK (back.complete);
    CHECK (back.problemPresets == juce::StringArray ("program:3:Broken"));
    REQUIRE (back.sounds.size() == 1);
    CHECK (back.sounds[0]["role"].toString() == "bass");
    REQUIRE (again.samples.size() == 1);
    CHECK (again.samples[0].size == 1234);
    CHECK (again.samples[0].modified == 5678);
    CHECK (again.samples[0].info["class"].toString() == "kick");
    CHECK (again.sampleFolders == juce::StringArray ("/x"));
    const auto summary = again.summarize();
    CHECK (summary.instruments == 1);
    CHECK (summary.presets == 1);
    CHECK (summary.samples == 1);
    CHECK (summary.problems == 1);
    CHECK (again.getDiskUse() > 0);

    // Another version is ignored: everything is measured again.
    auto edited = juce::JSON::parse (temp.folder.getChildFile ("index.json"));
    edited.getDynamicObject()->setProperty ("version", SoundIndex::version + 1);
    temp.folder.getChildFile ("index.json").replaceWithText (juce::JSON::toString (edited));
    SoundIndex older (temp.folder);
    older.load();
    CHECK (older.instruments.empty());
    CHECK (older.needsVisit (threeOsc()));

    CHECK (older.removeAll());
    CHECK_FALSE (temp.folder.exists());
}

TEST_CASE ("Sound index: only what changed is measured again", "[sounds][index]")
{
    SoundIndex index (juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("spinus-no-index"));
    auto source = threeOsc();
    CHECK (index.needsVisit (source)); // new

    SoundIndex::Instrument i;
    i.source = source;
    i.complete = true;
    i.measuredWith = SoundIndex::helperRevision;
    index.instruments[source.key] = i;
    CHECK_FALSE (index.needsVisit (source)); // unchanged
    auto changed = source;
    changed.fingerprint = "Spinus newer";
    CHECK (index.needsVisit (changed));
    index.instruments[source.key].complete = false; // stopped part way
    CHECK (index.needsVisit (source));
    index.instruments[source.key].complete = true;
    index.instruments[source.key].presetFiles = true; // more preset files may have come
    CHECK (index.needsVisit (source));
    index.instruments[source.key].presetFiles = false;
    index.instruments[source.key].problem = "crashed while loading"; // not again until it changes
    CHECK_FALSE (index.needsVisit (source));
    CHECK (index.needsVisit (changed));

    TempFolder temp;
    const auto pack = temp.folder.getChildFile ("Pack");
    writeKick (pack.getChildFile ("Kicks/k1.wav"));
    writeHat (pack.getChildFile ("h1.wav"));
    pack.getChildFile ("readme.txt").replaceWithText ("not audio");
    pack.getChildFile ("empty.wav").create();
    const auto files = SoundIndex::listSampleFiles ({ pack, pack.getChildFile ("Kicks") }); // overlapping folders
    REQUIRE (files.size() == 2);
    CHECK (files[0].file.getFullPathName() < files[1].file.getFullPathName()); // by path
    CHECK (files[0].file.getFileName() == "k1.wav");                           // "Pack/Kicks/..." before "Pack/h1.wav"
    CHECK (files[1].file.getFileName() == "h1.wav");

    for (const auto& f : files)
        index.samples.push_back ({ f.file.getFullPathName(), f.size, f.modified, {} });
    CHECK (index.changedSamples (files).empty());
    auto touched = files;
    touched[0].modified += 1000;
    const auto changedFiles = index.changedSamples (touched);
    REQUIRE (changedFiles.size() == 1);
    CHECK (changedFiles[0].file.getFileName() == "k1.wav");
}

TEST_CASE ("Sound index: silent or failed with an older helper is measured again, a healthy one is not",
           "[sounds][index]")
{
    TempFolder temp;
    SoundIndex index (temp.folder);
    const auto source = threeOsc();
    SoundIndex::Instrument i;
    i.source = source;
    i.complete = true;
    i.sounds.add (object ({ { "id", "a" }, { "name", "Lead" }, { "silent", false } }));
    index.instruments[source.key] = i; // measured by an older helper (measuredWith 0)
    CHECK_FALSE (index.instruments[source.key].silentOrFailed());
    CHECK_FALSE (index.needsVisit (source)); // healthy: kept, so an update stays quick

    index.instruments[source.key].sounds.add (object ({ { "id", "b" }, { "name", "Pad" }, { "silent", true } }));
    CHECK (index.instruments[source.key].silentOrFailed());
    CHECK (index.needsVisit (source)); // a silent sound from an older helper
    index.instruments[source.key].measuredWith = SoundIndex::helperRevision;
    CHECK_FALSE (index.needsVisit (source)); // silent with this helper too: as it is

    index.instruments[source.key].sounds.remove (1);
    index.instruments[source.key].problem = "crashed while listing its presets";
    CHECK_FALSE (index.needsVisit (source)); // failed with this helper: not again until it changes
    index.instruments[source.key].measuredWith = 1;
    CHECK (index.needsVisit (source)); // failed with an older one: tried again

    index.instruments[source.key].problem.clear();
    index.instruments[source.key].problemPresets.add ("Crashy");
    CHECK (index.needsVisit (source)); // a preset an older helper gave up on

    // measuredWith is kept on disk; an index without it is from before revision 2.
    index.instruments[source.key].measuredWith = SoundIndex::helperRevision;
    REQUIRE (index.saveInstrument (index.instruments[source.key]));
    REQUIRE (index.saveIndex());
    SoundIndex again (temp.folder);
    again.load();
    CHECK (again.instruments.at (source.key).measuredWith == SoundIndex::helperRevision);
}

TEST_CASE ("Sound index: Measure again forgets one instrument, or every silent or failed one", "[sounds][index]")
{
    TempFolder temp;
    SoundIndex index (temp.folder);
    auto healthy = threeOsc();
    auto silent = testSynth();
    auto failed = testSynth ("crash.clap", "Crash");
    for (const auto* s : { &healthy, &silent, &failed })
    {
        SoundIndex::Instrument i;
        i.source = *s;
        i.complete = true;
        i.measuredWith = SoundIndex::helperRevision;
        i.sounds.add (object ({ { "id", "a" }, { "name", "One" }, { "silent", s == &silent } }));
        if (s == &failed)
            i.problem = "crashed while loading";
        index.instruments[s->key] = i;
        REQUIRE (index.saveInstrument (i));
    }
    REQUIRE (index.saveIndex());
    for (const auto* s : { &healthy, &silent, &failed })
        CHECK_FALSE (index.needsVisit (*s));

    CHECK_FALSE (index.measureAgain ("not-in-the-index"));
    REQUIRE (index.measureAgain (healthy.key));
    {
        SoundIndex read (temp.folder);
        read.load();
        CHECK (read.instruments.at (healthy.key).sounds.isEmpty());
        CHECK_FALSE (read.instruments.at (healthy.key).complete);
        CHECK (read.needsVisit (healthy));
        CHECK (read.instruments.at (silent.key).sounds.size() == 1); // the others as they were
        CHECK_FALSE (read.needsVisit (silent));
    }

    CHECK (index.measureAgainSilentOrFailed() == 2);
    SoundIndex read (temp.folder);
    read.load();
    CHECK (read.needsVisit (silent));
    CHECK (read.needsVisit (failed));
    CHECK (read.instruments.at (failed.key).problem.isEmpty());
}

//==============================================================================
TEST_CASE ("Sound index: a saved sound is measured with its instrument, and kept when the index is deleted",
           "[sounds][index]")
{
    TempFolder temp;
    const auto folder = temp.folder.getChildFile ("sounds");
    SoundIndex index (folder);
    SoundIndex::Instrument osc;
    osc.source = threeOsc();
    osc.complete = true;
    osc.measuredWith = SoundIndex::helperRevision;
    osc.sounds.add (object ({ { "id", "program:0:Sub Bass" }, { "version", "1" }, { "name", "Sub Bass" } }));
    index.instruments[osc.source.key] = osc;
    REQUIRE (index.saveInstrument (osc));
    REQUIRE (index.saveIndex());
    CHECK_FALSE (index.needsVisit (threeOsc()));

    // Saved (Save a sound): its state beside the index, and the instrument is measured again for it.
    SavedSounds saved (folder);
    const auto added = saved.add (threeOsc().key, "  My Kit  ", juce::MemoryBlock ("state", 5));
    REQUIRE (added.has_value());
    const auto sound = added.value_or (SavedSounds::Sound {});
    CHECK (SavedSounds::isSaved (sound.id));
    CHECK (sound.name == "My Kit");
    CHECK (saved.stateFile (sound.id).existsAsFile());
    CHECK (saved.stateFile (sound.id) == SavedSounds::stateFileIn (folder, sound.id));
    CHECK_FALSE (saved.stateFile (sound.id).isAChildOf (folder)); // beside the index, not in it
    CHECK_FALSE (saved.add (threeOsc().key, "Empty", {}).has_value());
    CHECK (index.needsVisit (threeOsc()));

    // Measured (as the helper reports it): nothing more to do, until it is saved again or deleted.
    index.instruments[osc.source.key].sounds.add (
        object ({ { "id", sound.id }, { "version", sound.version }, { "name", sound.name } }));
    CHECK_FALSE (index.needsVisit (threeOsc()));
    index.instruments[osc.source.key].sounds.getReference (1).getDynamicObject()->setProperty ("version", "older");
    CHECK (index.needsVisit (threeOsc()));
    index.instruments[osc.source.key].sounds.getReference (1).getDynamicObject()->setProperty ("version",
                                                                                               sound.version);

    // Deleting the index keeps the saved sounds; they come back in a new one.
    REQUIRE (index.removeAll());
    SavedSounds after (folder);
    after.load();
    REQUIRE (after.all().size() == 1);
    CHECK (after.forInstrument (threeOsc().key).size() == 1);
    CHECK (after.forInstrument ("another").empty());
    CHECK (after.all()[0].name == "My Kit");
    // Removed by the user: gone, file and all.
    REQUIRE (after.remove (sound.id));
    CHECK_FALSE (after.stateFile (sound.id).existsAsFile());
    after.load();
    CHECK (after.all().empty());
}

#if defined(SPINUS_PLUGIN_SCANNER)
TEST_CASE ("Sound index: a saved sound plays as the user set it up, in the helper", "[sounds][index][helper]")
{
    // 3x Osc as the Sub Bass preset sets it, saved as a state: measured as a preset of 3x Osc, in its own
    // category, and it sounds like that preset.
    TempFolder temp;
    const auto folder = temp.folder.getChildFile ("sounds");
    auto instance = dsp::SpinusPluginFormat::create ("spinus:3x-osc");
    REQUIRE (instance != nullptr);
    int sub = -1;
    for (int i = 0; i < instance->getNumPrograms(); ++i)
        if (instance->getProgramName (i) == "Sub Bass")
            sub = i;
    REQUIRE (sub >= 0);
    instance->setCurrentProgram (sub);
    juce::MemoryBlock state;
    instance->getStateInformation (state);
    SavedSounds saved (folder);
    const auto added = saved.add (threeOsc().key, "Deep Bass", state);
    REQUIRE (added.has_value());
    const auto sound = added.value_or (SavedSounds::Sound {});

    SoundIndex index (folder);
    const auto result = SoundIndexer::update (index, helperOptions(), { threeOsc() }, {}, {}, {});
    CHECK (result.problems == 0);
    const auto& osc = index.instruments.at (threeOsc().key);
    const auto* mine = findSound (osc, "Deep Bass");
    REQUIRE (mine != nullptr);
    CHECK ((*mine)["id"].toString() == sound.id);
    CHECK ((*mine)["category"].toString() == SavedSounds::category);
    CHECK_FALSE ((bool)(*mine)["silent"]);
    const auto* factory = findSound (osc, "Sub Bass");
    REQUIRE (factory != nullptr);
    CHECK ((*mine)["role"].toString() == (*factory)["role"].toString());
    CHECK ((int)(*mine)["low"] == (int)(*factory)["low"]);
    CHECK_FALSE (osc.presetFiles); // a saved sound is no preset file: it doesn't make every update visit 3x Osc
    CHECK_FALSE (index.needsVisit (threeOsc()));

    // One instrument on its own (as Save a sound does), the rest of the index left as it is.
    REQUIRE (saved.add (threeOsc().key, "Deep Bass 2", state).has_value());
    index.instruments["other"].source.key = "other";
    SoundIndexer::updateInstrument (index, helperOptions(), threeOsc(), {});
    const auto* deep = findSound (index.instruments.at (threeOsc().key), "Deep Bass 2");
    REQUIRE (deep != nullptr);
    // Its role guessed as a whole update guesses it (learnt, or the rules when too few presets say theirs).
    CHECK ((*deep)["soundRoleFrom"].toString().isNotEmpty());
    CHECK (index.instruments.contains ("other"));

    // Deleted: it leaves the index at the next update.
    REQUIRE (saved.remove (sound.id));
    CHECK (index.needsVisit (threeOsc()));
    SoundIndexer::updateInstrument (index, helperOptions(), threeOsc(), {});
    CHECK (findSound (index.instruments.at (threeOsc().key), "Deep Bass") == nullptr);
}
#endif

#if defined(SPINUS_PLUGIN_SCANNER) && defined(SPINUS_BROKEN_PLUGINS_DIR)
TEST_CASE ("Sound index: Spinus's 3x Osc, a CLAP synth and a sample folder, in the helper", "[sounds][index][helper]")
{
    TempFolder temp;
    const auto pack = temp.folder.getChildFile ("My samples");
    writeKick (pack.getChildFile ("a1.wav"));
    writeHat (pack.getChildFile ("a2.wav"));
    writeBass (pack.getChildFile ("Basses/b1.wav"));
    pack.getChildFile ("broken.wav").replaceWithText ("RIFF, but not really a WAV file");
    {
        // An AIFF file named .wav (some packs have them): read by its contents.
        juce::AudioBuffer<float> b (1, 22050);
        for (int i = 0; i < b.getNumSamples(); ++i)
            b.setSample (0, i, (float)(0.5 * std::sin (2 * pi * 55.0 * i / 44100.0) * std::exp (-i / 8000.0)));
        std::unique_ptr<juce::OutputStream> stream =
            std::make_unique<juce::FileOutputStream> (pack.getChildFile ("aiff inside.wav"));
        auto writer = juce::AiffAudioFormat().createWriterFor (
            stream, juce::AudioFormatWriterOptions().withSampleRate (44100).withNumChannels (1).withBitsPerSample (16));
        REQUIRE (writer != nullptr);
        writer->writeFromAudioSampleBuffer (b, 0, b.getNumSamples());
    }
    writeWav (pack.getChildFile ("empty.wav"), [] (double) { return 0.0; }, 0.0); // a header, no sound

    SoundIndex index (temp.folder.getChildFile ("index"));
    const std::vector<SoundSource> sources { threeOsc(), testSynth() };
    std::vector<SoundIndexer::Progress> seen;
    auto result = SoundIndexer::update (index, helperOptions(), sources, { pack }, {},
                                        [&] (const SoundIndexer::Progress& p) { seen.push_back (p); });
    CHECK_FALSE (result.cancelled);
    CHECK (result.instrumentsVisited == 2);
    CHECK (result.problems == 0);
    CHECK_FALSE (seen.empty());

    // 3x Osc: each factory preset (its programs, without "Default").
    const auto& osc = index.instruments.at ("stock-spinus.3x-osc");
    CHECK (osc.problem.isEmpty());
    CHECK (osc.complete);
    CHECK (osc.sounds.size() == (int)dsp::threeOscPresets::all().size());
    for (const auto& s : osc.sounds)
    {
        CHECK_FALSE ((bool)s["silent"]);
        CHECK (sounds::roles().contains (s["role"].toString()));
    }

    // The test synth's six presets: one voice, so no chords; the roles its settings make.
    const auto& synth = index.instruments.at ("plugin-test-synth.clap");
    CHECK (synth.problem.isEmpty());
    REQUIRE (synth.sounds.size() == 6);
    for (const auto& s : synth.sounds)
    {
        // (Bright Saw blows up; Sine Pluck is a 20 ms blip, too short to hear its pitch.)
        if (s["name"].toString() == "Bright Saw" || s["name"].toString() == "Sine Pluck")
            continue;
        CHECK ((bool)s["tracksPitch"]);
        CHECK_FALSE ((bool)s["polyphonic"]);
    }
    REQUIRE (findSound (synth, "Soft Sine Pad") != nullptr);
    CHECK ((*findSound (synth, "Soft Sine Pad"))["role"].toString() == "pad");
    CHECK ((*findSound (synth, "Square Pluck"))["role"].toString() == "pluck");
    CHECK ((*findSound (synth, "Sine Pluck"))["role"].toString() == "pluck");
    CHECK (juce::StringArray { "bass", "lead" }.contains ((*findSound (synth, "Resonant Saw"))["role"].toString()));
    // The test synth's filter blows up with Bright Saw's settings (infinite samples): noted, not measured.
    CHECK ((bool)(*findSound (synth, "Bright Saw"))["invalid"]);
    CHECK ((*findSound (synth, "Bright Saw"))["role"].toString() == "none");
    CHECK ((*findSound (synth, "Dark Square"))["role"].toString() == "bass");

    // The samples (the broken file noted, not fatal).
    REQUIRE (index.samples.size() == 6);
    std::map<juce::String, juce::var> byName;
    for (const auto& s : index.samples)
        byName[juce::File (s.path).getFileName()] = s.info;
    CHECK (byName["a1.wav"]["class"].toString() == "kick");
    CHECK (byName["a2.wav"]["class"].toString() == "hat");
    CHECK (byName["b1.wav"]["class"].toString() == "bass");
    CHECK (byName["broken.wav"].hasProperty ("problem"));
    CHECK (byName["empty.wav"]["problem"].toString() == "It holds no sound.");
    CHECK (byName["aiff inside.wav"]["kind"].toString() == "one-shot");
    const auto summary = index.summarize();
    CHECK (summary.instruments == 2);
    CHECK (summary.samples == 4);

    // Kept on disk.
    SoundIndex kept (temp.folder.getChildFile ("index"));
    kept.load();
    CHECK (kept.instruments.size() == 2);
    CHECK (kept.samples.size() == 6);
    CHECK (kept.rows().size() == (size_t)(osc.sounds.size() + 6 + 6));

    // Nothing changed: nothing is measured again.
    result = SoundIndexer::update (kept, helperOptions(), sources, { pack }, {}, {});
    CHECK (result.instrumentsVisited == 0);
    CHECK (result.soundsMeasured == 0);
    CHECK (result.samplesMeasured == 0);

    // A sample changed, one removed, one added; an instrument gone and one changed.
    writeHat (pack.getChildFile ("a1.wav"));
    pack.getChildFile ("a1.wav").setLastModificationTime (juce::Time::getCurrentTime() + juce::RelativeTime::hours (1));
    pack.getChildFile ("a2.wav").deleteFile();
    writeKick (pack.getChildFile ("a3.wav"));
    auto synthChanged = testSynth();
    synthChanged.fingerprint = "2";
    result = SoundIndexer::update (kept, helperOptions(), { synthChanged }, { pack }, {}, {});
    CHECK (result.instrumentsVisited == 1);
    CHECK (result.soundsMeasured == 6);
    CHECK (result.samplesMeasured == 2);
    CHECK (result.samplesRemoved == 1);
    CHECK (kept.instruments.size() == 1);
    CHECK_FALSE (temp.folder.getChildFile ("index/instruments/stock-spinus.3x-osc.json").exists());
    byName.clear();
    for (const auto& s : kept.samples)
        byName[juce::File (s.path).getFileName()] = s.info;
    CHECK (byName.size() == 6);
    CHECK (byName["a1.wav"]["class"].toString() == "hat");
    CHECK (byName["a3.wav"]["class"].toString() == "kick");
}

TEST_CASE ("Sound index: presets that crash or hang the helper are left out", "[sounds][index][helper]")
{
    TempFolder temp;
    SoundIndex index (temp.folder);
    const auto source = testSynth ("misbehaving-synth.clap", "Spinus Misbehaving Synth");
    const auto result = SoundIndexer::update (index, helperOptions(), { source }, {}, {}, {});
    const auto& entry = index.instruments.at (source.key);
    CHECK (entry.problem.isEmpty());
    CHECK (entry.complete);
    CHECK (entry.sounds.size() == 6);
    CHECK (entry.problemPresets.size() == 2);
    CHECK (result.problems == 2);
    CHECK (findSound (entry, "Crashes") == nullptr);
    CHECK (findSound (entry, "Hangs") == nullptr);
    // Not tried again; why is kept, and Show sounds lists both with it.
    SoundIndex again (temp.folder);
    again.load();
    CHECK (again.instruments.at (source.key).problemPresets.size() == 2);
    juce::StringArray problems;
    for (const auto& row : again.rows())
        if (row.role == "problem")
            problems.add (row.name + ": " + row.detail);
    CHECK (problems.size() == again.summarize().problems);
    CHECK (problems.joinIntoString ("\n").contains ("Crashes: the instrument crashed on this preset"));
    CHECK (problems.joinIntoString ("\n").contains ("Hangs: the instrument stopped answering on this preset"));
}

TEST_CASE ("Sound index: every problem it counts is listed, with why", "[sounds][index]")
{
    TempFolder temp;
    SoundIndex index (temp.folder);
    SoundIndex::Instrument broken;
    broken.source = threeOsc();
    broken.source.key = "plugin-broken";
    broken.source.name = "Broken Synth";
    broken.problem = "Broken Synth crashed while loading";
    index.instruments[broken.source.key] = broken;
    SoundIndex::Instrument crashy;
    crashy.source = threeOsc();
    crashy.problemPresets.add ("program:3:Wobble");
    crashy.problemDetails["program:3:Wobble"] = { "Wobble", "stopped answering" };
    auto* failed = new juce::DynamicObject();
    failed->setProperty ("id", "file:abc/Leads/Saw.fxp");
    failed->setProperty ("name", "Saw");
    failed->setProperty ("problem", "its file could not be read");
    crashy.sounds.add (juce::var (failed));
    index.instruments[crashy.source.key] = crashy;
    for (auto& [key, i] : index.instruments)
        REQUIRE (index.saveInstrument (i));
    REQUIRE (index.saveIndex());

    SoundIndex again (temp.folder);
    again.load();
    CHECK (again.instruments.at (crashy.source.key).problemDetails.at ("program:3:Wobble").why == "stopped answering");
    juce::StringArray problems;
    for (const auto& row : again.rows())
        if (row.role == "problem")
            problems.add (row.name + " (" + row.source + "): " + row.detail);
    CHECK (again.summarize().problems == 3);
    REQUIRE (problems.size() == 3);
    CHECK (problems.contains (
        "Broken Synth (Broken Synth): Broken Synth crashed while loading (no sound of it is measured)"));
    CHECK (problems.contains ("Wobble (3x Osc): the instrument stopped answering on this preset, so it is left out"));
    CHECK (problems.contains ("Saw (3x Osc): its file could not be read"));

    CHECK (SoundIndex::presetNameFromId ("program:12:Big: Pad") == "Big: Pad");
    CHECK (SoundIndex::presetNameFromId ("file:1a2b/Basses/Fingered.amhstate") == "Basses/Fingered.amhstate");
    CHECK (SoundIndex::presetNameFromId ("odin2/Init") == "Init");
    CHECK (SoundIndex::presetNameFromId ("plugin|Lead 4") == "Lead 4");
}

TEST_CASE ("Sound index: a sound an older helper found silent is measured again, and sounds now",
           "[sounds][index][helper]")
{
    // As an instrument that loads its sounds late was measured before the helper waited for it: silent.
    TempFolder temp;
    SoundIndex index (temp.folder);
    const auto source = testSynth ("difficult-synth.clap", "Spinus Difficult Synth");
    SoundIndex::Instrument old;
    old.source = source;
    old.complete = true;
    old.sounds.add (object ({ { "id", "default" }, { "name", "Default sound" }, { "silent", true } }));
    index.instruments[source.key] = old;
    REQUIRE (index.needsVisit (source));

    SoundIndexer::update (index, helperOptions(), { source }, {}, {}, {});
    const auto& entry = index.instruments.at (source.key);
    CHECK (entry.measuredWith == SoundIndex::helperRevision);
    CHECK (entry.problem.isEmpty());
    REQUIRE (entry.sounds.size() == 1);
    CHECK_FALSE ((bool)entry.sounds[0]["silent"]);
    CHECK_FALSE (index.needsVisit (source));
}

TEST_CASE ("Sound index: an instrument measured with its sound as it opens can be visited again",
           "[sounds][index][helper]")
{
    // Its sound as it opens has no id. Visited again (a preset folder, a saved sound, Measure again), the helper
    // still reads the request: before, it quit at once and the instrument was "crashed while listing its presets".
    TempFolder temp;
    SoundIndex index (temp.folder);
    const auto source = testSynth ("difficult-synth.clap", "Spinus Difficult Synth"); // only its sound as it opens
    SoundIndexer::update (index, helperOptions(), { source }, {}, {}, {});
    const auto& first = index.instruments.at (source.key);
    REQUIRE (first.problem.isEmpty());
    bool asItOpens = false;
    for (const auto& s : first.sounds)
        asItOpens = asItOpens || s["id"].toString().isEmpty();
    REQUIRE (asItOpens);

    const auto result = SoundIndexer::updateInstrument (index, helperOptions(), source, {});
    const auto& again = index.instruments.at (source.key);
    CHECK (result.problems == 0);
    CHECK (again.problem.isEmpty());
    CHECK (again.complete);
    CHECK (again.sounds.size() == first.sounds.size());
}

TEST_CASE ("Sound index: an instrument that crashes listing its presets and loads its sounds late is still measured",
           "[sounds][index][helper]")
{
    // As some big sample instruments do (crash while their presets are listed; silent until their samples are
    // loaded): its sound as it opens is measured, once it sounds.
    TempFolder temp;
    SoundIndex index (temp.folder);
    const auto source = testSynth ("difficult-synth.clap", "Spinus Difficult Synth");
    const auto result = SoundIndexer::update (index, helperOptions(), { source }, {}, {}, {});
    const auto& entry = index.instruments.at (source.key);
    CHECK (entry.problem.isEmpty());
    CHECK (entry.complete);
    CHECK (result.problems == 0);
    REQUIRE (entry.sounds.size() == 1);
    CHECK (entry.sounds[0]["name"].toString() == "Default sound");
    CHECK_FALSE ((bool)entry.sounds[0]["silent"]);
    CHECK (entry.sounds[0]["role"].toString() != "none");
}

TEST_CASE ("Sound index: an instrument that crashes or hangs while loading is a problem", "[sounds][index][helper]")
{
    TempFolder temp;
    SoundIndex index (temp.folder);
    auto crash = testSynth ("crash.clap", "Crash");
    auto hang = testSynth ("hang.clap", "Hang");
    auto missing = testSynth ("missing.clap", "Missing");
    const auto result = SoundIndexer::update (index, helperOptions (4000), { crash, hang, missing }, {}, {}, {});
    CHECK (result.problems == 3);
    CHECK (index.instruments.at (crash.key).problem.contains ("crashed while loading"));
    CHECK (index.instruments.at (hang.key).problem.contains ("stopped answering while loading"));
    CHECK (index.instruments.at (missing.key).problem.isNotEmpty());
    for (const auto& s : { crash, hang, missing })
        CHECK_FALSE (index.needsVisit (s)); // not again until it changes
}

TEST_CASE ("Sound index: several instruments are measured at once, each in its own helper", "[sounds][index][helper]")
{
    TempFolder temp;
    SoundIndex index (temp.folder);
    const auto misbehaving = testSynth ("misbehaving-synth.clap", "Spinus Misbehaving Synth");
    auto options = helperOptions();
    options.helpers = 3;
    bool together = false;
    int lastSounds = 0;
    bool countsUp = true;
    const auto result = SoundIndexer::update (index, options, { threeOsc(), testSynth(), misbehaving }, {}, {},
                                              [&] (const SoundIndexer::Progress& p)
                                              {
                                                  if (p.stage != "instruments")
                                                      return;
                                                  together = together || p.current.contains (" | ");
                                                  countsUp = countsUp && p.sounds >= lastSounds;
                                                  lastSounds = p.sounds;
                                              });
    CHECK (together);
    CHECK (countsUp);
    CHECK_FALSE (result.cancelled);
    CHECK (result.instrumentsVisited == 3);
    CHECK (result.problems == 2); // the misbehaving synth's two presets, as when measured alone
    CHECK (index.instruments.at ("plugin-test-synth.clap").sounds.size() == 6);
    CHECK (index.instruments.at (misbehaving.key).sounds.size() == 6);
    CHECK (index.instruments.at (misbehaving.key).problemPresets.size() == 2);
    CHECK (index.instruments.at (threeOsc().key).complete);
    CHECK (result.soundsMeasured == lastSounds);

    // All three are in the saved index, and none needs measuring again.
    SoundIndex again (temp.folder);
    again.load();
    CHECK (again.instruments.size() == 3);
    for (const auto& s : { threeOsc(), testSynth(), misbehaving })
        CHECK_FALSE (again.needsVisit (s));
    CHECK (SoundIndexer::helpersFor ({}) >= 1);
    CHECK (SoundIndexer::helpersFor ({}) <= 4);
}

TEST_CASE ("Sound index: cancelled, it carries on from where it stopped", "[sounds][index][helper]")
{
    TempFolder temp;
    SoundIndex index (temp.folder);
    std::atomic<int> sounds { 0 };
    auto result = SoundIndexer::update (
        index, helperOptions(), { testSynth() }, {}, [&] { return sounds.load() >= 2; },
        [&] (const SoundIndexer::Progress& p) { sounds = p.sounds; });
    CHECK (result.cancelled);
    const auto& entry = index.instruments.at ("plugin-test-synth.clap");
    CHECK_FALSE (entry.complete);
    const auto first = entry.sounds.size();
    CHECK (first >= 2);
    CHECK (first < 6);

    SoundIndex again (temp.folder);
    again.load();
    CHECK (again.needsVisit (testSynth()));
    result = SoundIndexer::update (again, helperOptions(), { testSynth() }, {}, {}, {});
    CHECK_FALSE (result.cancelled);
    CHECK (result.soundsMeasured == 6 - first);
    CHECK (again.instruments.at ("plugin-test-synth.clap").sounds.size() == 6);
    CHECK (again.instruments.at ("plugin-test-synth.clap").complete);
}

TEST_CASE ("Sound index: the background indexer reports on the message thread", "[sounds][index][helper]")
{
    TempFolder temp;
    SoundIndexer indexer (temp.folder, helperOptions());
    std::optional<SoundIndexer::Result> finished;
    int progressCalls = 0;
    REQUIRE (indexer.start (
        { testSynth() }, {}, [&] (const SoundIndexer::Progress&) { ++progressCalls; },
        [&] (const SoundIndexer::Result& r) { finished = r; }));
    CHECK (SoundIndexer::isAnyRunning());
    for (int i = 0; i < 600 && ! finished; ++i)
        juce::MessageManager::getInstance()->runDispatchLoopUntil (50);
    REQUIRE (finished);
    CHECK (finished.value().soundsMeasured == 6);
    CHECK (progressCalls > 0);
    CHECK_FALSE (SoundIndexer::isAnyRunning());
}
#endif

//==============================================================================
/** The sample index on the folders of the Browser's sample list (sample-folders.txt in the settings folder of
    the HOME it runs with), timed, then updated again with nothing changed. The index goes to that HOME's
    settings too. Never writes in the sample folders. Run by hand: spinus_tests "[.realsamples]". */
TEST_CASE ("Sound index on the Browser's real sample folders", "[.realsamples]")
{
    juce::Array<juce::File> folders;
    for (const auto& line :
         juce::StringArray::fromLines (getSettingsFolder().getChildFile ("sample-folders.txt").loadFileAsString()))
        if (line.trim().isNotEmpty())
            folders.add (juce::File (line.trim()));
    if (folders.isEmpty())
        SKIP ("no sample folders in " + getSettingsFolder().getFullPathName().toStdString());
    SoundIndex index (SoundIndex::getDefaultFolder());
    index.load();
    auto options = helperOptions();
    options.soundTimeoutMs = 30000;
    options.loadTimeoutMs = 60000;
    auto started = juce::Time::getMillisecondCounterHiRes();
    auto result = SoundIndexer::update (index, options, {}, folders, {}, {});
    const auto first = (juce::Time::getMillisecondCounterHiRes() - started) / 1000.0;
    started = juce::Time::getMillisecondCounterHiRes();
    const auto again = SoundIndexer::update (index, options, {}, folders, {}, {});
    const auto second = (juce::Time::getMillisecondCounterHiRes() - started) / 1000.0;
    std::cout << "measured " << result.samplesMeasured << " samples (" << result.problems << " problems) in " << first
              << " s; nothing changed: " << again.samplesMeasured << " measured in " << second << " s; index "
              << index.getFolder().getFullPathName() << "\n";
    CHECK (again.samplesMeasured == 0);
}

TEST_CASE ("Sound index: an instrument's preset files are listed again only when they changed", "[sounds][index]")
{
    // The index in a folder of its own: the preset folders chosen are kept beside it.
    TempFolder temp;
    const auto indexFolder = temp.folder.getChildFile ("sounds");
    SoundIndex index (indexFolder);
    const auto presets = temp.folder.getChildFile ("Preset files of a synth");
    REQUIRE (presets.getChildFile ("Leads").createDirectory());
    REQUIRE (presets.getChildFile ("Leads/Saw.fxp").replaceWithText ("saw"));
    REQUIRE (presets.getChildFile ("Pad.fxp").replaceWithText ("pad"));

    SoundIndex::Instrument i;
    i.source = threeOsc();
    i.complete = true;
    i.presetFiles = true;
    i.presetFolders.add (presets.getFullPathName());
    i.presetFilesStamp = SoundIndex::presetFilesStamp (i.presetFolders, {});
    index.instruments[i.source.key] = i;
    REQUIRE (index.saveInstrument (index.instruments.begin()->second));
    REQUIRE (index.saveIndex());

    SoundIndex again (indexFolder);
    again.load();
    CHECK (again.instruments.begin()->second.presetFilesStamp == i.presetFilesStamp);
    CHECK_FALSE (again.needsVisit (threeOsc())); // nothing changed: not loaded again

    REQUIRE (presets.getChildFile ("Leads/Square.fxp").replaceWithText ("square")); // a new preset
    CHECK (again.needsVisit (threeOsc()));
    REQUIRE (presets.getChildFile ("Leads/Square.fxp").deleteFile());
    CHECK_FALSE (again.needsVisit (threeOsc()));

    // A preset folder the user chooses for it: listed again.
    const auto mine = temp.folder.getChildFile ("My presets");
    REQUIRE (mine.createDirectory());
    PresetFolders chosen (indexFolder);
    chosen.load();
    REQUIRE (chosen.add (threeOsc().key, mine));
    REQUIRE (chosen.save());
    CHECK (again.needsVisit (threeOsc()));
}

TEST_CASE ("Sound index: the role guess learnt from presets that name their role", "[sounds][index]")
{
    // Two kinds of preset: dark one-note sounds named basses, bright slow chords named pads; then unnamed
    // ones of each kind.
    juce::Random random (3); // the same every time
    auto jitter = [&random] (auto&) { return 0.9 + 0.2 * random.nextDouble(); };
    const TempFolder unused; // never saved
    SoundIndex index (unused.folder.getChildFile ("index"));
    auto& synth = index.instruments["plugin-synth"];
    synth.source.key = "plugin-synth";
    synth.source.name = synth.source.pluginName = "Synth";
    synth.source.format = "CLAP";
    auto make = [&] (const juce::String& name, const juce::String& role, bool bass)
    {
        juce::DynamicObject::Ptr sound = new juce::DynamicObject();
        sounds::Descriptors d;
        d.attack = (bass ? 0.005 : 0.3) * jitter (random);
        d.sustain = bass ? 0.9 : 0.7;
        d.release = (bass ? 0.05 : 0.8) * jitter (random);
        d.brightness = (bass ? 300.0 : 3000.0) * jitter (random);
        d.harmonicBrightness = bass ? 2.0 : 12.0;
        d.fundamental = bass ? 65.0 : 130.0;
        sound->setProperty ("name", name);
        sound->setProperty ("id", name);
        sound->setProperty ("role", role);
        sound->setProperty ("roleFrom", role.isNotEmpty() ? "name" : "sound");
        sound->setProperty ("soundRole", "lead");
        sound->setProperty ("tracksPitch", true);
        sound->setProperty ("polyphonic", ! bass);
        sound->setProperty ("low", 24);
        sound->setProperty ("high", bass ? 60 : 96);
        sound->setProperty ("sound", sounds::toVar (d));
        synth.sounds.add (juce::var (sound.get()));
    };
    for (int i = 0; i < 40; ++i)
    {
        make ("Bass " + juce::String (i), "bass", true);
        make ("Pad " + juce::String (i), "pad", false);
    }
    // Too few roles to learn from (two): the rules decide.
    make ("Mystery Low", "", true);
    index.learnRoles();
    CHECK (index.roleExamples == 0);
    CHECK (synth.sounds.getLast()["soundRoleFrom"].toString() == "rules");

    // With four roles named, the guess is learnt.
    for (int i = 0; i < 10; ++i)
    {
        make ("Lead " + juce::String (i), "lead", true);
        make ("Keys " + juce::String (i), "keys", false);
    }
    make ("Mystery High", "", false);
    index.learnRoles();
    CHECK (index.roleExamples == 100);
    juce::var low, high;
    for (const auto& s : synth.sounds)
    {
        if (s["name"].toString() == "Mystery Low")
            low = s;
        if (s["name"].toString() == "Mystery High")
            high = s;
    }
    CHECK (low["soundRoleFrom"].toString() == "learnt");
    CHECK (juce::StringArray { "bass", "lead" }.contains (low["role"].toString()));
    CHECK (juce::StringArray { "pad", "keys" }.contains (high["role"].toString()));
    // A preset its name decides keeps its role; the sound's guess is kept beside it.
    CHECK (synth.sounds[0]["role"].toString() == "bass");
    CHECK (synth.sounds[0]["soundRoleFrom"].toString() == "learnt");
    CHECK (synth.sounds[0].hasProperty ("ruleRole"));
}

#if defined(SPINUS_PLUGIN_SCANNER) && defined(SPINUS_BROKEN_PLUGINS_DIR)
TEST_CASE ("Sound index: playing a synth in the helper, out of Spinus", "[sounds][index][helper]")
{
    TempFolder temp;
    SoundIndex index (temp.folder.getChildFile ("index"));
    const auto synth = testSynth();
    SoundIndexer::update (index, helperOptions(), { synth }, {}, {}, {});
    REQUIRE (findSound (index.instruments.at (synth.key), "Dark Square") != nullptr);
    const auto dark = (*findSound (index.instruments.at (synth.key), "Dark Square"))["id"].toString();
    REQUIRE (dark.isNotEmpty());

    // The target: Dark Square playing a phrase, rendered in the helper.
    const std::vector<OfflineInstrument::Note> notes { { 36, 0.0, 0.4, 0.8f },
                                                       { 43, 0.5, 0.4, 0.8f },
                                                       { 36, 1.0, 0.8, 0.8f } };
    juce::Array<juce::var> items;
    juce::Array<juce::var> list;
    for (const auto& n : notes)
        list.add (object ({ { "note", n.note }, { "start", n.start }, { "length", n.length } }));
    const auto target = temp.folder.getChildFile ("target.wav");
    items.add (object ({ { "id", "target" },
                         { "preset", dark },
                         { "notes", list },
                         { "tail", 0.3 },
                         { "output", target.getFullPathName() } }));
    items.add (object ({ { "id", "missing" },
                         { "preset", "no such preset" },
                         { "notes", list },
                         { "output", temp.folder.getChildFile ("x.wav").getFullPathName() } }));
    items.add (
        object ({ { "id", "cut" },
                  { "cut", object ({ { "file", target.getFullPathName() }, { "from", 0.5 }, { "length", 0.5 } }) },
                  { "output", temp.folder.getChildFile ("cut.wav").getFullPathName() } }));
    juce::String problem;
    const auto rendered = parts::renderInHelper (helperOptions(), synth, items, {}, problem);
    INFO (problem);
    CHECK (problem.isEmpty());
    REQUIRE (rendered.size() == 3);
    CHECK (rendered[0]["output"].toString() == target.getFullPathName());
    CHECK ((double)rendered[0]["peak"] > 0.01);
    CHECK (rendered[1]["problem"].toString().contains ("no preset"));
    // A saved sound (Save a sound) comes with its state: played from it, or said when it cannot be read.
    {
        const auto state = temp.folder.getChildFile ("saved.state");
        juce::Array<juce::var> saved;
        saved.add (object ({ { "id", "saved" },
                             { "preset", "saved:1234" },
                             { "state", state.getFullPathName() },
                             { "notes", list },
                             { "output", temp.folder.getChildFile ("saved.wav").getFullPathName() } }));
        SoundSource osc;
        osc.key = "stock-spinus.3x-osc";
        osc.name = "3x Osc";
        osc.format = "Spinus";
        osc.file = "spinus:3x-osc";
        osc.stockType = "spinus.3x-osc";
        juce::String why;
        auto none = parts::renderInHelper (helperOptions(), osc, saved, {}, why);
        REQUIRE (none.size() == 1);
        CHECK (none[0]["problem"].toString().contains ("could not read the saved sound"));
        juce::MemoryBlock data;
        {
            auto instance = dsp::SpinusPluginFormat::create ("spinus:3x-osc");
            REQUIRE (instance != nullptr);
            instance->getStateInformation (data);
        }
        REQUIRE (state.replaceWithData (data.getData(), data.getSize()));
        const auto heard = parts::renderInHelper (helperOptions(), osc, saved, {}, why);
        INFO (why);
        REQUIRE (heard.size() == 1);
        CHECK_FALSE (heard[0].hasProperty ("problem"));
    }
    CHECK (temp.folder.getChildFile ("cut.wav").existsAsFile());
    std::unique_ptr<juce::AudioFormatReader> reader (
        juce::WavAudioFormat().createReaderFor (target.createInputStream().release(), true));
    REQUIRE (reader != nullptr);
    CHECK (reader->numChannels == 2);
}

TEST_CASE ("Sound index: an instrument that loads its sounds late is played once it sounds", "[sounds][index][helper]")
{
    // Silent for its first seconds, and finding its presets crashes it: the notes are still heard (presets are not
    // looked for when none is asked for).
    TempFolder temp;
    const auto synth = testSynth ("difficult-synth.clap", "Spinus Difficult Synth");
    juce::Array<juce::var> list;
    list.add (object ({ { "note", 48 }, { "start", 0.0 }, { "length", 0.5 } }));
    juce::Array<juce::var> items;
    items.add (object ({ { "id", "part" },
                         { "notes", list },
                         { "output", temp.folder.getChildFile ("part.wav").getFullPathName() } }));
    juce::String problem;
    const auto rendered = parts::renderInHelper (helperOptions(), synth, items, {}, problem);
    INFO (problem);
    CHECK (problem.isEmpty());
    REQUIRE (rendered.size() == 1);
    CHECK ((double)rendered[0]["peak"] > 0.01);
}

TEST_CASE ("Sound index: a synth that crashes or hangs while it plays takes only the helper down",
           "[sounds][index][helper]")
{
    TempFolder temp;
    // The misbehaving synth's presets: "Crashes" and "Hangs" (left out of the index, so read from the plugin's list).
    SoundIndex index (temp.folder.getChildFile ("index"));
    const auto synth = testSynth ("misbehaving-synth.clap", "Spinus Misbehaving Synth");
    SoundIndexer::update (index, helperOptions(), { synth }, {}, {}, {});
    const auto& entry = index.instruments.at (synth.key);
    REQUIRE (entry.problemPresets.size() == 2);
    juce::Array<juce::var> notes;
    notes.add (object ({ { "note", 45 }, { "start", 0.0 }, { "length", 1.5 } }));
    for (const auto& id : entry.problemPresets)
    {
        juce::Array<juce::var> items;
        items.add (object ({ { "id", "part" },
                             { "preset", id },
                             { "notes", notes },
                             { "output", temp.folder.getChildFile (id + ".wav").getFullPathName() } }));
        juce::String problem;
        // Only here a short limit: the hang is the point.
        const auto rendered = parts::renderInHelper (helperOptions (4000), synth, items, {}, problem);
        CHECK (rendered.isEmpty());
        INFO (problem);
        CHECK ((problem.contains ("crashed") || problem.contains ("stopped answering")));
    }

    // Stopped by the user: the helper is killed at once.
    juce::Array<juce::var> longNotes;
    for (int i = 0; i < 600; ++i)
        longNotes.add (object ({ { "note", 48 + i % 12 }, { "start", i * 1.0 }, { "length", 0.9 } }));
    juce::Array<juce::var> items;
    items.add (object ({ { "id", "long" },
                         { "notes", longNotes },
                         { "output", temp.folder.getChildFile ("long.wav").getFullPathName() } }));
    juce::String problem;
    const auto started = juce::Time::getMillisecondCounterHiRes();
    std::atomic<bool> stop { false };
    std::thread stopper (
        [&]
        {
            juce::Thread::sleep (300);
            stop = true;
        });
    parts::renderInHelper (helperOptions(), testSynth(), items, [&] { return stop.load(); }, problem);
    stopper.join();
    CHECK (problem == "Stopped.");
    CHECK (juce::Time::getMillisecondCounterHiRes() - started < 30000.0);
}
#endif

//==============================================================================
//==============================================================================
TEST_CASE ("Role guess on an instrument's measured presets (a file named by SPINUS_ROLE_EVAL)", "[.roles]")
{
    // A check by hand: the sound helper's output for an instrument whose presets' categories name their role
    // (Surge XT's factory presets: spinus-plugin-scanner --sound-index). Each named preset is guessed from the
    // others in 5 folds; prints how often the rules and the learnt guess agree with the name, per role.
    const juce::File file (juce::SystemStats::getEnvironmentVariable ("SPINUS_ROLE_EVAL", {}));
    if (! file.existsAsFile())
        SKIP ("set SPINUS_ROLE_EVAL to the helper's output (one JSON line per preset)");
    juce::StringArray lines;
    file.readLines (lines);
    std::vector<juce::var> named;
    for (const auto& line : lines)
    {
        const auto v = juce::JSON::parse (line);
        const auto& s = v["sound"];
        if (s.isObject() && ! s.hasProperty ("problem") && ! (bool)s["silent"] && s["roleFrom"].toString() == "name")
            named.push_back (s);
    }
    REQUIRE (named.size() > 100);
    auto foldOf = [] (const juce::var& s) { return (int)((juce::uint32)s["id"].toString().hashCode() % 5u); };
    std::map<juce::String, std::pair<int, int>> rules, learnt; // role: right, all
    for (int fold = 0; fold < 5; ++fold)
    {
        sounds::RoleGuess guess;
        for (const auto& s : named)
            if (foldOf (s) != fold)
                guess.add (s, s["role"].toString());
        guess.prepare();
        for (const auto& s : named)
            if (foldOf (s) == fold)
            {
                const auto role = s["role"].toString();
                ++rules[role].second;
                ++learnt[role].second;
                rules[role].first += s["ruleRole"].toString() == role ? 1 : 0;
                learnt[role].first += guess.guess (s) == role ? 1 : 0;
            }
    }
    auto line = [] (const char* name, const std::map<juce::String, std::pair<int, int>>& counts)
    {
        int right = 0, all = 0;
        juce::String text;
        for (const auto& [role, c] : counts)
        {
            right += c.first;
            all += c.second;
            text << " " << role << " " << juce::roundToInt (100.0 * c.first / juce::jmax (1, c.second)) << "% ("
                 << c.second << ")";
        }
        std::cout << name << ": " << juce::String (100.0 * right / juce::jmax (1, all), 1) << "% of " << all << ";"
                  << text << "\n";
        return (double)right / juce::jmax (1, all);
    };
    const auto byRules = line ("rules ", rules);
    const auto byLearning = line ("learnt", learnt);
    CHECK (byLearning > byRules);
}
