// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "BoundControl.h"

namespace umbriel::ui
{
bool BoundControl::Knob::keyPressed(const juce::KeyPress& key)
{
    if (!isEnabled())
        return false;
    const auto mods = key.getModifiers();
    if (mods.isCommandDown() || mods.isAltDown() || mods.isCtrlDown())
        return false;
    if (owner.onKnobPress != nullptr
        && (key == juce::KeyPress::upKey || key == juce::KeyPress::rightKey || key == juce::KeyPress::downKey
            || key == juce::KeyPress::leftKey || key == juce::KeyPress::pageUpKey || key == juce::KeyPress::pageDownKey
            || key == juce::KeyPress::homeKey || key == juce::KeyPress::endKey))
        owner.onKnobPress();

    const double proportion = valueToProportionOfLength(getValue());
    const double step = mods.isShiftDown() ? 0.002 : 0.01;
    double target;
    if (key == juce::KeyPress::upKey || key == juce::KeyPress::rightKey)
        target = proportion + step;
    else if (key == juce::KeyPress::downKey || key == juce::KeyPress::leftKey)
        target = proportion - step;
    else if (key == juce::KeyPress::pageUpKey)
        target = proportion + 0.1;
    else if (key == juce::KeyPress::pageDownKey)
        target = proportion - 0.1;
    else if (key == juce::KeyPress::homeKey)
        target = 0.0;
    else if (key == juce::KeyPress::endKey)
        target = 1.0;
    else
        return false;

    auto value = snapValue(proportionOfLengthToValue(juce::jlimit(0.0, 1.0, target)), notDragging);
    // A step smaller than the parameter's interval would snap back to where it was: move one interval instead.
    if (const double interval = getInterval(); interval > 0.0 && std::abs(value - getValue()) < interval * 0.5
                                               && target != proportion && target > 0.0 && target < 1.0)
        value = getValue() + (target > proportion ? interval : -interval);
    value = juce::jlimit(getMinimum(), getMaximum(), value);

    if (owner.parameter != nullptr)
        owner.parameter->beginChangeGesture();
    setValue(value, juce::sendNotificationSync);
    if (owner.parameter != nullptr)
        owner.parameter->endChangeGesture();
    return true;
}

void BoundControl::Knob::mouseDown(const juce::MouseEvent& e)
{
    // Before juce::Slider takes the value the drag starts from.
    if (isEnabled() && e.mods.isLeftButtonDown() && owner.onKnobPress != nullptr)
        owner.onKnobPress();
    juce::Slider::mouseDown(e);
}

bool BoundControl::Toggle::keyPressed(const juce::KeyPress& key)
{
    if (isEnabled() && (key == juce::KeyPress::spaceKey || key == juce::KeyPress::returnKey))
    {
        setToggleState(!getToggleState(), juce::sendNotificationSync); // the attachment makes it one host gesture
        return true;
    }
    return juce::ToggleButton::keyPressed(key);
}

// juce::Button calls this on every toggle-state change (with or without a notification), so automation, a session
// load and a click all relabel the key.
void BoundControl::Toggle::buttonStateChanged()
{
    juce::ToggleButton::buttonStateChanged();
    showState();
}

void BoundControl::Toggle::showState()
{
    const juce::String text = getToggleState() ? "On" : "Off";
    if (getButtonText() != text)
        setButtonText(text);
}

bool BoundControl::Choice::keyPressed(const juce::KeyPress& key)
{
    const int delta = key == juce::KeyPress::upKey || key == juce::KeyPress::leftKey      ? -1
                      : key == juce::KeyPress::downKey || key == juce::KeyPress::rightKey ? 1
                                                                                          : 0;
    if (delta == 0 || !isEnabled())
        return juce::ComboBox::keyPressed(key);
    const int target = getSelectedItemIndex() + delta;
    if (juce::isPositiveAndBelow(target, getNumItems()))
        setSelectedItemIndex(target, juce::sendNotificationSync);
    return true;
}

BoundControl::BoundControl(UiModel& model, const juce::String& id, const juce::String& labelText,
                           Shape placeholderShape)
    : parameterId(id), parameter(model.findParameter(id)), shape(placeholderShape)
{
    if (parameter != nullptr)
        shape = dynamic_cast<juce::AudioParameterBool*>(parameter) != nullptr     ? Shape::toggle
                : dynamic_cast<juce::AudioParameterChoice*>(parameter) != nullptr ? Shape::choice
                                                                                  : Shape::knob;

    const auto fullName = parameter != nullptr ? parameter->getName(64) : labelText;
    const auto unit = parameter != nullptr ? parameter->getLabel() : juce::String();
    const auto description = parameter != nullptr
                                 ? fullName + (unit.isNotEmpty() ? " (" + unit + ")" : juce::String())
                                 : labelText + ": coming in a later build";
    label.setText(labelText, juce::dontSendNotification);
    label.setJustificationType(juce::Justification::centred);
    label.setMinimumHorizontalScale(0.6f);
    label.setInterceptsMouseClicks(false, false);
    label.setAccessible(false); // the widget's own title says the same
    addAndMakeVisible(label);

    setTitle(fullName);
    setDescription(description);
    setTooltip(parameter != nullptr ? fullName : labelText + " (coming in a later build)");

    switch (shape)
    {
        case Shape::knob:
            slider.setSliderStyle(juce::Slider::RotaryHorizontalVerticalDrag);
            slider.setTextBoxStyle(juce::Slider::TextBoxBelow, false, 72, 16);
            if (parameter != nullptr)
            {
                if (unit.isNotEmpty())
                    slider.setTextValueSuffix(" " + unit);
                sliderAttachment = std::make_unique<juce::SliderParameterAttachment>(*parameter, slider);
            }
            else
            {
                slider.setRange(0.0, 1.0);
                slider.setTextBoxStyle(juce::Slider::NoTextBox, true, 0, 0);
            }
            break;
        case Shape::toggle:
            if (parameter != nullptr)
                buttonAttachment = std::make_unique<juce::ButtonParameterAttachment>(*parameter, toggle);
            toggle.showState();
            break;
        case Shape::choice:
            if (parameter != nullptr)
            {
                combo.addItemList(parameter->getAllValueStrings(), 1);
                comboAttachment = std::make_unique<juce::ComboBoxParameterAttachment>(*parameter, combo);
            }
            else
            {
                combo.setTextWhenNothingSelected("-");
            }
            break;
    }

    auto& target = getFocusTarget();
    target.setTitle(fullName);
    target.setDescription(description);
    target.setHelpText(getTooltip());
    target.setWantsKeyboardFocus(true);
    addAndMakeVisible(target);

    // Placeholders: visible so the layout reads as the finished panel, but inert until the parameter exists.
    setEnabled(parameter != nullptr);
}

BoundControl::~BoundControl() = default;

juce::Component& BoundControl::getFocusTarget() noexcept
{
    switch (shape)
    {
        case Shape::toggle:
            return toggle;
        case Shape::choice:
            return combo;
        case Shape::knob:
            break;
    }
    return slider;
}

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
