// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <juce_audio_processors/juce_audio_processors.h>

#include "PluginProcessor.h"
#include "ui/DevPanel.h"
#include "ui/HeaderBar.h"
#include "ui/MainPanel.h"
#include "ui/ThemeLookAndFeel.h"
#include "ui/UiModel.h"

// The editor: header + the designed main panel, with the Dev panel (every parameter as a plain control) one click
// away. Everything reaches the processor through ui::UiModel. One timer (30 Hz) drives the readouts and runs only
// while the editor is showing.
class UmbrielEditor : public juce::AudioProcessorEditor, private juce::Timer
{
public:
    explicit UmbrielEditor(UmbrielProcessor&);
    ~UmbrielEditor() override;

    void paint(juce::Graphics&) override;
    void resized() override;
    void visibilityChanged() override;
    void parentHierarchyChanged() override;

    void setDevPanelShown(bool shown);
    bool isDevPanelShown() const noexcept { return devPanel != nullptr && devPanel->isVisible(); }
    void setThemeVariant(umbriel::ui::ThemeVariant variant);
    umbriel::ui::ThemeVariant getThemeVariant() const noexcept { return lookAndFeel.getVariant(); }

    // ---- For tests -----------------------------------------------------------------------------------------------
    umbriel::ui::HeaderBar& getHeader() noexcept { return header; }
    umbriel::ui::MainPanel& getMainPanel() noexcept { return mainPanel; }
    umbriel::ui::DevPanel* getDevPanel() noexcept { return devPanel.get(); }
    bool isRefreshTimerRunning() const noexcept { return isTimerRunning(); }
    void refreshNow() { tick(true); }

    static constexpr int refreshHz = 30;
    // JUCE's Direct2D renderer cost a full core on the development machine (docs/ui-spike-results.md); the editor
    // uses the software renderer unless UMBRIEL_RENDERER=direct2d.
    static juce::String preferredRenderer();

private:
    void timerCallback() override;
    void tick(bool slow);
    void updateTimer();
    void applyPreferredRenderer();
    bool isOnScreen() const;

    // Tells the editor when it, or any parent, is shown or hidden, or moves to another window.
    class VisibilityWatcher : public juce::ComponentMovementWatcher
    {
    public:
        explicit VisibilityWatcher(UmbrielEditor& e) : juce::ComponentMovementWatcher(&e), editor(e) {}
        void componentMovedOrResized(bool, bool) override {}
        void componentPeerChanged() override { editor.updateTimer(); }
        void componentVisibilityChanged() override { editor.updateTimer(); }

    private:
        UmbrielEditor& editor;
    };

    umbriel::ui::UiModel model;
    umbriel::ui::ThemeLookAndFeel lookAndFeel;
    umbriel::ui::HeaderBar header;
    umbriel::ui::MainPanel mainPanel;
    std::unique_ptr<umbriel::ui::DevPanel> devPanel; // built on first use
    int ticks = 0;
    juce::uint32 rendererAppliedToPeer = 0; // unique ID of the peer the renderer choice was applied to
    VisibilityWatcher visibilityWatcher { *this };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(UmbrielEditor)
};
