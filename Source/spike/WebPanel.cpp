// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "WebPanel.h"

#include <SpikeWebAssets.h>

#if JUCE_WINDOWS
    #ifndef NOMINMAX
        #define NOMINMAX
    #endif
    #include <windows.h>
    #include <WebView2.h>
#endif

#include <atomic>

#include "SpikeTokens.h"

namespace umbriel::spike
{
namespace
{
double nowMs()
{
    return juce::Time::getMillisecondCounterHiRes();
}

juce::WebBrowserComponent::Options baseOptions()
{
    using Options = juce::WebBrowserComponent::Options;
    // A host's own folder (the WebView2 default) is often read-only, e.g. under Program Files.
    return Options {}
        .withBackend(Options::Backend::webview2)
        .withWinWebView2Options(Options::WinWebView2 {}
                                    .withUserDataFolder(WebPanel::userDataFolder())
                                    .withBackgroundColour(tokens::colour("surface"))
                                    .withStatusBarDisabled());
}

std::vector<std::byte> toBytes(const char* data, int size)
{
    const auto* begin = reinterpret_cast<const std::byte*>(data);
    return { begin, begin + size };
}

std::atomic<int> liveBrowsers { 0 };

// Counts live browsers, so the open/close test can prove none outlives its editor.
struct CountedBrowser : juce::WebBrowserComponent
{
    explicit CountedBrowser(const Options& options) : WebBrowserComponent(options) { ++liveBrowsers; }
    ~CountedBrowser() override { --liveBrowsers; }
};

juce::String mimeTypeFor(const juce::String& path)
{
    if (path.endsWith(".html")) return "text/html";
    if (path.endsWith(".js")) return "text/javascript";
    if (path.endsWith(".css")) return "text/css";
    return "application/octet-stream";
}
} // namespace

juce::File WebPanel::userDataFolder()
{
    return juce::File::getSpecialLocation(juce::File::windowsLocalAppData)
        .getChildFile("Umbriel Audio")
        .getChildFile("Umbriel UI Spike")
        .getChildFile("WebView2");
}

int WebPanel::getLiveBrowserCount()
{
    return liveBrowsers.load();
}

bool WebPanel::isRuntimeAvailable()
{
    // On Windows this asks the WebView2 loader for the installed runtime's version: synchronous, and it creates
    // nothing. JUCE 9.0.3's WebBrowserComponent::areOptionsSupported() instead creates (and discards) a whole
    // WebView2 environment on every call.
    if (!userDataFolder().createDirectory() || !userDataFolder().hasWriteAccess())
        return false;
   #if JUCE_WINDOWS
    LPWSTR version = nullptr;
    const HRESULT hr = GetAvailableCoreWebView2BrowserVersionString(nullptr, &version);
    const bool found = SUCCEEDED(hr) && version != nullptr;
    if (version != nullptr)
        CoTaskMemFree(version);
    return found;
   #else
    return juce::WebBrowserComponent::areOptionsSupported(baseOptions());
   #endif
}

WebPanel::WebPanel(SpikeProcessor& p) : processor(p), createdAtMs(nowMs())
{
    setOpaque(true);

    if (isRuntimeAvailable())
    {
        browser = std::make_unique<CountedBrowser>(createOptions());
        auto& state = processor.getState();
        driveAttachment = std::make_unique<juce::WebSliderParameterAttachment>(
            *state.getParameter("drive"), driveRelay);
        toneAttachment = std::make_unique<juce::WebSliderParameterAttachment>(
            *state.getParameter("tone"), toneRelay);
        levelAttachment = std::make_unique<juce::WebSliderParameterAttachment>(
            *state.getParameter("level"), levelRelay);
        brightAttachment = std::make_unique<juce::WebToggleButtonParameterAttachment>(
            *state.getParameter("bright"), brightRelay);
        voicingAttachment = std::make_unique<juce::WebComboBoxParameterAttachment>(
            *state.getParameter("voicing"), voicingRelay);
        addAndMakeVisible(*browser);
        browser->goToURL(juce::WebBrowserComponent::getResourceProviderRoot());
    }
    else
    {
        fallback.setText("The web view needs the Microsoft Edge WebView2 Runtime, which isn't available on this "
                         "computer.\n\nInstall it from https://developer.microsoft.com/microsoft-edge/webview2/ "
                         "(the \"Evergreen\" runtime), then reopen this window. Until then, choose \"Native\" "
                         "above: it has the same controls.",
                         juce::dontSendNotification);
        fallback.setJustificationType(juce::Justification::centred);
        fallback.setFont(juce::FontOptions(16.0f));
        fallback.setColour(juce::Label::textColourId, tokens::colour("ink"));
        fallback.setTitle("WebView2 runtime missing");
        addAndMakeVisible(fallback);
    }

    startTimerHz(30);
}

WebPanel::~WebPanel()
{
    stopTimer();
}

juce::WebBrowserComponent::Options WebPanel::createOptions()
{
    return baseOptions()
        .withNativeIntegrationEnabled()
        .withKeepPageLoadedWhenBrowserIsHidden()
        .withOptionsFrom(driveRelay)
        .withOptionsFrom(toneRelay)
        .withOptionsFrom(levelRelay)
        .withOptionsFrom(brightRelay)
        .withOptionsFrom(voicingRelay)
        // Called by the page once its controls are bound and its first frame has been painted.
        .withNativeFunction("spikeReady",
                            [safe = juce::Component::SafePointer<WebPanel>(this)](const juce::Array<juce::var>&,
                                                                                  auto complete)
                            {
                                if (safe != nullptr && safe->pageReadyMs < 0.0)
                                    safe->pageReadyMs = nowMs() - safe->createdAtMs;
                                complete(juce::var());
                            })
        // Called by the page about once a second with the number of sonar frames it has drawn.
        .withNativeFunction("spikeStats",
                            [safe = juce::Component::SafePointer<WebPanel>(this)](const juce::Array<juce::var>& args,
                                                                                  auto complete)
                            {
                                if (safe != nullptr && args.size() > 0)
                                    safe->framesDrawnByPage = (int) args[0];
                                complete(juce::var());
                            })
        .withResourceProvider([this](const juce::String& url) { return getResource(url); });
}

std::optional<juce::WebBrowserComponent::Resource> WebPanel::getResource(const juce::String& url) const
{
    const auto path = url == "/" ? juce::String("index.html") : url.fromLastOccurrenceOf("/", false, false);

    if (path == "theme.css")
    {
        const auto css = tokens::toCss();
        return juce::WebBrowserComponent::Resource { toBytes(css.toRawUTF8(), (int) css.getNumBytesAsUTF8()),
                                                     "text/css" };
    }

    for (int i = 0; i < SpikeWebAssets::namedResourceListSize; ++i)
    {
        if (path == SpikeWebAssets::originalFilenames[i])
        {
            int size = 0;
            if (const char* data = SpikeWebAssets::getNamedResource(SpikeWebAssets::namedResourceList[i], size))
                return juce::WebBrowserComponent::Resource { toBytes(data, size), mimeTypeFor(path) };
        }
    }
    return std::nullopt;
}

void WebPanel::refreshNativeBounds()
{
    if (browser == nullptr)
        return;
    const auto bounds = browser->getBounds();
    browser->setBounds(bounds.withWidth(bounds.getWidth() + 1));
    browser->setBounds(bounds);
}

void WebPanel::paint(juce::Graphics& g)
{
    g.fillAll(tokens::colour("surface"));
}

void WebPanel::resized()
{
    if (browser != nullptr)
        browser->setBounds(getLocalBounds());
    fallback.setBounds(getLocalBounds().reduced(32));
}

void WebPanel::timerCallback()
{
    analyser.update(processor.getFeed()); // drains the feed even when the page isn't ready yet
    if (browser == nullptr || !isPageReady())
        return;

    juce::Array<juce::var> bands;
    bands.ensureStorageAllocated(SonarAnalyser::numBands);
    for (float level : analyser.getBands())
        bands.add(juce::roundToInt(level * 255.0f));

    auto frame = std::make_unique<juce::DynamicObject>();
    frame->setProperty("peak", analyser.getPeak());
    frame->setProperty("bands", std::move(bands));
    browser->emitEventIfBrowserIsVisible("sonar", juce::var(frame.release()));
    ++framesSent;
}
} // namespace umbriel::spike
