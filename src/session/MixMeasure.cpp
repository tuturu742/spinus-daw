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
