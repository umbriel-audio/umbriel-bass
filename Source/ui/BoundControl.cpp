// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "BoundControl.h"

namespace umbriel::ui
{
BoundControl::BoundControl(UiModel& model, const juce::String& id, const juce::String& labelText,
                           Shape placeholderShape)
    : parameterId(id), parameter(model.findParameter(id)), shape(placeholderShape)
{
    if (parameter != nullptr)
        shape = dynamic_cast<juce::AudioParameterBool*>(parameter) != nullptr     ? Shape::toggle
                : dynamic_cast<juce::AudioParameterChoice*>(parameter) != nullptr ? Shape::choice
                                                                                  : Shape::knob;

    const auto fullName = parameter != nullptr ? parameter->getName(64) : labelText;
    label.setText(labelText, juce::dontSendNotification);
    label.setJustificationType(juce::Justification::centred);
    label.setMinimumHorizontalScale(0.6f);
    label.setInterceptsMouseClicks(false, false);
    addAndMakeVisible(label);

    setTitle(fullName);
    setTooltip(parameter != nullptr ? fullName : labelText + " (coming in a later build)");

    switch (shape)
    {
        case Shape::knob:
            slider.setSliderStyle(juce::Slider::RotaryHorizontalVerticalDrag);
            slider.setTextBoxStyle(juce::Slider::TextBoxBelow, false, 72, 16);
            slider.setTitle(fullName);
            if (parameter != nullptr)
            {
                if (const auto unit = parameter->getLabel(); unit.isNotEmpty())
                    slider.setTextValueSuffix(" " + unit);
                sliderAttachment = std::make_unique<juce::SliderParameterAttachment>(*parameter, slider);
            }
            else
            {
                slider.setRange(0.0, 1.0);
                slider.setTextBoxStyle(juce::Slider::NoTextBox, true, 0, 0);
            }
            addAndMakeVisible(slider);
            break;
        case Shape::toggle:
            toggle.setButtonText("On");
            toggle.setTitle(fullName);
            if (parameter != nullptr)
                buttonAttachment = std::make_unique<juce::ButtonParameterAttachment>(*parameter, toggle);
            addAndMakeVisible(toggle);
            break;
        case Shape::choice:
            combo.setTitle(fullName);
            if (parameter != nullptr)
            {
                combo.addItemList(parameter->getAllValueStrings(), 1);
                comboAttachment = std::make_unique<juce::ComboBoxParameterAttachment>(*parameter, combo);
            }
            else
            {
                combo.setTextWhenNothingSelected("-");
            }
            addAndMakeVisible(combo);
            break;
    }

    // Placeholders: visible so the layout reads as the finished panel, but inert until the parameter exists.
    setEnabled(parameter != nullptr);
}

BoundControl::~BoundControl() = default;

void BoundControl::resized()
{
    auto area = getLocalBounds().reduced(2);
    label.setBounds(area.removeFromTop(16));
    switch (shape)
    {
        case Shape::toggle:
            toggle.setBounds(area.withSizeKeepingCentre(juce::jmin(area.getWidth(), 56), 24));
            break;
        case Shape::choice:
            combo.setBounds(area.withSizeKeepingCentre(area.getWidth(), 24));
            break;
        case Shape::knob:
            slider.setBounds(area);
            break;
    }
}
} // namespace umbriel::ui
