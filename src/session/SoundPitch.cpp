#include "SoundPitch.h"

#include "HiddenInstrument.h"
#include "InstrumentBanks.h"
#include "InstrumentPresets.h"
#include "MixMeasure.h"
#include "PartModes.h"
#include "Session.h"

#include <juce_cryptography/juce_cryptography.h>

#include <cmath>
#include <map>

namespace spinus::soundpitch
{

namespace
{
constexpr double rate = OfflineInstrument::sampleRate;
constexpr double held = 0.45, before = 0.1, tail = 0.1;

/** What was heard, by instrument and state (message thread). */
std::map<juce::String, Heard>& heardBefore()
{
    static std::map<juce::String, Heard> kept;
    return kept;
}

juce::AudioPluginInstance* liveInstanceOf (Session& session, const model::Device& device)
{
    auto* plugin = dynamic_cast<tracktion::ExternalPlugin*> (session.getAdapter().getDevicePlugin (device.id));
    return plugin != nullptr ? plugin->getAudioPluginInstance() : nullptr;
}

/** The key what was heard is kept under, and the state it was made from; empty when the device has no plugin
    playing or it gives no state. */
juce::String keyOf (Session& session, const model::Device& device, juce::MemoryBlock& state)
{
    auto* instance = liveInstanceOf (session, device);
    if (instance == nullptr)
        return {};
    instance->getStateInformation (state);
    if (state.isEmpty())
        return {};
    return InstrumentPresets::libraryOf (device) + "|" + juce::SHA256 (state.getData(), state.getSize()).toHexString();
}

juce::String keyWith (const juce::String& stateKey, const Options& options)
{
    auto key = stateKey + "|" + juce::String (options.enterKey);
    for (const auto k : options.keys)
        key << "," << k;
    return key;
}

juce::String apartInWords (int semitones)
{
    const auto n = std::abs (semitones);
    if (n % 12 == 0)
        return n == 12 ? juce::String ("an octave") : juce::String (n / 12) + " octaves";
    return n == 1 ? juce::String ("a semitone") : juce::String (n) + " semitones";
}
} // namespace

Heard hear (const sounds::Player& play, const Options& options)
{
    Heard result;
    if (! play || options.keys.empty())
    {
        result.notHeard = "it could not be played";
        return result;
    }
    const auto started = juce::Time::getMillisecondCounterHiRes();
    std::map<int, int> votes; // semitones from the key -> keys
    std::vector<float> all;   // the held notes one after another, for the cents
    int played = 0, sounded = 0, pitched = 0;
    for (const auto key : options.keys)
    {
        // Two keys at least are heard, however slow the instrument: fewer say nothing.
        if (played >= 2 && juce::Time::getMillisecondCounterHiRes() - started > options.seconds * 1000.0)
            break;
        ++played;
        std::vector<sounds::Note> notes;
        if (options.enterKey >= 0)
            notes.push_back ({ options.enterKey, 0.0, 0.05, 0.8f });
        notes.push_back ({ key, before, held, 0.8f });
        const auto audio = play (notes, tail);
        if (audio.getNumSamples() <= 0 || audio.getNumChannels() <= 0)
            continue;
        std::vector<float> mono ((size_t)audio.getNumSamples(), 0.0f);
        for (int c = 0; c < audio.getNumChannels(); ++c)
            for (int i = 0; i < audio.getNumSamples(); ++i)
                mono[(size_t)i] += audio.getSample (c, i) / (float)audio.getNumChannels();
        const auto from = juce::jlimit (0, (int)mono.size(), (int)((before + 0.03) * rate));
        const auto to = juce::jlimit (from, (int)mono.size(), (int)((before + held) * rate));
        float peak = 0.0f;
        for (int i = from; i < to; ++i)
            peak = juce::jmax (peak, std::abs (mono[(size_t)i]));
        if (peak <= 1.0e-4f)
            continue;
        ++sounded;
        const auto pitch = sounds::detectPitch (mono.data(), (int)mono.size(), rate, before + 0.03, before + held);
        if (pitch.frequency <= 0.0 || pitch.clarity < 0.6)
            continue;
        ++pitched;
        const auto expected = 440.0 * std::pow (2.0, (key - 69) / 12.0);
        ++votes[(int)std::round (12.0 * std::log2 (pitch.frequency / expected))];
        // Each note at the same loudness, so a quiet key counts as much in the cents.
        for (int i = from; i < to; ++i)
            all.push_back (mono[(size_t)i] * 0.5f / peak);
    }
    if (sounded == 0)
    {
        result.notHeard = "it made no sound (it may still be loading, or it needs something set up first)";
        return result;
    }
    const auto most = std::max_element (votes.begin(), votes.end(),
                                        [] (const auto& a, const auto& b) { return a.second < b.second; });
    if (pitched < 2 || most == votes.end() || most->second < 2 || 2 * most->second <= pitched)
    {
        result.notHeard = "its keys did not sound as single clear notes";
        return result;
    }
    result.measured = true;
    result.semitones = most->first;
    if (const auto tuning = mixmeasure::tuningOf (all.data(), (int)all.size(), rate); tuning.measured)
        result.cents = tuning.cents;
    return result;
}

std::optional<Options> optionsFor (const InstrumentProfiles::Mode* mode)
{
    Options options;
    if (mode == nullptr)
        return options;
    options.enterKey = mode->enterKey;
    const auto playable = mode->playable();
    if (! playable)
    {
        if (partmodes::isChordMode (*mode))
            return std::nullopt;
        return options;
    }
    // A kit whose playing keys all have names plays drums, not pitches.
    bool named = true;
    for (const auto& key : mode->keys)
        named = named && (key.job != InstrumentProfiles::Job::plays || key.what.isNotEmpty());
    if (named)
        return std::nullopt;
    // Four of its playing keys nearest the usual ones (each once), heard an octave either way too.
    std::vector<int> keys;
    for (const auto wanted : options.keys)
    {
        int best = -1;
        for (int k = 36; k <= 88; ++k)
            if (playable->plays (k) && std::find (keys.begin(), keys.end(), k) == keys.end() &&
                (best < 0 || std::abs (k - wanted) < std::abs (best - wanted)))
                best = k;
        if (best >= 0)
            keys.push_back (best);
    }
    if (keys.size() < 2)
        return std::nullopt;
    options.keys = std::move (keys);
    return options;
}

std::optional<Heard> known (Session& session, const model::Device& device)
{
    juce::MemoryBlock state;
    const auto key = keyOf (session, device, state);
    if (key.isEmpty())
        return std::nullopt;
    // Whatever keys it was heard with.
    const auto found = heardBefore().lower_bound (key + "|");
    if (found != heardBefore().end() && found->first.startsWith (key + "|"))
        return found->second;
    return std::nullopt;
}

Heard measure (Session& session, const model::Device& device, const Options& options)
{
    Heard result;
    juce::MemoryBlock state;
    const auto stateKey = keyOf (session, device, state);
    if (stateKey.isEmpty())
    {
        result.notHeard = "its plugin is not playing here";
        return result;
    }
    const auto key = keyWith (stateKey, options);
    if (const auto found = heardBefore().find (key); found != heardBefore().end())
        return found->second;
    {
        HiddenInstrument hidden (session, device);
        if (hidden.getInstance() == nullptr)
        {
            result.notHeard = "a copy of it could not be made to listen to";
            return result;
        }
        InstrumentPreset sound;
        sound.kind = InstrumentPreset::Kind::state;
        sound.state = std::move (state);
        if (const auto loaded = hidden.loadPreset (sound); loaded.failed())
        {
            result.notHeard = "a copy of it did not take its sound";
            return result;
        }
        result = hear (
            [&hidden] (const std::vector<sounds::Note>& notes, double after)
            {
                std::vector<HiddenInstrument::Note> played;
                played.reserve (notes.size());
                for (const auto& n : notes)
                    played.push_back ({ n.note, n.start, n.length, n.velocity });
                return hidden.render (played, after);
            },
            options);
    }
    if (heardBefore().size() > 256)
        heardBefore().clear();
    heardBefore()[key] = result;
    return result;
}

juce::String inWords (const Heard& heard, double channelCents, int learnedOctaves)
{
    if (! heard.measured)
        return {};
    // With the channel's own pitch: whole semitones of it move the notes, the rest tunes them.
    const auto total = 100.0 * heard.semitones + heard.cents + channelCents;
    const auto semitones = (int)std::round (total / 100.0) - 12 * learnedOctaves;
    const auto cents = total - 100.0 * std::round (total / 100.0);
    juce::StringArray said;
    if (semitones != 0)
    {
        const auto apart = apartInWords (semitones);
        const auto other = semitones > 0 ? "lower" : "higher";
        if (semitones % 12 == 0)
            said.add ("this sound plays " + apart + (semitones > 0 ? " above" : " below") +
                      " its keys (many bass and lead sounds do, on purpose): write the part " + apart + " " + other +
                      " to hear it where it is written");
        else
            said.add ("this sound plays " + apart + (semitones > 0 ? " above" : " below") +
                      " its keys (a capo or a transposition saved in the sound): write the part " + apart + " " +
                      other + ", or change the setting that causes it");
    }
    if (std::abs (cents) >= mixmeasure::tuningApart)
    {
        const auto n = juce::roundToInt (std::abs (cents));
        said.add (juce::String (said.isEmpty() ? "this sound is tuned " : "it is tuned ") + juce::String (n) +
                  " cents " + (cents > 0 ? "sharp" : "flat") +
                  " of the scale's notes: correct it with the channel's pitch (channel.set with pitchCents " +
                  juce::String (juce::roundToInt (channelCents - cents)) + ") or choose another sound");
    }
    return said.joinIntoString ("; ");
}

juce::var toVar (const Heard& heard, double channelCents, int learnedOctaves)
{
    auto* o = new juce::DynamicObject();
    o->setProperty ("measured", heard.measured);
    if (heard.measured)
    {
        o->setProperty ("semitones", heard.semitones);
        o->setProperty ("cents", std::round (heard.cents * 10.0) / 10.0);
        if (const auto note = inWords (heard, channelCents, learnedOctaves); note.isNotEmpty())
            o->setProperty ("note", note);
    }
    else
        o->setProperty ("notMeasured", heard.notHeard);
    return juce::var (o);
}

juce::var forChannel (Session& session, const InstrumentProfiles& profiles, const model::Channel& channel, bool play)
{
    if (! channel.instrument || channel.audioTrack)
        return {};
    const auto& device = *channel.instrument;
    if (device.kind == model::Device::Kind::stock &&
        (device.stockType == "spinus.drum-machine" || device.stockType == "spinus.beat-slicer"))
        return {};
    const auto instrument = InstrumentPresets::libraryOf (device);
    const auto profile = profiles.byBank (instrument)
                             ? profiles.get (instrument, instrumentbanks::of (session, channel))
                             : profiles.get (instrument);
    const auto* mode =
        profile.has_value() && ! profile.value().modes.empty() ? &profile.value().modes.front() : nullptr;
    const auto options = optionsFor (mode);
    if (! options.has_value())
        return {};
    const auto octaves = mode != nullptr ? mode->octaves : 0;
    if (play)
        return toVar (measure (session, device, options.value()), channel.pitchCents, octaves);
    if (const auto before = known (session, device))
        return toVar (before.value(), channel.pitchCents, octaves);
    return {};
}

} // namespace spinus::soundpitch
