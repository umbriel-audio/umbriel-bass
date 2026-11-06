// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "Contracts.h"
#include "Theme.h"

namespace umbriel::ui
{
// The outer box (knob plus its value ticks) each style::KnobSize is drawn for; layouts size knobs from these.
inline constexpr int knobBoxSize(style::KnobSize size)
{
    return size == style::KnobSize::large ? 96 : size == style::KnobSize::medium ? 72 : 40;
}

// A chip shows its effect's on/off lamp from this property (default: on); its toggle state is "page open".
inline const juce::Identifier chipLampProperty { "umbriel.chipLamp" };
inline void setChipLamp(juce::Button& chip, bool on)
{
    chip.getProperties().set(chipLampProperty, on);
    chip.repaint();
}

// LookAndFeel driven only by the theme tokens (N3: black anodised + black glass, moon knobs, machined keys).
// setVariant() rewrites every JUCE colour ID it uses; the owner then calls sendLookAndFeelChange() so the components
// repaint. Knob and key styles come from the style hooks in Contracts.h.
class ThemeLookAndFeel : public juce::LookAndFeel_V4
{
public:
    explicit ThemeLookAndFeel(ThemeVariant initial = ThemeVariant::dark);

    void setVariant(ThemeVariant variant);
    ThemeVariant getVariant() const noexcept { return variant; }
    const ThemeTokens& tokens() const noexcept { return tokensFor(variant); }
    juce::Colour colour(Token token) const { return tokens()[token]; }

    // ---- Type: JUCE's default sans, tracked out (no bundled face yet) --------------------------------------------
    // Engraved caps: station names, knob captions, key text (the caller upper-cases).
    static juce::Font labelFont(float height);
    // Readouts (values, units): the default monospaced face.
    static juce::Font valueFont(float height);
    // Plain running text (notes, menus).
    static juce::Font textFont(float height);

    // ---- Moon knob ---------------------------------------------------------------------------------------------
    void drawRotarySlider(juce::Graphics&, int x, int y, int width, int height, float sliderPos, float startAngle,
                          float endAngle, juce::Slider&) override;
    // The knob itself, for anything that draws one without a Slider. `bipolarCentre` < 0: ticks light from the start.
    void drawMoonKnob(juce::Graphics&, juce::Rectangle<float> box, float position, float startAngle, float endAngle,
                      style::KnobSize size, bool enabled, float bipolarCentre = -1.0f) const;

    // ---- Keys (style::KeyKind) ---------------------------------------------------------------------------------
    void drawButtonBackground(juce::Graphics&, juce::Button&, const juce::Colour& background, bool highlighted,
                              bool down) override;
    void drawButtonText(juce::Graphics&, juce::TextButton&, bool highlighted, bool down) override;
    juce::Font getTextButtonFont(juce::TextButton&, int buttonHeight) override;
    // ToggleButtons draw as latches: a key with a lamp.
    void drawToggleButton(juce::Graphics&, juce::ToggleButton&, bool highlighted, bool down) override;
    void drawKey(juce::Graphics&, juce::Rectangle<float> area, style::KeyKind kind, bool selected, bool lampOn,
                 bool highlighted, bool down, bool enabled) const;
    void drawKeyText(juce::Graphics&, juce::Rectangle<float> area, const juce::String& text, style::KeyKind kind,
                     bool selected, bool highlighted, bool enabled) const;

    // ---- Choice boxes, menus, text, scroll bars, tooltips -------------------------------------------------------
    void drawComboBox(juce::Graphics&, int width, int height, bool down, int buttonX, int buttonY, int buttonW,
                      int buttonH, juce::ComboBox&) override;
    juce::Font getComboBoxFont(juce::ComboBox&) override;
    void drawPopupMenuBackground(juce::Graphics&, int width, int height) override;
    void drawPopupMenuItem(juce::Graphics&, const juce::Rectangle<int>& area, bool isSeparator, bool isActive,
                           bool isHighlighted, bool isTicked, bool hasSubMenu, const juce::String& text,
                           const juce::String& shortcutKeyText, const juce::Drawable* icon,
                           const juce::Colour* textColour) override;
    juce::Font getPopupMenuFont() override;
    void fillTextEditorBackground(juce::Graphics&, int width, int height, juce::TextEditor&) override;
    void drawTextEditorOutline(juce::Graphics&, int width, int height, juce::TextEditor&) override;
    void drawScrollbar(juce::Graphics&, juce::ScrollBar&, int x, int y, int width, int height, bool vertical,
                       int thumbStart, int thumbSize, bool mouseOver, bool mouseDown) override;
    void drawTooltip(juce::Graphics&, const juce::String& text, int width, int height) override;

    // ---- Meters ------------------------------------------------------------------------------------------------
    // Segmented bar (2 px segments on a 3 px pitch, N3), lit up to `level` (0..1); a vertical meter's top segments
    // turn hot. Usable by any component.
    void drawSegmentedMeter(juce::Graphics&, juce::Rectangle<float> area, float level, bool vertical,
                            Token fill = Token::meterLow) const;
    void drawLevelMeter(juce::Graphics&, int width, int height, float level) override;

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

// A token colour for a component, falling back to the dark (product) theme outside a ThemeLookAndFeel.
inline juce::Colour tokenColour(juce::Component& component, Token token)
{
    if (const auto* theme = themeOf(component))
        return theme->colour(token);
    return tokensFor(ThemeVariant::dark)[token];
}
} // namespace umbriel::ui
