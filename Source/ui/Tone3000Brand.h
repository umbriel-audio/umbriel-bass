// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

// TONE3000 branding in one place (N22). The repository has no official TONE3000 logo assets yet, so the wordmark is
// plain text and the compact mark is a "T3K" badge, both drawn here and nowhere else: when TONE3000's assets arrive
// (separately licensed, not under AGPL), only these functions change. Every TONE3000 surface (the slot card's entry
// button and loaded-tone mark, the dialog, the Settings items) draws through them.

#include <juce_gui_basics/juce_gui_basics.h>

namespace umbriel::ui
{
struct Tone3000Brand
{
    static constexpr const char* name = "TONE3000";
    static constexpr const char* homeUrl = "https://www.tone3000.com";
    static juce::String poweredBy() { return "Powered by TONE3000"; }

    // The full wordmark (entry points), fitted into `area`.
    static void drawWordmark(juce::Graphics& g, juce::Rectangle<float> area, juce::Colour colour,
                             juce::Justification justification = juce::Justification::centred);
    // The compact mark (loaded-tone info and other small spots).
    static void drawMark(juce::Graphics& g, juce::Rectangle<float> area, juce::Colour colour);
    // An "Open on TONE3000" link only ever opens an HTTPS page on tone3000.com (the URL comes from the API).
    static bool isTonePageUrl(const juce::String& url);
};

// The slot card's entry: the wordmark, or a recovery action's text ("Download again", "Sign in to restore") beside the
// compact mark.
class Tone3000Button : public juce::Button
{
public:
    Tone3000Button();
    // Empty: the wordmark (browse).
    void setActionText(const juce::String& text);
    const juce::String& getActionText() const noexcept { return actionText; }
    void paintButton(juce::Graphics&, bool highlighted, bool down) override;

private:
    juce::String actionText;
};
} // namespace umbriel::ui
