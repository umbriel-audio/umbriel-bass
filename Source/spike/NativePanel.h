// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

// UI spike (N17): option (b), native JUCE controls styled only through design tokens (SpikeTokens.h).

#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_gui_basics/juce_gui_basics.h>

#include "SonarAnalyser.h"
#include "SpikeProcessor.h"

namespace umbriel::spike
{
class TokenLookAndFeel : public juce::LookAndFeel_V4
{
public:
    TokenLookAndFeel();

    void drawRotarySlider(juce::Graphics&, int x, int y, int width, int height, float sliderPos, float startAngle,
                          float endAngle, juce::Slider&) override;
};

// Meter + scrolling spectrogram, drawn from SonarAnalyser columns.
class SonarView : public juce::Component
{
public:
    SonarView();
    void addColumn(const SonarAnalyser& analyser);
    void paint(juce::Graphics&) override;
    void resized() override;

private:
    juce::Image history;
    float peak = 0.0f;
};

class NativePanel : public juce::Component, private juce::Timer
{
public:
    explicit NativePanel(SpikeProcessor&);
    ~NativePanel() override;

    void paint(juce::Graphics&) override;
    void resized() override;

    int getFramesDrawn() const noexcept { return framesDrawn; }

private:
    void timerCallback() override;

    using SliderAttachment = juce::AudioProcessorValueTreeState::SliderAttachment;
    using ButtonAttachment = juce::AudioProcessorValueTreeState::ButtonAttachment;
    using ComboBoxAttachment = juce::AudioProcessorValueTreeState::ComboBoxAttachment;

    SpikeProcessor& processor;
    TokenLookAndFeel lookAndFeel;
    juce::Slider knobs[3];
    juce::Label knobLabels[3];
    juce::ToggleButton bright { "Bright" };
    juce::ComboBox voicing;
    std::unique_ptr<SliderAttachment> knobAttachments[3];
    std::unique_ptr<ButtonAttachment> brightAttachment;
    std::unique_ptr<ComboBoxAttachment> voicingAttachment;
    SonarView sonar;
    SonarAnalyser analyser;
    int framesDrawn = 0;
};
} // namespace umbriel::spike
