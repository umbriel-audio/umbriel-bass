// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

// The Umbriel mark (N3, 2026-11-05): the "Low orbit" sigil with the Current (lead) moon. An ivory orbit ring open at
// the bottom, a horizon, Uranus as the centre dot, and Umbriel in teal at the lowest point of its orbit, outlined with
// a lit crescent at 45 degrees. Three cuts: full (64 px and up: inner orbit and ticks), bold (thicker lines, no
// details) and a hand-hinted 16 px pixel cut. Geometry from mockups/brand/v2/N3-final.html (sigilInner), in a
// -50..50 design box.

#include <juce_gui_basics/juce_gui_basics.h>

namespace umbriel::ui::brand
{
enum class SigilCut
{
    full,   // >= 64 px
    bold,   // smaller vector sizes
    pixel16 // the hand-hinted bitmap cut, drawn on whole pixels (16 px, or whole multiples of it)
};

// The cut for a sigil drawn `px` device pixels square.
SigilCut cutForSize(float px);

// Draws the sigil filling `area` (centred square). `line` is the orbit system (ivory), `moon` the moon (teal).
void drawSigil(juce::Graphics&, juce::Rectangle<float> area, juce::Colour line, juce::Colour moon, SigilCut cut);
inline void drawSigil(juce::Graphics& g, juce::Rectangle<float> area, juce::Colour line, juce::Colour moon)
{
    drawSigil(g, area, line, moon, cutForSize(juce::jmin(area.getWidth(), area.getHeight())));
}

// The 16 px cut, one string per row: '.' clear, 'o' line colour, 't' moon colour.
const char* const* pixelSigilRows();

// Renders the sigil (or the app icon: the sigil on an anodised rounded square) into a new ARGB image.
juce::Image renderSigil(int px, juce::Colour line, juce::Colour moon, juce::Colour background = {});
juce::Image renderAppIcon(int px);

inline const juce::Colour ivory { 0xffeeece6 }, teal { 0xff86cfc4 }, anodised { 0xff151618 };

// "UMBRIEL" + smaller "BASS": horizontal (sigil, UMBRIEL, BASS on one line: the header) or stacked (sigil over
// UMBRIEL over BASS: about box, first run). Colours come from the theme tokens.
class BrandLockup : public juce::Component
{
public:
    enum class Layout
    {
        horizontal,
        stacked
    };
    explicit BrandLockup(Layout layout = Layout::horizontal);

    void setLayout(Layout newLayout);
    Layout getLayout() const noexcept { return layout; }
    // The width a horizontal lockup needs at a given height (its sigil is as tall as the component).
    static int preferredWidthForHeight(int height);

    void paint(juce::Graphics&) override;
    std::unique_ptr<juce::AccessibilityHandler> createAccessibilityHandler() override;

private:
    Layout layout;
};
} // namespace umbriel::ui::brand
