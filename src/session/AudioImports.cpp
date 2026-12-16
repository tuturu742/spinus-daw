#include "AudioImports.h"
#include "Session.h"
#include "dsp/sampler/SampleStorage.h"
#include "dsp/sampler/SamplerProcessor.h"

namespace spinus
{
namespace
{
juce::Result prepareSample (AudioImports::Item& item, double threshold)
{
    const auto& file = item.source;
    if (! project::isImportableAudio (file))
        return juce::Result::fail ("Unsupported audio file " + file.getFileName());
    if (threshold > 0.0)
    {
        std::unique_ptr<juce::AudioFormatReader> reader (dsp::getAudioFormats().createReaderFor (file));
        if (reader == nullptr || reader->sampleRate <= 0.0 ||
            (double)reader->lengthInSamples / reader->sampleRate > threshold)
        {
            item.sendToTracks = true;
            return juce::Result::ok();
        }
    }

    auto source = file;
    if (! file.hasFileExtension (project::ownAudioFormats))
        if (auto result = project::makePlayable (file, project::getDecodedAudioFolder(), source); result.failed())
            return result;
    dsp::SampleZone zone;
    if (auto result = dsp::readAudioFile (source, zone, dsp::SamplerProcessor::maxSampleSeconds); result.failed())
        return result;
    if (auto note = dsp::noteFromFileName (zone.name))
        zone.rootNote = *note;
    item.sample = std::move (zone);
    return juce::Result::ok();
}
} // namespace

AudioImports::~AudioImports()
{
    lifetime.reset();
    worker.removeAllJobs (true, -1);
}

void AudioImports::clips (const juce::StringArray& files, Callback callback, std::function<bool()> valid)
{
    add (files, {}, std::move (callback), std::move (valid));
}

void AudioImports::samples (const juce::StringArray& files, double threshold, Callback callback)
{
    add (files, threshold, std::move (callback));
}

void AudioImports::add (const juce::StringArray& files, std::optional<double> threshold, Callback callback,
                        std::function<bool()> valid)
{
    if (files.isEmpty())
        return;
    requests.push_back ({ files, session.getProjectFolder(), session.getProjectLoadCount(), 0, threshold,
                          std::move (callback), std::move (valid) });
    if (requests.size() == 1)
        start();
}

bool AudioImports::current() const
{
    const auto& request = requests.front();
    return request.load == session.getProjectLoadCount() && request.folder == session.getProjectFolder() &&
           (! request.valid || request.valid());
}

void AudioImports::start()
{
    const auto& request = requests.front();
    auto item = std::make_shared<Item>();
    item->source = juce::File (request.files[request.index]);
    auto pending = std::make_shared<project::PendingAudio>();
    auto done = [this, guard = std::weak_ptr<int> (lifetime), item, pending]
    {
        if (! guard.expired())
            complete (*item, *pending);
    };
    if (! current())
    {
        juce::MessageManager::callAsync (std::move (done));
        return;
    }
    worker.addJob (
        [item, pending, folder = request.folder, threshold = request.threshold, done = std::move (done)]() mutable
        {
            const auto result = threshold ? prepareSample (*item, *threshold) : pending->prepare (item->source, folder);
            item->error = result.getErrorMessage();
            juce::MessageManager::callAsync (std::move (done));
        });
}

void AudioImports::complete (Item& item, project::PendingAudio& pending)
{
    auto& request = requests.front();
    item.cancelled = ! current();
    if (item.cancelled)
        item.error = "Import stopped because the destination changed.";
    else if (! request.threshold && item.error.isEmpty())
    {
        item.error = pending.finish (item.path).getErrorMessage();
        item.seconds = pending.seconds;
    }
    const bool last = item.cancelled || ++request.index == request.files.size();
    request.callback (item, last);
    if (last)
        requests.pop_front();
    if (! requests.empty())
        start();
}
} // namespace spinus
