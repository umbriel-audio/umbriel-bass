// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "Brand.h"

#include <cmath>

#include "ThemeLookAndFeel.h"

namespace umbriel::ui::brand
{
namespace
{
float deg(float degrees) { return juce::degreesToRadians(degrees); }

// An arc of the orbit circle (centre 0,0) open at the bottom, between the points at +/- `halfOpenDegrees` from the top.
juce::Path orbitArc(float radius, float edgeDegrees)
{
    juce::Path p;
    p.addCentredArc(0.0f, 0.0f, radius, radius, 0.0f, deg(-edgeDegrees), deg(edgeDegrees), true);
    return p;
}

juce::Path line(float x1, float y1, float x2, float y2)
{
    juce::Path p;
    p.startNewSubPath(x1, y1);
    p.lineTo(x2, y2);
    return p;
}

// The Current moon's lit crescent: the moon disc minus the same disc moved `offset` towards the upper right, so the
// lit sliver sits at the lower left.
juce::Path crescent(juce::Point<float> centre, float r, float offset)
{
    const float half = std::acos(offset / (2.0f * r));
    const float spread = juce::radiansToDegrees(half);
    juce::Path p;
    p.addCentredArc(centre.x, centre.y, r, r, 0.0f, deg(45.0f + spread), deg(405.0f - spread), true);
    const auto cut = centre.translated(offset * std::sqrt(0.5f), -offset * std::sqrt(0.5f));
    const auto angleOf = [&cut](juce::Point<float> point) { return std::atan2(point.x - cut.x, cut.y - point.y); };
    const auto start = centre.getPointOnCircumference(r, deg(405.0f - spread));
    const auto end = centre.getPointOnCircumference(r, deg(45.0f + spread));
    float from = angleOf(start), to = angleOf(end);
    // Back along the cutting circle's lower-left side.
    while (to > from)
        to -= juce::MathConstants<float>::twoPi;
    p.addCentredArc(cut.x, cut.y, r, r, 0.0f, from, to, false);
    p.closeSubPath();
    return p;
}

void strokeScaled(juce::Graphics& g, juce::Path path, float width, const juce::AffineTransform& toArea, float scale)
{
    path.applyTransform(toArea);
    g.strokePath(path, juce::PathStrokeType(width * scale, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
}

// Hand-hinted on a 16 x 16 grid: whole-pixel orbit, a one-pixel horizon across the full width, a 2 x 3 Uranus on it,
// and a 6 px moon with its crescent filled at the lower left (the one bright cluster under the ring).
const char* const pixelRows[16] = {
    "................",
    ".....oooooo.....",
    "...oo......oo...",
    "..o..........o..",
    "..o..........o..",
    ".o.....oo.....o.",
    "oooooooooooooooo",
    ".o.....oo.....o.",
    ".o............o.",
    "..o..........o..",
    "..o....tt....o..",
    "...o..t..t..o...",
    ".....t....t.....",
    ".....ttt..t.....",
    "......tttt......",
    ".......tt.......",
};
} // namespace

const char* const* pixelSigilRows()
{
    return pixelRows;
}

SigilCut cutForSize(float px)
{
    if (px < 20.0f)
        return SigilCut::pixel16;
    return px >= 64.0f ? SigilCut::full : SigilCut::bold;
}

void drawSigil(juce::Graphics& g, juce::Rectangle<float> area, juce::Colour lineColour, juce::Colour moon, SigilCut cut)
{
    const float side = juce::jmin(area.getWidth(), area.getHeight());
    if (side <= 0.0f)
        return;
    const auto square = juce::Rectangle<float>(side, side).withCentre(area.getCentre());

    if (cut == SigilCut::pixel16)
    {
        // Whole pixels only: at 16 px (or a whole multiple, from a whole-pixel origin) every edge lands on the grid.
        const float cell = side / 16.0f;
        for (int row = 0; row < 16; ++row)
            for (int col = 0; col < 16; ++col)
            {
                const char c = pixelRows[row][col];
                if (c == '.')
                    continue;
                g.setColour(c == 't' ? moon : lineColour);
                g.fillRect(square.getX() + (float) col * cell, square.getY() + (float) row * cell, cell, cell);
            }
        return;
    }

    const float k = side / 100.0f;
    const auto toArea = juce::AffineTransform::scale(k).translated(square.getCentreX(), square.getCentreY());
    const bool full = cut == SigilCut::full;

    g.setColour(lineColour);
    if (full)
    {
        strokeScaled(g, orbitArc(33.0f, 141.45f), 3.0f, toArea, k); // the orbit, open where the moon sits
        strokeScaled(g, line(-48.0f, -8.0f, 48.0f, -8.0f), 2.4f, toArea, k); // the horizon
        g.setColour(lineColour.withMultipliedAlpha(0.55f));
        strokeScaled(g, orbitArc(27.0f, 128.83f), 1.0f, toArea, k); // inner orbit
        g.setColour(lineColour.withMultipliedAlpha(0.8f));
        juce::Path ticks = line(0.0f, -44.0f, 0.0f, -49.0f);
        ticks.addPath(line(25.5f, -33.5f, 29.0f, -37.0f));
        ticks.addPath(line(-25.5f, -33.5f, -29.0f, -37.0f));
        strokeScaled(g, ticks, 1.4f, toArea, k);
        g.setColour(lineColour);
    }
    else
    {
        strokeScaled(g, orbitArc(33.0f, 135.92f), 5.5f, toArea, k);
        strokeScaled(g, line(-47.0f, -8.0f, 47.0f, -8.0f), 4.5f, toArea, k);
    }
    const float uranus = full ? 4.5f : 6.0f;
    juce::Path planet;
    planet.addEllipse(-uranus, -8.0f - uranus, uranus * 2.0f, uranus * 2.0f);
    g.fillPath(planet, toArea);

    // Umbriel at the lowest point of its orbit: an outlined disc with a lit crescent.
    const float r = full ? 12.0f : 12.5f;
    juce::Path disc;
    disc.addEllipse(-r, 25.0f - r, r * 2.0f, r * 2.0f);
    g.setColour(moon);
    strokeScaled(g, disc, full ? 1.6f : 3.4f, toArea, k);
    g.fillPath(crescent({ 0.0f, 25.0f }, r, full ? 5.0f : 7.0f), toArea);
}

juce::Image renderSigil(int px, juce::Colour lineColour, juce::Colour moon, juce::Colour background)
{
    juce::Image image(juce::Image::ARGB, px, px, true);
    {
        juce::Graphics g(image); // flushed when it goes, before the image is handed out
        if (!background.isTransparent())
            g.fillAll(background);
        drawSigil(g, image.getBounds().toFloat(), lineColour, moon);
    }
    return image;
}

juce::Image renderAppIcon(int px)
{
    juce::Image image(juce::Image::ARGB, px, px, true);
    const auto area = image.getBounds().toFloat();
    {
        juce::Graphics g(image); // flushed when it goes, before the image is handed out
        if (px <= 16)
        {
            // The hinted cut fills the whole 16 px square; the plate behind it is square so its edges stay crisp too.
            g.fillAll(anodised);
            drawSigil(g, area, ivory, teal, SigilCut::pixel16);
        }
        else
        {
            g.setColour(anodised);
            g.fillRoundedRectangle(area, (float) px * 0.2f);
            g.setColour(juce::Colours::white.withAlpha(0.06f));
            g.drawRoundedRectangle(area.reduced((float) px / 256.0f), (float) px * 0.2f,
                                   juce::jmax(1.0f, (float) px / 256.0f));
            drawSigil(g, area.reduced((float) px * 0.14f), ivory, teal);
        }
    }
    return image;
}

// ---- BrandLockup -----------------------------------------------------------------------------------------------
namespace
{
juce::Font wordmarkFont(float height)
{
    return juce::Font(juce::FontOptions(height).withKerningFactor(0.3f));
}

juce::Font subFont(float height)
{
    return juce::Font(juce::FontOptions(height, juce::Font::bold).withKerningFactor(0.42f));
}

constexpr float wordmarkScale = 0.62f, subScale = 0.34f, gapScale = 0.28f, subGapScale = 0.3f;
} // namespace

BrandLockup::BrandLockup(Layout l) : layout(l)
{
    setTitle("Umbriel Bass");
    setInterceptsMouseClicks(false, false);
}

void BrandLockup::setLayout(Layout newLayout)
{
    if (newLayout == layout)
        return;
    layout = newLayout;
    repaint();
}

int BrandLockup::preferredWidthForHeight(int height)
{
    const float h = (float) height;
    return juce::roundToInt(h + h * gapScale
                            + juce::GlyphArrangement::getStringWidth(wordmarkFont(h * wordmarkScale), "UMBRIEL")
                            + h * subGapScale + juce::GlyphArrangement::getStringWidth(subFont(h * subScale), "BASS"));
}

void BrandLockup::paint(juce::Graphics& g)
{
    const auto ink = tokenColour(*this, Token::ink), moon = tokenColour(*this, Token::accent),
               sub = tokenColour(*this, Token::inkMuted);
    auto area = getLocalBounds().toFloat();
    if (area.isEmpty())
        return;

    if (layout == Layout::horizontal)
    {
        const float h = area.getHeight();
        drawSigil(g, area.removeFromLeft(h), ink, moon);
        area.removeFromLeft(h * gapScale);
        const auto mark = wordmarkFont(h * wordmarkScale);
        const float baseline = area.getCentreY() + mark.getAscent() * 0.36f; // caps centred on the sigil
        g.setColour(ink);
        g.setFont(mark);
        g.drawSingleLineText("UMBRIEL", juce::roundToInt(area.getX()), juce::roundToInt(baseline));
        area.removeFromLeft(juce::GlyphArrangement::getStringWidth(mark, "UMBRIEL") + h * subGapScale);
        g.setColour(sub);
        g.setFont(subFont(h * subScale));
        g.drawSingleLineText("BASS", juce::roundToInt(area.getX()), juce::roundToInt(baseline));
        return;
    }

    // Stacked: sigil over UMBRIEL over BASS, centred.
    const float sigil = juce::jmin(area.getWidth() * 0.6f, area.getHeight() * 0.6f);
    const float markHeight = sigil * 0.3f, subHeight = juce::jmax(9.0f, sigil * 0.12f);
    const float total = sigil + sigil * 0.2f + markHeight + sigil * 0.09f + subHeight;
    auto column = area.withSizeKeepingCentre(area.getWidth(), total);
    drawSigil(g, column.removeFromTop(sigil).withSizeKeepingCentre(sigil, sigil), ink, moon);
    column.removeFromTop(sigil * 0.2f);
    g.setColour(ink);
    g.setFont(wordmarkFont(markHeight));
    g.drawText("UMBRIEL", column.removeFromTop(markHeight), juce::Justification::centred, false);
    column.removeFromTop(sigil * 0.09f);
    g.setColour(sub);
    g.setFont(subFont(subHeight));
    g.drawText("BASS", column.removeFromTop(subHeight), juce::Justification::centred, false);
}

std::unique_ptr<juce::AccessibilityHandler> BrandLockup::createAccessibilityHandler()
{
    return std::make_unique<juce::AccessibilityHandler>(*this, juce::AccessibilityRole::image);
}
} // namespace umbriel::ui::brand
