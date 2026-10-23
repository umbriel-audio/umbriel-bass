// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

// UI spike (N17): the editor shell. A header switches between the web and native panels at runtime; the choice is
// stored in the processor so it survives editor close and session reload.

#include <juce_audio_processors/juce_audio_processors.h>

#include "NativePanel.h"
#include "SpikeProcessor.h"
#include "WebPanel.h"

namespace umbriel::spike
{
class SpikeEditor : public juce::AudioProcessorEditor, private juce::Timer
{
public:
    explicit SpikeEditor(SpikeProcessor&);
    ~SpikeEditor() override;

    void paint(juce::Graphics&) override;
    void resized() override;
    void setScaleFactor(float newScale) override;

    void setKind(EditorKind kind);
    EditorKind getKind() const noexcept { return processor.getEditorKind(); }
    WebPanel* getWebPanel() noexcept { return webPanel.get(); }
    NativePanel* getNativePanel() noexcept { return nativePanel.get(); }

    // The renderer the editor asks its window for: "Software Renderer" unless UMBRIEL_SPIKE_RENDERER=direct2d. JUCE 9's
    // default Direct2D renderer cost ~96% of a core at 30 fps here (docs/ui-spike-results.md).
    static juce::String preferredRenderer();
    void parentHierarchyChanged() override;

private:
    void updateButtons();
    void timerCallback() override;
    void applyPreferredRenderer();

    SpikeProcessor& processor;
    TokenLookAndFeel lookAndFeel;
    juce::Label title;
    juce::TextButton webButton { "Web" }, nativeButton { "Native" };
    std::unique_ptr<WebPanel> webPanel;
    std::unique_ptr<NativePanel> nativePanel;
};
} // namespace umbriel::spike
