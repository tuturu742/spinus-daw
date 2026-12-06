#include "MixMeasure.h"

#include "dsp/loudness/LoudnessEngine.h"

#include <juce_audio_formats/juce_audio_formats.h>
#include <juce_dsp/juce_dsp.h>

#include <algorithm>
#include <cmath>
#include <map>

namespace spinus::mixmeasure
{

namespace
{
// The bands' upper edges in Hz (the last has none).
constexpr std::array<double, numBands - 1> edges { 60.0, 200.0, 500.0, 2000.0, 6000.0 };
constexpr int fftOrder = 12; // 4096 samples: 11 Hz a bin at 44.1 kHz, enough to tell the sub from the bass

// A part's pitches are told when its partials gather this closely about one tuning (tuningOf): tones, held or
// plucked, with vibrato or chorus, do (0.6 and more, a spread of 15 cents at most, in the tests); drums and noise
// do not (under 0.2, a spread near 25).
constexpr double tuningGathered = 0.4, tuningSpread = 18.0;

double round1 (double v) { return std::isfinite (v) ? std::round (v * 10.0) / 10.0 : -100.0; }
double round2 (double v) { return std::isfinite (v) ? std::round (v * 100.0) / 100.0 : 0.0; }
double toDb (double power) { return power > 1.0e-12 ? 10.0 * std::log10 (power) : -100.0; }
juce::String db (double v) { return juce::String (std::abs (v), 1) + " dB"; }

juce::var object (std::initializer_list<std::pair<juce::Identifier, juce::var>> properties)
{
    auto* o = new juce::DynamicObject();
    for (const auto& [name, value] : properties)
        o->setProperty (name, value);
    return juce::var (o);
}

juce::var toneOf (const std::array<double, numBands>& bands)
{
    auto* o = new juce::DynamicObject();
    for (int b = 0; b < numBands; ++b)
        o->setProperty (bandNames()[b], round1 (bands[(size_t)b]));
    return juce::var (o);
}

/** The reference's part a family of the song's parts stands for. */
juce::String referencePartOf (const juce::String& family)
{
    const auto f = family.toLowerCase();
    return f == "drums"     ? "drums"
           : f == "bass"    ? "bass"
           : f == "guitars" ? "guitar"
           : f == "keys"    ? "piano"
           : f == "leads"   ? "vocals"
                            : "other";
}

/** Levels in LUFS added as their powers. */
double sumOfLevels (const std::vector<double>& levels)
{
    double power = 0.0;
    for (const auto l : levels)
        if (l > -90.0)
            power += std::pow (10.0, l / 10.0);
    return toDb (power);
}
} // namespace

const juce::StringArray& bandNames()
{
    static const juce::StringArray names { "sub", "bass", "lowMid", "mid", "presence", "air" };
    return names;
}

juce::String bandWords (int band)
{
    static const juce::StringArray words { "under 60 Hz",          "from 60 to 200 Hz", "from 200 to 500 Hz",
                                           "from 500 Hz to 2 kHz", "from 2 to 6 kHz",   "above 6 kHz" };
    return words[juce::jlimit (0, numBands - 1, band)];
}

Measure measure (const std::vector<juce::File>& files)
{
    Measure result;
    juce::AudioFormatManager formats;
    formats.registerBasicFormats();
    std::vector<std::unique_ptr<juce::AudioFormatReader>> readers;
    for (const auto& file : files)
        if (std::unique_ptr<juce::AudioFormatReader> reader (formats.createReaderFor (file));
            reader != nullptr && reader->sampleRate > 0.0 &&
            (readers.empty() || std::abs (reader->sampleRate - readers.front()->sampleRate) < 1.0))
            readers.push_back (std::move (reader));
    if (readers.empty())
        return result;
    const auto sampleRate = readers.front()->sampleRate;
    juce::int64 length = 0;
    for (const auto& r : readers)
        length = juce::jmax (length, r->lengthInSamples);

    // In 100 ms steps, as the loudness is metered; the tone from 4096-sample windows of the same samples.
    dsp::LoudnessEngine meter;
    meter.prepare (sampleRate);
    const int block = juce::jmax (1, (int)std::round (sampleRate / 10.0));
    juce::AudioBuffer<float> buffer (2, block), one (2, block);
    juce::dsp::FFT fft (fftOrder);
    const int fftSize = fft.getSize();
    juce::dsp::WindowingFunction<float> window ((size_t)fftSize, juce::dsp::WindowingFunction<float>::hann);
    std::vector<float> gathered[2], work ((size_t)fftSize * 2);
    std::array<double, numBands> bandPower {};
    std::array<int, numBands - 1> edgeBins {};
    for (size_t e = 0; e < edges.size(); ++e)
        edgeBins[e] = (int)std::round (edges[e] * fftSize / sampleRate);
    double mid = 0.0, side = 0.0;
    std::vector<float> shortTerm;
    int steps = 0, sounding = 0;
    for (juce::int64 at = 0; at < length; at += block)
    {
        const auto n = (int)juce::jmin ((juce::int64)block, length - at);
        buffer.setSize (2, n, false, false, true);
        buffer.clear();
        for (const auto& r : readers)
        {
            if (at >= r->lengthInSamples)
                continue;
            one.setSize (2, n, false, false, true);
            r->read (&one, 0, n, at, true, true); // a mono file plays in both
            for (int c = 0; c < 2; ++c)
                buffer.addFrom (c, 0, one, c, 0, n);
        }
        meter.process (buffer);
        ++steps;
        if (meter.getMomentary() > -60.0f)
            ++sounding;
        if (meter.getMeasuredSeconds() >= 3.0)
            shortTerm.push_back (meter.getShortTerm());
        const auto* l = buffer.getReadPointer (0);
        const auto* r = buffer.getReadPointer (1);
        for (int i = 0; i < n; ++i)
        {
            mid += (double)(l[i] + r[i]) * (l[i] + r[i]);
            side += (double)(l[i] - r[i]) * (l[i] - r[i]);
        }
        for (int c = 0; c < 2; ++c)
            gathered[c].insert (gathered[c].end(), buffer.getReadPointer (c), buffer.getReadPointer (c) + n);
        while ((int)gathered[0].size() >= fftSize)
        {
            for (auto& channel : gathered)
            {
                std::fill (work.begin(), work.end(), 0.0f);
                std::copy_n (channel.begin(), fftSize, work.begin());
                window.multiplyWithWindowingTable (work.data(), (size_t)fftSize);
                fft.performFrequencyOnlyForwardTransform (work.data(), true);
                int band = 0;
                for (int bin = 1; bin < fftSize / 2; ++bin)
                {
                    while (band < numBands - 1 && bin >= edgeBins[(size_t)band])
                        ++band;
                    bandPower[(size_t)band] += (double)work[(size_t)bin] * work[(size_t)bin];
                }
                channel.erase (channel.begin(), channel.begin() + fftSize);
            }
        }
    }

    result.ok = true;
    result.seconds = (double)length / sampleRate;
    result.lufs = meter.getIntegrated();
    result.truePeakDb = meter.getTruePeakDb();
    result.soundingSeconds = result.seconds * (double)sounding / (double)juce::jmax (1, steps);
    result.width = mid + side > 0.0 ? side / (mid + side) : 0.0;
    double total = 0.0;
    for (const auto p : bandPower)
        total += p;
    for (int b = 0; b < numBands; ++b)
        result.bands[(size_t)b] = total > 0.0 ? toDb (bandPower[(size_t)b] / total) : -100.0;
    // The loudness range, as EBU R 128 has it: the short-term loudness above the gates (-70 LUFS, and 20 LU under
    // their mean), from its 10th to its 95th percentile.
    std::erase_if (shortTerm, [] (float v) { return ! (v > -70.0f); });
    if (! shortTerm.empty())
    {
        double power = 0.0;
        for (const auto v : shortTerm)
            power += std::pow (10.0, v / 10.0);
        const auto gate = (float)(toDb (power / (double)shortTerm.size()) - 20.0);
        std::erase_if (shortTerm, [gate] (float v) { return v < gate; });
    }
    if (shortTerm.size() >= 10)
    {
        std::sort (shortTerm.begin(), shortTerm.end());
        const auto at = [&] (double share) { return shortTerm[(size_t)(share * (double)(shortTerm.size() - 1))]; };
        result.rangeLu = at (0.95) - at (0.10);
    }
    return result;
}

juce::var toVar (const Measure& m)
{
    auto v = object ({ { "seconds", round2 (m.seconds) },
                       { "lufs", round1 (m.lufs) },
                       { "truePeakDb", round1 (m.truePeakDb) },
                       { "soundingSeconds", round1 (m.soundingSeconds) } });
    if (m.ok && m.soundingSeconds > 0.0)
    {
        auto* o = v.getDynamicObject();
        o->setProperty ("rangeLu", round1 (m.rangeLu));
        o->setProperty ("width", round2 (m.width));
        o->setProperty ("tone", toneOf (m.bands));
    }
    return v;
}

juce::StringArray clashes (const Measure& mix, const std::vector<Part>& parts)
{
    juce::StringArray found;
    if (! mix.ok)
        return found;
    for (int b = 0; b < numBands - 1; ++b) // not the air: nothing is hidden up there
    {
        if (mix.bands[(size_t)b] < -25.0) // the band hardly counts in the mix
            continue;
        // Each part's level in the band, the loudest first; a part that sounds for under a tenth of the song is a
        // spot effect, not something to make room for.
        std::vector<std::pair<double, juce::String>> levels;
        for (const auto& p : parts)
            if (p.measure.ok && p.measure.soundingSeconds >= 0.1 * mix.seconds && p.measure.lufs > -70.0)
                levels.emplace_back (p.measure.lufs + p.measure.bands[(size_t)b], p.name);
        if (levels.size() < 2)
            continue;
        std::sort (levels.begin(), levels.end(), [] (const auto& a, const auto& c) { return a.first > c.first; });
        const auto bandInMix = mix.lufs + mix.bands[(size_t)b];
        if (levels[0].first - levels[1].first <= 3.0 && bandInMix - levels[1].first <= 9.0)
            found.add (levels[0].second + " and " + levels[1].second + " are both strong " + bandWords (b) + " (" +
                       juce::String (levels[0].first, 1) + " and " + juce::String (levels[1].first, 1) +
                       " LUFS there): one should give way (EQ, another octave, or ducking)");
    }
    return found;
}

Tuning tuningOf (const float* samples, int count, double rate)
{
    Tuning result;
    if (samples == nullptr || rate <= 0.0)
        return result;
    // Windows of about a third of a second: 2.7 Hz a bin at 44.1 kHz, so a partial's frequency is read (between the
    // bins, by the parabola through its peak) to a cent or two from 100 Hz up.
    const int order = rate > 50000.0 ? 15 : 14;
    juce::dsp::FFT fft (order);
    const int size = fft.getSize(), hop = size / 2;
    if (count < size)
        return result;
    juce::dsp::WindowingFunction<float> window ((size_t)size, juce::dsp::WindowingFunction<float>::hann);
    const int low = juce::jmax (2, (int)std::ceil (100.0 * size / rate));
    const int high = juce::jmin (size / 2 - 2, (int)std::floor (1000.0 * size / rate));
    struct Partial
    {
        double cents, weight;
    };
    struct Frame
    {
        double rms = 0.0;
        std::vector<Partial> partials;
    };
    std::vector<Frame> frames;
    std::vector<float> work ((size_t)size * 2);
    std::vector<std::pair<float, int>> peaks;
    double loudest = 0.0;
    for (int at = 0; at + size <= count; at += hop)
    {
        Frame frame;
        double sum = 0.0;
        for (int i = 0; i < size; ++i)
            sum += (double)samples[at + i] * samples[at + i];
        frame.rms = std::sqrt (sum / size);
        loudest = juce::jmax (loudest, frame.rms);
        if (frame.rms > 1.0e-4)
        {
            std::fill (work.begin(), work.end(), 0.0f);
            std::copy_n (samples + at, size, work.begin());
            window.multiplyWithWindowingTable (work.data(), (size_t)size);
            fft.performFrequencyOnlyForwardTransform (work.data(), true);
            // Its strongest partials: the peaks within 12 dB of the strongest, five at most.
            peaks.clear();
            float top = 0.0f;
            for (int bin = low; bin <= high; ++bin)
                if (work[(size_t)bin] > work[(size_t)bin - 1] && work[(size_t)bin] >= work[(size_t)bin + 1])
                {
                    peaks.emplace_back (work[(size_t)bin], bin);
                    top = juce::jmax (top, work[(size_t)bin]);
                }
            std::sort (peaks.begin(), peaks.end(), [] (const auto& a, const auto& b) { return a.first > b.first; });
            for (size_t p = 0; p < peaks.size() && p < 5 && peaks[p].first > 0.25f * top; ++p)
            {
                const auto bin = peaks[p].second;
                const auto a = std::log ((double)work[(size_t)bin - 1] + 1.0e-12);
                const auto b = std::log ((double)work[(size_t)bin] + 1.0e-12);
                const auto c = std::log ((double)work[(size_t)bin + 1] + 1.0e-12);
                const auto bend = a - 2.0 * b + c;
                const auto between = bend < 0.0 ? juce::jlimit (-0.5, 0.5, 0.5 * (a - c) / bend) : 0.0;
                const auto note = 69.0 + 12.0 * std::log2 ((bin + between) * rate / size / 440.0);
                frame.partials.push_back ({ 100.0 * (note - std::round (note)), (double)peaks[p].first });
            }
        }
        frames.push_back (std::move (frame));
    }
    // Only where it sounds: the windows within 30 dB of its loudest.
    std::vector<Partial> all;
    int sounding = 0;
    for (const auto& frame : frames)
        if (frame.rms > 0.03 * loudest && ! frame.partials.empty())
        {
            ++sounding;
            all.insert (all.end(), frame.partials.begin(), frame.partials.end());
        }
    if (sounding < 6 || loudest < 1.0e-3) // about a second and a half of sound, above -60 dB
        return result;
    // Cents from the nearest note go round (50 sharp is 50 flat of the next): their middle on that circle first.
    // Pitches gather there; a drum's or a noise's partials are anywhere, so they pull no way.
    double x = 0.0, y = 0.0, total = 0.0;
    for (const auto& p : all)
    {
        const auto angle = juce::MathConstants<double>::twoPi * p.cents / 100.0;
        x += p.weight * std::cos (angle);
        y += p.weight * std::sin (angle);
        total += p.weight;
    }
    if (total <= 0.0)
        return result;
    const auto gathered = std::hypot (x, y) / total; // 1: all at one place; 0: anywhere
    const auto centre = std::atan2 (y, x) * 100.0 / juce::MathConstants<double>::twoPi;
    for (auto& p : all)
        p.cents = centre + std::remainder (p.cents - centre, 100.0);
    std::sort (all.begin(), all.end(), [] (const Partial& a, const Partial& b) { return a.cents < b.cents; });
    double passed = 0.0, median = centre;
    for (const auto& p : all)
    {
        passed += p.weight;
        if (passed >= 0.5 * total)
        {
            median = p.cents;
            break;
        }
    }
    double apart = 0.0;
    for (const auto& p : all)
        apart += p.weight * std::abs (p.cents - median);
    result.cents = std::remainder (median, 100.0);
    result.spread = apart / total;
    result.measured = gathered >= tuningGathered && result.spread <= tuningSpread;
    return result;
}

Tuning tuning (const juce::File& file)
{
    juce::AudioFormatManager formats;
    formats.registerBasicFormats();
    std::unique_ptr<juce::AudioFormatReader> reader (formats.createReaderFor (file));
    // At most 20 minutes: a song's stem, not a recording of a whole evening.
    if (reader == nullptr || reader->sampleRate <= 0.0 || reader->lengthInSamples <= 0 ||
        (double)reader->lengthInSamples / reader->sampleRate > 1200.0)
        return {};
    const auto count = (int)reader->lengthInSamples;
    std::vector<float> mono ((size_t)count);
    const int block = 65536;
    juce::AudioBuffer<float> buffer (2, block);
    for (int at = 0; at < count; at += block)
    {
        const auto n = juce::jmin (block, count - at);
        reader->read (&buffer, 0, n, at, true, true); // a mono file plays in both
        const auto* l = buffer.getReadPointer (0);
        const auto* r = buffer.getReadPointer (1);
        for (int i = 0; i < n; ++i)
            mono[(size_t)at + (size_t)i] = 0.5f * (l[i] + r[i]);
    }
    return tuningOf (mono.data(), count, reader->sampleRate);
}

juce::StringArray tuningProblems (const std::vector<TunedPart>& parts)
{
    juce::StringArray found;
    for (size_t i = 0; i < parts.size(); ++i)
    {
        const auto& part = parts[i];
        if (! part.tuning.measured || ! part.played)
            continue;
        std::vector<double> others;
        for (size_t o = 0; o < parts.size(); ++o)
            if (o != i && parts[o].tuning.measured && parts[o].played)
                others.push_back (parts[o].tuning.cents);
        if (others.empty())
            continue;
        std::sort (others.begin(), others.end());
        const auto middle = others.size() % 2 == 1 ? others[others.size() / 2]
                                                   : 0.5 * (others[others.size() / 2 - 1] + others[others.size() / 2]);
        const auto away = part.tuning.cents - middle;
        // Of two parts apart, the one further from the scale's notes is the one to tune.
        if (std::abs (away) < tuningApart || std::abs (part.tuning.cents) < std::abs (middle))
            continue;
        const auto cents = juce::roundToInt (std::abs (away));
        found.add (part.name + " sounds " + juce::String (cents) + " cents " + (away > 0 ? "sharp" : "flat") +
                   " of the other parts: tune it with its channel's pitch (channel.set with pitchCents " +
                   (away > 0 ? "-" : "") + juce::String (cents) +
                   " added to what it has; the channel's Pitch setting in the window) or choose another sound");
    }
    return found;
}

juce::var referenceProfile (AnalysisLibrary library, const juce::String& key)
{
    if (! library.isAvailable())
        return {};
    const auto entry = library.read (key);
    if (const auto& kept = entry["mixProfile"]; (int)kept["version"] == profileVersion && kept.hasProperty ("mix"))
        return kept;
    // The separation whose stems are the parts a mix is compared by (drums, bass, vocals, guitar, piano, other):
    // the one with the most of them (a finer separation names its stems otherwise).
    static const juce::StringArray known { "drums", "bass", "vocals", "guitar", "piano", "other" };
    std::map<juce::String, juce::File> stems;
    int most = 0;
    for (const auto& model : library.stemModels (key))
    {
        auto found = library.findStems (key, model);
        int named = 0;
        for (const auto& [name, file] : found)
            named += known.contains (name) ? 1 : 0;
        if (named > most)
        {
            most = named;
            stems = std::move (found);
        }
    }
    if (stems.empty())
        return {};
    std::vector<juce::File> all;
    all.reserve (stems.size());
    for (const auto& [name, file] : stems)
        all.push_back (file);
    const auto mix = measure (all);
    if (! mix.ok)
        return {};
    auto* parts = new juce::DynamicObject();
    for (const auto& [name, file] : stems)
        if (const auto m = measure ({ file }); m.ok && m.soundingSeconds > 0.0 && m.lufs > -70.0)
            parts->setProperty (name, object ({ { "level", round1 (m.lufs - mix.lufs) },
                                                { "width", round2 (m.width) },
                                                { "tone", toneOf (m.bands) } }));
    const auto profile = object ({ { "version", profileVersion },
                                   { "song", entry["name"].toString() },
                                   { "mix", toVar (mix) },
                                   { "parts", juce::var (parts) } });
    library.set (key, entry["name"].toString(), "mixProfile", profile);
    return profile;
}

juce::StringArray compare (const Measure& mix, const std::vector<Part>& parts, const juce::var& reference)
{
    std::vector<std::pair<double, juce::String>> found; // how far apart, and the words
    const auto& ref = reference["mix"];
    if (! mix.ok || ! ref.isObject())
        return {};
    if (const auto d = mix.lufs - (double)ref["lufs"]; std::abs (d) >= 2.0)
        found.emplace_back (std::abs (d), "the mix is " + db (d) + (d > 0 ? " louder" : " quieter") +
                                              " than the reference (" + juce::String (mix.lufs, 1) + " against " +
                                              juce::String ((double)ref["lufs"], 1) + " LUFS)");
    if (const auto d = mix.rangeLu - (double)ref["rangeLu"]; ref.hasProperty ("rangeLu") && std::abs (d) >= 3.0)
        found.emplace_back (std::abs (d),
                            juce::String (d < 0 ? "its loud and quiet passages differ less than the reference's"
                                                : "its loud and quiet passages differ more than the reference's") +
                                " (a loudness range of " + juce::String (mix.rangeLu, 1) + " LU against " +
                                juce::String ((double)ref["rangeLu"], 1) +
                                (d < 0 ? "): let the verses and breaks drop further under the choruses" : ")"));
    if (const auto& tone = ref["tone"]; tone.isObject())
        for (int b = 0; b < numBands; ++b)
            if (const auto d = mix.bands[(size_t)b] - (double)tone[juce::Identifier (bandNames()[b])];
                std::abs (d) >= 3.0 &&
                juce::jmax (mix.bands[(size_t)b], (double)tone[juce::Identifier (bandNames()[b])]) > -30.0)
                found.emplace_back (std::abs (d), "it has " + db (d) + (d > 0 ? " more " : " less ") + bandWords (b) +
                                                      " than the reference");
    if (const auto d = mix.width - (double)ref["width"]; ref.hasProperty ("width") && std::abs (d) >= 0.08)
        found.emplace_back (
            10.0 * std::abs (d) / 0.08 * 0.3,
            juce::String (d < 0 ? "it is narrower than the reference" : "it is wider than the reference") + " (" +
                juce::String (juce::roundToInt (mix.width * 100.0)) +
                "% of its energy at the "
                "sides against " +
                juce::String (juce::roundToInt ((double)ref["width"] * 100.0)) + "%)" +
                (d < 0 ? ": pan parts apart, or widen pads and doubled guitars" : ""));

    // Each family of parts against the reference's part it stands for, by its level under the mix.
    const auto& refParts = reference["parts"];
    std::map<juce::String, std::vector<double>> levels;
    std::map<juce::String, juce::StringArray> names;
    for (const auto& p : parts)
        if (p.measure.ok && p.measure.lufs > -70.0 && p.family.isNotEmpty())
        {
            auto part = referencePartOf (p.family);
            if (! refParts.hasProperty (juce::Identifier (part)))
                part = "other"; // a separation without a guitar or a piano keeps them in "other"
            levels[part].push_back (p.measure.lufs);
            names[part].addIfNotAlreadyThere (p.family);
        }
    for (const auto& [part, list] : levels)
    {
        const auto theirs = refParts[juce::Identifier (part)];
        if (! theirs.isObject())
            continue;
        const auto mine = sumOfLevels (list) - mix.lufs;
        if (const auto d = mine - (double)theirs["level"]; std::abs (d) >= 3.0)
            found.emplace_back (std::abs (d),
                                names[part].joinIntoString (" and ") + " together are " + db (d) +
                                    (d > 0 ? " louder" : " quieter") + " in the mix than the reference's " +
                                    (part == "vocals" ? juce::String ("vocals (the lead stands for them)") : part) +
                                    " (" + juce::String (mine, 1) + " against " +
                                    juce::String ((double)theirs["level"], 1) + " dB from the mix)");
    }
    std::stable_sort (found.begin(), found.end(), [] (const auto& a, const auto& b) { return a.first > b.first; });
    juce::StringArray words;
    for (const auto& f : found)
        words.add (f.second);
    return words;
}

} // namespace spinus::mixmeasure
