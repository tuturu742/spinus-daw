#pragma once

#include <juce_audio_basics/juce_audio_basics.h>

#include <array>
#include <atomic>
#include <memory>

namespace spinus::engine
{

/** Plays one of two whole renderings of a song through the sound card, outside the song, and switches from
    one to the other at once, at the same place: hearing two checkpoints of a project against each other
    without opening either (session/CheckpointAudio). SamplePreview owns one and adds it to the output.

    The sounds are whole songs in memory, stereo, at the sound card's rate. Everything but mix() is called
    from the message thread; mix() from the audio thread, which only reads the sounds and a few atomics
    (docs/dev/realtime-checklist.md). A switch, a start and a stop cross-fade over a few milliseconds, so
    nothing clicks. */
class MixPlayer final
{
public:
    using Sound = juce::AudioBuffer<float>;
    static constexpr int numSlots = 2;
    static constexpr int fadeSamples = 256;

    /** Puts a sound in a slot, or takes it out (nullptr). Once it returns the audio thread no longer uses
        the sound that was there. */
    void setSound (int slot, std::shared_ptr<const Sound>);
    std::shared_ptr<const Sound> getSound (int slot) const;

    /** Plays the slot's sound from where the player is (the other slot's place, or where it was stopped). */
    void play (int slot);
    /** Stops, staying where it is. */
    void stop();
    bool isPlaying() const noexcept { return playing.load(); }
    /** The slot playing, or played last. */
    int getSlot() const noexcept { return slot.load(); }

    void setPosition (juce::int64 samples);
    juce::int64 getPosition() const noexcept;

    /** Audio thread: adds the next block to the outputs (the first two channels). */
    void mix (float* const* outputs, int numChannels, int numSamples) noexcept;

private:
    static void add (const Sound* sound, juce::int64 from, float* const* outputs, int numChannels, int numSamples,
                     float startGain, float endGain, int fade) noexcept;

    std::array<std::shared_ptr<const Sound>, numSlots> held; // message thread: keeps the sounds alive
    std::array<std::atomic<const Sound*>, numSlots> sounds { { { nullptr }, { nullptr } } };
    std::atomic<bool> mixing { false }, playing { false };
    std::atomic<int> slot { 0 };
    std::atomic<juce::int64> seekTo { -1 }, shownPosition { 0 };

    // Audio thread only.
    juce::int64 position = 0;
    int lastSlot = -1; // what the block before played; -1: nothing
};

} // namespace spinus::engine
