// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "HeaderBar.h"

#include "RigBrowser.h"

namespace umbriel::ui
{
HeaderBar::HeaderBar(UiModel& m) : model(m), quality(m, umbriel::params::quality, "Quality", { "Full", "Lite" })
{
    addAndMakeVisible(brandLockup);
    // N23: rig controls.
    rigPrev.setTitle("Previous rig");
    rigPrev.setTooltip("Previous rig");
    rigPrev.onClick = [this] { stepRig(-1); };
    rigNext.setTitle("Next rig");
    rigNext.setTooltip("Next rig");
    rigNext.onClick = [this] { stepRig(1); };
    rigSave.setTitle("Save rig");
    rigSave.setTooltip("Save what plays as one of your rigs (your bass profile and Input trim are not part of a rig)");
    rigSave.onClick = [this] { promptSaveRig(); };
    rigName.setTitle(rigNameTitle());
    rigName.setTooltip("Rigs: click to browse the factory rigs and your own");
    rigName.onClick = [this] { openRigBrowser(); };
    rigsButton.setTitle("Rig browser");
    rigsButton.setTooltip("Rigs: browse the factory rigs and your own");
    rigsButton.onClick = [this] { openRigBrowser(); };
    for (auto* button : { &rigPrev, &rigName, &rigNext, &rigSave, &rigsButton })
        addAndMakeVisible(*button);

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

    quality.horizontal = true;
    for (int i = 0; i < quality.getNumKeys(); ++i)
        quality.getKey(i).setTooltip("A2 captures: Full or Lite (less CPU)");
    addAndMakeVisible(quality);
    qualityHint.setFont(juce::FontOptions(11.0f));
    qualityHint.setJustificationType(juce::Justification::centredLeft);
    addAndMakeVisible(qualityHint);

    settingsButton.onClick = [this] { showSettingsMenu(); };
    addAndMakeVisible(settingsButton);

    refresh(true);
}

HeaderBar::~HeaderBar()
{
    model.onCalibrateRequested = nullptr;
    calibrationDialog.reset();
}

std::vector<juce::Component*> HeaderBar::getPlaceholders()
{
    return {}; // N23: the rig controls are live
}

// ---- N23: rig controls ---------------------------------------------------------------------------------------------

juce::String HeaderBar::rigNameText() const
{
    const auto name = model.getCurrentRigName();
    if (model.getCurrentRigId().isEmpty() || name.isEmpty())
        return "No rig";
    return name + (model.isRigModified() ? " *" : "");
}

// What a screen reader says for the name button (JUCE reads the title, not the button text): the rig and its state.
juce::String HeaderBar::rigNameTitle() const
{
    const auto name = model.getCurrentRigName();
    if (model.getCurrentRigId().isEmpty() || name.isEmpty())
        return "Rig browser, no rig loaded";
    return "Rig browser, current rig " + name + (model.isRigModified() ? ", modified" : "");
}

void HeaderBar::showRigMessage(const juce::String& message)
{
    if (message.isNotEmpty())
        juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::WarningIcon, "Rig", message);
}

void HeaderBar::stepRig(int delta)
{
    const auto message = model.stepRig(delta);
    refresh(true);
    showRigMessage(message);
}

juce::String HeaderBar::saveRigNamed(const juce::String& name)
{
    const auto error = model.saveCurrentAsRig(name);
    refresh(true);
    return error;
}

void HeaderBar::promptSaveRig()
{
    const auto currentId = model.getCurrentRigId();
    // A user rig's own name is offered, so Save then OK overwrites it (after the confirmation).
    const auto suggested = currentId.startsWith(umbriel::state::RigLibrary::userPrefix) ? model.getCurrentRigName()
                                                                                       : juce::String();
    auto* window = new juce::AlertWindow("Save rig", "A name for this rig:", juce::MessageBoxIconType::NoIcon, this);
    window->addTextEditor("name", suggested);
    window->addButton("Save", 1, juce::KeyPress(juce::KeyPress::returnKey));
    window->addButton("Cancel", 0, juce::KeyPress(juce::KeyPress::escapeKey));
    window->enterModalState(
        true, juce::ModalCallbackFunction::create(
                  [safe = juce::Component::SafePointer<HeaderBar>(this), window](int button)
                  {
                      if (safe == nullptr || button != 1)
                          return;
                      const auto name = umbriel::state::RigLibrary::cleanName(window->getTextEditorContents("name"));
                      if (!safe->model.userRigExists(name))
                      {
                          safe->showRigMessage(safe->saveRigNamed(name));
                          return;
                      }
                      const auto options = juce::MessageBoxOptions::makeOptionsOkCancel(
                          juce::MessageBoxIconType::QuestionIcon, "Save rig",
                          "You already have a rig called \"" + name + "\". Replace it?", "Replace", "Cancel", safe.getComponent());
                      juce::AlertWindow::showAsync(options, [safe, name](int choice)
                                                   {
                                                       if (safe != nullptr && choice == 1)
                                                           safe->showRigMessage(safe->saveRigNamed(name));
                                                   });
                  }),
        true);
}

void HeaderBar::openRigBrowser()
{
    auto browser = std::make_unique<RigBrowser>(model);
    auto* raw = browser.get();
    // Inside the editor (hosts don't always like extra desktop windows).
    auto* parent = getTopLevelComponent();
    const auto area = parent->getLocalArea(this, rigName.getBounds());
    auto& box = juce::CallOutBox::launchAsynchronously(std::move(browser), area, parent);
    raw->onRigLoaded = [safe = juce::Component::SafePointer<HeaderBar>(this),
                        boxSafe = juce::Component::SafePointer<juce::CallOutBox>(&box)](const juce::String& message)
    {
        if (boxSafe != nullptr)
            boxSafe->dismiss();
        if (safe != nullptr)
        {
            safe->refresh(true);
            safe->showRigMessage(message);
        }
    };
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
    devPanelShown = shown;
}

void HeaderBar::refresh(bool slow)
{
    if (!slow)
        return;
    // Full/Lite only means something for A2 captures.
    const bool available = model.findParameter(umbriel::params::quality) != nullptr && model.isQualityAvailable();
    quality.setEnabled(available);
    const auto error = model.getQualityError();
    qualityHint.setText(error.isNotEmpty() ? error : available ? juce::String() : juce::String("A2 only"),
                        juce::dontSendNotification);
    qualityHint.setColour(juce::Label::textColourId,
                          tokenColour(*this, error.isNotEmpty() ? Token::warning : Token::inkMuted));

    // N23: the current rig and its modified marker.
    if (const auto text = rigNameText(); rigName.getButtonText() != text)
        rigName.setButtonText(text);
    if (const auto title = rigNameTitle(); rigName.getTitle() != title)
        rigName.setTitle(title);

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
    // N22: the TONE3000 account.
    menu.addSeparator();
    menu.addSectionHeader(Tone3000Brand::name);
    const bool t3kConfigured = model.isTone3000Configured();
    const bool t3kSignedIn = t3kConfigured && model.isTone3000SignedIn();
    menu.addItem(t3kSignIn, t3kConfigured ? "Sign in to TONE3000..." : "Sign in to TONE3000 (not configured in this build)",
                 t3kConfigured && !t3kSignedIn, false);
    menu.addItem(t3kSignOut, "Sign out of TONE3000", t3kSignedIn, false);
    menu.addItem(t3kClearCache, "Clear downloaded TONE3000 models...", true, false);
    menu.addSeparator(); // N24
    menu.addItem(runSetup, "Set up Umbriel..."); // N24
    // Every parameter as a plain control. A header key while the designed pages were being built; they hold every
    // parameter now, so it lives here for listening tests, bug reports and people adding parameters.
    menu.addSeparator();
    menu.addItem(developerPanel, "Developer panel", true, devPanelShown);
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
        case t3kSignIn: openTone3000SignIn(); break;   // N22
        case t3kSignOut: model.signOutOfTone3000(); break;
        case t3kClearCache: confirmClearTone3000(); break;
        case runSetup: // N24
            if (onRunSetup)
                onRunSetup();
            break;
        case developerPanel:
            if (onDevPanelToggled)
                onDevPanelToggled(!devPanelShown); // the editor shows it and calls setDevPanelShown()
            break;
        default:
            break;
    }
}

// ---- N22: TONE3000 account items ----------------------------------------------------------------------------------
void HeaderBar::openTone3000SignIn()
{
    tone3000Dialog.reset();
    tone3000Dialog = std::make_unique<Tone3000Dialog>(model, UiModel::Slot::model);
    tone3000Dialog->onClose = [safe = juce::Component::SafePointer<HeaderBar>(this)]
    {
        juce::MessageManager::callAsync([safe]
                                        {
                                            if (safe != nullptr)
                                                safe->closeTone3000Dialog();
                                        });
    };
    auto* host = getParentComponent() != nullptr ? getParentComponent() : static_cast<juce::Component*>(this);
    Tone3000Dialog::present(*tone3000Dialog, *host);
    tone3000Dialog->getFlow().signIn();
}

void HeaderBar::closeTone3000Dialog()
{
    tone3000Dialog.reset();
}

juce::String HeaderBar::clearTone3000Question(int count)
{
    // Honest about what can't come back: a tone made private or deleted on TONE3000 can't be downloaded again.
    return "Delete " + juce::String(count) + " downloaded TONE3000 model" + (count == 1 ? "" : "s")
           + " from this computer? The ones open plugin instances or your saved rigs use are kept. Sessions that use "
             "the others can download them again when you're signed in, unless the tone has since been made private or "
             "deleted on TONE3000; then that capture is gone for good.";
}

void HeaderBar::confirmClearTone3000()
{
    const int count = model.countTone3000Downloads();
    if (count == 0)
    {
        juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::InfoIcon, "Clear downloaded TONE3000 models",
                                               "There are no downloaded TONE3000 models to clear (the ones open "
                                               "plugin instances or your saved rigs use are kept).");
        return;
    }
    const auto options = juce::MessageBoxOptions::makeOptionsOkCancel(
        juce::MessageBoxIconType::QuestionIcon, "Clear downloaded TONE3000 models", clearTone3000Question(count),
        "Delete", "Cancel", this);
    juce::AlertWindow::showAsync(options, [safe = juce::Component::SafePointer<HeaderBar>(this)](int result)
                                 {
                                     if (safe != nullptr && result == 1)
                                         safe->model.clearTone3000Downloads();
                                 });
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
    g.setColour(tokenColour(*this, Token::surface));
    g.fillRect(getLocalBounds());
    g.setColour(tokenColour(*this, Token::outline));
    g.fillRect(getLocalBounds().removeFromBottom(1));

    // Section captions before their controls (the brand lockup draws itself in the brand slot).
    g.setColour(tokenColour(*this, Token::inkMuted));
    g.setFont(juce::FontOptions(12.0f).withStyle("Bold"));
    const auto caption = [&](const char* text, const juce::Component& before)
    { g.drawText(text, before.getX() - 74, 0, 66, getHeight(), juce::Justification::centredRight, false); };
    caption("RIG", rigPrev);
    caption("BASS", profileButton);
}

void HeaderBar::resized()
{
    auto area = getLocalBounds().reduced(20, 0);
    brandSlot = area.removeFromLeft(260).withSizeKeepingCentre(260, 36);
    brandLockup.setBounds(brandSlot.withWidth(juce::jmin(brandSlot.getWidth(),
                                                         brand::BrandLockup::preferredWidthForHeight(brandSlot.getHeight()))));
    area.removeFromLeft(56);

    auto centred = [](juce::Rectangle<int> r, int h) { return r.withSizeKeepingCentre(r.getWidth(), h); };
    rigPrev.setBounds(centred(area.removeFromLeft(26), 28));
    area.removeFromLeft(4);
    rigName.setBounds(centred(area.removeFromLeft(140), 28));
    area.removeFromLeft(4);
    rigNext.setBounds(centred(area.removeFromLeft(26), 28));
    area.removeFromLeft(10);
    rigSave.setBounds(centred(area.removeFromLeft(60), 28));
    area.removeFromLeft(6);
    rigsButton.setBounds(centred(area.removeFromLeft(70), 28));
    area.removeFromLeft(64);
    profileButton.setBounds(centred(area.removeFromLeft(156), 28));
    area.removeFromLeft(6);
    calibrateHint.setBounds(centred(area.removeFromLeft(96), 28));

    settingsButton.setBounds(centred(area.removeFromRight(96), 28));
    area.removeFromRight(14);
    quality.setBounds(centred(area.removeFromRight(112), 28));
    area.removeFromRight(4);
    qualityHint.setBounds(area.removeFromRight(110).reduced(0, 14));
}
} // namespace umbriel::ui
