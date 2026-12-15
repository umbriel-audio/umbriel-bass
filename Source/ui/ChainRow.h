// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

// The N3 chain row: the signal path as one engraved groove, left to right. Fixed frame stations (Input, Split, Amp +
// Cab with the clean and amp lanes and the sum node, EQ, Output) and the effect chips in the Pre (Comp, Env filter)
// and Post (Translate) trays. Each station name or chip is a tab that opens its page; the daily controls on it are
// mirrors (row/Mirror.h), never BoundControls: each parameter's one bound control is on its page. 1.0 has no "+"
// keys, no drag grips and no amp-lane slot.

#include <array>
#include <functional>

#include "Contracts.h"
#include "row/Mirror.h"

namespace umbriel::ui
{
// A station name or effect chip: a key that selects its page (Space / Return too), checked while its page shows. The
// LookAndFeel draws it (style::KeyKind::tab or chip); a chip's lamp (setChipLamp) shows whether its effect is on.
class StationTab : public juce::TextButton
{
public:
    StationTab(Station station, bool chip);
    Station getStation() const noexcept { return station; }
    bool isChip() const noexcept { return chip; }
    bool keyPressed(const juce::KeyPress&) override;
    void setValue(const juce::String& text); // a chip's second line ("6.0 dB", "Funk")
    juce::String value;

private:
    Station station;
    bool chip;
};

class ChainRow : public juce::Component
{
public:
    explicit ChainRow(UiModel& model);
    ~ChainRow() override;

    // Per UI tick, after UiModel::poll(). `slow` also refreshes the capture box, badges and accessible names.
    void refresh(bool slow);
    std::function<void(Station)> onStationSelected; // a tab or chip was clicked (or pressed with the keyboard)
    void setSelected(Station station);
    Station getSelected() const noexcept { return selected; }

    StationTab& getTab(Station station) noexcept { return *tabs[(size_t) station]; }
    // Where the station's page rises into the row as a tab, in this component's coordinates, down to the row's bottom:
    // a station's column from just above the groove, or (for a chip) its whole tray from under the groove.
    juce::Rectangle<int> getTabBounds(Station station) const;
    juce::Component& getStationView(Station station) noexcept;

    // ---- Mirrors and readouts (for tests) ----
    MirrorKnob& getTrim() noexcept { return trim; }
    MirrorKnob& getSplit() noexcept { return split; }
    MirrorKnob& getBlend() noexcept { return blend; }
    MirrorKnob& getDrive() noexcept { return drive; }
    MirrorKnob& getAmpLevel() noexcept { return ampLevel; }
    MirrorKnob& getCleanLevel() noexcept { return cleanLevel; }
    MirrorKnob& getLowGlue() noexcept { return lowGlue; }
    MirrorKnob& getOutputLevel() noexcept { return outputLevel; }
    MirrorKey& getCompLamp() noexcept { return compLamp; }
    MirrorKey& getEnvLamp() noexcept { return envLamp; }
    MirrorKey& getIrKey() noexcept { return irKey; }
    MirrorKey& getEqOn() noexcept { return eqOn; }
    MirrorKey& getMute() noexcept { return mute; }
    MirrorChoice& getModeKeys() noexcept { return modeKeys; }
    juce::TextButton& getCalibrateKey() noexcept { return calibrateKey; }
    Lamp& getLimitLamp() noexcept { return limitLamp; }
    Lamp& getGateLamp() noexcept { return gateLamp; }
    Lamp& getNanLamp() noexcept { return nanLamp; }
    juce::Label& getDiBadge() noexcept { return diBadge; }
    juce::Label& getCaptureName() noexcept { return captureName; }
    juce::Label& getCaptureState() noexcept { return captureState; }
    bool isCaptureWarning() const noexcept { return captureWarning; }
    // What the Amp + Cab lanes carry now: both bands (Split, Blend), the amp alone (Amp), or the untouched DI (DI mode,
    // Safe DI, True DI, or no capture playing). An idle lane and its knobs are dimmed.
    enum class LaneState { bands, ampOnly, di };
    LaneState getLaneState() const noexcept { return lanes; }
    juce::Label& getCleanCaption() noexcept { return cleanCaption; }
    MeterBar& getCompGr() noexcept { return compGr; }
    // Every mirror on the row (knobs, keys, the Mode keys).
    std::vector<juce::Component*> getMirrors();

    void paint(juce::Graphics&) override;
    void resized() override;

    static constexpr int baseWidth = 1440, preferredHeight = 180;

private:
    class View;
    void updateNames();
    void updateChipLamps();
    void updateCapture();
    void updateLanes();
    void updateEqCurve();

    UiModel& model;
    Station selected = Station::input;
    std::array<std::unique_ptr<View>, std::size(allStations)> views;
    std::array<StationTab*, std::size(allStations)> tabs {};

    MirrorKnob trim, split, blend, drive, ampLevel, cleanLevel, lowGlue, outputLevel;
    MirrorKey compLamp, envLamp, irKey, eqOn, mute;
    MirrorChoice modeKeys;
    juce::TextButton calibrateKey { "Calibrate" };
    MeterBar inputMeter, outputMeter, compGr { false, Token::accent };
    Lamp limitLamp { "LIMIT", Token::meterHot }, gateLamp { "GATE", Token::meterLow }, nanLamp { "NaN: reset", Token::warning };
    juce::Label diBadge, captureName, captureState, cleanCaption;
    bool captureWarning = false, capturePlays = false, lanesShown = false;
    LaneState lanes = LaneState::di;
    juce::Path eqCurve;
    std::array<float, 5> eqShown { -1000.0f, 0.0f, 0.0f, 0.0f, 0.0f }; // on, bass, low-mid, high-mid, treble

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(ChainRow)
};
} // namespace umbriel::ui
