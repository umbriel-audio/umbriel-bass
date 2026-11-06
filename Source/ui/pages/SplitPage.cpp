// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "Pages.h"

#include <tuple>

#include "../HeroDisplay.h" // sumHealth, predictedNotchDb, alignChipToken

namespace umbriel::ui
{
namespace
{
namespace pid = umbriel::params;
using Shape = BoundControl::Shape;
} // namespace

// Split (N3-coverage §5, G3, S2/S3): Mode keys, Split (big), Blend, Level lock, the Blend filters (Blend mode only),
// the Phase chip + RE-ALIGN; MORE: slope, overlap and the Phase controls (Rotate and Fine delay show their auto
// value while Auto; a grab seeds it and turns it Manual, N13). Graph: the bands and the sum-health prediction.
SplitPage::SplitPage(UiModel& m) : StationPage(m, Station::split, "where the clean band hands over to the amp")
{
    auto& modeKeys = keys(pid::mode, "Mode", 70, 34);
    phaseChip.setTooltip("Phase alignment: load a capture");
    phaseChip.setEnabled(false);
    phaseChip.onClick = [this]
    {
        model.realign();
        tickSlow();
    };
    realign.setTooltip("Every Phase control back to Auto, and the capture measured again");
    realign.onClick = [this]
    {
        model.realign();
        tickSlow();
    };
    auto& phase = make<Cell>();
    phase.addAndMakeVisible(phaseChip);
    phase.addAndMakeVisible(realign);
    phase.layout = [this](juce::Rectangle<int> r)
    {
        r.removeFromTop(22);
        phaseChip.setBounds(r.removeFromLeft(110).withHeight(34));
        r.removeFromLeft(8);
        realign.setBounds(r.withHeight(34));
    };
    addSection("", { item(modeKeys) });
    addSection("Phase", { item(phase, 220, modeKeys.preferredHeight()) });

    auto& split = bind(pid::splitFreq, "Split", style::KnobSize::large);
    auto& blend = bind(pid::blend, "Blend");
    auto& lock = bind(pid::levelLock, "Level lock");
    addSection("Bands", { item(split), item(blend), item(lock) });
    auto& lpf = bind(pid::cleanLpf, "Clean LPF");
    auto& hpf = bind(pid::ampHpf, "Amp HPF");
    addSection("Blend filters", { item(lpf), item(hpf) });

    addMore({ { pid::splitSlope, "Slope", Shape::choice },
              { pid::splitOverlap, "Overlap", Shape::knob },
              { pid::alignPolarity, "Polarity", Shape::choice },
              { pid::alignRotateAuto, "Rotate auto", Shape::toggle },
              { pid::alignRotate, "Rotate", Shape::knob },
              { pid::alignDelayAuto, "Delay auto", Shape::toggle },
              { pid::alignDelay, "Fine delay", Shape::knob } },
            { pid::splitSlope, pid::splitOverlap, pid::alignPolarity });
    for (const auto& [id, which] : { std::pair { pid::alignRotate, UmbrielProcessor::AlignControl::rotate },
                                     std::pair { pid::alignDelay, UmbrielProcessor::AlignControl::delay } })
        if (auto* bound = findControl(id); bound != nullptr && bound->isBound())
            bound->onKnobPress = [this, bound, control = which]
            {
                model.touchAlignControl(control);
                const auto* parameter = bound->getParameter();
                bound->getSlider().setValue(parameter->convertFrom0to1(parameter->getValue()), juce::dontSendNotification);
            };

    setLeftWidth(580);
    setGraph(splitGraph);
    tickSlow();
}

void SplitPage::update(bool slow)
{
    if (!slow)
        return;
    const int mode = juce::roundToInt(model.getValue(pid::mode));
    const bool lr4 = juce::roundToInt(model.getValue(pid::splitSlope)) == 1;
    const double splitHz = model.getValue(pid::splitFreq);
    const auto chip = model.getPhaseChip();
    const auto table = model.getAlignTable();
    const auto health = sumHealth(table, chip, splitHz, lr4, mode);
    std::vector<std::pair<double, double>> prediction;
    if (mode == pid::modeSplit)
        for (int i = 0; i <= 48; ++i)
        {
            const double hz = 50.0 * std::pow(20.0, i / 48.0);
            if (const auto notch = predictedNotchDb(table, hz, lr4))
                prediction.emplace_back(hz, *notch);
        }
    splitGraph.set(splitHz, lr4, mode, health.text, std::move(prediction));

    // The Phase chip (as the window's): text, colour, tooltip; off with no capture.
    const auto colour = tokenColour(*this, alignChipToken(chip.chip));
    phaseChip.setButtonText(chip.text);
    phaseChip.setTooltip(chip.detail);
    phaseChip.setColour(juce::TextButton::textColourOffId, colour);
    phaseChip.setEnabled(chip.chip != UmbrielProcessor::AlignChip::off);
    realign.setEnabled(chip.chip != UmbrielProcessor::AlignChip::off);

    // The Blend filters act in Blend mode only. Blend itself acts in every mode (in Split it's the cut-only band
    // balance, SplitPath ModeMix), so it stays enabled.
    for (const auto* id : { pid::cleanLpf, pid::ampHpf })
        if (auto* c = findControl(id); c != nullptr && c->isBound())
            c->setEnabled(mode == pid::modeBlend);

    // While Auto, Rotate and Fine delay show the auto value (display only: a grab seeds the parameter).
    const auto values = model.getAutoAlignValues();
    for (const auto& [id, autoId, shown] : { std::tuple { pid::alignRotate, pid::alignRotateAuto, values.rotateDeg },
                                             std::tuple { pid::alignDelay, pid::alignDelayAuto, values.delayMs } })
        if (auto* bound = findControl(id); bound != nullptr && bound->isBound() && model.getValue(autoId) > 0.5f
                                           && !bound->getSlider().isMouseButtonDown())
            bound->getSlider().setValue(shown, juce::dontSendNotification);
}
} // namespace umbriel::ui
