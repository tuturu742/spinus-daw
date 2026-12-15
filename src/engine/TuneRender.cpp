#include "TuneRender.h"

#include <juce_audio_formats/juce_audio_formats.h>
#include <rubberband/RubberBandStretcher.h>

namespace spinus::engine
{

namespace
{
constexpr double slowWindowSeconds = 0.2; // averaging over a vibrato cycle or so
constexpr double edgeSeconds = 0.015;
constexpr int blockSize = 256;
constexpr double lentSeconds = 0.02; // lent from each side to a gap between touching notes
constexpr double fastest = 8.0;      // the time ratio's limits, where a gap has too little sound to fill it

float midiOf (float hz) { return 69.0f + 12.0f * std::log2 (hz / 440.0f); }
} // namespace

PitchTrack PitchTrack::fromJson (const juce::var& track)
{
    PitchTrack result;
    const auto* times = track["times"].getArray();
    if (times != nullptr && times->size() > 1)
    {
        const auto step = (double)times->getReference (1) - (double)times->getReference (0);
        if (std::isfinite (step) && step > 0.0)
            result.frameSeconds = step;
    }
    if (auto* hz = track["hz"].getArray())
        for (auto& v : *hz)
            result.hz.push_back ((float)(double)v);
    return result;
}

std::optional<float> PitchTrack::pitchAt (double seconds) const
{
    if (! std::isfinite (frameSeconds) || frameSeconds <= 0.0)
        return std::nullopt;
    const auto frame = seconds / frameSeconds;
    const auto i = (int)std::floor (frame);
    if (i < 0 || i + 1 >= (int)hz.size())
        return std::nullopt;
    const auto a = hz[(size_t)i], b = hz[(size_t)i + 1];
    if (a <= 0.0f && b <= 0.0f)
        return std::nullopt;
    if (a <= 0.0f || b <= 0.0f)
        return midiOf (a > 0.0f ? a : b);
    const auto t = (float)(frame - i);
    return midiOf (a) + t * (midiOf (b) - midiOf (a));
}

//==============================================================================
TimeMap TimeMap::of (const std::vector<model::TuneNote>& notes, double seconds)
{
    if (std::none_of (notes.begin(), notes.end(), [] (auto& n) { return n.isMovedInTime(); }))
        return {};

    std::vector<std::pair<double, double>> raw { { 0.0, 0.0 } };
    for (size_t i = 0; i < notes.size(); ++i)
    {
        const auto& n = notes[i];
        const auto length = n.end - n.start;
        // Lend some of the note's edges to a gap too short to stretch (touching notes, or the file's ends).
        const auto previousEnd = i > 0 ? notes[i - 1].end : 0.0;
        const auto nextStart = i + 1 < notes.size() ? notes[i + 1].start : seconds;
        const auto lendStart = juce::jlimit (0.0, length * 0.25, lentSeconds - (n.start - previousEnd));
        const auto lendEnd = juce::jlimit (0.0, length * 0.25, lentSeconds - (nextStart - n.end));
        raw.emplace_back (n.start + lendStart, n.outputStart() + lendStart * n.stretch);
        raw.emplace_back (n.end - lendEnd, n.outputEnd() - lendEnd * n.stretch);
    }
    raw.emplace_back (seconds, seconds);

    // Both increasing and inside the file; of two points at one moment, the later one wins.
    TimeMap map;
    for (auto [source, output] : raw)
    {
        source = juce::jlimit (0.0, seconds, source);
        output = juce::jlimit (0.0, seconds, output);
        while (! map.points.empty() && source <= map.points.back().first + 1.0e-9)
            map.points.pop_back();
        if (! map.points.empty())
            output = juce::jmax (output, map.points.back().second);
        map.points.emplace_back (source, output);
    }
    return map;
}

namespace
{
double interpolate (const std::vector<std::pair<double, double>>& points, double x, bool forward)
{
    auto from = [forward] (const std::pair<double, double>& p) { return forward ? p.first : p.second; };
    auto to = [forward] (const std::pair<double, double>& p) { return forward ? p.second : p.first; };
    if (points.empty() || x <= from (points.front()))
        return x;
    const auto after = std::upper_bound (points.begin(), points.end(), x,
                                         [&] (double value, const auto& p) { return value < from (p); });
    if (after == points.end())
        return x - from (points.back()) + to (points.back());
    const auto& b = *after;
    const auto& a = *std::prev (after);
    const auto span = from (b) - from (a);
    return span > 0.0 ? to (a) + (x - from (a)) / span * (to (b) - to (a)) : to (b);
}
} // namespace

double TimeMap::toOutput (double source) const { return interpolate (points, source, true); }
double TimeMap::toSource (double output) const { return interpolate (points, output, false); }

std::vector<float> TuneRender::corrections (const PitchTrack& track, const std::vector<model::TuneNote>& notes,
                                            double seconds)
{
    const auto step = (std::isfinite (track.frameSeconds) && track.frameSeconds > 0.0) ? track.frameSeconds : 0.01;
    const auto duration = (std::isfinite (seconds) && seconds > 0.0) ? seconds : 0.0;
    std::vector<float> result ((size_t)std::ceil (duration / step) + 1, 0.0f);
    const auto half = juce::jmax (1, (int)std::round (slowWindowSeconds / step / 2.0));

    for (auto& note : notes)
    {
        if (note.isUnchanged())
            continue;

        const auto first = juce::jmax (0, (int)std::floor (note.start / step));
        const auto last = juce::jmin ((int)result.size() - 1, (int)std::ceil (note.end / step));

        // The curve inside the note (the note's centre where there is no pitch), and its slow part.
        std::vector<float> curve;
        for (int f = first; f <= last; ++f)
            curve.push_back (track.pitchAt (f * step).value_or (note.pitch));
        std::vector<float> slow (curve.size());
        for (int i = 0; i < (int)curve.size(); ++i)
        {
            const auto from = juce::jmax (0, i - half), to = juce::jmin ((int)curve.size() - 1, i + half);
            float sum = 0.0f;
            for (int k = from; k <= to; ++k)
                sum += curve[(size_t)k];
            slow[(size_t)i] = sum / (float)(to - from + 1);
        }

        for (int f = first; f <= last; ++f)
        {
            const auto i = (size_t)(f - first);
            const auto t = f * step;
            const auto edge = (float)juce::jlimit (0.0, 1.0, juce::jmin (t - note.start, note.end - t) / edgeSeconds);
            const auto correction = note.shift + (note.drift - 1.0f) * (slow[i] - note.pitch) +
                                    (note.vibrato - 1.0f) * (curve[i] - slow[i]);
            result[(size_t)f] = edge * correction;
        }
    }
    return result;
}

TuneRender::Shaping TuneRender::shaping (const std::vector<model::TuneNote>& notes, double step, double seconds)
{
    const auto safeStep = (std::isfinite (step) && step > 0.0) ? step : 0.01;
    const auto duration = (std::isfinite (seconds) && seconds > 0.0) ? seconds : 0.0;
    const auto frames = (size_t)std::ceil (duration / safeStep) + 1;
    Shaping result { std::vector<float> (frames, 0.0f), std::vector<float> (frames, 0.0f) };
    for (auto& note : notes)
    {
        if (juce::exactlyEqual (note.gainDb, 0.0f) && juce::exactlyEqual (note.formant, 0.0f))
            continue;
        const auto first = juce::jmax (0, (int)std::floor (note.start / safeStep));
        const auto last = juce::jmin ((int)frames - 1, (int)std::ceil (note.end / safeStep));
        for (int f = first; f <= last; ++f)
        {
            const auto t = f * safeStep;
            const auto edge = (float)juce::jlimit (0.0, 1.0, juce::jmin (t - note.start, note.end - t) / edgeSeconds);
            result.gainDb[(size_t)f] = edge * note.gainDb;
            result.formant[(size_t)f] = edge * note.formant;
        }
    }
    return result;
}

juce::Result TuneRender::render (const juce::File& source, const PitchTrack& track,
                                 const std::vector<model::TuneNote>& notes, const juce::File& destination,
                                 std::atomic<float>* progress, const std::atomic<bool>* cancel)
{
    juce::AudioFormatManager formats;
    formats.registerBasicFormats();
    std::unique_ptr<juce::AudioFormatReader> reader (formats.createReaderFor (source));
    if (reader == nullptr)
        return juce::Result::fail ("Cannot read " + source.getFullPathName());

    const auto rate = reader->sampleRate;
    if (! std::isfinite (rate) || rate <= 0.0)
        return juce::Result::fail ("Invalid sample rate in " + source.getFullPathName());
    const auto frameSeconds =
        (std::isfinite (track.frameSeconds) && track.frameSeconds > 0.0) ? track.frameSeconds : 0.01;
    const auto channels = (int)juce::jlimit (1u, 2u, reader->numChannels);
    const auto length = (int64_t)reader->lengthInSamples;
    const auto correction = corrections (track, notes, (double)length / rate);
    const auto shape = shaping (notes, frameSeconds, (double)length / rate);
    const auto timing = TimeMap::of (notes, (double)length / rate);
    auto frameAt = [&] (double samples)
    {
        return (size_t)juce::jlimit<int64_t> (0, (int64_t)correction.size() - 1,
                                              (int64_t)std::llround (samples / rate / frameSeconds));
    };

    using Stretcher = RubberBand::RubberBandStretcher;
    // Rubber Band's options are bit flags in a plain int.
    const auto options = (unsigned)Stretcher::OptionProcessRealTime | (unsigned)Stretcher::OptionEngineFiner |
                         (unsigned)Stretcher::OptionFormantPreserved | (unsigned)Stretcher::OptionPitchHighConsistency |
                         (unsigned)Stretcher::OptionChannelsTogether;
    Stretcher stretcher ((size_t)rate, (size_t)channels, (Stretcher::Options)options);
    stretcher.setMaxProcessSize (blockSize);

    if (! destination.getParentDirectory().createDirectory())
        return juce::Result::fail ("Cannot create " + destination.getParentDirectory().getFullPathName());
    destination.deleteFile();
    juce::WavAudioFormat wav;
    std::unique_ptr<juce::OutputStream> stream = std::make_unique<juce::FileOutputStream> (destination);
    auto writer = wav.createWriterFor (
        stream, juce::AudioFormatWriterOptions()
                    .withSampleRate (rate)
                    .withNumChannels (channels)
                    .withBitsPerSample (32)
                    .withSampleFormat (juce::AudioFormatWriterOptions::SampleFormat::floatingPoint));
    if (writer == nullptr)
        return juce::Result::fail ("Cannot write " + destination.getFullPathName());

    juce::AudioBuffer<float> in (channels, blockSize), out (channels, blockSize * 4);
    int64_t toSkip = (int64_t)stretcher.getStartDelay(); // the stretcher's delay, dropped from the output
    const auto delay = (double)toSkip;
    // The sound coming out is the start pad and the delay behind what goes in; a new time ratio already applies
    // to the sound halfway, as it is analysed (measured: tests/engine/TuneRenderTests.cpp).
    const auto behind = delay + (double)stretcher.getPreferredStartPad();
    int64_t written = 0;

    auto drain = [&]
    {
        while (stretcher.available() > 0)
        {
            const auto count = juce::jmin (stretcher.available(), out.getNumSamples());
            stretcher.retrieve (out.getArrayOfWritePointers(), (size_t)count);
            int offset = 0;
            if (toSkip > 0)
            {
                offset = (int)juce::jmin<int64_t> (toSkip, count);
                toSkip -= offset;
            }
            const auto keep = (int)juce::jmin<int64_t> (count - offset, length - written);
            if (keep > 0)
            {
                writer->writeFromAudioSampleBuffer (out, offset, keep);
                written += keep;
            }
        }
    };

    // Silence first, so the stretcher's output starts with the file's start.
    for (auto pad = (int)stretcher.getPreferredStartPad(); pad > 0; pad -= blockSize)
    {
        const auto count = juce::jmin (pad, blockSize);
        in.clear();
        stretcher.process (in.getArrayOfReadPointers(), (size_t)count, false);
        drain();
    }

    for (int64_t position = 0; position < length; position += blockSize)
    {
        if (cancel != nullptr && cancel->load())
        {
            writer.reset();
            destination.deleteFile();
            return juce::Result::fail ("Cancelled.");
        }

        const auto count = (int)juce::jmin<int64_t> (blockSize, length - position);
        in.clear();
        reader->read (&in, 0, count, position, true, channels > 1);
        // The pitch and formant apply to the sound coming out.
        const auto frame = frameAt ((double)position + count / 2.0 - behind);
        stretcher.setPitchScale (std::pow (2.0, (double)correction[frame] / 12.0));
        // Notes moved in time: as much sound out as the map says, for the sound being analysed.
        if (! timing.isIdentity())
        {
            const auto at = (double)position - delay;
            const auto produced = (timing.toOutput ((at + count) / rate) - timing.toOutput (at / rate)) * rate;
            stretcher.setTimeRatio (juce::jlimit (1.0 / fastest, fastest, produced / count));
        }
        // A formant of its own only where a note has one: otherwise Rubber Band keeps the voice's (0 = automatic).
        const auto formant = shape.formant[frame];
        stretcher.setFormantScale (juce::exactlyEqual (formant, 0.0f) ? 0.0 : std::pow (2.0, (double)formant / 12.0));
        // The volume per sample, between the frames' values, so it changes without steps.
        const auto gainFrom = shape.gainDb[frameAt ((double)position)];
        const auto gainTo = shape.gainDb[frameAt ((double)(position + count))];
        if (! juce::exactlyEqual (gainFrom, 0.0f) || ! juce::exactlyEqual (gainTo, 0.0f))
            for (int c = 0; c < channels; ++c)
                in.applyGainRamp (c, 0, count, juce::Decibels::decibelsToGain (gainFrom),
                                  juce::Decibels::decibelsToGain (gainTo));
        stretcher.process (in.getArrayOfReadPointers(), (size_t)count, position + count >= length);
        drain();

        if (progress != nullptr)
            *progress = (float)((double)(position + count) / (double)juce::jmax<int64_t> (1, length));
    }

    // What the stretcher still holds, then silence for anything missing at the end.
    drain();
    if (written < length)
    {
        out.clear();
        while (written < length)
        {
            const auto count = (int)juce::jmin<int64_t> (out.getNumSamples(), length - written);
            writer->writeFromAudioSampleBuffer (out, 0, count);
            written += count;
        }
    }
    return juce::Result::ok();
}

} // namespace spinus::engine
