#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

#include <array>
#include <cmath>

/** The Spinus colour palette: every colour the UI draws comes from here, from the theme (`Theme`, the roles
    a user can change in a theme file) or from the colours a user picks for channels, patterns, tracks and
    inserts (`ColourMenu`). The guide is docs/dev/colours.md; `[palette]` tests keep src/ui free of other
    literal colours and keep text readable. */
namespace spinus::ui::palette
{

/** Text on a light surface (a light channel colour, a white piano key). */
inline constexpr juce::uint32 ink = 0xff15171b;
/** Text on a dark surface that has no theme role (a dark channel colour). */
inline constexpr juce::uint32 paper = 0xfff3f4f6;

/** WCAG contrast ratio of two opaque colours (1 to 21). Body text needs 4.5 (WCAG AA). */
inline float contrast (juce::Colour a, juce::Colour b)
{
    const auto luminance = [] (juce::Colour c)
    {
        const auto channel = [] (juce::uint8 v)
        {
            const auto x = (double)v / 255.0;
            return x <= 0.03928 ? x / 12.92 : std::pow ((x + 0.055) / 1.055, 2.4);
        };
        return 0.2126 * channel (c.getRed()) + 0.7152 * channel (c.getGreen()) + 0.0722 * channel (c.getBlue());
    };
    const auto la = luminance (a), lb = luminance (b);
    return (float)((juce::jmax (la, lb) + 0.05) / (juce::jmin (la, lb) + 0.05));
}

/** Text that reads on a coloured surface (a channel's name, a clip, a badge): `ink` or `paper`, whichever
    stands out more. */
inline juce::Colour textOn (juce::Colour surface)
{
    const auto opaque = surface.withAlpha (1.0f);
    return contrast (juce::Colour (ink), opaque) >= contrast (juce::Colour (paper), opaque) ? juce::Colour (ink)
                                                                                            : juce::Colour (paper);
}

/** Black at `alpha`: darkens what is under it whatever its colour (a clip's waveform and note picture, the
    area outside a clip or pattern, a drop shadow). */
inline juce::Colour shade (float alpha) { return juce::Colour (0xff000000).withAlpha (alpha); }

/** Piano keys look like a piano's in every theme. */
namespace keys
{
inline constexpr juce::uint32 white = 0xffe8e8e8, black = 0xff1a1a1a;
/** A key that plays nothing (Learn this instrument; greyed in the Piano Roll's keyboard). */
inline constexpr juce::uint32 unused = 0xff7a7a7a, unusedBlack = 0xff303030;
} // namespace keys

/** The colour of each family of parts (one colour per family, shared by its channels, patterns and Playlist
    tracks). Spinus colours nothing by itself: agents use these, as the spinus skill tells them
    (skills/spinus/SKILL.md, kept equal by a test). */
struct Family
{
    const char* name;
    juce::uint32 argb;
};

inline constexpr std::array<Family, 10> families { {
    { "Drums", 0xffd65c5c },
    { "Bass", 0xffd68a4a },
    { "Guitars", 0xffd6b84a },
    { "Keys", 0xff5cb8d6 },
    { "Pads", 0xff8a7cd6 },
    { "Leads", 0xff5cd6a0 },
    { "Arps", 0xff5c8ad6 },
    { "Synths", 0xff6c9fd6 },
    { "FX", 0xffa8a8a8 },
    { "Textures", 0xff7fa88a },
} };

} // namespace spinus::ui::palette
