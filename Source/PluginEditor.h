// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <juce_audio_processors/juce_audio_processors.h>

#include "PluginProcessor.h"
#include "ui/DevPanel.h"
#include "ui/FirstRunWizard.h"
#include "ui/HeaderBar.h"
#include "ui/MainPanel.h"
#include "ui/ThemeLookAndFeel.h"
#include "ui/UiModel.h"
#include "ui/UiSettings.h"

// The editor: header + the designed main panel, with the Dev panel (every parameter as a plain control) one click
// away. Everything reaches the processor through ui::UiModel. One timer (30 Hz) drives the readouts and runs only
// while the editor is showing.
// The editor is resizable at a fixed aspect ratio: everything is laid out once at the base size and drawn through a
// scale transform, which JUCE renders as vectors (text stays sharp at any size or display scale). The size and the
// theme are remembered in the UI settings file (ui/UiSettings.h), never in the session, so they can't change the sound;
// an instance reopens at the size it last had.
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

    // N3: the base layout is 1440 x 900, drawn at 75-150 %.
    static constexpr int baseWidth = umbriel::ui::UiSettingsData::currentEditorBaseWidth;
    static constexpr int baseHeight = 900;
    static constexpr double minScale = 0.75, maxScale = 1.5;
    // The scale the base layout is drawn at.
    float getUiScale() const noexcept { return uiScale; }
    // Resizes as a host or the corner handle does: through the constrainer (aspect ratio, min/max).
    void setSizeConstrained(int width, int height);
    // Tests: forget every instance's remembered size (they are keyed by processor address, which a test can reuse).
    static void forgetInstanceSizesForTesting();
    const umbriel::ui::UiSettingsData& getUiSettings() const noexcept { return settingsData; }

    // ---- N24: the first-run setup ----------------------------------------------------------------------------------
    // Shown on this machine's first editor open (no setup done, no bass profile yet), and from Settings > "Set up
    // Umbriel...". At most one editor in the process shows it; returns false when another one already does.
    bool openFirstRun();
    void closeFirstRun();
    umbriel::ui::FirstRunWizard* getFirstRun() noexcept { return firstRun.get(); }

    // ---- For tests ---------------------------------------------------------------------------------------------
    juce::Component& getContent() noexcept { return content; }
    umbriel::ui::HeaderBar& getHeader() noexcept { return header; }
    umbriel::ui::MainPanel& getMainPanel() noexcept { return mainPanel; }
    umbriel::ui::DevPanel* getDevPanel() noexcept { return devPanel.get(); }
    umbriel::ui::UiModel& getUiModel() noexcept { return model; }
    juce::TooltipWindow* getTooltipWindow() noexcept { return tooltips.get(); } // null in the standalone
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

    void saveSettingsIfChanged();
    void maybeStartFirstRun(); // N24
    void markSetupDone();      // N24

    umbriel::ui::UiSettings settings { umbriel::ui::UiSettings::defaultDirectory() };
    umbriel::ui::UiSettingsData settingsData, savedSettings;
    float uiScale = 1.0f;
    juce::Component content; // header + panels at the base size, scaled to the editor
    umbriel::ui::UiModel model;
    umbriel::ui::ThemeLookAndFeel lookAndFeel;
    umbriel::ui::HeaderBar header;
    umbriel::ui::MainPanel mainPanel;
    std::unique_ptr<umbriel::ui::DevPanel> devPanel; // built on first use
    std::unique_ptr<umbriel::ui::FirstRunWizard> firstRun; // N24: while the setup shows
    std::unique_ptr<juce::TooltipWindow> tooltips;          // plugin hosts only (the standalone window has its own)
    int ticks = 0;
    juce::uint32 rendererAppliedToPeer = 0; // unique ID of the peer the renderer choice was applied to
    VisibilityWatcher visibilityWatcher { *this };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(UmbrielEditor)
};
