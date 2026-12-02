#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "engine/SamplePreview.h"

using namespace spinus;

namespace
{
/** A sound that is `value` everywhere (left; the right is its negative, to tell the sides apart). */
std::shared_ptr<const engine::MixPlayer::Sound> steady (float value, int length)
{
    auto sound = std::make_shared<engine::MixPlayer::Sound> (2, length);
    juce::FloatVectorOperations::fill (sound->getWritePointer (0), value, length);
    juce::FloatVectorOperations::fill (sound->getWritePointer (1), -value, length);
    return sound;
}

/** The next block as the audio thread mixes it. */
juce::AudioBuffer<float> block (engine::MixPlayer& player, int samples)
{
    juce::AudioBuffer<float> out (2, samples);
    out.clear();
    player.mix (out.getArrayOfWritePointers(), 2, samples);
    return out;
}

float biggestStep (const juce::AudioBuffer<float>& audio, float from)
{
    float biggest = 0.0f, last = from;
    for (int i = 0; i < audio.getNumSamples(); ++i)
    {
        biggest = std::max (biggest, std::abs (audio.getSample (0, i) - last));
        last = audio.getSample (0, i);
    }
    return biggest;
}
} // namespace

TEST_CASE ("The mix player switches between two sounds at the same place, without a click", "[engine][checkpoints]")
{
    engine::MixPlayer player;
    player.setSound (0, steady (0.5f, 48000));
    player.setSound (1, steady (-0.25f, 40000));

    // Silent until told to play.
    CHECK (block (player, 512).getMagnitude (0, 512) < 1.0e-9f);
    CHECK (player.getPosition() == 0);

    // The first sound fades in, then plays as it is, on both sides.
    player.play (0);
    auto out = block (player, 512);
    CHECK (out.getSample (0, 0) == Catch::Approx (0.0f).margin (0.01f));
    CHECK (out.getSample (0, 511) == Catch::Approx (0.5f));
    CHECK (out.getSample (1, 511) == Catch::Approx (-0.5f));
    CHECK (biggestStep (out, 0.0f) < 0.01f);
    CHECK (player.getPosition() == 512);

    // The other one: at once, from the same place, cross-faded.
    player.play (1);
    out = block (player, 512);
    CHECK (out.getSample (0, 511) == Catch::Approx (-0.25f));
    CHECK (biggestStep (out, 0.5f) < 0.01f);
    CHECK (player.getPosition() == 1024);
    CHECK (player.getSlot() == 1);

    // Stopped: fades out and stays where it is; playing again carries on from there.
    player.stop();
    out = block (player, 512);
    CHECK (out.getSample (0, 511) < 1.0e-9f);
    CHECK (biggestStep (out, -0.25f) < 0.01f);
    CHECK (player.getPosition() == 1024);
    CHECK (block (player, 512).getMagnitude (0, 512) < 1.0e-9f);

    // A jump, and the end of the shorter sound: it stops by itself, back at the start.
    player.setPosition (39900);
    CHECK (player.getPosition() == 39900);
    player.play (1);
    out = block (player, 512);
    CHECK (out.getSample (0, 99) == Catch::Approx (-0.25f * 99.0f / 256.0f).margin (0.01f));
    CHECK (out.getSample (0, 100) < 1.0e-9f); // past its end
    CHECK (player.isPlaying());
    CHECK (block (player, 512).getMagnitude (0, 512) < 1.0e-9f);
    CHECK_FALSE (player.isPlaying());
    CHECK (player.getPosition() == 0);

    // A sound taken out while it plays: silence, and the player stops.
    player.play (0);
    block (player, 512);
    player.setSound (0, nullptr);
    block (player, 512);
    CHECK_FALSE (player.isPlaying());
    CHECK (block (player, 512).getMagnitude (0, 512) < 1.0e-9f);
}

TEST_CASE ("The sample preview's output carries the mix player's sound", "[engine][checkpoints]")
{
    engine::SamplePreview preview; // no sound card: mixed by hand
    preview.getMixPlayer().setSound (0, steady (0.5f, 4800));
    preview.getMixPlayer().play (0);
    juce::AudioBuffer<float> out (2, 512);
    out.clear();
    preview.mix (out.getArrayOfWritePointers(), 2, 512);
    CHECK (out.getSample (0, 511) == Catch::Approx (0.5f));
    preview.getMixPlayer().setSound (0, nullptr);
}
