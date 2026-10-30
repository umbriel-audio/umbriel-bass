// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

// Design tokens: every colour and size the editor draws with comes from one of these two tables (light and dark),
// read through ThemeLookAndFeel. A skin replaces the tables and nothing else. Warm stone + brass is a placeholder
// palette, not brand assets.

#include <array>

#include <juce_gui_basics/juce_gui_basics.h>

namespace umbriel::ui
{
enum class ThemeVariant
{
    light,
    dark
};

enum class Token
{
    surface,       // editor background (stone)
    surfaceRaised, // module panels, text boxes
    surfaceSunken, // hero display, meter wells
    ink,           // text
    inkMuted,      // secondary text, placeholders
    accent,        // brass: knob value arcs, highlights
    accentStrong,  // focus rings, active toggles
    knobTrack,     // knob track, outlines
    outline,       // panel borders
    meterLow,
    meterHot,
    warning,       // NaN flag, missing files
    bandClean,     // N19: the hero display's clean band (cool)
    bandAmp,       // N19: the hero display's amp band (warm)
    numTokens
};

struct ThemeTokens
{
    std::array<juce::uint32, (size_t) Token::numTokens> argb;

    juce::Colour operator[](Token token) const { return juce::Colour(argb[(size_t) token]); }
};

inline constexpr float cornerRadius = 6.0f;
inline constexpr float knobStroke = 4.0f;

inline const ThemeTokens& tokensFor(ThemeVariant variant)
{
    static const ThemeTokens light { {
        0xffd7cfc0, // surface
        0xffe5ded2, // surfaceRaised
        0xffc3b9a7, // surfaceSunken
        0xff2b2620, // ink
        0xff6a6054, // inkMuted
        0xffb08d57, // accent
        0xff86683a, // accentStrong
        0xffa99f8d, // knobTrack
        0xffb9ae9b, // outline
        0xff7d8f5e, // meterLow
        0xffb5543a, // meterHot
        0xffb5543a, // warning
        0xff2f7f8c, // bandClean
        0xffc07a2c, // bandAmp
    } };
    static const ThemeTokens dark { {
        0xff23201b, // surface
        0xff2f2a24, // surfaceRaised
        0xff181612, // surfaceSunken
        0xffece4d6, // ink
        0xffa59a89, // inkMuted
        0xffc9a46a, // accent
        0xffe2c08a, // accentStrong
        0xff4c443a, // knobTrack
        0xff3e382f, // outline
        0xff8fa26a, // meterLow
        0xffd0684a, // meterHot
        0xffe07a52, // warning
        0xff5cc3cf, // bandClean
        0xffe8a04e, // bandAmp
    } };
    return variant == ThemeVariant::dark ? dark : light;
}
} // namespace umbriel::ui
