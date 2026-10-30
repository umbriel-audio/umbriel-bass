// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "Theme.h"

namespace umbriel::ui
{
// LookAndFeel driven only by the theme tokens. setVariant() rewrites every JUCE colour ID it uses; the owner then
// calls sendLookAndFeelChange() so the components repaint.
class ThemeLookAndFeel : public juce::LookAndFeel_V4
{
public:
    explicit ThemeLookAndFeel(ThemeVariant initial = ThemeVariant::light);

    void setVariant(ThemeVariant variant);
    ThemeVariant getVariant() const noexcept { return variant; }
    const ThemeTokens& tokens() const noexcept { return tokensFor(variant); }
    juce::Colour colour(Token token) const { return tokens()[token]; }

    void drawRotarySlider(juce::Graphics&, int x, int y, int width, int height, float sliderPos, float startAngle,
                          float endAngle, juce::Slider&) override;
    // The same token focus ring on buttons, toggles and choice boxes as on knobs (keyboard focus only).
    void drawButtonBackground(juce::Graphics&, juce::Button&, const juce::Colour& background, bool highlighted,
                              bool down) override;
    void drawToggleButton(juce::Graphics&, juce::ToggleButton&, bool highlighted, bool down) override;
    void drawComboBox(juce::Graphics&, int width, int height, bool down, int buttonX, int buttonY, int buttonW,
                      int buttonH, juce::ComboBox&) override;
    void drawFocusRing(juce::Graphics&, juce::Rectangle<float> area, float corner = cornerRadius) const;
    // Whether a control shows the focus ring (it has keyboard focus). A seam for tests, which can't count on the OS
    // focusing a window on a headless machine.
    virtual bool showsFocusRing(juce::Component& component) const { return component.hasKeyboardFocus(true); }

private:
    ThemeVariant variant;
};

// The ThemeLookAndFeel a component draws with, or null when it sits under some other LookAndFeel.
inline const ThemeLookAndFeel* themeOf(juce::Component& component)
{
    return dynamic_cast<const ThemeLookAndFeel*>(&component.getLookAndFeel());
}

// A token colour for a component, falling back to the light theme outside a ThemeLookAndFeel.
inline juce::Colour tokenColour(juce::Component& component, Token token)
{
    if (const auto* theme = themeOf(component))
        return theme->colour(token);
    return tokensFor(ThemeVariant::light)[token];
}
} // namespace umbriel::ui
