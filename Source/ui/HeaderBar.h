// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

// The editor header (spec §4.1): Rig prev/next/save (placeholders until rigs are wired in), the Bass profile picker
// with the gentle "Calibrate" hint while uncalibrated (N14b), Quality Full/Lite (live), Settings (theme switch) and
// the Dev panel toggle. The header also opens the Calibrate dialog (UiModel::requestCalibration) over the editor.

#include <functional>
#include <memory>

#include "BoundControl.h"
#include "CalibrationDialog.h"
#include "Widgets.h"

namespace umbriel::ui
{
class HeaderBar : public juce::Component
{
public:
    explicit HeaderBar(UiModel& model);
    ~HeaderBar() override;

    // ---- N14b: Bass profile picker and the Calibrate dialog ----
    // The picker's menu: every profile (the active one ticked), "No profile (uncalibrated)", "Calibrate new bass...",
    // and Rename / Delete for the active profile. Built fresh each time it opens; handleProfileChoice() acts on it.
    juce::PopupMenu buildProfileMenu();
    void handleProfileChoice(int itemId);
    enum ProfileItem
    {
        calibrateNew = 1,
        noProfile,
        renameActive,
        deleteActive,
        firstProfile = 100, // + index into the list the menu was built from
    };
    juce::TextButton& getProfileButton() noexcept { return profileButton; }
    juce::TextButton& getCalibrateHint() noexcept { return calibrateHint; }
    void openCalibrationDialog();
    void closeCalibrationDialog();
    CalibrationDialog* getCalibrationDialog() noexcept { return calibrationDialog.get(); }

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
    void showProfileMenu();
    void promptRename();
    void confirmDelete();

    UiModel& model;
    juce::TextButton rigPrev { "<" }, rigNext { ">" }, rigSave { "Save" }, settingsButton { "Settings" },
        devPanelButton { "Dev panel" };
    juce::Label rigName, qualityHint;
    juce::TextButton profileButton, calibrateHint { "Calibrate" };
    std::vector<UiModel::ProfileEntry> menuProfiles; // what the last profile menu listed
    std::unique_ptr<CalibrationDialog> calibrationDialog;
    BoundControl quality;
};
} // namespace umbriel::ui
