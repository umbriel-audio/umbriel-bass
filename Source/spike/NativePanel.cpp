// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "NativePanel.h"

#include "SpikeTokens.h"

namespace umbriel::spike
{
using tokens::colour;

TokenLookAndFeel::TokenLookAndFeel()
{
    setColour(juce::ResizableWindow::backgroundColourId, colour("surface"));
    setColour(juce::Label::textColourId, colour("ink"));
    setColour(juce::Slider::textBoxTextColourId, colour("ink"));
    setColour(juce::Slider::textBoxOutlineColourId, juce::Colours::transparentBlack);
    setColour(juce::Slider::textBoxBackgroundColourId, colour("surface-raised"));
    setColour(juce::ToggleButton::textColourId, colour("ink"));
    setColour(juce::ToggleButton::tickColourId, colour("accent-strong"));
    setColour(juce::ToggleButton::tickDisabledColourId, colour("ink-muted"));
    setColour(juce::ComboBox::backgroundColourId, colour("surface-raised"));
    setColour(juce::ComboBox::textColourId, colour("ink"));
    setColour(juce::ComboBox::outlineColourId, colour("knob-track"));
    setColour(juce::ComboBox::arrowColourId, colour("accent-strong"));
    setColour(juce::ComboBox::focusedOutlineColourId, colour("accent"));
    setColour(juce::PopupMenu::backgroundColourId, colour("surface-raised"));
    setColour(juce::PopupMenu::textColourId, colour("ink"));
    setColour(juce::PopupMenu::highlightedBackgroundColourId, colour("accent"));
    setColour(juce::PopupMenu::highlightedTextColourId, colour("ink"));
    setColour(juce::TextButton::buttonColourId, colour("surface-raised"));
    setColour(juce::TextButton::buttonOnColourId, colour("accent"));
    setColour(juce::TextButton::textColourOffId, colour("ink"));
    setColour(juce::TextButton::textColourOnId, colour("ink"));
}

void TokenLookAndFeel::drawRotarySlider(juce::Graphics& g, int x, int y, int width, int height, float sliderPos,
                                        float startAngle, float endAngle, juce::Slider& slider)
{
    const auto bounds = juce::Rectangle<int>(x, y, width, height).toFloat().reduced(tokens::knobStroke);
    const float radius = juce::jmin(bounds.getWidth(), bounds.getHeight()) / 2.0f;
    const auto centre = bounds.getCentre();
    const float angle = startAngle + sliderPos * (endAngle - startAngle);
    const float arcRadius = radius - tokens::knobStroke / 2.0f;
    const juce::PathStrokeType stroke(tokens::knobStroke, juce::PathStrokeType::curved, juce::PathStrokeType::rounded);

    juce::Path track;
    track.addCentredArc(centre.x, centre.y, arcRadius, arcRadius, 0.0f, startAngle, endAngle, true);
    g.setColour(colour("knob-track"));
    g.strokePath(track, stroke);

    juce::Path value;
    value.addCentredArc(centre.x, centre.y, arcRadius, arcRadius, 0.0f, startAngle, angle, true);
    g.setColour(colour("accent"));
    g.strokePath(value, stroke);

    const float capRadius = arcRadius - tokens::knobStroke * 2.0f;
    g.setColour(colour("surface-raised"));
    g.fillEllipse(centre.x - capRadius, centre.y - capRadius, capRadius * 2.0f, capRadius * 2.0f);
    g.setColour(colour("ink"));
    g.drawLine(juce::Line<float>(centre, centre.getPointOnCircumference(capRadius * 0.85f, angle)), 2.5f);

    if (slider.hasKeyboardFocus(true))
    {
        g.setColour(colour("accent-strong"));
        g.drawEllipse(bounds, 1.5f);
    }
}

SonarView::SonarView()
{
    setOpaque(true);
    setTitle("Sonar");
    setDescription("Input level meter and scrolling spectrogram");
}

void SonarView::resized()
{
    const int width = juce::jmax(1, getWidth() - 24);
    // A software image: the default (native) type is a GPU bitmap under JUCE 9's Direct2D renderer, and scrolling it a
    // pixel at a time from the CPU cost most of a core (see docs/ui-spike-results.md).
    history = juce::Image(juce::Image::RGB, width, SonarAnalyser::numBands, true, juce::SoftwareImageType());
    history.clear(history.getBounds(), colour("sonar-floor"));
}

void SonarView::addColumn(const SonarAnalyser& analyser)
{
    peak = analyser.getPeak();
    if (!history.isValid())
        return;

    const int w = history.getWidth();
    history.moveImageSection(0, 0, 1, 0, w - 1, history.getHeight());
    const auto& bands = analyser.getBands();
    juce::Image::BitmapData pixels(history, w - 1, 0, 1, SonarAnalyser::numBands, juce::Image::BitmapData::writeOnly);
    for (int b = 0; b < SonarAnalyser::numBands; ++b)
        pixels.setPixelColour(0, SonarAnalyser::numBands - 1 - b, tokens::sonarColour(bands[(size_t) b]));
    repaint();
}

void SonarView::paint(juce::Graphics& g)
{
    g.fillAll(colour("surface-sunken"));
    auto area = getLocalBounds().reduced(4);
    auto meter = area.removeFromRight(12);
    area.removeFromRight(4);

    g.setImageResamplingQuality(juce::Graphics::lowResamplingQuality);
    g.drawImage(history, area.toFloat());

    g.setColour(colour("sonar-floor"));
    g.fillRect(meter);
    const auto lit = meter.withTrimmedTop(juce::roundToInt((float) meter.getHeight() * (1.0f - peak)));
    g.setColour(peak > 0.9f ? colour("meter-hot") : colour("meter-low"));
    g.fillRect(lit);
}

NativePanel::NativePanel(SpikeProcessor& p) : processor(p)
{
    setLookAndFeel(&lookAndFeel);
    const char* ids[] = { "drive", "tone", "level" };
    for (int i = 0; i < 3; ++i)
    {
        auto& knob = knobs[i];
        knob.setSliderStyle(juce::Slider::RotaryHorizontalVerticalDrag);
        knob.setTextBoxStyle(juce::Slider::TextBoxBelow, false, 72, 20);
        knob.setWantsKeyboardFocus(true);
        addAndMakeVisible(knob);
        knobAttachments[i] = std::make_unique<SliderAttachment>(processor.getState(), ids[i], knob);
        knobLabels[i].setText(processor.getState().getParameter(ids[i])->getName(32), juce::dontSendNotification);
        knobLabels[i].setJustificationType(juce::Justification::centred);
        knobLabels[i].attachToComponent(&knob, false);
        knob.setTitle(knobLabels[i].getText());
    }

    addAndMakeVisible(bright);
    brightAttachment = std::make_unique<ButtonAttachment>(processor.getState(), "bright", bright);

    voicing.addItemList(processor.getState().getParameter("voicing")->getAllValueStrings(), 1);
    voicing.setTitle("Voicing");
    addAndMakeVisible(voicing);
    voicingAttachment = std::make_unique<ComboBoxAttachment>(processor.getState(), "voicing", voicing);

    addAndMakeVisible(sonar);
    startTimerHz(30);
}

NativePanel::~NativePanel()
{
    stopTimer();
    setLookAndFeel(nullptr);
}

void NativePanel::paint(juce::Graphics& g)
{
    g.fillAll(colour("surface"));
}

void NativePanel::resized()
{
    auto area = getLocalBounds().reduced(16);
    sonar.setBounds(area.removeFromBottom(juce::jmax(80, area.getHeight() / 2)));
    area.removeFromBottom(12);
    auto side = area.removeFromRight(160);
    bright.setBounds(side.removeFromTop(32));
    side.removeFromTop(8);
    voicing.setBounds(side.removeFromTop(28));
    area.removeFromTop(24); // knob labels sit above the knobs
    const int knobWidth = area.getWidth() / 3;
    for (auto& knob : knobs)
        knob.setBounds(area.removeFromLeft(knobWidth).reduced(6, 0));
}

void NativePanel::timerCallback()
{
    analyser.update(processor.getFeed());
    sonar.addColumn(analyser);
    ++framesDrawn;
}
} // namespace umbriel::spike
