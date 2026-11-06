// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "Pages.h"

namespace umbriel::ui
{
namespace
{
namespace pid = umbriel::params;
} // namespace

// EQ (N3-coverage §5): head ON; Bass + its corner (40/80/100 keys), Low-mid gain/freq/Q, High-mid gain/freq/Q, Treble
// (a fixed 4 kHz shelf). The curve editor drags the numbered points (mirrors of these parameters). Only the two mids
// have a width (Q); the shelves have none.
EqPage::EqPage(UiModel& m) : StationPage(m, Station::eq, "four bands after the bands sum"), curve(m)
{
    setHead(pid::eqOn);
    auto& bass = bind(pid::eqBass, "Bass", style::KnobSize::small);
    auto& bassCorner = keys(pid::eqBassFreq, "Corner", 52, 32);
    addSection("1 Bass", { item(bass), item(bassCorner) });
    auto& lowMid = bind(pid::eqLowMid, "Gain", style::KnobSize::small);
    auto& lowMidHz = bind(pid::eqLowMidFreq, "Freq", style::KnobSize::small);
    auto& lowMidQ = bind(pid::eqLowMidQ, "Q", style::KnobSize::small);
    addSection("2 Low-mid", { item(lowMid), item(lowMidHz), item(lowMidQ) });
    auto& highMid = bind(pid::eqHighMid, "Gain", style::KnobSize::small);
    auto& highMidHz = bind(pid::eqHighMidFreq, "Freq", style::KnobSize::small);
    auto& highMidQ = bind(pid::eqHighMidQ, "Q", style::KnobSize::small);
    addSection("3 High-mid", { item(highMid), item(highMidHz), item(highMidQ) });
    auto& treble = bind(pid::eqTreble, "Treble", style::KnobSize::small);
    addSection("4 Treble", { item(treble) });
    setLeftWidth(560);
    setGraph(curve);
    tickSlow();
}

void EqPage::update(bool slow)
{
    curve.refresh();
    juce::ignoreUnused(slow);
}
} // namespace umbriel::ui
