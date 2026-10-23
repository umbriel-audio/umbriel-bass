// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <juce_audio_processors/juce_audio_processors.h>

#include "PluginProcessor.h"

class UmbrielEditor : public juce::AudioProcessorEditor, private juce::Timer
{
public:
    explicit UmbrielEditor(UmbrielProcessor&);
    ~UmbrielEditor() override;

    void paint(juce::Graphics&) override;
    void resized() override;

private:
    using Slot = UmbrielProcessor::Slot;
    using SliderAttachment = juce::AudioProcessorValueTreeState::SliderAttachment;
    using ButtonAttachment = juce::AudioProcessorValueTreeState::ButtonAttachment;
    using ComboBoxAttachment = juce::AudioProcessorValueTreeState::ComboBoxAttachment;

    struct FileRow
    {
        juce::TextButton load, clear { "Clear" };
        juce::Label info;
    };

    void timerCallback() override;
    void setUpFileRow(FileRow& row, Slot slot, const juce::String& buttonText, const juce::String& patterns);
    void chooseFile(Slot slot, const juce::String& patterns);
    void setUpKnob(juce::Slider& slider, juce::Label& label, const juce::String& text);

    UmbrielProcessor& processor;

    FileRow modelRow, irRow;
    juce::Slider inputSlider, outputSlider;
    juce::Label inputLabel, outputLabel;
    juce::ToggleButton normalizeToggle { "Normalize" }, irToggle { "Cab IR on" };
    juce::ComboBox qualityBox;
    juce::Label qualityLabel;

    SliderAttachment inputAttachment, outputAttachment;
    ButtonAttachment normalizeAttachment, irAttachment;
    std::unique_ptr<ComboBoxAttachment> qualityAttachment;

    std::unique_ptr<juce::FileChooser> chooser;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(UmbrielEditor)
};
