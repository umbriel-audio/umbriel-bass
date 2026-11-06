// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

// The N3 station pages (N3-coverage §5): one page per station, shown below the chain row while its station is
// selected. Every registry parameter except tunerMute and tunerReference (the window's tuner) has its one
// BoundControl on exactly one page; a page builds all of its controls up front, so they exist while it is hidden.
// Layout at the base editor size: a 1408 x 390 page, a head (title, subtitle, the head ON latch), set-and-forget
// controls on the left, the graph on the right, and a MORE key (with a dot when anything folded under it is off its
// default, spec §8) that swaps the graph for the folded controls. A page's UI timer runs only while it is shown.

#include <functional>
#include <memory>
#include <vector>

#include "../BoundControl.h"
#include "../Contracts.h"
#include "../Widgets.h"
#include "graphs/EqCurve.h"
#include "graphs/Graphs.h"

namespace umbriel::ui
{
// A row of keys for a choice parameter (Sound, Style, Mode, Sub HPF, Bass corner). The parameter's one BoundControl
// stays the owner (hidden inside this component); a key selects its item through it, so the host sees the same
// single gesture as from the choice box.
class ChoiceKeys : public juce::Component
{
public:
    ChoiceKeys(BoundControl& control, const juce::String& caption, int keyWidth, int keyHeight);
    // Optional: draws a shape under a key's name (the Env filter's Sound curves).
    std::function<void(juce::Graphics&, int index, juce::Rectangle<float> area, bool selected)> drawShape;
    void refresh();
    int getNumKeys() const noexcept { return keys.size(); }
    juce::TextButton& getKey(int index) { return *keys[index]; }
    int getSelectedIndex() const noexcept { return selectedIndex; }
    BoundControl& getControl() noexcept { return control; }
    int preferredWidth() const;
    int preferredHeight() const { return keyHeight + 22; }
    void paint(juce::Graphics&) override;
    void resized() override;

private:
    class Key : public juce::TextButton
    {
    public:
        Key(ChoiceKeys& owner, int index);
        void paintButton(juce::Graphics&, bool highlighted, bool down) override;

    private:
        ChoiceKeys& owner;
        int index;
    };
    BoundControl& control;
    juce::String caption;
    int keyWidth, keyHeight, selectedIndex = -1;
    juce::OwnedArray<Key> keys;
};

// A momentary key: on while held (mouse button or Space), off on release, focus loss, when hidden and when destroyed.
class HoldKey : public juce::TextButton
{
public:
    explicit HoldKey(const juce::String& text);
    ~HoldKey() override;
    std::function<void(bool on)> onHoldChanged;
    bool isHeld() const noexcept { return held; }
    void release() { setHeld(false); }

    void mouseDown(const juce::MouseEvent&) override;
    void mouseUp(const juce::MouseEvent&) override;
    bool keyPressed(const juce::KeyPress&) override;
    bool keyStateChanged(bool isKeyDown) override;
    void focusLost(FocusChangeType) override;
    void visibilityChanged() override;
    void parentHierarchyChanged() override;

private:
    void setHeld(bool on);
    bool held = false;
};

// The shared page: head, sections, MORE fold, graph area, and the UI timer. The timer runs only while the page is
// shown: it and every ancestor visible, and the top-level component in a window. It watches its ancestors, so a host
// that hides a wrapper or detaches the page (or a wrapper holding it) stops it too; a window taken off screen stops it
// at the next tick.
class StationPage : public juce::Component, private juce::Timer, private juce::ComponentListener
{
public:
    static constexpr int baseWidth = 1408, baseHeight = 390;

    StationPage(UiModel& model, Station station, const juce::String& subtitle);
    ~StationPage() override;

    Station getStation() const noexcept { return station; }
    std::vector<BoundControl*> getControls() const;
    BoundControl* findControl(const juce::String& id) const;
    BoundControl* getHeadControl() const noexcept { return head; } // the head ON latch; null on a page without one
    static constexpr int headHeight = 56;

    // MORE: null on a page without one.
    juce::TextButton* getMoreButton() noexcept { return moreIds.isEmpty() ? nullptr : &moreButton; }
    const juce::StringArray& getMoreIds() const noexcept { return moreIds; }
    bool isMoreOpen() const noexcept { return moreOpen; }
    void setMoreOpen(bool open);
    juce::String getMoreSummary() const { return summary.getText(); }

    // One UI tick (the page's timer calls it; tests too). Every 8th tick is a slow one (MORE dot, summary, slots...).
    void tick();
    void tickSlow();
    bool isTicking() const { return isTimerRunning(); }
    bool isPageShown() const;
    static constexpr int tickHz = 30;

    void paint(juce::Graphics&) override;
    void resized() override;
    void visibilityChanged() override;
    void parentHierarchyChanged() override;

protected:
    struct Item
    {
        juce::Component* component;
        int width, height;
    };
    BoundControl& bind(const char* id, const juce::String& label, style::KnobSize size = style::KnobSize::medium,
                       BoundControl::Shape placeholderShape = BoundControl::Shape::knob);
    ChoiceKeys& keys(const char* id, const juce::String& caption, int keyWidth = 76, int keyHeight = 34);
    Item item(BoundControl& control) const;
    static Item item(ChoiceKeys& k) { return { &k, k.preferredWidth(), k.preferredHeight() }; }
    static Item item(juce::Component& c, int width, int height) { return { &c, width, height }; }
    // Owns an extra component (a label, a lamp, ...) for the page's lifetime.
    template <typename T, typename... Args>
    T& make(Args&&... args)
    {
        auto c = std::make_unique<T>(std::forward<Args>(args)...);
        auto& ref = *c;
        owned.push_back(std::move(c));
        return ref;
    }
    juce::Label& note(const juce::String& text, int fontSize = 13);

    void setHead(const char* onId); // the head ON latch
    // `titleToken`: a band's section (Amp, Clean band) titles in its band colour.
    void addSection(const juce::String& title, std::vector<Item> items, Token titleToken = Token::inkMuted);
    // The folded controls, and the IDs the summary line names (short name + value).
    void addMore(std::initializer_list<std::tuple<const char*, const char*, BoundControl::Shape>> controls,
                 juce::StringArray summaryIds = {});
    void addMoreHeaderButton(juce::Button& button) { moreHeaderButtons.push_back(&button); moreFold.addAndMakeVisible(button); }
    void setGraph(juce::Component& graph);
    void setLeftWidth(int width) { leftWidth = width; }
    void setSubtitle(const juce::String& text);

    // Called on every tick, with `slow` on every 8th.
    virtual void update(bool slow) { juce::ignoreUnused(slow); }
    // Called whenever the page is found not shown (repeatedly is fine): momentary things turn off here.
    virtual void pageHidden() {}
    // Lays out page-owned components that stay put in the right column (beside the graph) and returns the area the
    // graph and the MORE fold share. By default they share it all.
    virtual juce::Rectangle<int> layoutRightColumn(juce::Rectangle<int> area) { return area; }

    UiModel& model;

private:
    void timerCallback() override { tick(); }
    void updateShown();
    void watchAncestors();
    void unwatchAncestors();
    void componentVisibilityChanged(juce::Component&) override { updateShown(); }
    juce::Array<juce::Component::SafePointer<juce::Component>> watched;
    juce::String buildSummary() const;

    struct Section
    {
        juce::String title;
        std::vector<Item> items;
        Token titleToken = Token::inkMuted;
    };
    Station station;
    juce::String subtitle;
    std::vector<std::unique_ptr<BoundControl>> controls;
    std::vector<std::unique_ptr<juce::Component>> owned;
    std::vector<Section> sections;
    std::vector<Item> moreItems;
    std::vector<ChoiceKeys*> choiceKeys;
    std::vector<juce::Button*> moreHeaderButtons;
    juce::Component moreFold;
    juce::StringArray moreIds, moreLabels, summaryIds;
    juce::TextButton moreButton { "MORE" };
    juce::Label summary;
    BoundControl* head = nullptr;
    juce::Component* graph = nullptr;
    int leftWidth = 540, tickCount = 0;
    bool moreOpen = false;
};

// ---- The pages ---------------------------------------------------------------------------------------------------
class InputPage : public StationPage
{
public:
    explicit InputPage(UiModel& model);
    juce::TextButton& getCalibrateButton() noexcept { return calibrate; }
    juce::Label& getStatusLabel() noexcept { return status; }
    juce::ComboBox& getProfileBox() noexcept { return profiles; }
    graphs::HistoryGraph& getInputGraph() noexcept { return inputGraph; }

protected:
    void update(bool slow) override;

private:
    void rebuildProfiles();
    MeterBar meter;
    juce::Label status;
    juce::TextButton calibrate { "CALIBRATE" };
    juce::ComboBox profiles;
    juce::StringArray profileIds;
    juce::String shownProfiles;
    graphs::HistoryGraph inputGraph;
};

class CompPage : public StationPage
{
public:
    explicit CompPage(UiModel& model);
    graphs::CompTransferGraph& getTransfer() noexcept { return transfer; }
    graphs::HistoryGraph& getGrHistory() noexcept { return grHistory; }
    juce::TextButton& getStyleDefaults() noexcept { return styleDefaults; }

protected:
    void update(bool slow) override;

private:
    MeterBar grMeter { false, Token::accent };
    juce::Label grLabel;
    juce::TextButton styleDefaults { "Style defaults" };
    graphs::CompTransferGraph transfer;
    graphs::HistoryGraph grHistory;
    Cell graphArea;
};

class EnvFilterPage : public StationPage
{
public:
    explicit EnvFilterPage(UiModel& model);
    graphs::EnvResponseGraph& getResponse() noexcept { return response; }
    graphs::HistoryGraph& getCutoffHistory() noexcept { return cutoffHistory; }
    ChoiceKeys& getSoundKeys() noexcept { return *soundKeys; }
    // Tests: replaces UiModel::getEnvCutoffHz as the live cutoff source.
    void setCutoffSourceForTesting(std::function<float()> source) { cutoffSource = std::move(source); }
    // The filter shape a Sound key draws: that Sound's defaults (Funk band-pass, Growl deep low-pass...); the selected
    // Sound draws the live Voicing / Slope / Resonance.
    graphs::EnvResponseGraph::Shape soundShape(int sound, bool live) const;

protected:
    void update(bool slow) override;

private:
    ChoiceKeys* soundKeys = nullptr;
    std::function<float()> cutoffSource;
    graphs::EnvResponseGraph response;
    graphs::HistoryGraph cutoffHistory;
    Cell graphArea;
};

class SplitPage : public StationPage
{
public:
    explicit SplitPage(UiModel& model);
    juce::TextButton& getPhaseChip() noexcept { return phaseChip; }
    juce::TextButton& getRealignButton() noexcept { return realign; }
    graphs::SplitGraph& getSplitGraph() noexcept { return splitGraph; }

protected:
    void update(bool slow) override;

private:
    juce::TextButton phaseChip { "Phase" }, realign { "RE-ALIGN" };
    graphs::SplitGraph splitGraph;
};

class AmpCabPage : public StationPage
{
public:
    explicit AmpCabPage(UiModel& model);
    SlotView& getSlotView(UiModel::Slot slot) noexcept { return slot == UiModel::Slot::model ? captureSlot : cabSlot; }
    // The slot card's contextual button: Reconnect (missing/failed) or "Use this file" (changed).
    void runSlotAction(UiModel::Slot slot);
    MeterBar& getLowGlueMeter() noexcept { return glueMeter; }
    juce::Label& getLowGlueLabel() noexcept { return glueLabel; }
    juce::Label& getQualityNote() noexcept { return qualityNote; }
    graphs::AmpVoicingGraph& getVoicingGraph() noexcept { return voicing; }

protected:
    void update(bool slow) override;
    juce::Rectangle<int> layoutRightColumn(juce::Rectangle<int> area) override;

private:
    void updateVoicing();
    SlotLoader loader;
    SlotView captureSlot { "Capture" }, cabSlot { "Cab IR" };
    MeterBar glueMeter { false, Token::bandClean }; // Low Glue works on the clean band
    juce::Label glueLabel, qualityNote;
    graphs::AmpVoicingGraph voicing;
    bool irHeld = false; // the IR slot has an occupant (refreshed on slow ticks)
};

class EqPage : public StationPage
{
public:
    explicit EqPage(UiModel& model);
    graphs::EqCurveEditor& getCurve() noexcept { return curve; }

protected:
    void update(bool slow) override;

private:
    graphs::EqCurveEditor curve;
};

class TranslatePage : public StationPage
{
public:
    explicit TranslatePage(UiModel& model);
    ~TranslatePage() override;
    HoldKey& getPhoneKey() noexcept { return phoneKey; }
    const juce::Label& getPhoneReadout() const noexcept { return phoneReadout; }
    const juce::Label& getPhoneNote() const noexcept { return phoneNote; }
    graphs::PhoneGraph& getPhoneGraph() noexcept { return phoneGraph; }

protected:
    void update(bool slow) override;
    void pageHidden() override { phoneKey.release(); } // another station selected (or the page hidden) mid-hold

private:
    void showNote();
    HoldKey phoneKey { "PHONE PREVIEW (hold)" };
    juce::Label phoneReadout, phoneNote;
    MeterBar phoneMeter { false, Token::accent };
    graphs::PhoneGraph phoneGraph;
};

class OutputPage : public StationPage
{
public:
    explicit OutputPage(UiModel& model);
    Lamp& getLimiterLamp() noexcept { return limiterLamp; }
    Lamp& getGateLamp() noexcept { return gateLamp; }
    Lamp& getNanLamp() noexcept { return nanLamp; }
    graphs::HistoryGraph& getOutputHistory() noexcept { return outputHistory; }

protected:
    void update(bool slow) override;

private:
    MeterBar meter;
    Lamp limiterLamp { "Limiting", Token::meterHot }, gateLamp { "Gate open", Token::meterLow },
        nanLamp { "NaN guard", Token::warning };
    graphs::HistoryGraph outputHistory;
};
} // namespace umbriel::ui
