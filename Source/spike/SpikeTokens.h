// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

// UI spike (N17): one table of semantic design tokens drives both editors. The native editor reads it through
// TokenLookAndFeel; the web editor gets it as CSS custom properties (the resource provider serves toCss() as
// /theme.css), so the two can't drift. A skin would replace this table (or the CSS file) and nothing else.

#include <juce_graphics/juce_graphics.h>

namespace umbriel::spike::tokens
{
struct ColourToken
{
    const char* name; // CSS custom property name without the leading "--"
    juce::uint32 argb;
};

// Warm stone + brass. Placeholder palette, not brand assets.
inline constexpr ColourToken colours[] = {
    { "surface", 0xffd7cfc0 },        // stone
    { "surface-raised", 0xffe5ded2 },
    { "surface-sunken", 0xffc3b9a7 },
    { "ink", 0xff2b2620 },
    { "ink-muted", 0xff5e554a },
    { "accent", 0xffb08d57 },         // brass
    { "accent-strong", 0xff86683a },
    { "knob-track", 0xffa99f8d },
    { "meter-low", 0xff7d8f5e },
    { "meter-hot", 0xffb5543a },
    { "sonar-floor", 0xff1f1b16 },
    { "sonar-mid", 0xffb08d57 },
    { "sonar-peak", 0xfff3ead8 },
};

inline constexpr float radius = 6.0f;
inline constexpr float knobStroke = 4.0f;

inline juce::Colour colour(const char* name)
{
    for (const auto& token : colours)
        if (juce::String(token.name) == name)
            return juce::Colour(token.argb);
    jassertfalse; // unknown token
    return juce::Colours::magenta;
}

// Sonar colour map, shared by both editors: floor -> brass -> pale stone.
inline juce::Colour sonarColour(float level)
{
    level = juce::jlimit(0.0f, 1.0f, level);
    if (level < 0.5f)
        return colour("sonar-floor").interpolatedWith(colour("sonar-mid"), level * 2.0f);
    return colour("sonar-mid").interpolatedWith(colour("sonar-peak"), (level - 0.5f) * 2.0f);
}

inline juce::String toCss()
{
    juce::String css = ":root {\n";
    for (const auto& token : colours)
        css << "  --" << token.name << ": #" << juce::Colour(token.argb).toDisplayString(false).toLowerCase() << ";\n";
    css << "  --radius: " << radius << "px;\n";
    css << "  --knob-stroke: " << knobStroke << "px;\n";
    css << "}\n";
    return css;
}
} // namespace umbriel::spike::tokens
