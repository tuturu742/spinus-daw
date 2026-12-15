#include "CheckpointAudio.h"

namespace spinus
{

namespace
{
std::optional<project::Checkpoint> withId (const std::vector<project::Checkpoint>& all, const juce::String& id)
{
    for (auto& c : all)
        if (c.getId() == id)
            return c;
    return std::nullopt;
}
} // namespace

CheckpointAudio::CheckpointAudio (ProjectDocument& d) : document (d), projectFolder (d.getFolder())
{
    document.addChangeListener (this);
}

CheckpointAudio::~CheckpointAudio()
{
    *alive = false;
    document.removeChangeListener (this);
    stopTimer();
    job = nullptr;
    if (rendering != juce::File())
        rendering.deleteFile();
    player().stop();
    forgetSounds();
}

engine::MixPlayer& CheckpointAudio::player() const { return document.getSession().getSamplePreview().getMixPlayer(); }

double CheckpointAudio::rate() const { return document.getSession().getSamplePreview().getSampleRate(); }

juce::File CheckpointAudio::fileOf (const project::Checkpoint& c) { return c.folder.getChildFile ("mix.flac"); }

void CheckpointAudio::forgetSounds()
{
    for (int i = 0; i < engine::MixPlayer::numSlots; ++i)
    {
        player().setSound (i, nullptr);
        slotIds[(size_t)i].clear();
    }
}

//==============================================================================
void CheckpointAudio::render (const project::Checkpoint& checkpoint, Done done)
{
    if (isRendered (checkpoint))
    {
        if (done)
            done ({});
        return;
    }
    for (auto& w : queue)
        if (w.checkpoint == checkpoint)
        {
            if (done)
                w.done.push_back (std::move (done));
            return;
        }
    queue.push_back ({ checkpoint, {} });
    if (done)
        queue.back().done.push_back (std::move (done));
    if (queue.size() == 1)
        startNextRender();
    sendChangeMessage();
}

void CheckpointAudio::startNextRender()
{
    while (job == nullptr && ! queue.empty())
    {
        const auto checkpoint = queue.front().checkpoint;
        auto failed = [this] (const juce::String& error)
        {
            auto done = std::move (queue.front().done);
            problem = "Could not render " + queue.front().checkpoint.name + ": " + error;
            queue.erase (queue.begin());
            for (auto& d : done)
                d (error);
        };

        project::ProjectData data;
        if (auto r = ProjectDocument::loadCheckpoint (checkpoint, data); r.failed())
        {
            failed (r.getErrorMessage());
            continue;
        }
        engine::ExportSettings settings;
        settings.format = engine::ExportSettings::Format::flac;
        settings.sampleRate = juce::roundToInt (data.project.settings.sampleRate) == 44100 ? 44100.0 : 48000.0;
        settings.maxTailSeconds = engine::ExportSettings::ringOutSeconds; // as an export: reverbs ring out
        if (const auto why = engine::ExportJob::findProblem (data.project, settings); why.isNotEmpty())
        {
            failed (why);
            continue;
        }
        // Rendered beside where it goes, and moved there when whole: a file there is always a whole song.
        job = document.getSession().createExportJobFor (
            data, checkpoint.folder.getChildFile ("mix-rendering.flac"), settings,
            [this, stillAlive = alive] (const engine::ExportJob::Result& result)
            {
                // Not handled (and the job not freed) here, inside its own callback: a moment later.
                juce::MessageManager::callAsync (
                    [this, stillAlive, result]
                    {
                        if (*stillAlive)
                            renderFinished (result);
                    });
            });
        rendering = job->getPlannedFiles().front();
        rendering.deleteFile();
        job->start();
        startTimerHz (10);
    }
}

void CheckpointAudio::renderFinished (const engine::ExportJob::Result& result)
{
    job = nullptr;
    if (queue.empty()) // cancelled meanwhile
        return;
    const auto checkpoint = queue.front().checkpoint;
    auto done = std::move (queue.front().done);
    queue.erase (queue.begin());

    juce::String error;
    if (! result.ok)
        error = result.cancelled ? juce::String ("cancelled") : result.error;
    else if (const auto file = fileOf (checkpoint); ! (file.deleteFile() && rendering.moveFileTo (file)))
        error = "Spinus could not write " + file.getFullPathName();
    rendering.deleteFile();
    rendering = juce::File();

    if (error.isNotEmpty() && ! result.cancelled)
        problem = "Could not render " + checkpoint.name + ": " + error;
    else if (result.ok && result.warning.isNotEmpty())
        problem = checkpoint.name + ": " + result.warning; // made, but not as it should sound
    for (auto& d : done)
        d (error);
    if (wanted == checkpoint.getId())
    {
        wanted.clear();
        if (error.isEmpty())
            playRendered (checkpoint);
    }
    startNextRender();
    sendChangeMessage();
}

std::optional<project::Checkpoint> CheckpointAudio::getRendering() const
{
    return job != nullptr && ! queue.empty() ? std::optional<project::Checkpoint> (queue.front().checkpoint)
                                             : std::nullopt;
}

float CheckpointAudio::getRenderProgress() const { return job != nullptr ? job->getProgress() : 0.0f; }

bool CheckpointAudio::isWaitingFor (const project::Checkpoint& checkpoint) const
{
    return std::any_of (queue.begin(), queue.end(), [&] (auto& w) { return w.checkpoint == checkpoint; });
}

void CheckpointAudio::cancelRenders()
{
    job = nullptr;
    if (rendering != juce::File())
        rendering.deleteFile();
    rendering = juce::File();
    auto waiting = std::move (queue);
    queue.clear();
    for (auto& w : waiting)
    {
        if (wanted == w.checkpoint.getId())
            wanted.clear();
        for (auto& d : w.done)
            d ("cancelled");
    }
    sendChangeMessage();
}

//==============================================================================
std::shared_ptr<const juce::AudioBuffer<float>> CheckpointAudio::read (const juce::File& file, double rate)
{
    juce::AudioFormatManager formats;
    formats.registerBasicFormats();
    std::unique_ptr<juce::AudioFormatReader> reader (formats.createReaderFor (file));
    if (reader == nullptr || reader->sampleRate <= 0.0 || reader->lengthInSamples <= 0 || rate <= 0.0 ||
        reader->lengthInSamples > std::numeric_limits<int>::max() / 4)
        return nullptr;

    const auto length = (int)reader->lengthInSamples;
    juce::AudioBuffer<float> source ((int)juce::jlimit (1u, 2u, reader->numChannels), length);
    reader->read (&source, 0, length, 0, true, source.getNumChannels() > 1);

    const auto ratio = reader->sampleRate / rate;
    const auto outLength = juce::jmax (1, (int)((double)length / ratio));
    auto sound = std::make_shared<juce::AudioBuffer<float>> (2, outLength);
    sound->clear();
    for (int ch = 0; ch < 2; ++ch)
    {
        const auto* in = source.getReadPointer (juce::jmin (ch, source.getNumChannels() - 1));
        auto* out = sound->getWritePointer (ch);
        if (juce::approximatelyEqual (ratio, 1.0))
            juce::FloatVectorOperations::copy (out, in, juce::jmin (length, outLength));
        else
        {
            juce::LagrangeInterpolator interpolator;
            interpolator.process (ratio, in, out, outLength, length, 0);
        }
    }
    return sound;
}

void CheckpointAudio::playRendered (const project::Checkpoint& checkpoint)
{
    if (! juce::approximatelyEqual (loadedRate, rate())) // the sound card's rate changed: read them again
        forgetSounds();
    loadedRate = rate();

    const auto id = checkpoint.getId();
    int slot = -1;
    for (int i = 0; i < engine::MixPlayer::numSlots; ++i)
        if (slotIds[(size_t)i] == id)
            slot = i;
    if (slot < 0)
    {
        // An empty slot, else the one not heard last (the other side of the comparison stays).
        for (int i = engine::MixPlayer::numSlots; --i >= 0;)
            if (slotIds[(size_t)i].isEmpty())
                slot = i;
        if (slot < 0)
            slot = player().getSlot() == 0 ? 1 : 0;
        auto sound = read (fileOf (checkpoint), loadedRate);
        if (sound == nullptr)
        {
            problem = "Could not read the sound of " + checkpoint.name + ".";
            fileOf (checkpoint).deleteFile(); // rendered again next time
            sendChangeMessage();
            return;
        }
        player().setSound (slot, std::move (sound));
        slotIds[(size_t)slot] = id;
    }
    document.getSession().stop();
    player().play (slot);
    sounding = id;
    wasPlaying = true;
    startTimerHz (10);
    sendChangeMessage();
}

void CheckpointAudio::listen (const project::Checkpoint& checkpoint)
{
    problem.clear();
    wanted.clear();
    if (isRendered (checkpoint))
        playRendered (checkpoint);
    else
    {
        wanted = checkpoint.getId();
        render (checkpoint); // plays when it is there (renderFinished)
    }
    sendChangeMessage();
}

void CheckpointAudio::stop()
{
    wanted.clear();
    sounding.clear();
    player().stop();
    wasPlaying = false;
    sendChangeMessage();
}

void CheckpointAudio::stopWaiting()
{
    wanted.clear();
    sendChangeMessage();
}

std::optional<project::Checkpoint> CheckpointAudio::getListening() const
{
    return sounding.isEmpty() || ! player().isPlaying() ? std::nullopt : withId (document.getCheckpoints(), sounding);
}

std::optional<project::Checkpoint> CheckpointAudio::getWaiting() const
{
    return wanted.isEmpty() ? std::nullopt : withId (document.getCheckpoints(), wanted);
}

double CheckpointAudio::getPositionSeconds() const
{
    return loadedRate > 0.0 ? (double)player().getPosition() / loadedRate : 0.0;
}

double CheckpointAudio::getLengthSeconds() const
{
    // Of the one that sounds, or sounded last.
    const auto sound = player().getSound (player().getSlot());
    return sound != nullptr && loadedRate > 0.0 ? (double)sound->getNumSamples() / loadedRate : 0.0;
}

void CheckpointAudio::setPositionSeconds (double seconds)
{
    if (loadedRate > 0.0)
        player().setPosition ((juce::int64)(juce::jmax (0.0, seconds) * loadedRate));
}

juce::String CheckpointAudio::getStatus() const
{
    if (const auto r = getRendering())
        return "Rendering " + r->name + ": " + juce::String (juce::roundToInt (getRenderProgress() * 100.0f)) + "%" +
               (queue.size() > 1 ? " (" + juce::String ((int)queue.size() - 1) + " more waiting)" : juce::String());
    return problem;
}

//==============================================================================
void CheckpointAudio::timerCallback()
{
    const bool playing = player().isPlaying();
    // The song started: one at a time.
    if (playing && document.getSession().isPlaying())
        return stop();
    if (wasPlaying && ! playing) // it reached its end
    {
        wasPlaying = false;
        sounding.clear();
        sendChangeMessage();
    }
    if (job != nullptr)
        sendChangeMessage(); // the progress
    else if (! playing)
        stopTimer();
}

void CheckpointAudio::changeListenerCallback (juce::ChangeBroadcaster*)
{
    // Another project (or Save As to a new folder): cached sounds and queued renders belong to the old folder.
    const bool switchedProject = document.getFolder() != projectFolder;
    if (switchedProject)
        projectFolder = document.getFolder();

    // Checkpoints removed (or another project opened): their sounds and renders go.
    const auto all = switchedProject ? std::vector<project::Checkpoint> {} : document.getCheckpoints();
    for (int i = 0; i < engine::MixPlayer::numSlots; ++i)
        if (slotIds[(size_t)i].isNotEmpty() && ! withId (all, slotIds[(size_t)i]))
        {
            if (sounding == slotIds[(size_t)i])
            {
                player().stop();
                sounding.clear();
                wasPlaying = false;
                sendChangeMessage();
            }
            player().setSound (i, nullptr);
            slotIds[(size_t)i].clear();
        }
    if (wanted.isNotEmpty() && ! withId (all, wanted))
        wanted.clear();

    // Renders of checkpoints that are gone: the one running stops, those waiting leave the queue.
    std::vector<Done> gone;
    for (size_t i = queue.size(); i-- > 0;)
        if (! withId (all, queue[i].checkpoint.getId()))
        {
            if (i == 0 && job != nullptr)
            {
                job = nullptr;
                rendering.deleteFile();
                rendering = juce::File();
            }
            for (auto& d : queue[i].done)
                gone.push_back (std::move (d));
            queue.erase (queue.begin() + (std::ptrdiff_t)i);
        }
    for (auto& d : gone)
        d ("cancelled");
    if (! gone.empty() || (job == nullptr && ! queue.empty()))
    {
        startNextRender();
        sendChangeMessage();
    }
}

} // namespace spinus
