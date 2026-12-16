#pragma once

#include "dsp/sampler/SampleSet.h"
#include "project/AudioImport.h"

#include <deque>

namespace spinus
{
class Session;

/** One queue per session. A worker prepares one file at a time. Only the message thread
    publishes files and calls the destination, in drop order. */
class AudioImports
{
public:
    explicit AudioImports (Session& s) : session (s) {}
    ~AudioImports();

    struct Item
    {
        juce::File source;
        juce::String path, error;
        double seconds = 0.0;
        std::optional<dsp::SampleZone> sample;
        bool sendToTracks = false, cancelled = false;
    };

    using Callback = std::function<void (const Item&, bool last)>;
    void clips (const juce::StringArray&, Callback, std::function<bool()> valid = {});
    /** Above the threshold, send the file to Audio tracks. A zero threshold forces Sampler. */
    void samples (const juce::StringArray&, double threshold, Callback);
    bool busy() const noexcept { return ! requests.empty(); }

private:
    struct Request
    {
        juce::StringArray files;
        juce::File folder;
        int load, index;
        std::optional<double> threshold;
        Callback callback;
        std::function<bool()> valid;
    };
    void add (const juce::StringArray&, std::optional<double>, Callback, std::function<bool()> valid = {});
    void start();
    void complete (Item&, project::PendingAudio&);
    bool current() const;

    Session& session;
    std::deque<Request> requests;
    juce::ThreadPool worker { 1 };
    std::shared_ptr<int> lifetime = std::make_shared<int>();
};
} // namespace spinus
