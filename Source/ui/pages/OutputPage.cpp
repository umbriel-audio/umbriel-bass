// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "Pages.h"

namespace umbriel::ui
{
namespace
{
namespace pid = umbriel::params;
using Shape = BoundControl::Shape;
juce::String dbText(float db) { return db <= -59.5f ? juce::String("-inf") : juce::String(juce::roundToInt(db)) + " dB"; }
} // namespace

// Output (N3-coverage §5, G5/G6/G8/G13): Level (big) + meter, Mute; Gate: on, threshold, open lamp (MORE: hysteresis,
// release, range); Safety: Limiter on + its activity, the NaN guard; Bypass: Safe DI and True DI, one line each on
// what they bypass. Graph: the output level over the last few seconds.
OutputPage::OutputPage(UiModel& m)
    : StationPage(m, Station::output, "level, safety and the bypasses"),
      outputHistory("OUTPUT LEVEL", "the last three seconds, after the limiter", -60.0f, 0.0f, false, dbText)
{
    auto& level = bind(pid::output, "Level", style::KnobSize::large);
    meter.setTitle("Output level");
    auto& mute = bind(pid::outputMute, "Mute");
    addSection("Output", { item(level), item(meter, 16, 128), item(mute) });
    auto& gateOn = bind(pid::gateOn, "Gate");
    auto& threshold = bind(pid::gateThreshold, "Threshold");
    addSection("Gate", { item(gateOn), item(threshold), item(gateLamp, 96, 58) });

    auto& limiter = bind(pid::limiterOn, "Limiter");
    addSection("Safety", { item(limiter), item(limiterLamp, 88, 58), item(nanLamp, 130, 58) });
    auto& safeDi = bind(pid::safeDi, "Safe DI");
    auto& trueDi = bind(pid::trueDi, "True DI");
    auto& bypassNote = note("Safe DI: the capture and Comp out; your clean DI plays.\n"
                            "True DI: only trim, Sub HPF, DC block and limiter stay.",
                            13);
    addSection("Bypass", { item(safeDi), item(trueDi), item(bypassNote, 380, 58) });

    addMore({ { pid::gateHysteresis, "Hysteresis", Shape::knob },
              { pid::gateRelease, "Release", Shape::knob },
              { pid::gateRange, "Range", Shape::knob } },
            { pid::gateHysteresis, pid::gateRelease, pid::gateRange });
    outputHistory.setLineToken(Token::meterLow);
    setLeftWidth(900);
    setGraph(outputHistory);
    tickSlow();
}

void OutputPage::update(bool slow)
{
    const auto& r = model.getReadings();
    meter.setLevel(MeterBar::fromDb(r.outputDb));
    outputHistory.push(r.outputDb);
    const bool limiterOn = model.getValue(pid::limiterOn) > 0.5f;
    limiterLamp.setOn(limiterOn && std::abs(r.limiterReductionDb) > 0.05f);
    limiterLamp.setCaption(limiterOn ? "Limiting" : "Limiter off");
    gateLamp.setOn(model.getValue(pid::gateOn) > 0.5f && r.gateOpen);
    nanLamp.setOn(r.nanFlag);
    nanLamp.setCaption(r.nanFlag ? "NaN: capture reset" : "NaN guard");
    juce::ignoreUnused(slow);
}
} // namespace umbriel::ui
