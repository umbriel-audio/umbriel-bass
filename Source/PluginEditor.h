// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <juce_audio_processors/juce_audio_processors.h>

#include "PluginProcessor.h"

// Functional editor: every parameter of the default signal path as a plain JUCE control, grouped as Comp / EQ /
// Gate / Output / Tuner, plus meters and the tuner readout. The designed UI comes later.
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

    // One registry parameter: a rotary slider, toggle or combo box (by its kind) with its label and attachment.
    class ParamControl : public juce::Component
    {
    public:
        ParamControl(juce::AudioProcessorValueTreeState& state, const umbriel::params::Spec& spec,
                     const juce::String& shortName);
        void resized() override;

    private:
        juce::Label label;
        juce::Slider slider;
        juce::ToggleButton toggle;
        juce::ComboBox combo;
        std::unique_ptr<SliderAttachment> sliderAttachment;
        std::unique_ptr<ButtonAttachment> buttonAttachment;
        std::unique_ptr<ComboBoxAttachment> comboAttachment;
        bool isToggle = false, isCombo = false;
    };

    struct Group
    {
        juce::String title;
        int columns = 1;
        std::vector<std::unique_ptr<ParamControl>> controls;
        juce::Rectangle<int> bounds;
    };

    void timerCallback() override;
    void setUpFileRow(FileRow& row, Slot slot, const juce::String& buttonText, const juce::String& patterns);
    void chooseFile(Slot slot, const juce::String& patterns);
    void setUpKnob(juce::Slider& slider, juce::Label& label, const juce::String& text);
    Group& addGroup(const juce::String& title, int columns,
                    std::initializer_list<std::pair<const char*, const char*>> idsAndShortNames);
    void applyStyleDefaults();
    void layOut(Group& group, juce::Rectangle<int> area);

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

    std::vector<std::unique_ptr<Group>> groups;
    Group* compGroup = nullptr;
    juce::TextButton styleDefaultsButton { "Style defaults" };
    juce::Label meterReadout, tunerReadout;
    int lastNanTrips = 0;
    double nanFlagUntil = 0.0;

    std::unique_ptr<juce::FileChooser> chooser;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(UmbrielEditor)
};
