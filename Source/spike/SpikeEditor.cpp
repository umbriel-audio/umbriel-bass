// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "SpikeEditor.h"

#include "SpikeTokens.h"

namespace umbriel::spike
{
namespace
{
constexpr int headerHeight = 40;
}

SpikeEditor::SpikeEditor(SpikeProcessor& p) : AudioProcessorEditor(p), processor(p)
{
    setLookAndFeel(&lookAndFeel);

    title.setText("Umbriel UI Spike", juce::dontSendNotification);
    title.setFont(juce::FontOptions(18.0f, juce::Font::bold));
    addAndMakeVisible(title);

    for (auto* button : { &webButton, &nativeButton })
    {
        button->setClickingTogglesState(false);
        addAndMakeVisible(*button);
    }
    webButton.onClick = [this] { setKind(EditorKind::web); };
    nativeButton.onClick = [this] { setKind(EditorKind::native); };

    setKind(processor.getEditorKind());

    setResizable(true, true);
    setResizeLimits(560, 360, 1440, 900);
    setSize(720, 440);
    startTimerHz(4); // hosts can re-create the window under the editor; keep the renderer choice applied
}

juce::String SpikeEditor::preferredRenderer()
{
    return juce::SystemStats::getEnvironmentVariable("UMBRIEL_SPIKE_RENDERER", {}).equalsIgnoreCase("direct2d")
               ? "Direct2D"
               : "Software Renderer";
}

void SpikeEditor::parentHierarchyChanged()
{
    applyPreferredRenderer();
}

void SpikeEditor::timerCallback()
{
    applyPreferredRenderer();
}

void SpikeEditor::applyPreferredRenderer()
{
    if (auto* peer = getPeer())
    {
        const int index = peer->getAvailableRenderingEngines().indexOf(preferredRenderer());
        if (index >= 0 && index != peer->getCurrentRenderingEngine())
            peer->setCurrentRenderingEngine(index);
    }
}

SpikeEditor::~SpikeEditor()
{
    stopTimer();
    webPanel.reset();
    nativePanel.reset();
    setLookAndFeel(nullptr);
}

void SpikeEditor::setKind(EditorKind kind)
{
    processor.setEditorKind(kind);
    if (kind == EditorKind::web && webPanel == nullptr)
    {
        nativePanel.reset();
        webPanel = std::make_unique<WebPanel>(processor);
        addAndMakeVisible(*webPanel);
    }
    else if (kind == EditorKind::native && nativePanel == nullptr)
    {
        webPanel.reset();
        nativePanel = std::make_unique<NativePanel>(processor);
        addAndMakeVisible(*nativePanel);
    }
    updateButtons();
    resized();
}

void SpikeEditor::setScaleFactor(float newScale)
{
    AudioProcessorEditor::setScaleFactor(newScale);
    if (webPanel != nullptr)
        webPanel->refreshNativeBounds();
}

void SpikeEditor::updateButtons()
{
    webButton.setToggleState(getKind() == EditorKind::web, juce::dontSendNotification);
    nativeButton.setToggleState(getKind() == EditorKind::native, juce::dontSendNotification);
}

void SpikeEditor::paint(juce::Graphics& g)
{
    g.fillAll(tokens::colour("surface"));
    g.setColour(tokens::colour("knob-track"));
    g.fillRect(0, headerHeight - 1, getWidth(), 1);
}

void SpikeEditor::resized()
{
    auto area = getLocalBounds();
    auto header = area.removeFromTop(headerHeight).reduced(12, 6);
    nativeButton.setBounds(header.removeFromRight(80));
    header.removeFromRight(6);
    webButton.setBounds(header.removeFromRight(80));
    title.setBounds(header);

    if (webPanel != nullptr)
        webPanel->setBounds(area);
    if (nativePanel != nullptr)
        nativePanel->setBounds(area);
}
} // namespace umbriel::spike
