// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

// The N3 main panel ("frame + slots", 15 §4.1 UI direction 2026-11-05), under the header at the 1440 x 900 base size:
// the window (low-end view + tuner) on top, the chain row (stations and effect chips, each a tab with its daily
// controls as mirrors), the selected station's page below it, and the footer (CPU, latency, rates, a hint, the
// credit and the version). Every registry parameter has exactly one BoundControl: the tuner's two in the window,
// every other one on its page (the pages always exist, hidden while another one shows).

#include "BoundControl.h"
#include "ChainRow.h"
#include "HeroDisplay.h" // N19: the sonar display, Split line, band handles, sum health, Listen, tuner
#include "PageHost.h"
#include "Widgets.h"

namespace umbriel::ui
{
// Where the footer's CPU and latency come from: the UiModel's readouts in the editor (Footer::readoutsOf(model)).
struct FooterReadouts
{
    std::function<float()> cpuLoad, latencyMs;
};

// The footer: CPU and latency (UiModel readouts), the host rate and block size, the engine rate, a hint line, the
// "Captures from TONE3000" credit and the version.
class Footer : public juce::Component
{
public:
    Footer(UiModel& model, FooterReadouts readouts);
    // Reads any source with getCpuLoad() and getLatencyMs() (the UiModel; a fake one in tests). `source` must outlive
    // the footer.
    template <typename Source>
    static FooterReadouts readoutsOf(const Source& source)
    {
        return { [&source] { return source.getCpuLoad(); }, [&source] { return source.getLatencyMs(); } };
    }
    void refresh();
    juce::String getText() const; // every field, in order (tests)
    static juce::String formatCpu(float load);
    static juce::String formatLatency(float ms);
    static juce::String formatRate(double hostRate, int blockSize);
    void paint(juce::Graphics&) override;

private:
    UiModel& model;
    FooterReadouts readouts;
    juce::String cpuText, latencyText, rateText, engineText;
};

class MainPanel : public juce::Component
{
public:
    explicit MainPanel(UiModel& model);
    ~MainPanel() override;

    // Per UI tick, after UiModel::poll(). `slow` (a few times a second) also refreshes slots, names and the footer.
    void refresh(bool slow);
    void showAutoAlignValues(); // N13

    void paint(juce::Graphics&) override;
    void resized() override;

    static constexpr int preferredWidth = 1440, preferredHeight = 840; // + the header's 60: 1440 x 900
    static constexpr int windowHeight = 228, footerHeight = 30;

    // ---- For the editor and tests --------------------------------------------------------------------------------
    // Every BoundControl: the tuner's two, then each page's (hidden pages included), in station order.
    std::vector<BoundControl*> getControls() const;
    BoundControl* findControl(const juce::String& id) const;
    HeroDisplay& getHero() noexcept { return hero; }
    ChainRow& getChainRow() noexcept { return chainRow; }
    PageHost& getPageHost() noexcept { return pages; }
    Footer& getFooter() noexcept { return footer; }
    void selectStation(Station station) { pages.select(station); }

    // Components the pages provide by component ID (pages own them; the panel finds them for refreshes and tests):
    // "slot.capture", "slot.cab" (SlotView), "phonePreview" (a Button), "phoneWarning" (a Label).
    static constexpr const char* captureSlotId = "slot.capture";
    static constexpr const char* cabSlotId = "slot.cab";
    static constexpr const char* phonePreviewId = "phonePreview";
    static constexpr const char* phoneWarningId = "phoneWarning";
    juce::Component* findPageComponent(const juce::String& componentId) const;
    SlotView& getSlotView(UiModel::Slot slot) noexcept;
    juce::Button& getPhonePreviewToggle() noexcept;
    const juce::Label& getPhoneWarning() noexcept;
    // The slot card's contextual button: Reconnect (missing/failed) or "Use this file" (changed).
    void runSlotAction(UiModel::Slot slot);
    static void runSlotAction(UiModel& model, UiModel::Slot slot);

private:
    UiModel& model;
    HeroDisplay hero { model };
    ChainRow chainRow { model };
    PageHost pages { model };
    Footer footer { model, Footer::readoutsOf(model) };
    // Stand-ins returned only when a page lacks the component (a test then fails on its state, never crashes).
    SlotView missingSlot { "Missing" };
    juce::ToggleButton missingToggle;
    juce::Label missingLabel;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(MainPanel)
};
} // namespace umbriel::ui
