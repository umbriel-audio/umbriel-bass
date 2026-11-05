// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "Tone3000Brand.h"

#include "ThemeLookAndFeel.h"
#include "net/HostPolicy.h"

namespace umbriel::ui
{
void Tone3000Brand::drawWordmark(juce::Graphics& g, juce::Rectangle<float> area, juce::Colour colour,
                                 juce::Justification justification)
{
    // Pending official assets: a plain bold, slightly tracked wordmark.
    const auto height = juce::jlimit(9.0f, 22.0f, area.getHeight() * 0.62f);
    g.setColour(colour);
    g.setFont(juce::FontOptions(height).withStyle("Bold").withKerningFactor(0.06f));
    g.drawFittedText(name, area.toNearestInt(), justification, 1, 0.7f);
}

void Tone3000Brand::drawMark(juce::Graphics& g, juce::Rectangle<float> area, juce::Colour colour)
{
    const auto badge = area.withSizeKeepingCentre(juce::jmin(area.getWidth(), area.getHeight() * 1.9f),
                                                  juce::jmin(area.getHeight(), 14.0f));
    g.setColour(colour);
    g.drawRoundedRectangle(badge.reduced(0.5f), 2.5f, 1.0f);
    g.setFont(juce::FontOptions(juce::jmax(7.0f, badge.getHeight() - 5.0f)).withStyle("Bold"));
    g.drawText("T3K", badge, juce::Justification::centred, false);
}

bool Tone3000Brand::isTonePageUrl(const juce::String& url)
{
    return url.isNotEmpty() && umbriel::net::checkUrl(url).isEmpty();
}

Tone3000Button::Tone3000Button() : juce::Button(Tone3000Brand::name)
{
    setTooltip("Browse TONE3000 for a capture");
}

void Tone3000Button::setActionText(const juce::String& text)
{
    if (actionText == text)
        return;
    actionText = text;
    repaint();
}

void Tone3000Button::paintButton(juce::Graphics& g, bool highlighted, bool down)
{
    auto bounds = getLocalBounds().toFloat().reduced(0.5f);
    const auto ink = tokenColour(*this, isEnabled() ? Token::ink : Token::inkMuted);
    g.setColour(tokenColour(*this, down ? Token::surfaceSunken : Token::surfaceRaised)
                    .interpolatedWith(tokenColour(*this, Token::accent), highlighted && isEnabled() ? 0.12f : 0.0f));
    g.fillRoundedRectangle(bounds, 4.0f);
    g.setColour(tokenColour(*this, Token::outline));
    g.drawRoundedRectangle(bounds, 4.0f, 1.0f);
    auto inner = bounds.reduced(6.0f, 2.0f);
    if (actionText.isEmpty())
    {
        Tone3000Brand::drawWordmark(g, inner, ink);
        return;
    }
    Tone3000Brand::drawMark(g, inner.removeFromLeft(26.0f), ink);
    inner.removeFromLeft(4.0f);
    g.setColour(ink);
    g.setFont(juce::FontOptions(12.0f));
    g.drawFittedText(actionText, inner.toNearestInt(), juce::Justification::centredLeft, 1, 0.7f);
}
} // namespace umbriel::ui
