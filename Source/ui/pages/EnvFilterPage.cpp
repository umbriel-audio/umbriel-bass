// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "Pages.h"

#include "../../dsp/EnvelopeFilter.h"

namespace umbriel::ui
{
namespace
{
namespace pid = umbriel::params;
namespace envf = umbriel::dsp::envf;
using Shape = BoundControl::Shape;

juce::String hzText(float hz)
{
    return hz >= 1000.0f ? juce::String(hz / 1000.0f, 1) + " kHz" : juce::String(juce::roundToInt(hz)) + " Hz";
}

double openHzFor(double cutoff, double sweep, bool down)
{
    return juce::jlimit(30.0, 12000.0, cutoff * std::pow(2.0, down ? -sweep : sweep));
}
} // namespace

// Env filter (N3 as drawn; N3-coverage §5, P10/P11): head ON, Sound keys with their own shapes (Funk band-pass, Growl
// deep low-pass: drawn from each Sound's defaults, the selected one from the live settings), Sweep (big), Cutoff,
// Resonance, Mix; MORE with a live summary line. Graphs: the response at rest / fully open / now, and the cutoff
// over time, both from UiModel::getEnvCutoffHz sampled on the UI tick.
EnvFilterPage::EnvFilterPage(UiModel& m)
    : StationPage(m, Station::envFilter, "opens and closes with how hard you play"),
      cutoffHistory("CUTOFF OVER TIME", "the last three seconds", 30.0f, 5000.0f, true, [](float hz) { return hzText(hz); })
{
    cutoffSource = [this] { return model.getEnvCutoffHz(); };
    setHead(pid::envOn);
    soundKeys = &keys(pid::envSound, "Sound", 112, 50);
    soundKeys->drawShape = [this](juce::Graphics& g, int index, juce::Rectangle<float> area, bool selected)
    {
        const bool live = index == soundKeys->getSelectedIndex();
        const auto shape = soundShape(index, live);
        const auto defaults = envf::soundDefaults((envf::Sound) juce::jlimit(0, 3, index));
        const double cutoff = live ? (double) model.getValue(pid::envCutoff) : defaults.cutoffHz;
        const double sweep = live ? (double) model.getValue(pid::envSweep) : defaults.sweepOct;
        const double fc = juce::jlimit(30.0, 12000.0, cutoff * std::pow(2.0, 0.5 * sweep));
        juce::Path p;
        for (int i = 0; i <= 40; ++i)
        {
            const double hz = 40.0 * std::pow(100.0, i / 40.0);
            const double db = juce::jlimit(-18.0, 10.0, graphs::EnvResponseGraph::magnitudeDb(hz, fc, shape));
            const juce::Point<float> pt { area.getX() + area.getWidth() * (float) i / 40.0f,
                                          area.getBottom() - area.getHeight() * (float) ((db + 18.0) / 28.0) };
            if (i == 0)
                p.startNewSubPath(pt);
            else
                p.lineTo(pt);
        }
        g.setColour(tokenColour(*soundKeys, selected ? Token::accent : Token::inkMuted));
        g.strokePath(p, juce::PathStrokeType(1.2f));
    };
    addSection("", { item(*soundKeys) });
    auto& sweep = bind(pid::envSweep, "Sweep", style::KnobSize::large);
    auto& cutoff = bind(pid::envCutoff, "Cutoff");
    auto& resonance = bind(pid::envResonance, "Resonance");
    auto& mix = bind(pid::envMix, "Mix");
    addSection("", { item(sweep), item(cutoff), item(resonance), item(mix) });

    addMore({ { pid::envVoice, "Voicing", Shape::choice },
              { pid::envPoles, "Slope", Shape::choice },
              { pid::envResponse, "Envelope", Shape::choice },
              { pid::envAttack, "Attack", Shape::knob },
              { pid::envRelease, "Release", Shape::knob },
              { pid::envDirection, "Direction", Shape::choice },
              { pid::envSensitivity, "Sensitivity", Shape::knob },
              { pid::envCurve, "Curve", Shape::choice },
              { pid::envDetector, "Detector", Shape::choice },
              { pid::envDetectorHpf, "Det. low cut", Shape::knob },
              { pid::envSaturation, "Saturation", Shape::knob },
              { pid::envBassKeep, "Bass keep", Shape::knob },
              { pid::envOutput, "Output", Shape::knob } },
            { pid::envVoice, pid::envPoles, pid::envResponse, pid::envDirection, pid::envSensitivity, pid::envDetector,
              pid::envBassKeep });

    graphArea.addAndMakeVisible(response);
    graphArea.addAndMakeVisible(cutoffHistory);
    graphArea.layout = [this](juce::Rectangle<int> r)
    {
        response.setBounds(r.removeFromLeft(r.getWidth() * 3 / 5));
        r.removeFromLeft(12);
        cutoffHistory.setBounds(r);
    };
    setLeftWidth(560);
    setGraph(graphArea);
    tickSlow();
}

graphs::EnvResponseGraph::Shape EnvFilterPage::soundShape(int sound, bool live) const
{
    graphs::EnvResponseGraph::Shape s;
    if (live)
    {
        s.bandPass = juce::roundToInt(model.getValue(pid::envVoice)) == (int) envf::Voicing::bandPass;
        s.deep = juce::roundToInt(model.getValue(pid::envPoles)) == (int) envf::Slope::deep;
        s.resonance = model.getValue(pid::envResonance);
        s.saturation = 0.01 * model.getValue(pid::envSaturation); // the processor's mapping (percent -> 0-1)
        s.bassKeep = 0.01 * model.getValue(pid::envBassKeep);
        return s;
    }
    const auto d = envf::soundDefaults((envf::Sound) juce::jlimit(0, 3, sound));
    s.bandPass = d.voicing == envf::Voicing::bandPass;
    s.deep = d.slope == envf::Slope::deep;
    s.resonance = d.resonance;
    s.saturation = d.saturation;
    s.bassKeep = d.bassKeep;
    return s;
}

void EnvFilterPage::update(bool slow)
{
    const bool on = model.getValue(pid::envOn) > 0.5f;
    const float now = on && cutoffSource ? cutoffSource() : 0.0f;
    cutoffHistory.push(now > 0.0f ? now : 30.0f);
    const double rest = model.getValue(pid::envCutoff);
    const bool down = juce::roundToInt(model.getValue(pid::envDirection)) == (int) envf::Direction::down;
    response.set(soundShape(soundKeys->getSelectedIndex(), true), rest, openHzFor(rest, model.getValue(pid::envSweep), down),
                 now);
    if (!slow)
        return;
    soundKeys->refresh();
    soundKeys->repaint(); // the selected key's shape follows the live settings
    const int sound = soundKeys->getSelectedIndex();
    const juce::StringArray names { "Funk", "Growl", "Tuba", "Subtle" };
    setSubtitle((juce::isPositiveAndBelow(sound, names.size()) ? names[sound] + juce::String(juce::CharPointer_UTF8(" \xc2\xb7 ")) : juce::String())
                + "opens and closes with how hard you play");
    // Attack and Release act only while Envelope is Manual.
    const bool manual = juce::roundToInt(model.getValue(pid::envResponse)) == (int) envf::Response::manual;
    for (const auto* id : { pid::envAttack, pid::envRelease })
        if (auto* c = findControl(id); c != nullptr && c->isBound())
            c->setEnabled(manual);
}
} // namespace umbriel::ui
