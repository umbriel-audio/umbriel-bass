// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

// The functional Calibrate dialog: an overlay over the editor (a dimmed backdrop and a card) that shows
// CalibrationFlow's current step. Themed with the existing tokens; the designed first-run wizard comes later (N24).

#include "CalibrationFlow.h"
#include "Widgets.h"

namespace umbriel::ui
{
class CalibrationDialog : public juce::Component, private juce::Timer
{
public:
    explicit CalibrationDialog(UiModel& model, CalibrationFlow::Timing timing = {});
    ~CalibrationDialog() override;

    // Called when the player closes the dialog (Cancel, Done, Escape). The owner removes it (asynchronously is fine).
    std::function<void()> onClose;

    CalibrationFlow& getFlow() noexcept { return flow; }
    // Shows the flow's current step (the timer calls it after each tick).
    void refresh();

    // For tests: the buttons the current step shows.
    juce::TextButton& getPrimaryButton() noexcept { return primary; }
    juce::TextButton& getSecondaryButton() noexcept { return secondary; }
    juce::TextButton& getCloseButton() noexcept { return close; }
    juce::TextEditor& getNameEditor() noexcept { return nameEditor; }
    juce::String getPromptText() const { return prompt.getText(); }
    juce::String getStatusText() const { return status.getText(); }

    void paint(juce::Graphics&) override;
    void resized() override;
    bool keyPressed(const juce::KeyPress&) override;

private:
    void timerCallback() override;
    void primaryClicked();
    void secondaryClicked();
    void closeClicked();
    juce::Rectangle<int> cardBounds() const;

    CalibrationFlow flow;
    juce::Label title, prompt, status, countdown;
    juce::TextButton passive { "Passive" }, active { "Active" };
    juce::TextButton primary, secondary, close { "Cancel" };
    juce::TextEditor nameEditor;
    MeterBar meter { false, Token::meterLow };
};
} // namespace umbriel::ui
