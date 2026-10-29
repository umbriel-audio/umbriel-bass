// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "ThemeLookAndFeel.h"

namespace umbriel::ui
{
ThemeLookAndFeel::ThemeLookAndFeel(ThemeVariant initial) : variant(initial)
{
    setVariant(initial);
}

void ThemeLookAndFeel::setVariant(ThemeVariant newVariant)
{
    variant = newVariant;
    const auto& t = tokens();

    setColourScheme(ColourScheme(t[Token::surface], t[Token::surfaceRaised], t[Token::surfaceRaised], t[Token::outline],
                      t[Token::ink], t[Token::accent], t[Token::ink], t[Token::accent], t[Token::ink]));

    setColour(juce::ResizableWindow::backgroundColourId, t[Token::surface]);
    setColour(juce::Label::textColourId, t[Token::ink]);
    setColour(juce::Slider::textBoxTextColourId, t[Token::ink]);
    setColour(juce::Slider::textBoxOutlineColourId, juce::Colours::transparentBlack);
    setColour(juce::Slider::textBoxBackgroundColourId, t[Token::surfaceRaised]);
    setColour(juce::Slider::textBoxHighlightColourId, t[Token::accent].withAlpha(0.4f));
    setColour(juce::Slider::rotarySliderFillColourId, t[Token::accent]);
    setColour(juce::Slider::rotarySliderOutlineColourId, t[Token::knobTrack]);
    setColour(juce::Slider::thumbColourId, t[Token::accent]);
    setColour(juce::ToggleButton::textColourId, t[Token::ink]);
    setColour(juce::ToggleButton::tickColourId, t[Token::accentStrong]);
    setColour(juce::ToggleButton::tickDisabledColourId, t[Token::inkMuted]);
    setColour(juce::ComboBox::backgroundColourId, t[Token::surfaceRaised]);
    setColour(juce::ComboBox::textColourId, t[Token::ink]);
    setColour(juce::ComboBox::outlineColourId, t[Token::knobTrack]);
    setColour(juce::ComboBox::arrowColourId, t[Token::accentStrong]);
    setColour(juce::ComboBox::focusedOutlineColourId, t[Token::accent]);
    setColour(juce::PopupMenu::backgroundColourId, t[Token::surfaceRaised]);
    setColour(juce::PopupMenu::textColourId, t[Token::ink]);
    setColour(juce::PopupMenu::highlightedBackgroundColourId, t[Token::accent]);
    setColour(juce::PopupMenu::highlightedTextColourId, t[Token::surfaceSunken]);
    setColour(juce::TextButton::buttonColourId, t[Token::surfaceRaised]);
    setColour(juce::TextButton::buttonOnColourId, t[Token::accent]);
    setColour(juce::TextButton::textColourOffId, t[Token::ink]);
    setColour(juce::TextButton::textColourOnId, t[Token::surfaceSunken]);
    setColour(juce::TooltipWindow::backgroundColourId, t[Token::surfaceRaised]);
    setColour(juce::TooltipWindow::textColourId, t[Token::ink]);
    setColour(juce::TooltipWindow::outlineColourId, t[Token::outline]);
    setColour(juce::ScrollBar::thumbColourId, t[Token::knobTrack]);
    setColour(juce::TextEditor::backgroundColourId, t[Token::surfaceRaised]);
    setColour(juce::TextEditor::textColourId, t[Token::ink]);
    setColour(juce::CaretComponent::caretColourId, t[Token::accentStrong]);
}

void ThemeLookAndFeel::drawRotarySlider(juce::Graphics& g, int x, int y, int width, int height, float sliderPos,
                                        float startAngle, float endAngle, juce::Slider& slider)
{
    const auto& t = tokens();
    const auto bounds = juce::Rectangle<int>(x, y, width, height).toFloat().reduced(knobStroke);
    const float radius = juce::jmin(bounds.getWidth(), bounds.getHeight()) / 2.0f;
    if (radius < 6.0f)
        return;
    const auto centre = bounds.getCentre();
    const float angle = startAngle + sliderPos * (endAngle - startAngle);
    const float arcRadius = radius - knobStroke / 2.0f;
    const juce::PathStrokeType stroke(knobStroke, juce::PathStrokeType::curved, juce::PathStrokeType::rounded);
    const float alpha = slider.isEnabled() ? 1.0f : 0.4f;

    juce::Path track;
    track.addCentredArc(centre.x, centre.y, arcRadius, arcRadius, 0.0f, startAngle, endAngle, true);
    g.setColour(t[Token::knobTrack].withMultipliedAlpha(alpha));
    g.strokePath(track, stroke);

    if (slider.isEnabled())
    {
        juce::Path value;
        value.addCentredArc(centre.x, centre.y, arcRadius, arcRadius, 0.0f, startAngle, angle, true);
        g.setColour(t[Token::accent]);
        g.strokePath(value, stroke);
    }

    const float capRadius = arcRadius - knobStroke * 2.0f;
    g.setColour(t[Token::surfaceRaised].withMultipliedAlpha(alpha));
    g.fillEllipse(centre.x - capRadius, centre.y - capRadius, capRadius * 2.0f, capRadius * 2.0f);
    if (slider.isEnabled())
    {
        g.setColour(t[Token::ink]);
        g.drawLine(juce::Line<float>(centre, centre.getPointOnCircumference(capRadius * 0.85f, angle)), 2.5f);
    }

    if (slider.hasKeyboardFocus(true))
    {
        g.setColour(t[Token::accentStrong]);
        g.drawEllipse(bounds, 1.5f);
    }
}
} // namespace umbriel::ui
