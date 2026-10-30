// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

// The editor header (spec §4.1): Rig prev/next/save and Bass profile (placeholders until rigs and calibration are
// wired in), Quality Full/Lite (live), Settings (theme switch) and the Dev panel toggle.

#include <functional>

#include "BoundControl.h"
#include "Widgets.h"

namespace umbriel::ui
{
class HeaderBar : public juce::Component
{
public:
    explicit HeaderBar(UiModel& model);

    std::function<void(bool)> onDevPanelToggled;
    std::function<void(ThemeVariant)> onThemeChosen;

    void refresh(bool slow);
    void setDevPanelShown(bool shown);

    BoundControl& getQuality() noexcept { return quality; }
    juce::TextButton& getDevPanelButton() noexcept { return devPanelButton; }
    juce::TextButton& getSettingsButton() noexcept { return settingsButton; }
    std::vector<juce::Component*> getPlaceholders();
    // The Settings menu: theme, and "Embed my capture files in sessions" (saved with the session). Built fresh each
    // time it opens; handleSettingsChoice() acts on the item picked.
    juce::PopupMenu buildSettingsMenu();
    void handleSettingsChoice(int itemId);
    enum SettingsItem
    {
        themeLight = 1,
        themeDark,
        embedModels,
    };

    void paint(juce::Graphics&) override;
    void resized() override;

    static constexpr int height = 48;

private:
    void showSettingsMenu();

    UiModel& model;
    juce::TextButton rigPrev { "<" }, rigNext { ">" }, rigSave { "Save" }, settingsButton { "Settings" },
        devPanelButton { "Dev panel" };
    juce::Label rigName, qualityHint;
    juce::ComboBox bassProfile;
    BoundControl quality;
};
} // namespace umbriel::ui
