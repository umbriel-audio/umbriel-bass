// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

// UI spike (N17): option (a), a JUCE WebView editor. WebView2 backend on Windows with a writable user-data folder,
// native integration, parameter relays + Web*ParameterAttachments, and a resource provider that serves embedded assets
// (no npm step: vendored ES modules and CSS variables, with JUCE's own bridge module served from the pinned JUCE tree).
// If the WebView2 runtime is missing, a readable native fallback is shown instead: JUCE would otherwise silently fall
// back to the legacy IE engine, which can't run the page.

#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_gui_extra/juce_gui_extra.h>

#include "SonarAnalyser.h"
#include "SpikeProcessor.h"

namespace umbriel::spike
{
class WebPanel : public juce::Component, private juce::Timer
{
public:
    explicit WebPanel(SpikeProcessor&);
    ~WebPanel() override;

    void paint(juce::Graphics&) override;
    void resized() override;

    // Checks that a WebView2 environment can be created (runtime installed, user-data folder usable).
    static bool isRuntimeAvailable();
    static juce::File userDataFolder();
    static int getLiveBrowserCount(); // WebBrowserComponents currently alive in this process

    bool isShowingFallback() const noexcept { return browser == nullptr; }
    bool isPageReady() const noexcept { return pageReadyMs >= 0.0; }
    double getMsToPageReady() const noexcept { return pageReadyMs; } // construction -> first frame painted, or -1
    int getFramesSent() const noexcept { return framesSent; }
    int getFramesDrawnByPage() const noexcept { return framesDrawnByPage; }
    juce::WebBrowserComponent* getBrowser() noexcept { return browser.get(); }

    // Re-sends the browser bounds to the native WebView. A host scale change (a transform on an ancestor) moves no
    // component bounds, so JUCE never resizes the WebView2 window on its own.
    void refreshNativeBounds();

private:
    void timerCallback() override;
    juce::WebBrowserComponent::Options createOptions();
    std::optional<juce::WebBrowserComponent::Resource> getResource(const juce::String& url) const;

    SpikeProcessor& processor;
    const double createdAtMs;
    double pageReadyMs = -1.0;
    int framesSent = 0;
    int framesDrawnByPage = 0;

    // Relays before the browser (its options are built from them), attachments after it (JUCE's documented order).
    juce::WebSliderRelay driveRelay { "drive" }, toneRelay { "tone" }, levelRelay { "level" };
    juce::WebToggleButtonRelay brightRelay { "bright" };
    juce::WebComboBoxRelay voicingRelay { "voicing" };
    std::unique_ptr<juce::WebBrowserComponent> browser;
    std::unique_ptr<juce::WebSliderParameterAttachment> driveAttachment, toneAttachment, levelAttachment;
    std::unique_ptr<juce::WebToggleButtonParameterAttachment> brightAttachment;
    std::unique_ptr<juce::WebComboBoxParameterAttachment> voicingAttachment;

    juce::Label fallback;
    SonarAnalyser analyser;
};
} // namespace umbriel::spike
