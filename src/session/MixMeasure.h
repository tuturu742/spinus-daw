#pragma once

#include "AnalysisLibrary.h"

#include <juce_core/juce_core.h>

#include <array>
#include <vector>

namespace spinus
{

/** What an agent is told of how a rendered mix (or one of its parts) sounds, besides its loudness: where its
    energy is (its tone, in six bands), how wide it is, and how much its loudness changes over the song. With the
    parts measured too: which of them are strong in the same band, and how all of it compares with an analyzed
    reference song, whose kept stems are measured the same way. An agent cannot hear the mix: these are its ears.
    Plain data, any thread but the audio thread (reading the files takes a second or two a song). */
namespace mixmeasure
{
constexpr int numBands = 6;
/** The bands' names, low to high: "sub" (under 60 Hz), "bass" (60 to 200), "lowMid" (200 to 500), "mid" (500 Hz
    to 2 kHz), "presence" (2 to 6 kHz) and "air" (above 6 kHz). */
const juce::StringArray& bandNames();
/** A band in words: "under 60 Hz", "from 2 to 6 kHz". */
juce::String bandWords (int band);

struct Measure
{
    bool ok = false; // the file could be read
    double seconds = 0.0;
    double lufs = -100.0; // integrated, gated
    double truePeakDb = -100.0;
    double soundingSeconds = 0.0;          // how long its momentary loudness is above -60 LUFS
    double rangeLu = 0.0;                  // loudness range: how far its louder passages are above its quieter ones
    double width = 0.0;                    // the share of its energy at the sides: 0 mono, about 0.5 fully wide
    std::array<double, numBands> bands {}; // each band's level against the whole, in dB (0 would be all of it)
};

/** One file measured, or several played together (a reference song's stems summed are its mix). Files that
    cannot be read are left out; not ok when none could. */
Measure measure (const std::vector<juce::File>& files);

/** {seconds, lufs, truePeakDb, soundingSeconds, rangeLu, width, tone: {sub, bass, lowMid, mid, presence, air}};
    only the first five for a file that could not be read or is silent. */
juce::var toVar (const Measure&);

/** A part of the mix: a mixer insert's stem, with the family of the channels that play into it ("Drums", "Bass",
    "Guitars", "Keys", "Leads"...; empty when not known). */
struct Part
{
    juce::String name, family;
    Measure measure;
};

/** The parts that are strong in the same band, in words ("Kick and Bass are both strong under 60 Hz: one should
    give way there (EQ, another octave, or ducking)"): for each band that matters in the mix, its two loudest
    parts when they are within 3 dB of each other there. */
juce::StringArray clashes (const Measure& mix, const std::vector<Part>& parts);

/** A reference song's mix as measured from its kept stems (AnalysisLibrary): {song (its name), mix (toVar),
    parts: {drums: {level (LUFS against the mix), tone, width}, bass, vocals, ...}}; void when no stems named so
    are kept for it (those of the separation with the most of drums, bass, vocals, guitar, piano and other). Measured
   once and kept in the song's entry (`mixProfile`). */
juce::var referenceProfile (AnalysisLibrary, const juce::String& key);

/** Where the mix differs from the reference, in words, the largest differences first: its loudness, range, tone
    by band, width, and each family of parts' level against the mix beside the reference's part it stands for
    (Drums: drums, Bass: bass, Guitars: guitar, Keys: piano, Leads: vocals, the rest: other). Empty when they are
    close. */
juce::StringArray compare (const Measure& mix, const std::vector<Part>& parts, const juce::var& reference);

/** The version of the kept reference measurements (`mixProfile`): raise it when they are measured differently. */
constexpr int profileVersion = 1;
} // namespace mixmeasure

} // namespace spinus
