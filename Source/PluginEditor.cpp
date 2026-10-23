// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "PluginEditor.h"

namespace
{
const juce::Colour background { 0xff1b1d22 };
const juce::Colour panel { 0xff262931 };
const juce::Colour accent { 0xffe0a040 };
} // namespace

UmbrielEditor::UmbrielEditor(UmbrielProcessor& p)
    : AudioProcessorEditor(p),
      processor(p),
      inputAttachment(p.parameters, "input", inputSlider),
      outputAttachment(p.parameters, "output", outputSlider),
      normalizeAttachment(p.parameters, "normalize", normalizeToggle),
      irAttachment(p.parameters, "irEnabled", irToggle)
{
    setUpFileRow(modelRow, Slot::model, "Load Model...", "*.nam");
    setUpFileRow(irRow, Slot::ir, "Load IR...", "*.wav");

    setUpKnob(inputSlider, inputLabel, "Input");
    setUpKnob(outputSlider, outputLabel, "Output");

    addAndMakeVisible(normalizeToggle);
    addAndMakeVisible(irToggle);

    qualityBox.addItemList({ "Full", "Lite" }, 1);
    qualityAttachment = std::make_unique<ComboBoxAttachment>(p.parameters, "quality", qualityBox);
    addAndMakeVisible(qualityBox);
    qualityLabel.setText("A2 size", juce::dontSendNotification);
    qualityLabel.setJustificationType(juce::Justification::centredLeft);
    addAndMakeVisible(qualityLabel);

    setSize(560, 320);
    timerCallback();
    startTimerHz(4);
}

UmbrielEditor::~UmbrielEditor()
{
    stopTimer();
}

void UmbrielEditor::setUpFileRow(FileRow& row, Slot slot, const juce::String& buttonText,
                                   const juce::String& patterns)
{
    row.load.setButtonText(buttonText);
    row.load.onClick = [this, slot, patterns] { chooseFile(slot, patterns); };
    row.clear.onClick = [this, slot] { processor.clear(slot); timerCallback(); };
    row.info.setJustificationType(juce::Justification::centredLeft);
    row.info.setMinimumHorizontalScale(0.7f);

    addAndMakeVisible(row.load);
    addAndMakeVisible(row.clear);
    addAndMakeVisible(row.info);
}

void UmbrielEditor::setUpKnob(juce::Slider& slider, juce::Label& label, const juce::String& text)
{
    slider.setSliderStyle(juce::Slider::RotaryHorizontalVerticalDrag);
    slider.setTextBoxStyle(juce::Slider::TextBoxBelow, false, 70, 20);
    slider.setTextValueSuffix(" dB");
    slider.setColour(juce::Slider::rotarySliderFillColourId, accent);
    slider.setColour(juce::Slider::thumbColourId, accent);
    addAndMakeVisible(slider);

    label.setText(text, juce::dontSendNotification);
    label.setJustificationType(juce::Justification::centred);
    addAndMakeVisible(label);
}

void UmbrielEditor::chooseFile(Slot slot, const juce::String& patterns)
{
    chooser = std::make_unique<juce::FileChooser>(slot == Slot::model ? "Choose a NAM model" : "Choose a cab IR",
                                                  juce::File(), patterns);

    chooser->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                         [this, slot](const juce::FileChooser& fc)
                         {
                             const auto file = fc.getResult();
                             if (file == juce::File())
                                 return;

                             const auto error = processor.loadFile(slot, file);
                             if (error.isNotEmpty())
                                 juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::WarningIcon,
                                                                        "Couldn't load file", error);
                             timerCallback();
                         });
}

void UmbrielEditor::timerCallback()
{
    const auto show = [](juce::Label& label, const juce::String& text, const juce::String& placeholder)
    {
        label.setText(text.isNotEmpty() ? text : placeholder, juce::dontSendNotification);
        label.setColour(juce::Label::textColourId, text.isNotEmpty() ? juce::Colours::white : juce::Colours::grey);
    };
    auto modelText = processor.getDescription(Slot::model);
    if (const auto qualityError = processor.getQualityError(); qualityError.isNotEmpty())
        modelText << "\n" << qualityError;
    show(modelRow.info, modelText, "No model loaded");
    show(irRow.info, processor.getDescription(Slot::ir), "No IR loaded");

    // Full/Lite only means something for A2 (slimmable) models.
    qualityBox.setEnabled(processor.isModelSlimmable());
}

void UmbrielEditor::paint(juce::Graphics& g)
{
    g.fillAll(background);

    auto area = getLocalBounds().reduced(12);
    g.setColour(accent);
    g.setFont(juce::FontOptions(22.0f).withStyle("Bold"));
    g.drawText("UMBRIEL BASS", area.removeFromTop(30), juce::Justification::centredLeft);

    g.setColour(panel);
    g.fillRoundedRectangle(area.removeFromTop(120).toFloat(), 6.0f);
}

void UmbrielEditor::resized()
{
    auto area = getLocalBounds().reduced(12);
    area.removeFromTop(30);

    auto files = area.removeFromTop(120).reduced(10);
    for (auto* row : { &modelRow, &irRow })
    {
        auto line = files.removeFromTop(50);
        row->load.setBounds(line.removeFromLeft(110).withSizeKeepingCentre(110, 28));
        line.removeFromLeft(6);
        row->clear.setBounds(line.removeFromLeft(60).withSizeKeepingCentre(60, 28));
        line.removeFromLeft(10);
        row->info.setBounds(line);
    }

    area.removeFromTop(10);
    auto knobs = area;
    for (auto [slider, label] : { std::pair { &inputSlider, &inputLabel }, std::pair { &outputSlider, &outputLabel } })
    {
        auto column = knobs.removeFromLeft(130);
        label->setBounds(column.removeFromTop(20));
        slider->setBounds(column);
    }

    auto options = knobs.reduced(20, 10);
    normalizeToggle.setBounds(options.removeFromTop(30));
    irToggle.setBounds(options.removeFromTop(30));
    options.removeFromTop(8);
    auto qualityLine = options.removeFromTop(28);
    qualityLabel.setBounds(qualityLine.removeFromLeft(70));
    qualityBox.setBounds(qualityLine.removeFromLeft(110));
}
