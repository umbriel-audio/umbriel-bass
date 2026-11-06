// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

// Mirrors (N3): the chain row's small interactive views of a parameter whose one BoundControl lives on a page. They
// read and write through the UiModel by ID (a ParameterAttachment, so they follow automation), a drag or a click is
// one host gesture, and they are never BoundControls (the binding test counts exactly one of those per parameter).

#include "../HeroDisplay.h" // ParameterHandle

namespace umbriel::ui
{
// A small moon knob: drag up/down (relative to the grab; Shift for fine), arrows / Page Up/Down / Home/End, double-click
// resets. Its value text comes from the parameter (with the unit).
class MirrorKnob : public ParameterHandle
{
public:
    MirrorKnob(UiModel& model, const juce::String& parameterId, const juce::String& caption);
    static constexpr float dragPixels = 160.0f; // a full turn
};

// A key (or a lamp) for an on/off parameter: each click flips it as one complete gesture. A key named by its verb
// ("IR", "Mute") keeps its text and its lamp shows the state; given an offText, the text follows the state ("On" /
// "Off"), so an off key never reads "On".
class MirrorKey : public juce::TextButton
{
public:
    MirrorKey(UiModel& model, const juce::String& parameterId, const juce::String& text,
              const juce::String& offText = {});
    ~MirrorKey() override;
    bool isBound() const noexcept { return attachment != nullptr; }
    const juce::String& getParameterId() const noexcept { return parameterId; }
    bool isOn() const noexcept { return on; }
    void flip(); // what a click does (synchronously: a click goes through the message loop)
    // A lamp overlay: the key sits over a lamp something else draws (an effect chip's) and paints only its focus ring.
    bool overlay = false;
    void paintButton(juce::Graphics&, bool highlighted, bool down) override;

protected:
    void clicked() override { flip(); }

private:
    juce::String parameterId;
    std::unique_ptr<juce::ParameterAttachment> attachment;
    bool on = false;
};

// One key per choice (Split / Blend / Amp / DI): a click selects it as one complete gesture.
class MirrorChoice : public juce::Component
{
public:
    MirrorChoice(UiModel& model, const juce::String& parameterId, const juce::String& name, const juce::StringArray& labels);
    ~MirrorChoice() override;
    int getIndex() const noexcept { return index; }
    int getNumKeys() const noexcept { return (int) keys.size(); }
    juce::TextButton& getKey(int i) { return *keys[(size_t) i]; }
    std::function<void(int)> onChange;
    bool horizontal = false; // keys side by side (the header's Full / Lite) instead of stacked
    void resized() override;

private:
    void show(int newIndex);
    juce::String parameterId;
    std::vector<std::unique_ptr<juce::TextButton>> keys;
    std::unique_ptr<juce::ParameterAttachment> attachment;
    int index = 0;
};
} // namespace umbriel::ui
