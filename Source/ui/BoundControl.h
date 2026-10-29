// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "UiModel.h"

namespace umbriel::ui
{
// One parameter, found by ID through the UiModel: a knob, toggle or choice box (by the parameter's type) with its
// label, attached to the host parameter. If the ID is absent, it's a disabled placeholder in the given shape.
class BoundControl : public juce::Component, public juce::SettableTooltipClient
{
public:
    enum class Shape
    {
        knob,
        toggle,
        choice
    };

    BoundControl(UiModel& model, const juce::String& parameterId, const juce::String& labelText,
                 Shape placeholderShape = Shape::knob);
    ~BoundControl() override;

    const juce::String& getParameterId() const noexcept { return parameterId; }
    bool isBound() const noexcept { return parameter != nullptr; }
    juce::RangedAudioParameter* getParameter() const noexcept { return parameter; }
    Shape getShape() const noexcept { return shape; }

    juce::Slider& getSlider() noexcept { return slider; }
    juce::ToggleButton& getToggle() noexcept { return toggle; }
    juce::ComboBox& getCombo() noexcept { return combo; }

    void resized() override;

private:
    juce::String parameterId;
    juce::RangedAudioParameter* parameter = nullptr;
    Shape shape;
    juce::Label label;
    juce::Slider slider;
    juce::ToggleButton toggle;
    juce::ComboBox combo;
    std::unique_ptr<juce::SliderParameterAttachment> sliderAttachment;
    std::unique_ptr<juce::ButtonParameterAttachment> buttonAttachment;
    std::unique_ptr<juce::ComboBoxParameterAttachment> comboAttachment;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(BoundControl)
};
} // namespace umbriel::ui
