// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "ThemeLookAndFeel.h"

namespace umbriel::ui
{
namespace
{
constexpr float disabledAlpha = 0.38f;

// Per-size geometry of the moon knob (N3-final.html, moon()), in base-layout pixels.
struct MoonGeometry
{
    float tickGap, tickLength, endTickExtra, faceInset, pointerWidth;
    int ticks;
    float knurlStepDegrees;
};

MoonGeometry moonGeometry(style::KnobSize size)
{
    switch (size)
    {
        case style::KnobSize::large: return { 5.0f, 4.0f, 2.2f, 3.6f, 2.0f, 28, 3.0f };
        case style::KnobSize::medium: return { 5.0f, 3.5f, 2.2f, 3.6f, 1.6f, 20, 4.0f };
        case style::KnobSize::small: break;
    }
    return { 3.5f, 2.6f, 2.2f, 2.6f, 1.4f, 12, 7.0f };
}

void addLine(juce::Path& path, juce::Point<float> a, juce::Point<float> b)
{
    path.startNewSubPath(a);
    path.lineTo(b);
}

void drawLamp(juce::Graphics& g, juce::Point<float> centre, float radius, juce::Colour colour)
{
    g.setColour(colour);
    g.fillEllipse(juce::Rectangle<float>(radius * 2.0f, radius * 2.0f).withCentre(centre));
}

void drawChevron(juce::Graphics& g, juce::Rectangle<float> area, juce::Colour colour, bool down)
{
    const auto c = area.getCentre();
    juce::Path p;
    if (down)
    {
        p.startNewSubPath(c.x - 4.0f, c.y - 2.0f);
        p.lineTo(c.x, c.y + 2.0f);
        p.lineTo(c.x + 4.0f, c.y - 2.0f);
    }
    else
    {
        p.startNewSubPath(c.x - 2.0f, c.y - 4.0f);
        p.lineTo(c.x + 2.0f, c.y);
        p.lineTo(c.x - 2.0f, c.y + 4.0f);
    }
    g.setColour(colour);
    g.strokePath(p, juce::PathStrokeType(1.4f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
}
} // namespace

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
    setColour(juce::Slider::textBoxBackgroundColourId, juce::Colours::transparentBlack);
    setColour(juce::Slider::textBoxHighlightColourId, t[Token::accent].withAlpha(0.4f));
    setColour(juce::Slider::rotarySliderFillColourId, t[Token::accent]);
    setColour(juce::Slider::rotarySliderOutlineColourId, t[Token::knobTrack]);
    setColour(juce::Slider::thumbColourId, t[Token::accent]);
    setColour(juce::Slider::trackColourId, t[Token::accent]);
    setColour(juce::Slider::backgroundColourId, t[Token::meterGround]);
    setColour(juce::ToggleButton::textColourId, t[Token::ink]);
    setColour(juce::ToggleButton::tickColourId, t[Token::accent]);
    setColour(juce::ToggleButton::tickDisabledColourId, t[Token::inkMuted]);
    setColour(juce::ComboBox::backgroundColourId, t[Token::keyBottom]);
    setColour(juce::ComboBox::textColourId, t[Token::ink]);
    setColour(juce::ComboBox::outlineColourId, t[Token::keyEdge]);
    setColour(juce::ComboBox::arrowColourId, t[Token::engrave]);
    setColour(juce::ComboBox::focusedOutlineColourId, t[Token::accent]);
    setColour(juce::PopupMenu::backgroundColourId, t[Token::surfaceRaised]);
    setColour(juce::PopupMenu::textColourId, t[Token::ink]);
    setColour(juce::PopupMenu::headerTextColourId, t[Token::engrave]);
    setColour(juce::PopupMenu::highlightedBackgroundColourId, t[Token::accentDim]);
    setColour(juce::PopupMenu::highlightedTextColourId, t[Token::ink]);
    setColour(juce::TextButton::buttonColourId, t[Token::keyTop]);
    setColour(juce::TextButton::buttonOnColourId, t[Token::keyTop]);
    setColour(juce::TextButton::textColourOffId, t[Token::engrave]);
    setColour(juce::TextButton::textColourOnId, t[Token::ink]);
    setColour(juce::TooltipWindow::backgroundColourId, t[Token::glass]);
    setColour(juce::TooltipWindow::textColourId, t[Token::ink]);
    setColour(juce::TooltipWindow::outlineColourId, t[Token::outlineStrong]);
    setColour(juce::ScrollBar::thumbColourId, t[Token::knobTrack]);
    setColour(juce::ScrollBar::trackColourId, juce::Colours::transparentBlack);
    setColour(juce::TextEditor::backgroundColourId, t[Token::surfaceSunken]);
    setColour(juce::TextEditor::textColourId, t[Token::ink]);
    setColour(juce::TextEditor::highlightColourId, t[Token::accentDim]);
    setColour(juce::TextEditor::highlightedTextColourId, t[Token::ink]);
    setColour(juce::TextEditor::outlineColourId, t[Token::outline]);
    setColour(juce::TextEditor::focusedOutlineColourId, t[Token::accent]);
    setColour(juce::CaretComponent::caretColourId, t[Token::accent]);
    setColour(juce::ListBox::backgroundColourId, t[Token::surfaceSunken]);
    setColour(juce::ListBox::textColourId, t[Token::ink]);
    setColour(juce::AlertWindow::backgroundColourId, t[Token::surfaceRaised]);
    setColour(juce::AlertWindow::textColourId, t[Token::ink]);
    setColour(juce::AlertWindow::outlineColourId, t[Token::outlineStrong]);
}

// ---- Type ------------------------------------------------------------------------------------------------------
juce::Font ThemeLookAndFeel::labelFont(float height)
{
    return juce::Font(juce::FontOptions(height, juce::Font::bold).withKerningFactor(0.12f));
}

juce::Font ThemeLookAndFeel::valueFont(float height)
{
    return juce::Font(juce::FontOptions(juce::Font::getDefaultMonospacedFontName(), height, juce::Font::plain));
}

juce::Font ThemeLookAndFeel::textFont(float height)
{
    return juce::Font(juce::FontOptions(height));
}

// ---- Moon knob -------------------------------------------------------------------------------------------------
void ThemeLookAndFeel::drawRotarySlider(juce::Graphics& g, int x, int y, int width, int height, float sliderPos,
                                        float startAngle, float endAngle, juce::Slider& slider)
{
    // A range across zero (trim, EQ gain, levels) lights its ticks from zero outwards.
    float bipolarCentre = -1.0f;
    if (slider.getMinimum() < 0.0 && slider.getMaximum() > 0.0)
        bipolarCentre = (float) slider.valueToProportionOfLength(0.0);
    const auto box = juce::Rectangle<int>(x, y, width, height).toFloat();
    drawMoonKnob(g, box, sliderPos, startAngle, endAngle, style::getKnobSize(slider), slider.isEnabled(), bipolarCentre);

    if (showsFocusRing(slider))
    {
        const float side = juce::jmin(box.getWidth(), box.getHeight());
        g.setColour(colour(Token::accentStrong));
        g.drawEllipse(juce::Rectangle<float>(side, side).withCentre(box.getCentre()).reduced(1.0f), 1.5f);
    }
}

void ThemeLookAndFeel::drawMoonKnob(juce::Graphics& g, juce::Rectangle<float> box, float position, float startAngle,
                                    float endAngle, style::KnobSize size, bool enabled, float bipolarCentre) const
{
    const auto& t = tokens();
    const auto geo = moonGeometry(size);
    const auto centre = box.getCentre();
    const float outer = juce::jmin(box.getWidth(), box.getHeight()) / 2.0f;
    const float margin = geo.tickGap + geo.tickLength + geo.endTickExtra;
    // Small boxes shrink the tick ring with the knob rather than leave no knob at all.
    const float s = juce::jmin(1.0f, outer / (margin * 2.5f));
    const float r = outer - margin * s;
    if (r < 3.0f)
        return;
    position = juce::jlimit(0.0f, 1.0f, position);

    if (!enabled)
        g.beginTransparencyLayer(disabledAlpha);

    // Value ticks: lit up to the value (or between zero and the value for a bipolar range), longer at the ends.
    {
        const float ra = r + geo.tickGap * s, rb = ra + geo.tickLength * s;
        juce::Path lit, unlit;
        const bool bipolar = bipolarCentre >= 0.0f;
        const float lo = bipolar ? juce::jmin(bipolarCentre, position) : 0.0f;
        const float hi = bipolar ? juce::jmax(bipolarCentre, position) : position;
        for (int i = 0; i <= geo.ticks; ++i)
        {
            const float frac = (float) i / (float) geo.ticks;
            const float angle = startAngle + frac * (endAngle - startAngle);
            const bool isLit = frac >= lo - 1.0e-4f && frac <= hi + 1.0e-4f;
            const bool isEnd = i == 0 || i == geo.ticks || (bipolar && std::abs(frac - bipolarCentre) < 0.5f / geo.ticks);
            addLine(isLit ? lit : unlit, centre.getPointOnCircumference(ra, angle),
                    centre.getPointOnCircumference(rb + (isEnd ? geo.endTickExtra * s : 0.0f), angle));
        }
        const juce::PathStrokeType tick(1.1f);
        g.setColour(t[Token::knobTrack]);
        g.strokePath(unlit, tick);
        g.setColour(t[Token::knobTrackLit]);
        g.strokePath(lit, tick);
    }

    // Drop shadow, knurled edge, rim.
    const auto disc = [&centre](float radius) { return juce::Rectangle<float>(radius * 2.0f, radius * 2.0f).withCentre(centre); };
    g.setColour(juce::Colours::black.withAlpha(0.5f));
    g.fillEllipse(disc(r + 0.8f).translated(0.0f, 1.4f));
    g.setColour(t[Token::knurl]);
    g.fillEllipse(disc(r));
    const float rf = r - geo.faceInset * s; // the sphere face
    {
        juce::Path ridgesHi, ridgesLo;
        int i = 0;
        for (float deg = 0.0f; deg < 360.0f; deg += geo.knurlStepDegrees, ++i)
        {
            const float a = juce::degreesToRadians(deg);
            addLine(i % 2 != 0 ? ridgesHi : ridgesLo, centre.getPointOnCircumference(rf + 0.5f, a),
                    centre.getPointOnCircumference(r - 0.5f, a));
        }
        const juce::PathStrokeType ridge(0.9f);
        g.setColour(t[Token::knurlHi]);
        g.strokePath(ridgesHi, ridge);
        g.setColour(t[Token::knurlLo]);
        g.strokePath(ridgesLo, ridge);
    }
    g.setColour(t[Token::knobRim]);
    g.drawEllipse(disc(r), 1.0f);

    // The sphere, lit from the upper left, and the fixed dark-moon crescent (it never turns with the value).
    const auto face = disc(rf);
    const juce::Point<float> light(face.getX() + 0.34f * face.getWidth(), face.getY() + 0.28f * face.getHeight());
    juce::ColourGradient sphere(t[Token::sphereHi], light, t[Token::sphereLo], light.translated(0.85f * face.getWidth(), 0.0f),
                                true);
    sphere.addColour(0.48, t[Token::sphereMid]);
    g.setGradientFill(sphere);
    g.fillEllipse(face);
    {
        juce::Graphics::ScopedSaveState clip(g);
        juce::Path facePath;
        facePath.addEllipse(face);
        g.reduceClipRegion(facePath);
        const float offset = rf * 0.5f;
        juce::Path crescent;
        crescent.addEllipse(disc(rf + 3.0f));
        crescent.addEllipse(juce::Rectangle<float>(rf * 2.04f, rf * 2.04f).withCentre(centre.translated(-offset, -offset)));
        crescent.setUsingNonZeroWinding(false);
        g.setColour(t[Token::crescent].withAlpha(0.93f));
        g.fillPath(crescent);
    }
    g.setColour(juce::Colours::white.withAlpha(0.07f));
    g.drawEllipse(disc(rf - 0.4f), 0.8f);

    // One ivory pointer with a dark under-stroke.
    const float angle = startAngle + position * (endAngle - startAngle);
    const juce::Line<float> pointer(centre.getPointOnCircumference(rf * 0.2f, angle),
                                    centre.getPointOnCircumference(rf - 1.6f * s, angle));
    const float width = geo.pointerWidth * juce::jmax(s, 0.75f);
    juce::Path pointerPath;
    addLine(pointerPath, pointer.getStart(), pointer.getEnd());
    g.setColour(juce::Colours::black.withAlpha(0.55f));
    g.strokePath(pointerPath, juce::PathStrokeType(width + 1.6f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
    g.setColour(t[Token::pointer]);
    g.strokePath(pointerPath, juce::PathStrokeType(width, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));

    if (!enabled)
        g.endTransparencyLayer();
}

// ---- Keys ------------------------------------------------------------------------------------------------------
void ThemeLookAndFeel::drawKey(juce::Graphics& g, juce::Rectangle<float> area, style::KeyKind kind, bool selected,
                               bool lampOn, bool highlighted, bool down, bool enabled) const
{
    const auto& t = tokens();
    const float alpha = enabled ? 1.0f : disabledAlpha;
    area = area.reduced(0.5f);
    if (area.isEmpty())
        return;

    if (kind == style::KeyKind::tab)
    {
        // An engraved station name; the open one becomes a folder tab joined to its page below.
        if (selected)
        {
            g.setColour(t[Token::surfaceRaised].withMultipliedAlpha(alpha));
            g.fillRoundedRectangle(area, cornerRadius);
            g.setColour(t[Token::accent].withMultipliedAlpha(alpha));
            g.drawRoundedRectangle(area, cornerRadius, 1.0f);
        }
        else if (highlighted || down)
        {
            g.setColour(t[Token::outline].withMultipliedAlpha(down ? 0.9f : 0.6f));
            g.fillRoundedRectangle(area, cornerRadius);
        }
        const auto ring = juce::Rectangle<float>(7.0f, 7.0f).withCentre({ area.getX() + 10.0f, area.getCentreY() });
        if (selected)
        {
            g.setColour(t[Token::accent].withMultipliedAlpha(alpha));
            g.fillEllipse(ring);
        }
        else
        {
            g.setColour(t[Token::engrave].withMultipliedAlpha(alpha));
            g.drawEllipse(ring, 1.2f);
        }
        return;
    }

    const float corner = kind == style::KeyKind::chip ? 3.0f : 2.0f;
    if (kind == style::KeyKind::chip)
    {
        g.setColour(juce::Colours::black.withAlpha(0.55f * alpha));
        g.fillRoundedRectangle(area.translated(0.0f, 1.0f), corner);
    }

    auto top = t[Token::keyTop], bottom = t[Token::keyBottom];
    if (down)
    {
        top = t[Token::keyBottom].darker(0.15f); // pressed: lit from below, slightly sunk
        bottom = t[Token::keyTop];
    }
    else if (highlighted)
        top = top.interpolatedWith(t[Token::keyHighlight], 0.45f);
    juce::ColourGradient body(top.withMultipliedAlpha(alpha), area.getX(), area.getY(), bottom.withMultipliedAlpha(alpha),
                              area.getX(), area.getBottom(), false);
    g.setGradientFill(body);
    g.fillRoundedRectangle(area, corner);

    const bool outlined = selected && kind != style::KeyKind::latch;
    g.setColour((outlined ? t[Token::accent] : highlighted ? t[Token::outlineStrong] : t[Token::keyEdge])
                    .withMultipliedAlpha(alpha));
    g.drawRoundedRectangle(area, corner, 1.0f);
    if (!down)
    {
        g.setColour(t[Token::keyHighlight].withMultipliedAlpha(alpha));
        g.fillRect(juce::Rectangle<float>(area.getX() + 2.0f, area.getY() + 1.0f, area.getWidth() - 4.0f, 1.0f));
    }

    if (kind == style::KeyKind::latch || kind == style::KeyKind::chip)
    {
        const float radius = kind == style::KeyKind::chip ? 2.5f : 2.4f;
        drawLamp(g, { area.getX() + 10.0f, area.getCentreY() }, radius,
                 (lampOn ? t[Token::accent] : t[Token::lampOff]).withMultipliedAlpha(alpha));
    }
}

void ThemeLookAndFeel::drawKeyText(juce::Graphics& g, juce::Rectangle<float> area, const juce::String& text,
                                   style::KeyKind kind, bool selected, bool highlighted, bool enabled) const
{
    const auto& t = tokens();
    Token tone = Token::engrave;
    switch (kind)
    {
        case style::KeyKind::key: tone = selected || highlighted ? Token::ink : Token::engrave; break;
        case style::KeyKind::latch: tone = selected ? Token::ink : Token::engrave; break;
        case style::KeyKind::chip: tone = selected ? Token::accent : Token::engrave; break;
        case style::KeyKind::tab: tone = selected ? Token::accent : highlighted ? Token::ink : Token::engrave; break;
    }
    const float alpha = enabled ? 1.0f : disabledAlpha;
    if (kind != style::KeyKind::key)
        area.removeFromLeft(kind == style::KeyKind::latch ? 12.0f : 16.0f);
    area = area.reduced(4.0f, 0.0f);

    // A chip may carry its value on a second line ("COMP\n38 %").
    const auto name = text.upToFirstOccurrenceOf("\n", false, false).toUpperCase();
    const auto value = text.fromFirstOccurrenceOf("\n", false, false);
    const float labelHeight = juce::jlimit(9.0f, 13.0f, area.getHeight() * (value.isEmpty() ? 0.5f : 0.36f));
    const juce::Justification justification = kind == style::KeyKind::key || kind == style::KeyKind::latch
                                   ? juce::Justification::centred
                                   : juce::Justification::centredLeft;
    g.setColour(t[tone].withMultipliedAlpha(alpha));
    g.setFont(labelFont(labelHeight));
    if (value.isEmpty())
    {
        g.drawFittedText(name, area.toNearestInt(), justification, 1, 0.8f);
        return;
    }
    auto upper = area.removeFromTop(area.getHeight() * 0.5f);
    g.drawFittedText(name, upper.toNearestInt(), justification.getOnlyHorizontalFlags() | juce::Justification::bottom, 1,
                     0.8f);
    g.setColour(t[Token::ink].withMultipliedAlpha(alpha));
    g.setFont(valueFont(labelHeight + 0.5f));
    g.drawFittedText(value, area.toNearestInt(), justification.getOnlyHorizontalFlags() | juce::Justification::top, 1,
                     0.8f);
}

void ThemeLookAndFeel::drawButtonBackground(juce::Graphics& g, juce::Button& button, const juce::Colour&,
                                            bool highlighted, bool down)
{
    const auto kind = style::getKeyKind(button);
    const bool on = button.getToggleState();
    const bool lamp = kind == style::KeyKind::chip ? (bool) button.getProperties().getWithDefault(chipLampProperty, true)
                                                   : on;
    drawKey(g, button.getLocalBounds().toFloat(), kind, on, lamp, highlighted, down, button.isEnabled());
    if (showsFocusRing(button))
        drawFocusRing(g, button.getLocalBounds().toFloat(), 4.0f);
}

void ThemeLookAndFeel::drawButtonText(juce::Graphics& g, juce::TextButton& button, bool highlighted, bool)
{
    drawKeyText(g, button.getLocalBounds().toFloat(), button.getButtonText(), style::getKeyKind(button),
                button.getToggleState(), highlighted, button.isEnabled());
}

juce::Font ThemeLookAndFeel::getTextButtonFont(juce::TextButton&, int buttonHeight)
{
    return labelFont(juce::jlimit(9.0f, 13.0f, (float) buttonHeight * 0.5f));
}

void ThemeLookAndFeel::drawToggleButton(juce::Graphics& g, juce::ToggleButton& button, bool highlighted, bool down)
{
    const auto area = button.getLocalBounds().toFloat();
    const bool on = button.getToggleState();
    drawKey(g, area, style::KeyKind::latch, on, on, highlighted, down, button.isEnabled());
    drawKeyText(g, area, button.getButtonText(), style::KeyKind::latch, on, highlighted, button.isEnabled());
    if (showsFocusRing(button))
        drawFocusRing(g, area, 4.0f);
}

// ---- Choice boxes, menus, text, scroll bars, tooltips ----------------------------------------------------------
void ThemeLookAndFeel::drawComboBox(juce::Graphics& g, int width, int height, bool down, int buttonX, int buttonY,
                                    int buttonW, int buttonH, juce::ComboBox& box)
{
    const auto area = juce::Rectangle<int>(width, height).toFloat();
    drawKey(g, area, style::KeyKind::key, false, false, box.isMouseOver(true), down, box.isEnabled());
    drawChevron(g, juce::Rectangle<int>(buttonX, buttonY, buttonW, buttonH).toFloat(),
                colour(Token::engrave).withMultipliedAlpha(box.isEnabled() ? 1.0f : disabledAlpha), true);
    if (showsFocusRing(box))
        drawFocusRing(g, area, 3.0f);
}

juce::Font ThemeLookAndFeel::getComboBoxFont(juce::ComboBox& box)
{
    return textFont(juce::jlimit(11.0f, 15.0f, (float) box.getHeight() * 0.55f));
}

void ThemeLookAndFeel::drawPopupMenuBackground(juce::Graphics& g, int width, int height)
{
    const auto area = juce::Rectangle<int>(width, height).toFloat();
    g.fillAll(colour(Token::surfaceRaised));
    g.setColour(colour(Token::outlineStrong));
    g.drawRect(area, 1.0f);
}

void ThemeLookAndFeel::drawPopupMenuItem(juce::Graphics& g, const juce::Rectangle<int>& area, bool isSeparator,
                                         bool isActive, bool isHighlighted, bool isTicked, bool hasSubMenu,
                                         const juce::String& text, const juce::String& shortcutKeyText,
                                         const juce::Drawable* icon, const juce::Colour* textColour)
{
    const auto& t = tokens();
    if (isSeparator)
    {
        g.setColour(t[Token::outline]);
        g.fillRect(area.reduced(8, 0).withSizeKeepingCentre(area.getWidth() - 16, 1));
        return;
    }
    auto r = area.reduced(1);
    if (isHighlighted && isActive)
    {
        g.setColour(t[Token::accentDim]);
        g.fillRect(r);
    }
    auto ink = textColour != nullptr ? *textColour : t[Token::ink];
    if (!isActive)
        ink = t[Token::inkMuted].withMultipliedAlpha(0.7f);

    auto lampArea = r.removeFromLeft(r.getHeight()).toFloat();
    if (isTicked)
        drawLamp(g, lampArea.getCentre(), 3.0f, t[Token::accent]);
    else if (icon != nullptr)
        icon->drawWithin(g, lampArea.reduced(4.0f), juce::RectanglePlacement::centred, 1.0f);

    if (hasSubMenu)
        drawChevron(g, r.removeFromRight(r.getHeight()).toFloat(), ink, false);
    const auto font = getPopupMenuFont();
    g.setFont(font);
    if (shortcutKeyText.isNotEmpty())
    {
        g.setColour(t[Token::inkMuted]);
        g.drawText(shortcutKeyText, r.removeFromRight(juce::roundToInt(font.getHeight() * 5.0f)),
                   juce::Justification::centredRight);
    }
    g.setColour(ink);
    g.drawFittedText(text, r.reduced(4, 0), juce::Justification::centredLeft, 1);
}

juce::Font ThemeLookAndFeel::getPopupMenuFont()
{
    return textFont(15.0f);
}

void ThemeLookAndFeel::fillTextEditorBackground(juce::Graphics& g, int width, int height, juce::TextEditor& editor)
{
    g.setColour(editor.findColour(juce::TextEditor::backgroundColourId));
    g.fillRoundedRectangle(juce::Rectangle<int>(width, height).toFloat(), 2.0f);
}

void ThemeLookAndFeel::drawTextEditorOutline(juce::Graphics& g, int width, int height, juce::TextEditor& editor)
{
    if (!editor.isEnabled())
        return;
    const bool focused = editor.hasKeyboardFocus(true) && !editor.isReadOnly();
    g.setColour(editor.findColour(focused ? juce::TextEditor::focusedOutlineColourId : juce::TextEditor::outlineColourId));
    g.drawRoundedRectangle(juce::Rectangle<int>(width, height).toFloat().reduced(0.5f), 2.0f, 1.0f);
}

void ThemeLookAndFeel::drawScrollbar(juce::Graphics& g, juce::ScrollBar&, int x, int y, int width, int height,
                                     bool vertical, int thumbStart, int thumbSize, bool mouseOver, bool mouseDown)
{
    if (thumbSize <= 0)
        return;
    const auto thumb = vertical ? juce::Rectangle<int>(x, thumbStart, width, thumbSize)
                                : juce::Rectangle<int>(thumbStart, y, thumbSize, height);
    const auto bar = thumb.toFloat().reduced(vertical ? 3.0f : 1.0f, vertical ? 1.0f : 3.0f);
    g.setColour(colour(mouseOver || mouseDown ? Token::knobTrackLit : Token::knobTrack));
    g.fillRoundedRectangle(bar, juce::jmin(bar.getWidth(), bar.getHeight()) * 0.5f);
}

void ThemeLookAndFeel::drawTooltip(juce::Graphics& g, const juce::String& text, int width, int height)
{
    const auto area = juce::Rectangle<int>(width, height).toFloat();
    g.setColour(colour(Token::glass));
    g.fillRoundedRectangle(area, 2.0f);
    g.setColour(colour(Token::outlineStrong));
    g.drawRoundedRectangle(area.reduced(0.5f), 2.0f, 1.0f);
    g.setColour(colour(Token::ink));
    g.setFont(textFont(13.0f));
    g.drawFittedText(text, area.toNearestInt().reduced(8, 3), juce::Justification::centredLeft, 6, 1.0f);
}

// ---- Meters ----------------------------------------------------------------------------------------------------
void ThemeLookAndFeel::drawSegmentedMeter(juce::Graphics& g, juce::Rectangle<float> area, float level, bool vertical,
                                          Token fill) const
{
    const auto& t = tokens();
    g.setColour(t[Token::meterGround]);
    g.fillRoundedRectangle(area, 1.0f);
    constexpr float pitch = 3.0f, segment = 2.0f;
    const float length = vertical ? area.getHeight() : area.getWidth();
    const int count = (int) std::floor(length / pitch);
    level = juce::jlimit(0.0f, 1.0f, level);
    for (int i = 0; i < count; ++i)
    {
        const float frac = (float) i / (float) count;
        if (frac >= level)
            break;
        g.setColour(t[vertical && frac >= 0.9f ? Token::meterHot : fill]);
        if (vertical)
            g.fillRect(area.getX() + 1.0f, area.getBottom() - (float) (i + 1) * pitch + 1.0f, area.getWidth() - 2.0f, segment);
        else
            g.fillRect(area.getX() + (float) i * pitch, area.getY() + 1.0f, segment, area.getHeight() - 2.0f);
    }
}

void ThemeLookAndFeel::drawLevelMeter(juce::Graphics& g, int width, int height, float level)
{
    drawSegmentedMeter(g, juce::Rectangle<int>(width, height).toFloat(), level, false);
}

void ThemeLookAndFeel::drawFocusRing(juce::Graphics& g, juce::Rectangle<float> area, float corner) const
{
    g.setColour(colour(Token::accentStrong));
    g.drawRoundedRectangle(area.reduced(1.0f), corner, 2.0f);
}
} // namespace umbriel::ui
