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

    bassProfile.setTextWhenNothingSelected("Bass profile");
    bassProfile.setTitle("Bass profile");
    bassProfile.setTooltip("Bass profiles: coming with calibration");
    bassProfile.setEnabled(false);
    addAndMakeVisible(bassProfile);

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

std::vector<juce::Component*> HeaderBar::getPlaceholders()
{
    return { &rigPrev, &rigNext, &rigSave, &rigName, &bassProfile };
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
    bassProfile.setBounds(centred(area.removeFromLeft(160), 26));

    devPanelButton.setBounds(centred(area.removeFromRight(90), 26));
    area.removeFromRight(8);
    settingsButton.setBounds(centred(area.removeFromRight(80), 26));
    area.removeFromRight(20);
    qualityHint.setBounds(area.removeFromRight(110).reduced(0, 8));
    quality.setBounds(area.removeFromRight(96).withTrimmedBottom(2));
}
} // namespace umbriel::ui
