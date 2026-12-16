#include "Exporter.h"
#include "core/ChildProcess.h"
#include "core/Log.h"
#include "Beats.h"

#include "EngineAdapter.h"
#include "StemCapturePlugin.h"
#include "model/Freeze.h"
#include "model/StockDevices.h"
#include "plugins/sandbox/SandboxPluginFormat.h"

#include <chrono>
#include <vector>
#include <set>
#include <thread>

namespace tracktion::inline engine
{
// Deletes now the plugin instances queued to be deleted on a timer (tracktion_ExternalPlugin.cpp).
void deleteQueuedPlugins();
} // namespace tracktion::inline engine

namespace spinus::engine
{

namespace te = tracktion;
using namespace spinus::model;

namespace
{
// JUCE reads the LV2 latency output only after run(). Give the export's own effect
// one silent block on the message thread before Tracktion builds the render graph.
void prepareEffectLatency (juce::AudioPluginInstance& instance, const juce::PluginDescription& description, double rate,
                           int block)
{
    using Sandbox = plugins::sandbox::SandboxPluginFormat;
    const auto format = description.pluginFormatName == Sandbox::formatName
                            ? Sandbox::realFormatAndFile (description).first
                            : description.pluginFormatName;
    if (format != "LV2")
        return;

    instance.setNonRealtime (true);
    instance.prepareToPlay (rate, block);
    juce::AudioBuffer<float> silence (
        std::max ({ 2, instance.getTotalNumInputChannels(), instance.getTotalNumOutputChannels() }), block);
    silence.clear();
    juce::MidiBuffer midi;
    instance.processBlock (silence, midi);
    instance.reset();
    Sandbox::refreshLatency (instance);
    instance.setNonRealtime (false);
}

/** Instruments that load their sounds in the background after they open (big sample libraries, often Windows plugins
    through Wine) play silence at first, and an export makes fresh ones and renders faster than real time. Every
    plugin instrument is prepared first, so they all load at once; then each is played a few notes until it sounds,
    at most perInstrument each and `total` in all, as the sound index's helper does (SoundRender.cpp). Spinus's own
    instruments and the bundled ones (Surge XT...) are ready at once and get no notes: Surge XT, played those
    notes here, sometimes worked out a filter pitch that is not a number and crashed. The notes are played
    offline, as the render plays them: a plugin in a separate process then answers each block before the next (it
    may be slow while it loads), instead of being taken for hung by blocks coming faster than real time. Message
    thread. */
void prepareForRender (te::Edit& edit, const EngineAdapter& adapter, const Project& project, double rate,
                       std::chrono::milliseconds perInstrument, std::chrono::milliseconds total)
{
    using clock = std::chrono::steady_clock;
    constexpr int block = 512;
    std::vector<juce::AudioPluginInstance*> instances;
    for (auto* plugin : te::getAllPlugins (edit, false))
    {
        auto* external = dynamic_cast<te::ExternalPlugin*> (plugin);
        auto* instance = external != nullptr ? external->getAudioPluginInstance() : nullptr;
        if (instance == nullptr)
            continue;
        const auto description = instance->getPluginDescription();
        if (! external->isSynth())
        {
            prepareEffectLatency (*instance, description, rate, block);
            continue;
        }
        if (description.pluginFormatName == "Spinus")
            continue;
        const auto id = adapter.findDevice (*plugin);
        const auto* device = id ? project.findDevice (*id) : nullptr;
        if (device != nullptr && device->kind == Device::Kind::stock) // bundled: ready at once
            continue;
        instance->setNonRealtime (true);
        instance->prepareToPlay (rate, block); // starts loading its sounds, alongside the others
        instances.push_back (instance);
    }
    const auto started = clock::now();
    for (auto* instance : instances)
    {
        const auto channels =
            std::max ({ 2, instance->getTotalNumInputChannels(), instance->getTotalNumOutputChannels() });
        juce::AudioBuffer<float> buffer (channels, block);
        juce::MidiBuffer midi;
        const auto mine = clock::now();
        bool audible = false;
        int held = -1; // the test note still down: the loop ends as soon as it is heard
        while (! audible && clock::now() - mine < perInstrument && clock::now() - started < total)
        {
            for (const int pitch : { 60, 48, 36 }) // a drum instrument may play only its low keys
            {
                for (int i = 0; i < 10 && ! audible; ++i) // 0.1 s of a note
                {
                    buffer.clear();
                    midi.clear();
                    if (i == 0)
                    {
                        midi.addEvent (juce::MidiMessage::noteOn (1, pitch, (juce::uint8)100), 0);
                        held = pitch;
                    }
                    if (i == 9)
                    {
                        midi.addEvent (juce::MidiMessage::noteOff (1, pitch), block - 1);
                        held = -1;
                    }
                    instance->processBlock (buffer, midi);
                    audible = buffer.getMagnitude (0, block) > 1.0e-4f;
                }
                if (audible)
                    break;
            }
            if (! audible)
                std::this_thread::sleep_for (std::chrono::milliseconds (200)); // still loading: give it time
        }
        // The note is let go by its own note-off: an instrument that does not follow "all notes off" kept it
        // down otherwise, and a plugin in its own process (whose reset may not end a held note) played it
        // into the start of the export.
        buffer.clear();
        midi.clear();
        if (held >= 0)
            midi.addEvent (juce::MidiMessage::noteOff (1, held), 0);
        midi.addEvent (juce::MidiMessage::allNotesOff (1), 0);
        instance->processBlock (buffer, midi);
        // The test note rings out here, not into the start of the file: a reset stops an instrument's notes but
        // not always what it adds after them (an echo, a release sound loaded a moment later). Until it has
        // been quiet for a tenth of a second, five seconds of sound at most.
        midi.clear();
        for (int blocks = 0, quiet = 0; audible && blocks < (int)(5.0 * rate) / block && quiet < 10; ++blocks)
        {
            buffer.clear();
            instance->processBlock (buffer, midi);
            quiet = buffer.getMagnitude (0, block) < 1.0e-6f ? quiet + 1 : 0;
        }
        instance->reset();
        instance->setNonRealtime (false); // the render sets it again
        // An instrument's delay may be known only once it has played (one that moves hits about in time holds
        // its sound back): the render lines the other tracks up with what the plugin reports now.
        plugins::sandbox::SandboxPluginFormat::refreshLatency (*instance);
        if (! audible)
            core::Logs::warning ("export", instance->getName() + " played nothing to a test note; exporting anyway");
    }
}

/** Deletes now the plugins Tracktion would delete later, on timers: each edit's plugin cache drops the plugins no
    longer used once a second (after a project was replaced, or a change took one out), and a dropped plugin's
    instance is deleted 100 ms after. An export does this before it opens its plugins and again before it renders,
    so that none is deleted while it renders: a Windows plugin (through Wine) deleted while another one plays can
    leave both waiting for each other for ever, and the render with them. Message thread. */
void deleteUnusedPlugins (te::Engine& engine)
{
    for (auto* edit : engine.getActiveEdits().getEdits())
        ((juce::Timer&)edit->getPluginCache()).timerCallback(); // its once-a-second sweep (a private base: the cast)
    te::deleteQueuedPlugins();
}

int bitDepthFor (ExportSettings::Format f)
{
    switch (f)
    {
    case ExportSettings::Format::wav16:
        return 16;
    case ExportSettings::Format::wav32Float:
        return 32;
    case ExportSettings::Format::wav24:
    case ExportSettings::Format::mp3: // the others are rendered to a 24-bit WAV first
    case ExportSettings::Format::flac:
    case ExportSettings::Format::opus:
    case ExportSettings::Format::aac:
        return 24;
    }
    return 24;
}

bool isEncoded (ExportSettings::Format f)
{
    using F = ExportSettings::Format;
    return f != F::wav16 && f != F::wav24 && f != F::wav32Float;
}

/** FLAC and Opus: read the WAV, write the format, with the song's title and author. */
juce::String encodeWithJuce (juce::AudioFormat& format, const juce::File& wav, const juce::File& target, int bits,
                             int qualityIndex, const std::unordered_map<juce::String, juce::String>& metadata)
{
    std::unique_ptr<juce::AudioFormatReader> reader (
        juce::WavAudioFormat().createReaderFor (new juce::FileInputStream (wav), true));
    if (reader == nullptr)
        return "Could not read the rendered audio.";
    std::unique_ptr<juce::OutputStream> stream = std::make_unique<juce::FileOutputStream> (target);
    auto writer = format.createWriterFor (stream, juce::AudioFormatWriterOptions()
                                                      .withSampleRate (reader->sampleRate)
                                                      .withNumChannels ((int)reader->numChannels)
                                                      .withBitsPerSample (bits)
                                                      .withQualityOptionIndex (qualityIndex)
                                                      .withMetadataValues (metadata));
    if (writer == nullptr)
        return "Could not write " + target.getFileName() + ".";
    if (! writer->writeFromAudioReader (*reader, 0, reader->lengthInSamples))
        return "Could not encode " + target.getFileName() + ".";
    return {};
}

/** The project as the stems play it: as the song, without solos (a stem is the insert's sound in the whole song). */
Project withoutSolos (Project p)
{
    for (auto& channel : p.channels)
        channel.solo = false;
    for (auto& insert : p.mixer.inserts)
        insert.solo = false;
    p.mixer.master.solo = false;
    return p;
}

bool hasSolo (const Project& p)
{
    return std::any_of (p.channels.begin(), p.channels.end(), [] (auto& c) { return c.solo; }) ||
           std::any_of (p.mixer.inserts.begin(), p.mixer.inserts.end(), [] (auto& i) { return i.solo; });
}
} // namespace

//==============================================================================
ExportJob::ExportJob (te::Engine& e, DeviceFactory& d, const Project& project, std::map<DeviceId, juce::MemoryBlock> s,
                      const juce::File& destination, ExportSettings options,
                      std::function<void (const Result&)> callback)
    : engine (e), devices (d), states (std::move (s)), settings (std::move (options)), onFinished (std::move (callback))
{
    const auto extension = ExportSettings::extensionFor (settings.format);
    const auto mix = destination.withFileExtension (extension);
    steps.push_back ({ project, mix, {}, settings.unheardInserts, {} });

    if (settings.stems)
    {
        const auto folder = mix.getSiblingFile (mix.getFileNameWithoutExtension() + " stems");
        std::vector<Stem> stems;
        for (auto insert : getStemInserts (project))
        {
            const auto& inserts = project.mixer.inserts;
            const auto index = std::find_if (inserts.begin(), inserts.end(), [&] (auto& i) { return i.id == insert; });
            const auto number = juce::String ((int)(index - inserts.begin()) + 1).paddedLeft ('0', 2);
            const auto name = juce::File::createLegalFileName (number + " " + index->name);
            stems.push_back ({ insert, folder.getChildFile (name + extension), {}, nullptr });
        }

        // One render for the mix and the stems; a second for the stems when solos change what the mix plays.
        if (hasSolo (project))
            steps.push_back ({ withoutSolos (project), {}, {}, {}, std::move (stems) });
        else
            steps.front().stems = std::move (stems);
    }

    for (auto& step : steps)
    {
        if (step.file != juce::File())
            plannedFiles.push_back (step.file);
        for (auto& stem : step.stems)
            plannedFiles.push_back (stem.file);
    }
}

ExportJob::~ExportJob()
{
    *alive = false;
    handle.reset(); // cancels and waits for the render thread
    adapter.reset();
    edit.reset();
    for (auto& step : steps)
        deleteScratchFiles (step);
}

void ExportJob::start()
{
    jassert (! running);
    startedMs = juce::Time::getMillisecondCounterHiRes();
    noteStart (settings.stems ? "Export with stems" : "Export",
               plannedFiles.empty() ? juce::File() : plannedFiles.front(), settings);
    running = true;
    singleThreaded.emplace(); // its renders' players are made later, on each render's first block
    cancelRequested = false;
    current = 0;
    firstStepSamples = 0;
    renderStep();
}

void ExportJob::cancel()
{
    cancelRequested = true;
    if (handle != nullptr)
        handle->cancel();
}

float ExportJob::getProgress() const
{
    if (steps.empty())
        return 1.0f;
    const auto withinStep = handle != nullptr ? handle->getProgress() : 0.0f;
    return ((float)current + withinStep) / (float)steps.size();
}

//==============================================================================
void ExportJob::renderStep()
{
    auto& step = steps[current];

    deleteUnusedPlugins (engine); // the step before's, an earlier export's, a replaced project's

    edit = te::Edit::createSingleTrackEdit (engine);
    adapter = std::make_unique<EngineAdapter> (*edit, devices);
    adapter->setSavedDeviceStates (states);
    adapter->setAudioFolder (settings.audioFolder);
    adapter->setUnheardInserts (step.unheard);
    adapter->setTunedAudio (settings.tunedAudio);
    if (settings.pattern)
        adapter->setPlayMode (EngineAdapter::PlayMode::pattern, *settings.pattern);
    adapter->sync (step.project);

    if (settings.failOnMissingDevices && ! adapter->getMissingDevices().empty())
    {
        juce::StringArray names;
        for (auto id : adapter->getMissingDevices())
            if (const auto* device = step.project.findDevice (id))
                names.addIfNotAlreadyThere (model::getDeviceDisplayName (*device));
        return finish ({ false, false, "Missing plugin: " + names.joinIntoString (", "), {}, {} });
    }

    prepareForRender (*edit, *adapter, step.project, settings.sampleRate, std::chrono::seconds (45),
                      std::chrono::seconds (90));
    waitForClipRenders (0);
}

void ExportJob::waitForClipRenders (int attempt)
{
    // Reversed audio clips play from a copy Tracktion writes in the background (its RenderManager): wait for
    // those, up to a minute, before rendering.
    bool waiting = engine.getRenderManager().getNumJobs() > 0;
    for (auto* track : te::getAudioTracks (*edit))
        for (auto* clip : track->getClips())
            if (auto* wave = dynamic_cast<te::WaveAudioClip*> (clip))
                waiting = waiting || (wave->needsRender() && ! wave->getAudioFile().getFile().existsAsFile());
    if (waiting && attempt < 1200)
    {
        juce::Timer::callAfterDelay (50,
                                     [this, isAlive = alive, attempt]
                                     {
                                         if (*isAlive && ! cancelRequested)
                                             waitForClipRenders (attempt + 1);
                                         else if (*isAlive)
                                             stepFinished ({});
                                     });
        return;
    }
    startRender();
}

void ExportJob::startRender()
{
    auto& step = steps[current];

    te::TimeRange range;
    if (settings.pattern)
    {
        range = adapter->getPatternLoopRange();
        if (range.isEmpty())
            return finish ({ false, false, "That pattern does not exist or is empty.", {}, {} });
    }
    else
    {
        const auto end = getSongEnd (step.project);
        if (end <= 0)
            return finish ({ false, false, findProblem (step.project, settings), {}, {} });
        range = { te::TimePosition(), ticksToTime (*edit, (double)end) };
    }
    // Rendered with the longest tail; finishFiles cuts it once everything has rung out.
    // Ending::cut renders no tail; Ending::loop renders it and wrapTail mixes it into the start.
    using Ending = ExportSettings::Ending;
    step.songSamples = te::toSamples (range.getLength(), settings.sampleRate);
    step.shortestSamples =
        step.songSamples +
        (settings.ending == Ending::ringOut ? (juce::int64)(settings.tailSeconds * settings.sampleRate) : 0);
    if (settings.ending != Ending::cut)
        range = range.withEnd (range.getEnd() + te::TimeDuration::fromSeconds (
                                                    juce::jmax (settings.tailSeconds, settings.maxTailSeconds)));

    if (step.file != juce::File())
    {
        if (! step.file.getParentDirectory().createDirectory())
            return finish (
                { false, false, "Cannot create the folder " + step.file.getParentDirectory().getFullPathName(), {} });
        if (step.file.existsAsFile())
            step.file.deleteFile();
    }

    // What the render writes: the mix, a WAV to encode the mix from, or (a render only for the stems) a scratch
    // file thrown away.
    const bool encoded = isEncoded (settings.format);
    step.renderTo = step.file == juce::File() || encoded ? juce::File::createTempFile (".wav") : step.file;

    if (const auto error = prepareStems (step, range); error.isNotEmpty())
        return finish ({ false, false, error, {}, {} });

    deleteUnusedPlugins (engine); // any closed while this step waited for its instruments

    static juce::WavAudioFormat wav;
    te::Renderer::Parameters params (*edit);
    params.destFile = step.renderTo;
    params.tracksToDo = te::toBitSet (te::getAllTracks (*edit));
    params.audioFormat = &wav;
    params.bitDepth = bitDepthFor (settings.format);
    params.ditheringEnabled = settings.format == ExportSettings::Format::wav16;
    params.sampleRateForAudio = settings.sampleRate;
    params.blockSizeForAudio = 512;
    params.time = range;
    params.usePlugins = true;
    params.useMasterPlugins = true;
    params.canRenderInMono = false;
    // Stereo, always: without this the file gets as many channels as the widest plugin has outputs (a drum
    // plugin with 16 outputs: a 16-channel file, the song on its first two).
    params.channelConfig = te::ChannelConfiguration::stereo();
    params.checkNodesForAudio = false; // a silent stem is still a file

    // The callback runs on the render thread once the render is over: close and encode the files there, then
    // continue on the message thread.
    handle = te::EditRenderer::render (params,
                                       [this, isAlive = alive, &step] (tl::expected<juce::File, std::string> result)
                                       {
                                           juce::String error;
                                           if (! result)
                                               error = result.error();
                                           else if (*isAlive)
                                               error = finishFiles (step);

                                           juce::MessageManager::callAsync (
                                               [this, isAlive, error]
                                               {
                                                   if (*isAlive)
                                                       stepFinished (error);
                                               });
                                       });
}

juce::String ExportJob::prepareStems (Step& step, te::TimeRange range)
{
    if (step.stems.empty())
        return {};

    const auto silent = getSilentStems (step.project);
    const bool encoded = isEncoded (settings.format);
    const auto bits = bitDepthFor (settings.format);
    using SampleFormat = juce::AudioFormatWriterOptions::SampleFormat;

    for (auto& stem : step.stems)
    {
        auto* track = adapter->getInsertTrack (stem.insert);
        if (track == nullptr)
            return "The insert of " + stem.file.getFileName() + " is missing.";

        const auto folder = stem.file.getParentDirectory();
        if (! folder.createDirectory())
            return "Cannot create the folder " + folder.getFullPathName();
        if (stem.file.existsAsFile())
            stem.file.deleteFile();
        // An encoded stem is captured to a WAV beside it first (not in the temporary folder, often in memory:
        // there can be many).
        stem.wav = encoded ? folder.getNonexistentChildFile ("." + stem.file.getFileNameWithoutExtension(), ".wav.part")
                           : stem.file;

        auto capture = std::make_shared<StemCapture>();
        auto file = std::make_unique<juce::FileOutputStream> (stem.wav);
        if (! file->openedOk())
            return "Cannot write " + stem.wav.getFullPathName();
        std::unique_ptr<juce::OutputStream> stream = std::move (file);
        capture->writer = juce::WavAudioFormat().createWriterFor (
            stream, juce::AudioFormatWriterOptions()
                        .withSampleRate (settings.sampleRate)
                        .withNumChannels (2)
                        .withBitsPerSample (bits)
                        .withSampleFormat (bits == 32 ? SampleFormat::floatingPoint : SampleFormat::integral));
        if (capture->writer == nullptr)
            return "Cannot write " + stem.wav.getFullPathName();
        capture->start = range.getStart();
        capture->lengthSamples = te::toSamples (range.getLength(), settings.sampleRate);
        capture->sampleRate = settings.sampleRate;
        capture->dither = settings.format == ExportSettings::Format::wav16;
        capture->silent = silent.contains (stem.insert);

        // Last on the insert: after its effects, fader and sends, so it hears what the insert puts out.
        auto plugin = edit->getPluginCache().createNewPlugin (StemCapturePlugin::xmlTypeName, {});
        auto* capturer = dynamic_cast<StemCapturePlugin*> (plugin.get());
        if (capturer == nullptr)
            return "Cannot capture the stems.";
        capturer->setCapture (capture);
        track->pluginList.insertPlugin (plugin, -1, nullptr);
        stem.capture = std::move (capture);
    }
    return {};
}

juce::String ExportJob::finishFiles (Step& step)
{
    // The render is over (its graph is gone): nothing writes to the stems any more.
    juce::String error;
    for (auto& stem : step.stems)
        if (stem.capture != nullptr && ! stem.capture->finish() && error.isEmpty())
            error = "Could not write " + stem.file.getFileName() + ".";
    if (error.isEmpty() && settings.ending == ExportSettings::Ending::loop)
        error = wrapTail (step);
    else if (error.isEmpty() && settings.ending == ExportSettings::Ending::ringOut &&
             settings.maxTailSeconds > settings.tailSeconds)
        error = trimTail (step);
    if (error.isNotEmpty() || ! isEncoded (settings.format))
        return error;

    // Encode the mix and the stems, several at once.
    std::vector<std::pair<juce::File, juce::File>> jobs;
    if (step.file != juce::File())
        jobs.emplace_back (step.renderTo, step.file);
    for (auto& stem : step.stems)
        jobs.emplace_back (stem.wav, stem.file);

    std::vector<juce::String> errors (jobs.size());
    std::atomic<size_t> next { 0 };
    auto work = [&]
    {
        for (auto i = next++; i < jobs.size() && *alive; i = next++)
            errors[i] = encodeFile (jobs[i].first, jobs[i].second, settings, steps.front().project.settings);
    };
    std::vector<std::thread> workers;
    const auto threads = (size_t)juce::jlimit (1, 8, juce::SystemStats::getNumCpus() - 1);
    for (size_t i = 1; i < juce::jmin (threads, jobs.size()); ++i)
        workers.emplace_back (work);
    work();
    for (auto& w : workers)
        w.join();

    for (auto& e : errors)
        if (e.isNotEmpty())
            return e;
    return {};
}

namespace
{
/** The sample after the last one louder than `threshold` (0 for silence). */
juce::int64 findSoundEnd (juce::AudioFormatReader& reader, float threshold)
{
    constexpr int block = 65536;
    juce::AudioBuffer<float> buffer ((int)reader.numChannels, block);
    for (auto end = reader.lengthInSamples; end > 0;)
    {
        const auto start = std::max<juce::int64> (0, end - block);
        const auto count = (int)(end - start);
        reader.read (&buffer, 0, count, start, true, true);
        for (int i = count; --i >= 0;)
            for (int c = 0; c < buffer.getNumChannels(); ++c)
                if (std::abs (buffer.getSample (c, i)) > threshold)
                    return start + i + 1;
        end = start;
    }
    return 0;
}

/** Rewrites a WAV with only its first `length` samples (same format: the samples come back as they were). */
juce::String shortenWav (const juce::File& file, juce::int64 length)
{
    const auto shorter = file.getSiblingFile ("." + file.getFileName() + ".part");
    {
        juce::WavAudioFormat wav;
        std::unique_ptr<juce::AudioFormatReader> reader (wav.createReaderFor (new juce::FileInputStream (file), true));
        if (reader == nullptr)
            return "Could not read the rendered audio.";
        if (reader->lengthInSamples <= length)
            return {};
        shorter.deleteFile();
        std::unique_ptr<juce::OutputStream> stream = std::make_unique<juce::FileOutputStream> (shorter);
        using SampleFormat = juce::AudioFormatWriterOptions::SampleFormat;
        auto writer = wav.createWriterFor (stream, juce::AudioFormatWriterOptions()
                                                       .withSampleRate (reader->sampleRate)
                                                       .withNumChannels ((int)reader->numChannels)
                                                       .withBitsPerSample ((int)reader->bitsPerSample)
                                                       .withSampleFormat (reader->usesFloatingPointData
                                                                              ? SampleFormat::floatingPoint
                                                                              : SampleFormat::integral));
        if (writer == nullptr || ! writer->writeFromAudioReader (*reader, 0, length))
        {
            writer = nullptr;
            shorter.deleteFile();
            return "Could not write " + file.getFileName() + ".";
        }
    }
    if (! shorter.moveFileTo (file))
    {
        shorter.deleteFile();
        return "Could not write " + file.getFileName() + ".";
    }
    return {};
}
} // namespace

juce::String ExportJob::trimTail (Step& step)
{
    // The mix (when this render makes one) and the stems end together: when the last of them falls silent
    // (-80 dBFS, below 16-bit dither's noise), a moment after, and never before the shortest tail.
    std::vector<juce::File> files;
    if (step.file != juce::File())
        files.push_back (step.renderTo);
    for (auto& stem : step.stems)
        files.push_back (stem.wav);

    constexpr float threshold = 1.0e-4f;
    const auto pad = (juce::int64)(0.1 * settings.sampleRate);
    juce::int64 keep = std::max (step.shortestSamples, firstStepSamples), longest = 0;
    juce::WavAudioFormat wav;
    for (auto& file : files)
    {
        std::unique_ptr<juce::AudioFormatReader> reader (wav.createReaderFor (new juce::FileInputStream (file), true));
        if (reader == nullptr)
            return "Could not read the rendered audio.";
        longest = std::max (longest, reader->lengthInSamples);
        keep = std::max (keep, findSoundEnd (*reader, threshold) + pad);
    }
    keep = std::min (keep, longest);
    if (firstStepSamples == 0)
        firstStepSamples = keep;

    for (auto& file : files)
        if (const auto error = shortenWav (file, keep); error.isNotEmpty())
            return error;
    return {};
}

namespace
{
/** Rewrites a WAV as its first `length` samples with everything after them mixed in from the start again (as
    often as it takes, when more follows than `length`). */
juce::String wrapWav (const juce::File& file, juce::int64 length, float* peak = nullptr)
{
    const auto wrapped = file.getSiblingFile ("." + file.getFileName() + ".part");
    {
        juce::WavAudioFormat wav;
        std::unique_ptr<juce::AudioFormatReader> reader (wav.createReaderFor (new juce::FileInputStream (file), true));
        if (reader == nullptr)
            return "Could not read the rendered audio.";
        if (length <= 0 || reader->lengthInSamples <= length)
            return {};
        const auto channels = (int)reader->numChannels;
        constexpr int block = 65536;
        juce::AudioBuffer<float> buffer (channels, block);

        // What follows the song, folded onto as much of its start as it covers.
        const auto after = reader->lengthInSamples - length;
        juce::AudioBuffer<float> tail (channels, (int)std::min<juce::int64> (after, length));
        tail.clear();
        for (juce::int64 done = 0; done < after;)
        {
            const auto count = (int)std::min<juce::int64> (block, after - done);
            reader->read (&buffer, 0, count, length + done, true, true);
            for (int i = 0; i < count;)
            {
                const auto at = (int)((done + i) % length);
                const auto run = std::min (count - i, tail.getNumSamples() - at);
                for (int c = 0; c < channels; ++c)
                    tail.addFrom (c, at, buffer, c, i, run);
                i += run;
            }
            done += count;
        }

        wrapped.deleteFile();
        std::unique_ptr<juce::OutputStream> stream = std::make_unique<juce::FileOutputStream> (wrapped);
        using SampleFormat = juce::AudioFormatWriterOptions::SampleFormat;
        auto writer = wav.createWriterFor (stream, juce::AudioFormatWriterOptions()
                                                       .withSampleRate (reader->sampleRate)
                                                       .withNumChannels (channels)
                                                       .withBitsPerSample ((int)reader->bitsPerSample)
                                                       .withSampleFormat (reader->usesFloatingPointData
                                                                              ? SampleFormat::floatingPoint
                                                                              : SampleFormat::integral));
        bool ok = writer != nullptr;
        for (juce::int64 done = 0; ok && done < length;)
        {
            const auto count = (int)std::min<juce::int64> (block, length - done);
            reader->read (&buffer, 0, count, done, true, true);
            if (done < tail.getNumSamples())
            {
                const auto run = (int)std::min<juce::int64> (count, tail.getNumSamples() - done);
                for (int c = 0; c < channels; ++c)
                    buffer.addFrom (c, 0, tail, c, (int)done, run);
                if (peak != nullptr) // the loudest sample where the two meet
                    *peak = std::max (*peak, buffer.getMagnitude (0, run));
            }
            ok = writer->writeFromAudioSampleBuffer (buffer, 0, count);
            done += count;
        }
        writer = nullptr;
        if (! ok)
        {
            wrapped.deleteFile();
            return "Could not write " + file.getFileName() + ".";
        }
    }
    if (! wrapped.moveFileTo (file))
    {
        wrapped.deleteFile();
        return "Could not write " + file.getFileName() + ".";
    }
    return {};
}
} // namespace

juce::String ExportJob::wrapTail (Step& step)
{
    if (step.file != juce::File())
    {
        float peak = 0.0f;
        if (const auto error = wrapWav (step.renderTo, step.songSamples, &peak); error.isNotEmpty())
            return error;
        loopPeak.store (peak);
    }
    for (auto& stem : step.stems)
        if (const auto error = wrapWav (stem.wav, step.songSamples); error.isNotEmpty())
            return error;
    return {};
}

void ExportJob::deleteScratchFiles (Step& step)
{
    for (auto& stem : step.stems)
    {
        stem.capture = nullptr; // closes its file, if the render did not
        if (stem.wav != juce::File() && stem.wav != stem.file)
            stem.wav.deleteFile();
    }
    if (step.renderTo != juce::File() && step.renderTo != step.file)
        step.renderTo.deleteFile();
}

namespace
{
/** "Crash Test on 1 Tone": the device, and the channel or mixer insert it is on. */
juce::String describeDevice (const model::Project& project, model::DeviceId id)
{
    for (auto& channel : project.channels)
        if (channel.instrument && channel.instrument->id == id)
            return model::getDeviceDisplayName (*channel.instrument) + " on " + channel.name;
    auto search = [id] (const model::Insert& insert, const juce::String& where) -> juce::String
    {
        for (auto& slot : insert.effects)
            if (slot.device.id == id)
                return model::getDeviceDisplayName (slot.device) + " on " + where;
        return {};
    };
    if (auto found = search (project.mixer.master, "the Master"); found.isNotEmpty())
        return found;
    for (size_t i = 0; i < project.mixer.inserts.size(); ++i)
        if (auto found = search (project.mixer.inserts[i],
                                 "insert " + juce::String ((int)i + 1) + " " + project.mixer.inserts[i].name);
            found.isNotEmpty())
            return found;
    return {};
}
} // namespace

void ExportJob::stepFinished (const juce::String& error)
{
    // A plugin in its own process that crashed or stopped answering during the render was passed by: the file is
    // made without its sound, and the result says which (not a plain success).
    if (adapter != nullptr)
    {
        for (auto id : adapter->getStoppedDevices())
            if (const auto what = describeDevice (steps[current].project, id); what.isNotEmpty())
                leftOut.addIfNotAlreadyThere (what);
        // One that did not answer while it loaded for this render was left out the same way.
        for (auto id : adapter->getMissingDevices())
            if (devices.wasLeftOut (id))
                if (const auto what = describeDevice (steps[current].project, id); what.isNotEmpty())
                    notLoaded.addIfNotAlreadyThere (what);
    }

    handle.reset();
    adapter.reset();
    edit.reset();
    deleteScratchFiles (steps[current]);

    if (cancelRequested)
        return finish ({ false, true, "Export cancelled.", {}, {} });
    if (error.isNotEmpty())
        return finish ({ false, false, error, {}, {} });

    if (++current < steps.size())
        return renderStep();

    juce::String warning;
    // A loop whose ring-out, mixed into a start that is loud already, goes over full scale: clipped in every
    // format but 32-bit float.
    if (const auto over = juce::Decibels::gainToDecibels (loopPeak.load());
        over > 0.05f && settings.format != ExportSettings::Format::wav32Float)
        warning = "Exported, but the loop's start is " + juce::String (over, 1) +
                  " dB over full scale where the ring-out is mixed into it, and is clipped there. Lower the "
                  "Master by that much and export again, or export as WAV 32-bit float.";
    if (! leftOut.isEmpty())
        warning = "Exported, but " + leftOut.joinIntoString (" and ") +
                  (leftOut.size() == 1 ? " crashed during the export and is missing from the file. Reload it"
                                       : " crashed during the export and are missing from the file. Reload them") +
                  " and export again." + (warning.isEmpty() ? juce::String() : " " + warning);
    if (! notLoaded.isEmpty())
        warning = "Exported, but " + notLoaded.joinIntoString (" and ") +
                  (notLoaded.size() == 1 ? " did not answer while it loaded and is missing from the file. Reload it"
                                         : " did not answer while they loaded and are missing from the file. "
                                           "Reload them") +
                  " and export again." + (warning.isEmpty() ? juce::String() : " " + warning);
    finish ({ true, false, {}, plannedFiles, warning });
}

void ExportJob::finish (const Result& result)
{
    running = false;
    handle.reset();
    adapter.reset();
    edit.reset();
    singleThreaded.reset();

    // A failed or cancelled export leaves no half-written files behind.
    if (! result.ok)
        for (size_t i = 0; i <= current && i < steps.size(); ++i)
        {
            deleteScratchFiles (steps[i]);
            steps[i].file.deleteFile();
            for (auto& stem : steps[i].stems)
                stem.file.deleteFile();
        }

    noteEnd ("Export", plannedFiles.empty() ? juce::File() : plannedFiles.front(), result, startedMs);
    if (onFinished)
        onFinished (result);
}

void ExportJob::noteStart (const juce::String& what, const juce::File& file, const ExportSettings& s)
{
    core::Logs::info (
        "export", what + ": " + file.getFullPathName() + " (" + ExportSettings::extensionFor (s.format).substring (1) +
                      (s.format == ExportSettings::Format::wav16        ? " 16-bit"
                       : s.format == ExportSettings::Format::wav24      ? " 24-bit"
                       : s.format == ExportSettings::Format::wav32Float ? " 32-bit float"
                       : s.format == ExportSettings::Format::mp3        ? " " + juce::String (s.mp3Kbps) + " kbit/s"
                                                                        : juce::String()) +
                      ", " + juce::String (s.sampleRate / 1000.0, 1) + " kHz" + (s.pattern ? ", one pattern" : "") +
                      ")");
}

void ExportJob::noteEnd (const juce::String& what, const juce::File& file, const Result& r, double startedMs)
{
    const auto took = juce::String ((juce::Time::getMillisecondCounterHiRes() - startedMs) / 1000.0, 1) + " s";
    if (r.ok && r.warning.isNotEmpty())
        core::Logs::warning ("export", what + " done in " + took + ", with a problem: " + r.warning);
    else if (r.ok)
        core::Logs::info ("export", what + " done: " + juce::String ((int)r.files.size()) +
                                        (r.files.size() == 1 ? " file" : " files") + " in " + took);
    else if (r.cancelled)
        core::Logs::info ("export", what + " stopped after " + took + ": " + r.error);
    else
        core::Logs::warning ("export",
                             what + " failed after " + took + " (" + file.getFullPathName() + "): " + r.error);
}

namespace
{
juce::String encodeAac (const juce::File& wavFile, const juce::File& m4aFile, const ProjectSettings& song)
{
    juce::StringArray args { "ffmpeg", "-nostdin", "-loglevel", "error", "-y", "-i", wavFile.getFullPathName(),
                             "-c:a",   "aac",      "-b:a",      "256k" };
    if (song.title.isNotEmpty())
        args.addArray ({ "-metadata", "title=" + song.title });
    if (song.author.isNotEmpty())
        args.addArray ({ "-metadata", "artist=" + song.author });
    args.add (m4aFile.getFullPathName());

    core::ChildProcess ffmpeg;
    if (! ffmpeg.start (args, core::ChildProcess::wantStdErr))
        return "Could not run the AAC encoder: install the 'ffmpeg' package.";

    const auto output = ffmpeg.readAllProcessOutput();
    if (ffmpeg.getExitCode() != 0 || ! m4aFile.existsAsFile())
        return "The AAC encoder failed: " + output.trim();
    return {};
}

juce::String encodeMp3 (const juce::File& wavFile, const juce::File& mp3File, int kbps, const ProjectSettings& song)
{
    juce::StringArray args { "lame", "--quiet", "-b", juce::String (kbps), "--cbr", "-q", "2" };
    if (song.title.isNotEmpty())
        args.addArray ({ "--tt", song.title });
    if (song.author.isNotEmpty())
        args.addArray ({ "--ta", song.author });
    args.addArray ({ wavFile.getFullPathName(), mp3File.getFullPathName() });

    core::ChildProcess lame;
    if (! lame.start (args, core::ChildProcess::wantStdErr))
        return "Could not run the MP3 encoder: install the 'lame' package.";

    const auto output = lame.readAllProcessOutput();
    if (lame.getExitCode() != 0 || ! mp3File.existsAsFile())
        return "The MP3 encoder failed: " + output.trim();
    return {};
}
} // namespace

juce::String ExportJob::encodeFile (const juce::File& wav, const juce::File& target, const ExportSettings& settings,
                                    const ProjectSettings& song)
{
    // The encoders write through a FileOutputStream, which appends to a file that is there: a render over an
    // earlier one became the old song followed by the new.
    if (target.existsAsFile() && ! target.deleteFile())
        return "Could not replace " + target.getFullPathName() + ".";
    std::unordered_map<juce::String, juce::String> metadata;
    using F = ExportSettings::Format;
    switch (settings.format)
    {
    case F::mp3:
        return encodeMp3 (wav, target, settings.mp3Kbps, song);
    case F::aac:
        return encodeAac (wav, target, song);
    case F::flac:
    {
        juce::FlacAudioFormat flac;
        return encodeWithJuce (flac, wav, target, 24, 0, metadata);
    }
    case F::opus:
    {
        // The title and author, as the MP3 and AAC exports have them.
        metadata[juce::OpusAudioFormat::id3title] = song.title;
        metadata[juce::OpusAudioFormat::id3artist] = song.author;
        juce::OpusAudioFormat opus;
        const auto quality = opus.getQualityOptions().indexOf ("160 kbps");
        return encodeWithJuce (opus, wav, target, 32, juce::jmax (0, quality), metadata);
    }
    case F::wav16:
    case F::wav24:
    case F::wav32Float:
        break;
    }
    return {};
}

bool ExportJob::isEncodedFormat (ExportSettings::Format f) { return isEncoded (f); }

//==============================================================================
std::vector<InsertId> ExportJob::getStemInserts (const Project& p)
{
    // Those with a channel playing into them, through outputs or sends, or into what feeds their sidechains.
    std::vector<InsertId> result;
    for (auto& insert : p.mixer.inserts)
    {
        auto feeds = insertsReaching (p, { insert.id });
        const auto keyers = sidechainFeedsOf (p, feeds);
        feeds.insert (keyers.begin(), keyers.end());
        if (std::any_of (p.channels.begin(), p.channels.end(),
                         [&] (auto& c) { return ! c.muted && feeds.contains (c.targetInsert); }))
            result.push_back (insert.id);
    }
    return result;
}

std::set<InsertId> ExportJob::getSilentStems (const Project& p)
{
    std::set<InsertId> silent;
    for (auto& insert : p.mixer.inserts)
    {
        // Follow where it plays into, as Tracktion does ("muted because the destination is muted").
        std::set<InsertId> seen;
        for (const auto* i = &insert; i != nullptr && seen.insert (i->id).second;
             i = i->output == masterInsertId ? nullptr : p.findInsert (i->output))
            if (i->muted)
            {
                silent.insert (insert.id);
                break;
            }
    }
    return silent;
}

juce::String ExportJob::findProblem (const Project& project, const ExportSettings& options)
{
    if (options.pattern)
    {
        const auto* pattern = project.findPattern (*options.pattern);
        return pattern == nullptr || pattern->length <= 0 ? "That pattern does not exist or is empty." : juce::String();
    }
    return getSongEnd (project) <= 0
               ? "The playlist is empty: place a pattern or an audio clip in it, or export a pattern."
               : juce::String();
}

Ticks ExportJob::getSongEnd (const Project& p)
{
    Ticks end = 0;
    for (auto& clip : p.playlist.clips)
        // Clips that make sound; automation alone does not lengthen the song.
        if (! clip.muted && ! std::holds_alternative<AutomationClip> (clip.content))
            end = std::max (end, clip.start + clip.length);
    return end;
}

std::optional<ExportSettings::Ending> ExportSettings::endingNamed (const juce::String& name)
{
    if (name == "ringOut")
        return Ending::ringOut;
    if (name == "cut")
        return Ending::cut;
    if (name == "loop")
        return Ending::loop;
    return std::nullopt;
}

juce::String ExportSettings::extensionFor (Format f)
{
    switch (f)
    {
    case Format::mp3:
        return ".mp3";
    case Format::flac:
        return ".flac";
    case Format::opus:
        return ".opus";
    case Format::aac:
        return ".m4a";
    case Format::wav16:
    case Format::wav24:
    case Format::wav32Float:
        break;
    }
    return ".wav";
}

bool ExportJob::isAacAvailable()
{
    core::ChildProcess ffmpeg;
    return ffmpeg.start (juce::StringArray { "ffmpeg", "-hide_banner", "-encoders" }) &&
           ffmpeg.readAllProcessOutput().contains (" aac ") && ffmpeg.getExitCode() == 0;
}

bool ExportJob::isMp3Available()
{
    core::ChildProcess lame;
    return lame.start (juce::StringArray { "lame", "--version" }, 0) && lame.waitForProcessToFinish (5000) &&
           lame.getExitCode() == 0;
}

} // namespace spinus::engine
