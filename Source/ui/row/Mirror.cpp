// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "Mirror.h"

namespace umbriel::ui
{
namespace
{
// The parameter's own value text, with its unit when the text doesn't carry it ("6.0 dB", "150 Hz", "Funk").
juce::String valueText(const juce::RangedAudioParameter* parameter, float physical)
{
    if (parameter == nullptr)
        return juce::String(physical, 1);
    auto text = parameter->getText(parameter->convertTo0to1(physical), 32).trim();
    const auto unit = parameter->getLabel().trim();
    if (unit.isNotEmpty() && !text.endsWithIgnoreCase(unit))
        text << " " << unit;
    return text;
}
} // namespace

// ---- MirrorKnob ----------------------------------------------------------------------------------------------------
MirrorKnob::MirrorKnob(UiModel& model, const juce::String& id, const juce::String& captionText)
    : ParameterHandle(model, id, captionText, Style::knob)
{
    caption = captionText;
    getProperties().set(style::knobSizeProperty, (int) style::KnobSize::small); // the row's mini moon knobs
    auto* parameter = getParameter();
    reference = this;
    // Vertical drag over a fixed travel in the parameter's normalised (skewed) range, relative to the grab.
    positionOf = [parameter](float value)
    { return juce::Point<float>(0.0f, parameter != nullptr ? -parameter->convertTo0to1(value) * dragPixels : 0.0f); };
    valueAt = [parameter](juce::Point<float> p)
    { return parameter != nullptr ? parameter->convertFrom0to1(juce::jlimit(0.0f, 1.0f, -p.y / dragPixels)) : 0.0f; };
    // Arrows: 1 % of the travel; Shift: 0.1 %; Page: 10 % (choices: one step).
    step = [parameter](float value, int direction, bool fine, bool page)
    {
        if (parameter == nullptr)
            return value;
        const int steps = parameter->getNumSteps();
        const bool discrete = steps > 1 && steps < 100;
        const float increment = discrete ? 1.0f / (float) (steps - 1) : fine ? 0.001f : page ? 0.1f : 0.01f;
        return parameter->convertFrom0to1(juce::jlimit(0.0f, 1.0f, parameter->convertTo0to1(value) + (float) direction * increment));
    };
    format = [parameter](float value) { return valueText(parameter, value); };
    if (parameter != nullptr)
        setDescription(parameter->getName(64) + " (the page has the full control)");
    setTooltip(captionText + ": drag up or down (Shift: fine; double-click: default)");
}

// ---- MirrorKey -----------------------------------------------------------------------------------------------------
MirrorKey::MirrorKey(UiModel& model, const juce::String& id, const juce::String& text, const juce::String& offText)
    : juce::TextButton(offText.isNotEmpty() ? offText : text), parameterId(id)
{
    setClickingTogglesState(false);
    setToggleable(true);
    setWantsKeyboardFocus(true);
    if (auto* parameter = model.findParameter(id))
    {
        setTitle(parameter->getName(64));
        attachment = std::make_unique<juce::ParameterAttachment>(*parameter,
                                                                 [this, text, offText](float value)
                                                                 {
                                                                     on = value > 0.5f;
                                                                     setToggleState(on, juce::dontSendNotification);
                                                                     if (offText.isNotEmpty())
                                                                         setButtonText(on ? text : offText);
                                                                 });
        attachment->sendInitialUpdate();
    }
    else
    {
        setTitle(text);
        setEnabled(false);
    }
}

MirrorKey::~MirrorKey() = default;

void MirrorKey::paintButton(juce::Graphics& g, bool highlighted, bool down)
{
    if (!overlay)
        return juce::TextButton::paintButton(g, highlighted, down);
    const auto* theme = themeOf(*this);
    if (theme != nullptr && theme->showsFocusRing(*this))
        theme->drawFocusRing(g, getLocalBounds().toFloat(), 4.0f);
    else if (highlighted)
    {
        g.setColour(tokenColour(*this, Token::outlineStrong));
        g.drawEllipse(getLocalBounds().toFloat().withSizeKeepingCentre(12.0f, 12.0f), 1.0f);
    }
}

void MirrorKey::flip()
{
    if (attachment != nullptr)
        attachment->setValueAsCompleteGesture(on ? 0.0f : 1.0f);
}

// ---- MirrorChoice --------------------------------------------------------------------------------------------------
MirrorChoice::MirrorChoice(UiModel& model, const juce::String& id, const juce::String& name, const juce::StringArray& labels)
    : parameterId(id)
{
    setTitle(name);
    auto* parameter = model.findParameter(id);
    for (int i = 0; i < labels.size(); ++i)
    {
        auto key = std::make_unique<juce::TextButton>(labels[i]);
        key->setTitle(name + " " + labels[i]);
        key->setClickingTogglesState(false);
        key->setToggleable(true);
        key->setRadioGroupId(0);
        key->setExplicitFocusOrder(i + 1);
        key->onClick = [this, i]
        {
            if (attachment != nullptr)
                attachment->setValueAsCompleteGesture((float) i);
        };
        key->setEnabled(parameter != nullptr);
        addAndMakeVisible(*key);
        keys.push_back(std::move(key));
    }
    if (parameter != nullptr)
    {
        attachment = std::make_unique<juce::ParameterAttachment>(*parameter, [this](float value) { show(juce::roundToInt(value)); });
        attachment->sendInitialUpdate();
    }
}

MirrorChoice::~MirrorChoice() = default;

void MirrorChoice::show(int newIndex)
{
    index = newIndex;
    for (int i = 0; i < (int) keys.size(); ++i)
        keys[(size_t) i]->setToggleState(i == index, juce::dontSendNotification);
    if (onChange)
        onChange(index);
}

void MirrorChoice::resized()
{
    auto area = getLocalBounds();
    const int n = juce::jmax(1, (int) keys.size());
    const int size = (horizontal ? area.getWidth() : area.getHeight()) / n;
    for (auto& key : keys)
        key->setBounds(horizontal ? area.removeFromLeft(size) : area.removeFromTop(size));
}
} // namespace umbriel::ui
