// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "PluginEditor.h"

namespace
{
// The theme picked last in this process; new editors open with it. (Saving it per user comes with settings.)
umbriel::ui::ThemeVariant lastTheme = umbriel::ui::ThemeVariant::light;
} // namespace

UmbrielEditor::UmbrielEditor(UmbrielProcessor& p)
    : AudioProcessorEditor(p), model(p), lookAndFeel(lastTheme), header(model), mainPanel(model)
{
    setLookAndFeel(&lookAndFeel);
    header.onDevPanelToggled = [this](bool shown) { setDevPanelShown(shown); };
    header.onThemeChosen = [this](umbriel::ui::ThemeVariant variant) { setThemeVariant(variant); };
    addAndMakeVisible(header);
    addAndMakeVisible(mainPanel);

    setOpaque(true);
    setSize(umbriel::ui::MainPanel::preferredWidth,
            umbriel::ui::HeaderBar::height + umbriel::ui::MainPanel::preferredHeight);
    tick(true);
}

UmbrielEditor::~UmbrielEditor()
{
    stopTimer();
    devPanel.reset();
    setLookAndFeel(nullptr);
}

juce::String UmbrielEditor::preferredRenderer()
{
    return juce::SystemStats::getEnvironmentVariable("UMBRIEL_RENDERER", {}).equalsIgnoreCase("direct2d")
               ? "Direct2D"
               : "Software Renderer";
}

void UmbrielEditor::applyPreferredRenderer()
{
   #if JUCE_WINDOWS
    auto* peer = getPeer();
    if (peer == nullptr || peer->getUniqueID() == rendererAppliedToPeer)
        return;
    rendererAppliedToPeer = peer->getUniqueID();
    // The Direct2D cost was measured on Windows only; macOS also lists a software renderer, but its default
    // CoreGraphics renderer is the right one there, so other platforms keep their default.
    const auto engines = peer->getAvailableRenderingEngines();
    const int index = engines.indexOf(preferredRenderer());
    if (index >= 0 && index != peer->getCurrentRenderingEngine())
        peer->setCurrentRenderingEngine(index);
   #endif
}

void UmbrielEditor::setDevPanelShown(bool shown)
{
    if (shown && devPanel == nullptr)
    {
        devPanel = std::make_unique<umbriel::ui::DevPanel>(model);
        addChildComponent(*devPanel);
    }
    if (devPanel != nullptr)
        devPanel->setVisible(shown);
    mainPanel.setVisible(!shown);
    header.setDevPanelShown(shown);
    resized();
    tick(true);
}

void UmbrielEditor::setThemeVariant(umbriel::ui::ThemeVariant variant)
{
    lastTheme = variant;
    lookAndFeel.setVariant(variant);
    sendLookAndFeelChange();
    tick(true); // re-colours the text the panels colour themselves
    repaint();
}

void UmbrielEditor::paint(juce::Graphics& g)
{
    g.fillAll(lookAndFeel.colour(umbriel::ui::Token::surface));
}

void UmbrielEditor::resized()
{
    auto area = getLocalBounds();
    header.setBounds(area.removeFromTop(umbriel::ui::HeaderBar::height));
    mainPanel.setBounds(area);
    if (devPanel != nullptr)
        devPanel->setBounds(area);
}

void UmbrielEditor::visibilityChanged()
{
    updateTimer();
}

void UmbrielEditor::parentHierarchyChanged()
{
    updateTimer();
}

bool UmbrielEditor::isOnScreen() const
{
    // Like isShowing(), but a minimised window still counts: JUCE sends no callback on restore.
    for (const juce::Component* c = this; c != nullptr; c = c->getParentComponent())
        if (!c->isVisible())
            return false;
    return getPeer() != nullptr;
}

void UmbrielEditor::updateTimer()
{
    // Readouts only matter on screen: a hidden or detached editor runs no timer at all.
    if (isOnScreen())
    {
        applyPreferredRenderer();
        if (!isTimerRunning())
            startTimerHz(refreshHz);
    }
    else
    {
        stopTimer();
    }
}

void UmbrielEditor::timerCallback()
{
    if (getPeer() == nullptr) // the window went away without a hierarchy change (removeFromDesktop)
    {
        updateTimer();
        return;
    }
    applyPreferredRenderer(); // hosts can re-create the window under the editor
    if (!isShowing())
        return; // minimised
    tick(++ticks % (refreshHz / 4) == 0); // slots, quality and drawer dots ~4 times a second
}

void UmbrielEditor::tick(bool slow)
{
    model.poll();
    header.refresh(slow);
    if (isDevPanelShown())
        devPanel->refresh(slow);
    else
        mainPanel.refresh(slow);
}
