// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "Pages.h"

namespace umbriel::ui
{
namespace
{
namespace pid = umbriel::params;
using Shape = BoundControl::Shape;
} // namespace

// Comp (N3-coverage §5, C1/C2): head ON, Amount (dB, big), Style keys, Mix, Low Guard + its frequency, the GR meter;
// MORE: ratio, knee, attack, release + auto release, SC listen, auto gain, output and Style defaults. Graph: the
// static transfer curve and the gain reduction over the last few seconds.
CompPage::CompPage(UiModel& m)
    : StationPage(m, Station::comp, "evens out your playing before the split"),
      grHistory("GAIN REDUCTION", "the last three seconds", 0.0f, 20.0f, false,
                [](float db) { return juce::String(db, 1) + " dB"; })
{
    setHead(pid::compOn);
    auto& amount = bind(pid::compAmount, "Amount", style::KnobSize::large);
    auto& mix = bind(pid::compMix, "Mix");
    auto& guard = bind(pid::compLowGuard, "Low Guard");
    auto& guardHz = bind(pid::compLowGuardHz, "Guard freq");
    grMeter.setTitle("Comp gain reduction");
    grLabel.setFont(juce::FontOptions(14.0f));
    grLabel.setJustificationType(juce::Justification::centred);
    auto& gr = make<Cell>();
    gr.addAndMakeVisible(grLabel);
    gr.addAndMakeVisible(grMeter);
    gr.layout = [this](juce::Rectangle<int> r)
    {
        r.removeFromTop(24);
        grLabel.setBounds(r.removeFromTop(22));
        grMeter.setBounds(r.removeFromTop(10));
    };
    addSection("Amount", { item(amount), item(mix) });
    addSection("Low Guard", { item(guard), item(guardHz) });
    addSection("GR", { item(gr, 92, 104) });
    auto& styleKeys = keys(pid::compStyle, "Style", 92, 34);
    addSection("", { item(styleKeys) });

    addMore({ { pid::compRatio, "Ratio", Shape::knob },
              { pid::compKnee, "Knee", Shape::knob },
              { pid::compAttack, "Attack", Shape::knob },
              { pid::compRelease, "Release", Shape::knob },
              { pid::compAutoRelease, "Auto release", Shape::toggle },
              { pid::compScListen, "SC listen", Shape::toggle },
              { pid::compAutoGain, "Auto gain", Shape::toggle },
              { pid::compOutput, "Output", Shape::knob } },
            { pid::compRatio, pid::compKnee, pid::compAttack, pid::compRelease, pid::compAutoGain });
    styleDefaults.setTooltip("Set ratio, knee, attack and release to the selected Style's defaults");
    styleDefaults.onClick = [this]
    {
        model.applyCompStyleDefaults();
        tickSlow();
    };
    addMoreHeaderButton(styleDefaults);

    graphArea.addAndMakeVisible(transfer);
    graphArea.addAndMakeVisible(grHistory);
    graphArea.layout = [this](juce::Rectangle<int> r)
    {
        transfer.setBounds(r.removeFromLeft(r.getWidth() * 11 / 20));
        r.removeFromLeft(12);
        grHistory.setBounds(r);
    };
    setLeftWidth(580);
    setGraph(graphArea);
    tickSlow();
}

void CompPage::update(bool slow)
{
    const float gr = std::abs(model.getReadings().compGainReductionDb);
    grMeter.setLevel(gr / 20.0f);
    grHistory.push(gr);
    const auto text = "GR " + juce::String(gr, 1) + " dB";
    if (grLabel.getText() != text)
        grLabel.setText(text, juce::dontSendNotification);
    transfer.set(model.getValue(pid::compAmount), model.getValue(pid::compRatio), model.getValue(pid::compKnee),
                 model.getValue(pid::compOn) > 0.5f, gr);
    juce::ignoreUnused(slow);
}
} // namespace umbriel::ui
