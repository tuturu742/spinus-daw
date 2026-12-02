#include "MixPlayer.h"

#include <juce_core/juce_core.h>

namespace spinus::engine
{

void MixPlayer::setSound (int index, std::shared_ptr<const Sound> sound)
{
    if (! juce::isPositiveAndBelow (index, numSlots))
        return;
    sounds[(size_t)index].store (sound.get());
    // The audio thread may still be reading the one before: wait for that block to end (a few milliseconds).
    while (mixing.load())
        juce::Thread::yield();
    held[(size_t)index] = std::move (sound);
}

std::shared_ptr<const MixPlayer::Sound> MixPlayer::getSound (int index) const
{
    return juce::isPositiveAndBelow (index, numSlots) ? held[(size_t)index] : nullptr;
}

void MixPlayer::play (int index)
{
    if (! juce::isPositiveAndBelow (index, numSlots))
        return;
    slot.store (index);
    playing.store (true);
}

void MixPlayer::stop() { playing.store (false); }

void MixPlayer::setPosition (juce::int64 samples)
{
    seekTo.store (std::max<juce::int64> (0, samples));
    shownPosition.store (std::max<juce::int64> (0, samples));
}

juce::int64 MixPlayer::getPosition() const noexcept
{
    const auto seek = seekTo.load();
    return seek >= 0 ? seek : shownPosition.load();
}

void MixPlayer::add (const Sound* sound, juce::int64 from, float* const* outputs, int numChannels, int numSamples,
                     float startGain, float endGain, int fade) noexcept
{
    if (sound == nullptr || from >= sound->getNumSamples() || sound->getNumChannels() <= 0)
        return;
    const auto count = (int)std::min<juce::int64> (numSamples, sound->getNumSamples() - from);
    const auto ramp = std::min (fade, count);
    for (int ch = 0; ch < std::min (numChannels, 2); ++ch)
    {
        auto* out = outputs[ch];
        if (out == nullptr)
            continue;
        const auto* in = sound->getReadPointer (std::min (ch, sound->getNumChannels() - 1), (int)from);
        // The fade, then the rest at the gain it ends on.
        const auto step = fade > 0 ? (endGain - startGain) / (float)fade : 0.0f;
        for (int i = 0; i < ramp; ++i)
            out[i] += in[i] * (startGain + step * (float)i);
        if (count > ramp && endGain > 0.0f)
            juce::FloatVectorOperations::addWithMultiply (out + ramp, in + ramp, endGain, count - ramp);
    }
}

void MixPlayer::mix (float* const* outputs, int numChannels, int numSamples) noexcept
{
    mixing.store (true);
    std::array<const Sound*, numSlots> now {};
    for (size_t i = 0; i < numSlots; ++i)
        now[i] = sounds[i].load();

    if (const auto seek = seekTo.exchange (-1); seek >= 0)
        position = seek;

    auto wanted = playing.load() ? slot.load() : -1;
    if (wanted >= 0 && (now[(size_t)wanted] == nullptr || position >= now[(size_t)wanted]->getNumSamples()))
    {
        // Nothing (more) to play: stopped; the end leaves the player at the start again.
        if (now[(size_t)wanted] != nullptr)
        {
            position = 0;
            lastSlot = -1; // it ended in its own silence: nothing to fade out (not the start, where it is now)
        }
        playing.store (false);
        wanted = -1;
    }

    const auto fade = std::min (numSamples, fadeSamples);
    if (wanted != lastSlot)
    {
        if (lastSlot >= 0)
            add (now[(size_t)lastSlot], position, outputs, numChannels, fade, 1.0f, 0.0f, fade);
        if (wanted >= 0)
            add (now[(size_t)wanted], position, outputs, numChannels, numSamples, 0.0f, 1.0f, fade);
    }
    else if (wanted >= 0)
        add (now[(size_t)wanted], position, outputs, numChannels, numSamples, 1.0f, 1.0f, 0);

    if (wanted >= 0)
        position += numSamples;
    lastSlot = wanted;
    shownPosition.store (position);
    mixing.store (false);
}

} // namespace spinus::engine
