// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "HeaderBar.h"

namespace umbriel::ui
{
HeaderBar::HeaderBar(UiModel& m) : model(m), quality(m, umbriel::params::quality, "Quality", BoundControl::Shape::choice)
{
    for (auto* button : { &rigPrev, &rigNext, &rigSave })
    {
        button->setEnabled(false);
        button->setTooltip("Rigs: coming in a later build");
        addAndMakeVisible(*button);
    }
    rigName.setText("No rig", juce::dontSendNotification);
    rigName.setJustificationType(juce::Justification::centred);
    rigName.setEnabled(false);
    addAndMakeVisible(rigName);

    // N14b: the Bass profile picker and the "Calibrate" hint.
    profileButton.setTitle("Bass profile");
    profileButton.setTooltip("Bass profile: calibration per bass, kept on this computer (never in sessions or rigs)");
    profileButton.onClick = [this] { showProfileMenu(); };
    addAndMakeVisible(profileButton);
    calibrateHint.setTitle("Calibrate your bass");
    calibrateHint.setTooltip("Not calibrated: Comp and Drive assume a loudest note of -12 dBFS. Calibrate takes under a minute.");
    calibrateHint.onClick = [this] { model.requestCalibration(); };
    addChildComponent(calibrateHint);
    model.onCalibrateRequested = [this] { openCalibrationDialog(); };

    quality.setTooltip("A2 captures: Full or Lite (less CPU)");
    addAndMakeVisible(quality);
    qualityHint.setFont(juce::FontOptions(11.0f));
    qualityHint.setJustificationType(juce::Justification::centredLeft);
    addAndMakeVisible(qualityHint);

    settingsButton.onClick = [this] { showSettingsMenu(); };
    addAndMakeVisible(settingsButton);

    devPanelButton.setClickingTogglesState(true);
    devPanelButton.setTooltip("Every parameter as a plain control, for listening tests");
    devPanelButton.onClick = [this]
    {
        if (onDevPanelToggled)
            onDevPanelToggled(devPanelButton.getToggleState());
    };
    addAndMakeVisible(devPanelButton);
    refresh(true);
}

HeaderBar::~HeaderBar()
{
    model.onCalibrateRequested = nullptr;
    calibrationDialog.reset();
}

std::vector<juce::Component*> HeaderBar::getPlaceholders()
{
    return { &rigPrev, &rigNext, &rigSave, &rigName };
}

// ---- N14b: Bass profile picker and the Calibrate dialog ----------------------------------------------------------

juce::PopupMenu HeaderBar::buildProfileMenu()
{
    menuProfiles = model.listProfiles();
    const auto activeId = model.getActiveProfileId();
    juce::PopupMenu menu;
    menu.addSectionHeader("Bass profile");
    for (size_t i = 0; i < menuProfiles.size(); ++i)
    {
        const auto& p = menuProfiles[i];
        menu.addItem(firstProfile + (int) i, p.name + (p.calibrated ? juce::String() : juce::String(" (not calibrated)")),
                     true, p.id == activeId);
    }
    menu.addItem(noProfile, "No profile (uncalibrated)", true, activeId.isEmpty());
    menu.addSeparator();
    menu.addItem(calibrateNew, "Calibrate new bass...");
    if (activeId.isNotEmpty())
    {
        menu.addItem(renameActive, "Rename " + model.getActiveProfileName() + "...");
        menu.addItem(deleteActive, "Delete " + model.getActiveProfileName() + "...");
    }
    return menu;
}

void HeaderBar::handleProfileChoice(int itemId)
{
    juce::String error;
    if (itemId >= firstProfile && itemId - firstProfile < (int) menuProfiles.size())
        error = model.selectProfile(menuProfiles[(size_t) (itemId - firstProfile)].id);
    else if (itemId == noProfile)
        error = model.selectProfile({});
    else if (itemId == calibrateNew)
        model.requestCalibration();
    else if (itemId == renameActive)
        promptRename();
    else if (itemId == deleteActive)
        confirmDelete();
    if (error.isNotEmpty())
        juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::WarningIcon, "Bass profile", error);
    refresh(true);
}

void HeaderBar::showProfileMenu()
{
    buildProfileMenu().showMenuAsync(juce::PopupMenu::Options().withTargetComponent(&profileButton),
                                     [safe = juce::Component::SafePointer<HeaderBar>(this)](int result)
                                     {
                                         if (safe != nullptr && result != 0)
                                             safe->handleProfileChoice(result);
                                     });
}

void HeaderBar::promptRename()
{
    const auto id = model.getActiveProfileId();
    if (id.isEmpty())
        return;
    auto* window = new juce::AlertWindow("Rename bass profile", "A name for this bass:", juce::MessageBoxIconType::NoIcon, this);
    window->addTextEditor("name", model.getActiveProfileName());
    window->addButton("Rename", 1, juce::KeyPress(juce::KeyPress::returnKey));
    window->addButton("Cancel", 0, juce::KeyPress(juce::KeyPress::escapeKey));
    window->enterModalState(true, juce::ModalCallbackFunction::create(
                                      [safe = juce::Component::SafePointer<HeaderBar>(this), window, id](int button)
                                      {
                                          if (safe == nullptr || button != 1)
                                              return;
                                          const auto name = window->getTextEditorContents("name");
                                          if (const auto error = safe->model.renameProfile(id, name); error.isNotEmpty())
                                              juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::WarningIcon,
                                                                                     "Bass profile", error);
                                          safe->refresh(true);
                                      }),
                            true);
}

void HeaderBar::confirmDelete()
{
    const auto id = model.getActiveProfileId();
    if (id.isEmpty())
        return;
    const auto options = juce::MessageBoxOptions::makeOptionsOkCancel(
        juce::MessageBoxIconType::QuestionIcon, "Delete bass profile",
        "Delete \"" + model.getActiveProfileName() + "\" and its calibration? Rigs and sessions are not affected.",
        "Delete", "Cancel", this);
    juce::AlertWindow::showAsync(options, [safe = juce::Component::SafePointer<HeaderBar>(this), id](int button)
                                 {
                                     if (safe == nullptr || button != 1)
                                         return;
                                     if (const auto error = safe->model.deleteProfile(id); error.isNotEmpty())
                                         juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::WarningIcon,
                                                                                "Bass profile", error);
                                     safe->refresh(true);
                                 });
}

void HeaderBar::openCalibrationDialog()
{
    if (calibrationDialog == nullptr)
    {
        calibrationDialog = std::make_unique<CalibrationDialog>(model);
        calibrationDialog->onClose = [safe = juce::Component::SafePointer<HeaderBar>(this)]
        {
            // Not from inside the dialog's own callback: it is deleted on the next message.
            juce::MessageManager::callAsync([safe]
                                            {
                                                if (safe != nullptr)
                                                    safe->closeCalibrationDialog();
                                            });
        };
    }
    // Over the whole editor content when the header sits in it, else over the header itself (tests).
    auto* host = getParentComponent() != nullptr ? getParentComponent() : static_cast<juce::Component*>(this);
    host->addAndMakeVisible(*calibrationDialog);
    calibrationDialog->setBounds(host->getLocalBounds());
    calibrationDialog->toFront(true);
}

void HeaderBar::closeCalibrationDialog()
{
    calibrationDialog.reset();
    refresh(true);
}

void HeaderBar::setDevPanelShown(bool shown)
{
    devPanelButton.setToggleState(shown, juce::dontSendNotification);
}

void HeaderBar::refresh(bool slow)
{
    if (!slow)
        return;
    // Full/Lite only means something for A2 captures.
    const bool available = quality.isBound() && model.isQualityAvailable();
    quality.setEnabled(available);
    const auto error = model.getQualityError();
    qualityHint.setText(error.isNotEmpty() ? error : available ? juce::String() : juce::String("A2 only"),
                        juce::dontSendNotification);
    qualityHint.setColour(juce::Label::textColourId,
                          tokenColour(*this, error.isNotEmpty() ? Token::warning : Token::inkMuted));

    // N14b: the active profile's name, and the gentle "Calibrate" hint while uncalibrated.
    profileButton.setButtonText(model.getActiveProfileName());
    const bool hint = !model.isCalibrated();
    if (calibrateHint.isVisible() != hint)
        calibrateHint.setVisible(hint);
    calibrateHint.setColour(juce::TextButton::textColourOffId, tokenColour(*this, Token::accentStrong));
}

juce::PopupMenu HeaderBar::buildSettingsMenu()
{
    const auto* theme = themeOf(*this);
    const bool dark = theme != nullptr && theme->getVariant() == ThemeVariant::dark;
    juce::PopupMenu menu;
    menu.addSectionHeader("Theme");
    menu.addItem(themeLight, "Light", true, !dark);
    menu.addItem(themeDark, "Dark", true, dark);
    menu.addSeparator();
    menu.addSectionHeader("Sessions");
    menu.addItem(embedModels, "Embed my capture files in sessions", true, model.getEmbedModelsInSession());
    menu.addItem(99, "  (TONE3000 files are never embedded)", false, false);
    return menu;
}

void HeaderBar::handleSettingsChoice(int itemId)
{
    switch (itemId)
    {
        case themeLight:
        case themeDark:
            if (onThemeChosen)
                onThemeChosen(itemId == themeDark ? ThemeVariant::dark : ThemeVariant::light);
            break;
        case embedModels:
            model.setEmbedModelsInSession(!model.getEmbedModelsInSession());
            break;
        default:
            break;
    }
}

void HeaderBar::showSettingsMenu()
{
    buildSettingsMenu().showMenuAsync(juce::PopupMenu::Options().withTargetComponent(&settingsButton),
                                      [safe = juce::Component::SafePointer<HeaderBar>(this)](int result)
                                      {
                                          if (safe != nullptr)
                                              safe->handleSettingsChoice(result);
                                      });
}

void HeaderBar::paint(juce::Graphics& g)
{
    g.setColour(tokenColour(*this, Token::surfaceRaised));
    g.fillRect(getLocalBounds());
    g.setColour(tokenColour(*this, Token::outline));
    g.fillRect(getLocalBounds().removeFromBottom(1));
    g.setColour(tokenColour(*this, Token::accentStrong));
    g.setFont(juce::FontOptions(20.0f).withStyle("Bold"));
    g.drawText("UMBRIEL BASS", getLocalBounds().reduced(12, 0).removeFromLeft(180), juce::Justification::centredLeft);
}

void HeaderBar::resized()
{
    auto area = getLocalBounds().reduced(12, 0);
    area.removeFromLeft(190);

    auto centred = [](juce::Rectangle<int> r, int h) { return r.withSizeKeepingCentre(r.getWidth(), h); };
    rigPrev.setBounds(centred(area.removeFromLeft(28), 26));
    rigName.setBounds(centred(area.removeFromLeft(150), 26));
    rigNext.setBounds(centred(area.removeFromLeft(28), 26));
    area.removeFromLeft(6);
    rigSave.setBounds(centred(area.removeFromLeft(56), 26));
    area.removeFromLeft(20);
    profileButton.setBounds(centred(area.removeFromLeft(160), 26));
    area.removeFromLeft(6);
    calibrateHint.setBounds(centred(area.removeFromLeft(84), 26));

    devPanelButton.setBounds(centred(area.removeFromRight(90), 26));
    area.removeFromRight(8);
    settingsButton.setBounds(centred(area.removeFromRight(80), 26));
    area.removeFromRight(20);
    qualityHint.setBounds(area.removeFromRight(110).reduced(0, 8));
    quality.setBounds(area.removeFromRight(96).withTrimmedBottom(2));
}
} // namespace umbriel::ui
