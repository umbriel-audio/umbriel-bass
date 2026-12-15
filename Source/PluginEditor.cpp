// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "PluginEditor.h"

#include <map>

namespace
{
// The width each processor's editor last had, so an instance reopens at its own size. Keyed by address: a later
// processor at a reused address only inherits a window size, nothing that affects audio.
std::map<const void*, int>& instanceWidths()
{
    static std::map<const void*, int> widths;
    return widths;
}
} // namespace

UmbrielEditor::UmbrielEditor(UmbrielProcessor& p)
    : AudioProcessorEditor(p),
      settingsData(settings.load()),
      savedSettings(settingsData),
      model(p),
      lookAndFeel(settingsData.theme),
      header(model),
      mainPanel(model)
{
    setLookAndFeel(&lookAndFeel);
    header.onDevPanelToggled = [this](bool shown) { setDevPanelShown(shown); };
    header.onThemeChosen = [this](umbriel::ui::ThemeVariant variant) { setThemeVariant(variant); };
    content.setTitle("Umbriel Bass");
    content.addAndMakeVisible(header);
    content.addAndMakeVisible(mainPanel);
    content.setBounds(0, 0, baseWidth, baseHeight);
    addAndMakeVisible(content);
    // Tooltips in plugin hosts. The standalone's window has its own TooltipWindow, which covers the editor inside it
    // (same peer), so a second one here would show every tip twice.
    if (processor.wrapperType != juce::AudioProcessor::wrapperType_Standalone)
        tooltips = std::make_unique<juce::TooltipWindow>(this);

    // This instance's last size, else the last size saved, else the base size (read before the resize limits,
    // which resize the still empty editor).
    int width = baseWidth;
    if (const auto it = instanceWidths().find(&p); it != instanceWidths().end())
        width = it->second;
    else if (settingsData.editorWidth > 0)
        width = settingsData.editorWidthForBase(baseWidth); // same scale, even if saved under the pre-N3 base
    width = juce::jlimit(juce::roundToInt(baseWidth * minScale), juce::roundToInt(baseWidth * maxScale), width);

    setOpaque(true);
    setResizable(true, true);
    setResizeLimits(juce::roundToInt(baseWidth * minScale), juce::roundToInt(baseHeight * minScale),
                    juce::roundToInt(baseWidth * maxScale), juce::roundToInt(baseHeight * maxScale));
    getConstrainer()->setFixedAspectRatio((double) baseWidth / (double) baseHeight);
    setSize(width, juce::roundToInt(width * (double) baseHeight / (double) baseWidth));
    header.onRunSetup = [this] { openFirstRun(); }; // N24
    maybeStartFirstRun();                            // N24
    tick(true);
}

UmbrielEditor::~UmbrielEditor()
{
    stopTimer();
    // N24: closing the editor mid-setup counts as Skip setup: nothing committed, Input trim put back, first run done.
    if (firstRun != nullptr && !firstRun->isFinished())
    {
        firstRun->onFinished = nullptr; // no asynchronous removal: it goes now
        firstRun->skipSetup();
        markSetupDone();
    }
    firstRun.reset();
    saveSettingsIfChanged();
    devPanel.reset();
    tooltips.reset();
    setLookAndFeel(nullptr);
}

void UmbrielEditor::saveSettingsIfChanged()
{
    // Only the fields this editor changed: another editor may have saved its own changes since.
    if (settingsData != savedSettings && settings.saveChanges(savedSettings, settingsData))
        savedSettings = settingsData;
}

// ---- N24: the first-run setup ----------------------------------------------------------------------------------------

void UmbrielEditor::maybeStartFirstRun()
{
    if (!umbriel::ui::FirstRunWizard::autoShowApplies(processor.wrapperType))
        return; // a processor no plugin wrapper made (the test and soak binaries): leave the machine's settings alone
    using Decision = umbriel::ui::FirstRunWizard::Decision;
    // Fresh from the file: another editor may have finished the setup since this one read its settings.
    switch (umbriel::ui::FirstRunWizard::decide(settings.load(), !model.listProfiles().empty(),
                                                umbriel::ui::FirstRunWizard::getOpenCount() > 0))
    {
        case Decision::show: openFirstRun(); break;
        case Decision::markDone: markSetupDone(); break;
        case Decision::none: break;
    }
}

void UmbrielEditor::markSetupDone()
{
    settingsData.setupVersion = umbriel::ui::UiSettingsData::currentSetupVersion;
    saveSettingsIfChanged();
}

bool UmbrielEditor::openFirstRun()
{
    if (firstRun != nullptr && firstRun->isFinished())
        firstRun.reset(); // finished, waiting for its asynchronous removal
    if (firstRun == nullptr)
    {
        if (umbriel::ui::FirstRunWizard::getOpenCount() > 0)
            return false; // another editor is showing it
        header.closeCalibrationDialog();
        firstRun = std::make_unique<umbriel::ui::FirstRunWizard>(model);
        firstRun->onFinished = [this](bool)
        {
            // Finished or skipped, the setup has run on this machine.
            markSetupDone();
            // Not from inside the wizard's own callback: it is deleted on the next message.
            juce::MessageManager::callAsync([safe = juce::Component::SafePointer<UmbrielEditor>(this)]
                                            {
                                                if (safe != nullptr)
                                                    safe->closeFirstRun();
                                            });
        };
        content.addAndMakeVisible(*firstRun);
        firstRun->setBounds(content.getLocalBounds());
    }
    firstRun->toFront(true);
    return true;
}

void UmbrielEditor::closeFirstRun()
{
    firstRun.reset();
    tick(true);
}

void UmbrielEditor::forgetInstanceSizesForTesting()
{
    instanceWidths().clear();
}

void UmbrielEditor::setSizeConstrained(int width, int height)
{
    getConstrainer()->setBoundsForComponent(this, getBounds().withSize(width, height), false, false, true, true);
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
        devPanel->onBack = [this] { setDevPanelShown(false); };
        content.addChildComponent(*devPanel);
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
    settingsData.theme = variant;
    saveSettingsIfChanged();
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
    // The base layout, scaled to fit and centred (a host that ignores the aspect ratio gets a margin, not clipping).
    uiScale = (float) juce::jmin((double) getWidth() / baseWidth, (double) getHeight() / baseHeight);
    if (uiScale <= 0.0f)
        uiScale = 1.0f;
    content.setTransform(juce::AffineTransform::scale(uiScale).translated(
        (float) (getWidth() - baseWidth * uiScale) * 0.5f, (float) (getHeight() - baseHeight * uiScale) * 0.5f));
    instanceWidths()[&processor] = getWidth();
    settingsData.editorWidth = getWidth();
    settingsData.editorBaseWidth = baseWidth;

    auto area = content.getLocalBounds();
    header.setBounds(area.removeFromTop(umbriel::ui::HeaderBar::height));
    mainPanel.setBounds(area);
    if (devPanel != nullptr)
        devPanel->setBounds(area);
    if (firstRun != nullptr)
        firstRun->setBounds(content.getLocalBounds()); // N24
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
