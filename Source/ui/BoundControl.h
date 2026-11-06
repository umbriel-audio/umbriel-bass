// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "UiModel.h"

namespace umbriel::ui
{
// One parameter, found by ID through the UiModel: a knob, toggle or choice box (by the parameter's type) with its
// label, attached to the host parameter. If the ID is absent, it's a disabled placeholder in the given shape.
// Keyboard: knobs take arrows (1 % of the range; Shift for fine), Page Up/Down (10 %), Home/End; toggles take Space or
// Return; choices take the arrows. Screen readers get the parameter's full name, a description and the value with its
// unit (the value text comes from the parameter itself).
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
    // The widget that takes keyboard focus and speaks for this control.
    juce::Component& getFocusTarget() noexcept;
    // Knobs: called just before a mouse grab or an arrow/page key reads the knob's value, so the owner can set the
    // parameter first and the gesture starts from it (N13: a Phase control seeding from its auto value).
    std::function<void()> onKnobPress;

    void resized() override;

private:
    // Wraps a keyboard change in a host gesture, as a mouse drag is.
    class Knob : public juce::Slider
    {
    public:
        explicit Knob(BoundControl& owner) : owner(owner) {}
        bool keyPressed(const juce::KeyPress&) override;
        void mouseDown(const juce::MouseEvent&) override;

    private:
        BoundControl& owner;
    };
    // Its key reads "On" or "Off" with the state (the lamp shows it too); the caption above names the control.
    class Toggle : public juce::ToggleButton
    {
    public:
        bool keyPressed(const juce::KeyPress&) override;
        void buttonStateChanged() override;
        void showState();
    };
    class Choice : public juce::ComboBox
    {
    public:
        bool keyPressed(const juce::KeyPress&) override;
    };

    juce::String parameterId;
    juce::RangedAudioParameter* parameter = nullptr;
    Shape shape;
    juce::Label label;
    Knob slider { *this };
    Toggle toggle;
    Choice combo;
    std::unique_ptr<juce::SliderParameterAttachment> sliderAttachment;
    std::unique_ptr<juce::ButtonParameterAttachment> buttonAttachment;
    std::unique_ptr<juce::ComboBoxParameterAttachment> comboAttachment;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(BoundControl)
};
} // namespace umbriel::ui
