// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

// The editor header (spec §4.1): Rig prev/next/save and the rig name (N23: < > step through the library and wrap, the
// name shows the current rig with " *" once it is modified and opens the rig browser, Save asks for a name and
// confirms before overwriting one of the player's rigs), the Bass profile picker
// with the gentle "Calibrate" hint while uncalibrated (N14b), Quality Full/Lite (a mirror: the Amp + Cab page holds
// its bound control) and Settings (theme, sessions, TONE3000, setup, the Developer panel); the brand lockup on the left (N3). The header
// also opens the Calibrate dialog (UiModel::requestCalibration) over the editor.

#include <functional>
#include <memory>

#include "Brand.h" // N3: the lockup in the brand slot
#include "CalibrationDialog.h"
#include "Tone3000Dialog.h" // N22
#include "Widgets.h"
#include "row/Mirror.h"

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
    // The Dev panel is opened from Settings ("Developer panel"); the editor tells the header whether it shows.
    void setDevPanelShown(bool shown);
    bool isDevPanelShown() const noexcept { return devPanelShown; }

    // Full / Lite: a mirror of the Quality parameter (its one BoundControl is on the Amp + Cab page), one host gesture
    // per click; disabled unless the capture is an A2 one.
    MirrorChoice& getQuality() noexcept { return quality; }
    const juce::Label& getQualityHint() const noexcept { return qualityHint; }
    brand::BrandLockup& getBrandLockup() noexcept { return brandLockup; }
    juce::TextButton& getSettingsButton() noexcept { return settingsButton; }
    std::vector<juce::Component*> getPlaceholders();

    // ---- N23: rig controls ----
    juce::TextButton& getRigPrevButton() noexcept { return rigPrev; }
    juce::TextButton& getRigNextButton() noexcept { return rigNext; }
    juce::TextButton& getRigSaveButton() noexcept { return rigSave; }
    juce::TextButton& getRigNameButton() noexcept { return rigName; }
    juce::TextButton& getRigsButton() noexcept { return rigsButton; } // N3: "Rigs..." opens the rig browser too
    // N3: where the brand lockup goes (top left, about 260 x 36 at the base size).
    juce::Rectangle<int> getBrandSlot() const noexcept { return brandSlot; }
    // What the rig name shows: "No rig", or the current rig's name with " *" when modified.
    juce::String rigNameText() const;
    // The name button's accessible title: the rig's name and whether it was modified (no rig: says so).
    juce::String rigNameTitle() const;
    // Save's last step (after the name prompt and any overwrite confirmation): returns the error, empty on success.
    juce::String saveRigNamed(const juce::String& name);
    void openRigBrowser();
    // ---- end N23 ----
    // The Settings menu: theme, and "Embed my capture files in sessions" (saved with the session). Built fresh each
    // time it opens; handleSettingsChoice() acts on the item picked.
    juce::PopupMenu buildSettingsMenu();
    void handleSettingsChoice(int itemId);
    enum SettingsItem
    {
        themeLight = 1,
        themeDark,
        embedModels,
        // N22: the TONE3000 account
        t3kSignIn = 10,
        t3kSignOut = 11,
        t3kClearCache = 12,
        runSetup = 20, // N24: "Set up Umbriel..." re-runs the first-run setup
        developerPanel = 30, // shows or hides the Dev panel (every parameter as a plain control)
    };
    std::function<void()> onRunSetup; // N24: the editor opens the first-run setup
    // ---- N22: TONE3000 account items ----
    // Sign in opens the TONE3000 dialog (splash, then the browser); Clear asks first, then deletes the downloaded
    // TONE3000 models no open plugin instance uses.
    Tone3000Dialog* getTone3000Dialog() noexcept { return tone3000Dialog.get(); }
    void openTone3000SignIn();
    void closeTone3000Dialog();
    void confirmClearTone3000();
    static juce::String clearTone3000Question(int count); // the confirmation's text
    // ---- end N22 ----

    void paint(juce::Graphics&) override;
    void resized() override;

    static constexpr int height = 60; // N3: 60 + the main panel's 840 = the 900 px base height

private:
    void showSettingsMenu();
    void showProfileMenu();
    void promptRename();
    void confirmDelete();
    void stepRig(int delta);     // N23
    void promptSaveRig();        // N23
    void showRigMessage(const juce::String& message); // N23

    UiModel& model;
    juce::TextButton rigPrev { "<" }, rigNext { ">" }, rigSave { "Save" }, rigName { "No rig" },
        settingsButton { "Settings" }, rigsButton { "Rigs..." };
    bool devPanelShown = false;
    juce::Rectangle<int> brandSlot;
    juce::Label qualityHint;
    juce::TextButton profileButton, calibrateHint { "Calibrate" };
    std::vector<UiModel::ProfileEntry> menuProfiles; // what the last profile menu listed
    std::unique_ptr<CalibrationDialog> calibrationDialog;
    std::unique_ptr<Tone3000Dialog> tone3000Dialog; // N22
    MirrorChoice quality;
    brand::BrandLockup brandLockup { brand::BrandLockup::Layout::horizontal };
};
} // namespace umbriel::ui
