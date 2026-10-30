// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

// The designed main panel (spec §4.1), one signal line left to right: Input, hero display, Output on top; Comp,
// Split, Amp, EQ below; one Advanced drawer at a time underneath. Controls bind to parameters by ID through the
// UiModel; IDs that don't exist yet are disabled placeholders.

#include "BoundControl.h"
#include "Widgets.h"

namespace umbriel::ui
{
// Placeholder for the sonar display (a later node), with the tuner readout that lives there.
class HeroDisplay : public juce::Component
{
public:
    HeroDisplay();
    void setTuner(const umbriel::analysis::TunerReading& reading);
    const juce::String& getTunerText() const noexcept { return tunerText; }
    void paint(juce::Graphics&) override;

private:
    juce::String tunerText { "--" };
};

class MainPanel : public juce::Component
{
public:
    explicit MainPanel(UiModel& model);
    ~MainPanel() override;

    // Per UI tick, after UiModel::poll(). `slow` (a few times a second) also refreshes the slots and drawer dots.
    void refresh(bool slow);
    void showAutoAlignValues(); // N13

    void paint(juce::Graphics&) override;
    void resized() override;

    static constexpr int preferredWidth = 1210, preferredHeight = 600;

    // ---- For the editor and tests --------------------------------------------------------------------------------
    std::vector<BoundControl*> getControls() const;
    BoundControl* findControl(const juce::String& id) const;
    int getNumDrawers() const noexcept { return (int) drawers.size(); }
    void toggleDrawer(int index);
    int getOpenDrawer() const noexcept { return openDrawer; }
    juce::String getDrawerTitle(int index) const;
    SlotView& getSlotView(UiModel::Slot slot) noexcept { return slot == UiModel::Slot::model ? captureSlot : cabSlot; }
    juce::Component& getHero() noexcept { return hero; }
    // The slot card's contextual button: Reconnect (missing/failed) or "Use this file" (changed).
    void runSlotAction(UiModel::Slot slot);

private:
    struct Drawer
    {
        juce::String buttonText;
        juce::StringArray ids;
        std::unique_ptr<juce::TextButton> button;
        std::unique_ptr<ModulePanel> panel;
    };

    BoundControl& add(ModulePanel& module, const char* id, const juce::String& label,
                      BoundControl::Shape placeholderShape = BoundControl::Shape::knob);
    Drawer& addDrawer(ModulePanel& owner, const juce::String& buttonText, const juce::String& title,
                      std::initializer_list<std::tuple<const char*, const char*, BoundControl::Shape>> controls);

    UiModel& model;
    SlotLoader loader;
    std::vector<std::unique_ptr<BoundControl>> controls;

    ModulePanel inputModule { "Input", 1 }, outputModule { "Output", 3 }, compModule { "Comp", 3 },
        splitModule { "Split", 3 }, ampModule { "Amp", 4 }, eqModule { "EQ", 4 };
    HeroDisplay hero;

    MeterBar inputMeter, outputMeter, grMeter { false, Token::accent };
    juce::TextButton calibrateButton { "Calibrate" }, phaseChip { "Phase" }, styleDefaults { "Style defaults" };
    Lamp limiterLamp { "Limiter", Token::meterHot }, gateLamp { "Gate open", Token::meterLow },
        nanLamp { "NaN guard", Token::warning };
    juce::Label grLabel;
    Cell outputMeterCell, compGrCell, inputMeterCell, calibrateCell, phaseCell;
    SlotView captureSlot { "Capture" }, cabSlot { "Cab IR" };

    std::vector<std::unique_ptr<Drawer>> drawers;
    int openDrawer = -1;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(MainPanel)
};
} // namespace umbriel::ui
