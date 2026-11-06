// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

// Design tokens: every colour the editor draws with comes from one of these two tables, read through
// ThemeLookAndFeel. A skin replaces the tables and nothing else. N3 (2026-11-05): black anodised face, black glass
// windows, moon knobs, teal #86CFC4 as the Umbriel colour. Dark is the product theme; the light table ("silver") is
// only tokens, offered as a Settings option.

#include <array>
#include <cmath>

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
    surface,       // the anodised face (editor background)
    surfaceRaised, // bezels, module panels, text boxes
    surfaceSunken, // wells: meter wells, recessed areas
    ink,           // values and primary text
    inkMuted,      // secondary text, captions, placeholders
    accent,        // the Umbriel teal: lit lamps, selection, live values
    accentStrong,  // keyboard focus rings only
    knobTrack,     // unlit knob ticks, slider tracks
    outline,       // panel borders, engraved dividers
    meterLow,      // meter segments
    meterHot,      // a meter at the top, limiter lamp
    warning,       // missing files, attention (amber)
    bandClean,     // the clean band (low end window, chain row)
    bandAmp,       // the amp band
    // ---- N3 additions ----
    glass,           // black glass windows (low end window, graphs, tuner)
    engrave,         // engraved labels (the label tier: station names, knob captions, key text)
    accentDim,       // teal at rest: unlit selection, graph fills
    alert,           // errors, clipping, NaN guard
    knobTrackLit,    // lit knob ticks (the value)
    outlineStrong,   // bezel highlight, key outlines on hover
    bandCleanSignal, // the clean band's signal line on the chain row
    bandAmpSignal,   // the amp band's signal line
    keyTop,          // machined key gradient, top
    keyBottom,       // machined key gradient, bottom
    keyHighlight,    // the key's top edge highlight
    keyEdge,         // the key's dark outline
    lampOff,         // an unlit lamp
    knurl,           // moon knob: knurled edge
    knurlHi,         // moon knob: knurl ridges, lit
    knurlLo,         // moon knob: knurl ridges, shaded
    knobRim,         // moon knob: outer rim
    sphereHi,        // moon knob face: lit (upper left)
    sphereMid,
    sphereLo,
    crescent,  // moon knob face: the fixed dark-moon crescent
    pointer,   // moon knob pointer (ivory)
    meterGround, // the unlit meter channel
    numTokens
};

struct ThemeTokens
{
    std::array<juce::uint32, (size_t) Token::numTokens> argb;

    juce::Colour operator[](Token token) const { return juce::Colour(argb[(size_t) token]); }
};

inline constexpr float cornerRadius = 3.0f;
inline constexpr float knobStroke = 4.0f;

// Text tiers: tokens that carry text a player has to read, and the grounds they sit on. The "Look" tests hold every
// pair to WCAG AA (4.5:1) in both tables.
inline constexpr Token textTokens[] { Token::ink, Token::inkMuted, Token::engrave, Token::accent, Token::warning,
                                      Token::alert };
inline constexpr Token groundTokens[] { Token::surface, Token::surfaceRaised, Token::surfaceSunken, Token::glass };

inline const ThemeTokens& tokensFor(ThemeVariant variant)
{
    static const ThemeTokens light { {
        0xffc6c8ca, // surface (silver anodised)
        0xffd3d5d7, // surfaceRaised
        0xffbdc0c3, // surfaceSunken
        0xff111314, // ink
        0xff3a3e42, // inkMuted
        0xff0b544c, // accent (deep teal: readable on silver)
        0xff00302a, // accentStrong
        0xff9a9ea2, // knobTrack
        0xffa9acaf, // outline
        0xff2a2d30, // meterLow
        0xff8a2218, // meterHot
        0xff5e3d00, // warning
        0xff1f6a61, // bandClean
        0xff6e6249, // bandAmp
        0xffdcdedf, // glass
        0xff2a2e32, // engrave
        0xff8fb8b2, // accentDim
        0xff7e1d14, // alert
        0xff1c1e20, // knobTrackLit
        0xff8e9296, // outlineStrong
        0xff4f8a82, // bandCleanSignal
        0xff9a8f74, // bandAmpSignal
        0xffe2e4e6, // keyTop
        0xffc9cbcd, // keyBottom
        0xfff4f5f6, // keyHighlight
        0xff8e9296, // keyEdge
        0xffa3a7ab, // lampOff
        0xff202326, // knurl (the knobs stay black on silver)
        0xff3e4246, // knurlHi
        0xff0b0c0d, // knurlLo
        0xff050606, // knobRim
        0xff8c9195, // sphereHi
        0xff4c5155, // sphereMid
        0xff2a2d30, // sphereLo
        0xff070809, // crescent
        0xfff4f2ec, // pointer
        0xffa9acaf, // meterGround
    } };
    static const ThemeTokens dark { {
        0xff151618, // surface (black anodised)
        0xff1d1f22, // surfaceRaised
        0xff0f1011, // surfaceSunken
        0xffeeece6, // ink (ivory)
        0xff8e9296, // inkMuted
        0xff86cfc4, // accent (Umbriel teal)
        0xffbdeee6, // accentStrong
        0xff363a3e, // knobTrack
        0xff24272a, // outline
        0xffc9cdd0, // meterLow
        0xffe5675a, // meterHot
        0xffe3b35a, // warning
        0xff5fa59b, // bandClean (deep teal, as N3-final draws it)
        0xffe3d6bc, // bandAmp (warm ivory)
        0xff060708, // glass
        0xffa6aaae, // engrave
        0xff2f5a55, // accentDim
        0xffe5675a, // alert
        0xffb3b7bb, // knobTrackLit
        0xff33373b, // outlineStrong
        0xff36625c, // bandCleanSignal
        0xff5e5848, // bandAmpSignal
        0xff2a2d30, // keyTop
        0xff1c1e20, // keyBottom
        0xff3b3f43, // keyHighlight
        0xff090a0b, // keyEdge
        0xff2b2f32, // lampOff
        0xff202326, // knurl
        0xff3e4246, // knurlHi
        0xff0b0c0d, // knurlLo
        0xff050606, // knobRim
        0xff8c9195, // sphereHi
        0xff4c5155, // sphereMid
        0xff2a2d30, // sphereLo
        0xff070809, // crescent
        0xfff4f2ec, // pointer
        0xff0a0b0c, // meterGround
    } };
    return variant == ThemeVariant::dark ? dark : light;
}

// WCAG 2 contrast ratio between two opaque colours (1..21).
inline double contrastRatio(juce::Colour a, juce::Colour b)
{
    const auto luminance = [](juce::Colour c)
    {
        const auto channel = [](juce::uint8 v)
        {
            const double s = v / 255.0;
            return s <= 0.04045 ? s / 12.92 : std::pow((s + 0.055) / 1.055, 2.4);
        };
        return 0.2126 * channel(c.getRed()) + 0.7152 * channel(c.getGreen()) + 0.0722 * channel(c.getBlue());
    };
    const double la = luminance(a), lb = luminance(b);
    return (juce::jmax(la, lb) + 0.05) / (juce::jmin(la, lb) + 0.05);
}
} // namespace umbriel::ui
