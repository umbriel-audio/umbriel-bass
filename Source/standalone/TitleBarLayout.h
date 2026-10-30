// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

// Lays out the standalone window's title bar: JUCE's Options button, the Safe DI / True DI / Tuner Mute switches and
// the input picker on the left, the window buttons on the right, and between them the space the window title is drawn
// in. The "no signal on this input" hint, when it shows, takes the start of that space and the title gets what's left
// (or isn't drawn at all), so nothing ever overlaps the title or the window buttons, at any window width. Plain
// arithmetic in window coordinates, so the tests check it headlessly.

#include <vector>

#include <juce_graphics/juce_graphics.h>

namespace umbriel::standalone
{
struct TitleBarInput
{
    int windowWidth = 0;
    int titleBarHeight = 26;
    int leftStart = 74;               // just right of JUCE's Options button (8 + 60 + 6)
    std::vector<int> switchWidths;    // each switch's best width for the bar's button height
    int pickerWidth = 150;            // the picker's preferred width (it shrinks before anything overlaps)
    int windowButtonsLeft = 0;        // x of the leftmost window button on the right; windowWidth when none
    int titleTextWidth = 0;           // the window name in the title bar's font
    int hintWidth = 0;                // the hint text's width in its font
    bool hintShown = false;
};

struct TitleBarLayout
{
    std::vector<juce::Rectangle<int>> switches;
    juce::Rectangle<int> picker, hint;
    juce::Rectangle<int> titleSpace; // where the title may be drawn (DocumentWindow centres it within this space)
    bool titleShown = true;          // false while the hint leaves too little room for the whole title
};

inline constexpr float hintFontHeight = 13.0f;

// Text widths as drawn: the title in LookAndFeel_V4's title-bar font (65 % of the bar's height), the hint in its
// label (plus the label's default 5 px side borders). A little slack covers font metric differences.
inline int titleTextWidthFor(const juce::String& title, int titleBarHeight)
{
    return juce::GlyphArrangement::getStringWidthInt(juce::Font(juce::FontOptions((float) titleBarHeight * 0.65f)),
                                                     title)
         + 4;
}

inline int hintWidthFor(const juce::String& hint)
{
    return juce::GlyphArrangement::getStringWidthInt(juce::Font(juce::FontOptions(hintFontHeight)), hint) + 14;
}

inline TitleBarLayout layoutTitleBar(const TitleBarInput& in)
{
    constexpr int top = 6, gap = 4, groupGap = 8, edgeMargin = 6;
    const int buttonHeight = juce::jmax(0, in.titleBarHeight - 8);
    const int right = juce::jmax(in.leftStart, juce::jmin(in.windowWidth, in.windowButtonsLeft) - edgeMargin);
    const auto clampedRect = [right](int x, int y, int width, int height)
    {
        x = juce::jmin(x, right);
        return juce::Rectangle<int>(x, y, juce::jlimit(0, right - x, width), height);
    };

    TitleBarLayout layout;
    int x = in.leftStart;
    for (const int width : in.switchWidths)
    {
        layout.switches.push_back(clampedRect(x, top, width, buttonHeight));
        x = layout.switches.back().getRight() + gap;
    }
    layout.picker = clampedRect(x + groupGap, top, in.pickerWidth, buttonHeight);
    x = layout.picker.getRight() + groupGap;

    if (in.hintShown)
    {
        layout.hint = clampedRect(x, top - 2, in.hintWidth, buttonHeight + 4);
        x = layout.hint.getRight() + groupGap;
    }
    layout.titleSpace = clampedRect(x, 0, right - x, in.titleBarHeight);
    // Without the hint the title is always drawn (shortened with an ellipsis if it must); with it, only when it fits.
    layout.titleShown = !in.hintShown || layout.titleSpace.getWidth() >= in.titleTextWidth;
    return layout;
}
} // namespace umbriel::standalone
