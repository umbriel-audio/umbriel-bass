// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

// Small token-styled building blocks shared by the main panel and the Dev panel. Every widget repaints only when
// what it shows changes, so an idle editor draws nothing.

#include <memory>
#include <vector>

#include "ThemeLookAndFeel.h"
#include "Tone3000Brand.h" // N22
#include "UiModel.h"

namespace umbriel::ui
{
class Tone3000Dialog; // N22
// IDs of parameters other nodes add (the frozen contract): controls bind to them by ID and stay placeholders until
// they exist. mode, blend, levelLock, cleanLpf and ampHpf are the next batch's.
namespace ids
{
inline constexpr const char* splitFreq = "splitFreq";
inline constexpr const char* splitSlope = "splitSlope";
inline constexpr const char* splitOverlap = "splitOverlap";
inline constexpr const char* cleanLevel = "cleanLevel";
inline constexpr const char* ampLevel = "ampLevel";
inline constexpr const char* lowGlue = "lowGlue";
inline constexpr const char* drive = "drive";
inline constexpr const char* grunt = "grunt";
inline constexpr const char* attack = "attack";
inline constexpr const char* cabPlacement = "cabPlacement";
inline constexpr const char* fizzAuto = "fizzAuto";
inline constexpr const char* fizzFreq = "fizzFreq";
inline constexpr const char* trueDi = "trueDi";
inline constexpr const char* mode = "mode";
inline constexpr const char* blend = "blend";
inline constexpr const char* levelLock = "levelLock";
inline constexpr const char* cleanLpf = "cleanLpf";
inline constexpr const char* ampHpf = "ampHpf";
// N13: auto-align's Phase controls.
inline constexpr const char* alignPolarity = "alignPolarity";
inline constexpr const char* alignRotateAuto = "alignRotateAuto";
inline constexpr const char* alignRotate = "alignRotate";
inline constexpr const char* alignDelayAuto = "alignDelayAuto";
// N33W: the envelope filter's simple layer and Translate (its advanced controls bind by registry ID).
inline constexpr const char* envOn = "envOn";
inline constexpr const char* envSound = "envSound";
inline constexpr const char* envSweep = "envSweep";
inline constexpr const char* envCutoff = "envCutoff";
inline constexpr const char* envResonance = "envResonance";
inline constexpr const char* envMix = "envMix";
inline constexpr const char* translateAmount = "translateAmount";
inline constexpr const char* alignDelay = "alignDelay";
} // namespace ids

namespace layout
{
inline constexpr int cellWidth = 78, cellHeight = 92, titleHeight = 24, padding = 8, gap = 10;
}

// A level bar: vertical (meters) or horizontal (gain reduction). Level is 0..1.
class MeterBar : public juce::Component
{
public:
    explicit MeterBar(bool vertical = true, Token fill = Token::meterLow);
    void setLevel(float normalised);
    float getLevel() const noexcept { return level; }
    void paint(juce::Graphics&) override;

    static float fromDb(float db, float floorDb = -60.0f);

private:
    bool vertical;
    Token fill;
    float level = 0.0f;
};

// An on/off indicator with a caption (limiter, gate, NaN guard).
class Lamp : public juce::Component
{
public:
    Lamp(const juce::String& caption, Token onColour);
    void setOn(bool on);
    bool isOn() const noexcept { return lit; }
    void setCaption(const juce::String& caption);
    void paint(juce::Graphics&) override;

private:
    juce::String caption;
    Token onColour;
    bool lit = false;
};

// A titled, raised module panel that lays its cells out in a grid. Header buttons sit at the right of the title.
class ModulePanel : public juce::Component
{
public:
    explicit ModulePanel(const juce::String& title, int columns = 3);
    void addCell(juce::Component& cell, int columnSpan = 1);
    void addHeaderButton(juce::TextButton& button);
    void setColumns(int newColumns) { columns = newColumns; }
    const juce::String& getTitleText() const noexcept { return title; }
    int preferredWidth() const;
    int preferredHeight() const;

    void paint(juce::Graphics&) override;
    void resized() override;

private:
    struct Cell
    {
        juce::Component* component;
        int span;
    };
    juce::String title;
    int columns;
    std::vector<Cell> cells;
    std::vector<juce::TextButton*> headerButtons;
};

// A capture or cab slot card (the N16 states): file name, status line, Load... and Clear; when the session's file is
// missing or failed, Locate... and Reconnect; when the file changed since the session was saved, a "Changed" badge,
// Locate... and "Use this file". The status line says when a located file isn't the session's own.
class SlotView : public juce::Component
{
public:
    explicit SlotView(const juce::String& caption);
    void update(const UiModel::SlotInfo& info);
    juce::TextButton& getLoadButton() noexcept { return load; }
    juce::TextButton& getClearButton() noexcept { return clear; }
    // Reconnect (missing/failed) or "Use this file" (changed); hidden otherwise.
    juce::TextButton& getActionButton() noexcept { return action; }
    juce::Label& getNameLabel() noexcept { return name; }
    juce::Label& getDetailLabel() noexcept { return detail; }
    UiModel::SlotState getState() const noexcept { return state; }
    bool isChangedBadgeShown() const noexcept { return state == UiModel::SlotState::changed; }
    void paint(juce::Graphics&) override;
    void resized() override;

    // ---- N22: TONE3000 on the capture card ----
    // Shows the TONE3000 entry (browse; for a session's missing TONE3000 model "Download again" or "Sign in to
    // restore"), disabled when this build has no publishable key (the reason shows in the info row, since a plugin
    // editor has no TooltipWindow, and in the tooltip), and the loaded tone's info row (compact mark, title, creator,
    // gear type, format, "Open on TONE3000").
    ~SlotView() override;
    void enableTone3000(UiModel& model, UiModel::Slot slot);
    Tone3000Button& getTone3000Button() noexcept { return tone3000; }
    juce::Label& getTone3000InfoLabel() noexcept { return tone3000Info; }
    juce::HyperlinkButton& getTone3000Link() noexcept { return tone3000Link; }
    // The open TONE3000 dialog, or null. openTone3000() is the entry button's click.
    Tone3000Dialog* getTone3000Dialog() noexcept { return tone3000Dialog.get(); }
    void openTone3000();
    void closeTone3000();
    // ---- end N22 ----

private:
    juce::String caption;
    juce::Label name, detail;
    juce::TextButton load { "Load..." }, action { "Reconnect" }, clear { "Clear" };
    UiModel::SlotState state = UiModel::SlotState::empty;

    // N22
    void updateTone3000();
    UiModel* tone3000Model = nullptr;
    UiModel::Slot tone3000Slot = UiModel::Slot::model;
    Tone3000Button tone3000;
    juce::Label tone3000Info;
    juce::HyperlinkButton tone3000Link { "Open on TONE3000", juce::URL(Tone3000Brand::homeUrl) };
    std::unique_ptr<Tone3000Dialog> tone3000Dialog;
    bool tone3000Mark = false; // the compact mark beside the info row
    juce::int64 detailsRequestedFor = 0;
    umbriel::net::RequestHandle detailsRequest;
    std::shared_ptr<SlotView*> detailsSelf = std::make_shared<SlotView*>(this);
};

// Opens a file chooser for a slot and loads the choice (relinks it when the slot is locating the session's file);
// reports errors in an alert. Owns the chooser while open.
class SlotLoader
{
public:
    explicit SlotLoader(UiModel& model) : model(model) {}
    void choose(UiModel::Slot slot, std::function<void()> onDone);

private:
    UiModel& model;
    std::unique_ptr<juce::FileChooser> chooser;
};

// A grid cell that lays out its own children with a callback (meter + lamps, a centred button, ...).
class Cell : public juce::Component
{
public:
    std::function<void(juce::Rectangle<int>)> layout;
    void resized() override
    {
        if (layout)
            layout(getLocalBounds());
    }
};

// Returns the label for a header/drawer button, with a dot when any of `ids` is away from its default (spec §8:
// "the Advanced drawer never hides state").
juce::String drawerButtonText(const UiModel& model, const juce::String& text, const juce::StringArray& ids);
} // namespace umbriel::ui
