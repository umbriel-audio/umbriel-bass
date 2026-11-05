// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

// The TONE3000 dialog (N22): shows a Tone3000Flow over the editor (splash, "Waiting for browser... [Cancel]", tone
// details with the model selector, download progress with Cancel, the result or a readable error). It owns the flow,
// so closing it (or the editor) cancels whatever runs. Message thread only.

#include "Tone3000Brand.h"
#include "Tone3000Flow.h"
#include "Widgets.h"

namespace umbriel::ui
{
class Tone3000Dialog : public juce::Component
{
public:
    Tone3000Dialog(UiModel& model, UiModel::Slot slot);
    ~Tone3000Dialog() override;

    // Called when the player closes the dialog (Cancel, Close, Escape) or the flow went back to idle. The owner
    // removes it (asynchronously is fine).
    std::function<void()> onClose;

    Tone3000Flow& getFlow() noexcept { return flow; }
    void refresh();

    // For tests.
    juce::TextButton& getPrimaryButton() noexcept { return primary; }
    juce::TextButton& getCloseButton() noexcept { return close; }
    juce::ComboBox& getModelBox() noexcept { return modelBox; }
    juce::String getBodyText() const { return body.getText(); }
    juce::String getDetailsText() const { return details.getText(); }

    void paint(juce::Graphics&) override;
    void resized() override;
    bool keyPressed(const juce::KeyPress&) override;

    // Shows `dialog` over the editor that contains `anchor` (or over `anchor` itself, e.g. in a headless test).
    static void present(Tone3000Dialog& dialog, juce::Component& anchor);

private:
    void primaryClicked();
    void closeClicked();
    juce::Rectangle<int> cardBounds() const;

    Tone3000Flow flow;
    juce::Label title, body, details;
    juce::ComboBox modelBox;
    double progress = 0.0;
    juce::ProgressBar progressBar { progress };
    juce::HyperlinkButton toneLink { "Open on TONE3000", juce::URL(Tone3000Brand::homeUrl) };
    juce::TextButton primary, close { "Cancel" };
    bool closing = false;
};
} // namespace umbriel::ui
