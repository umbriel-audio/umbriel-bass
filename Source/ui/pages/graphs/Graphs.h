// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

// The station pages' graphs (N3): each one draws in a sunken "window" with a heading. They hold only what they show
// and repaint only when it changes; the page feeds them from its UI timer.

#include <functional>
#include <optional>
#include <vector>

#include "../../ThemeLookAndFeel.h"
#include "../../UiModel.h"

namespace umbriel::ui::graphs
{
// A log-frequency axis over a horizontal span.
struct FreqAxis
{
    double lowHz = 20.0, highHz = 20000.0;
    float x0 = 0.0f, x1 = 1.0f;
    float toX(double hz) const;
    double toHz(float x) const;
};

// The sunken frame + heading every graph shares.
class GraphPanel : public juce::Component
{
public:
    GraphPanel(const juce::String& heading, const juce::String& subheading);
    void paint(juce::Graphics&) override;
    const juce::String& getHeading() const noexcept { return heading; }

protected:
    virtual void paintGraph(juce::Graphics&, juce::Rectangle<float> plot) = 0;
    void drawFreqGrid(juce::Graphics&, juce::Rectangle<float> plot, const FreqAxis&) ;
    juce::Colour colour(Token token) { return tokenColour(*this, token); }

private:
    juce::String heading, subheading;
};

// A value over time (the last few seconds at the UI tick), optionally on a log scale, with an optional marker line.
class HistoryGraph : public GraphPanel
{
public:
    HistoryGraph(const juce::String& heading, const juce::String& subheading, float minValue, float maxValue,
                 bool logScale, std::function<juce::String(float)> format, int capacity = 90);
    void push(float value);
    float getLatest() const noexcept { return values.empty() ? 0.0f : values.back(); }
    int getNumValues() const noexcept { return (int) values.size(); }
    void setMarker(std::optional<float> value, const juce::String& label);
    void setLineToken(Token token) { lineToken = token; }
    // Tests: how many pushes asked for a repaint (a full buffer of one value draws the same picture, so it doesn't).
    int getRepaintRequests() const noexcept { return repaintRequests; }

protected:
    void paintGraph(juce::Graphics&, juce::Rectangle<float> plot) override;

private:
    float toY(float value, juce::Rectangle<float> plot) const;
    float position(float value) const; // 0-1 up the plot
    bool drawsSame(float a, float b) const;
    size_t sameRun = 0; // trailing values that draw the same as runAnchor
    float runAnchor = 0.0f;
    int repaintRequests = 0;
    float minValue, maxValue;
    bool logScale;
    std::function<juce::String(float)> format;
    size_t capacity;
    std::vector<float> values;
    std::optional<float> marker;
    juce::String markerLabel;
    Token lineToken = Token::accent;
};

// The Comp's static transfer curve (output vs input, relative to the loudest note) from Amount, Ratio and Knee,
// with the live gain reduction marked at the loudest note.
class CompTransferGraph : public GraphPanel
{
public:
    CompTransferGraph();
    void set(double amountDb, double ratio, double kneeDb, bool on, float grNowDb);
    // Output level (dB re LN) for an input level (dB re LN): the comp's static curve.
    static double outputDb(double inputDb, double amountDb, double ratio, double kneeDb);

protected:
    void paintGraph(juce::Graphics&, juce::Rectangle<float> plot) override;

private:
    double amountDb = 6.0, ratio = 3.0, kneeDb = 12.0;
    bool on = true;
    float grNowDb = 0.0f;
};

// The envelope filter's wet response at rest, fully open and now (the live cutoff): the DSP's own linear ladder at the
// engine rate (dsp::envf::EnvelopeFilter: four TPT one-poles, feedback k from Resonance under the ring cap at that
// cutoff, taps LP4 = y4, LP2 = y2, BP2 = 2 (y1 - y2), Bass keep on the low-pass taps, the wet makeup). Small-signal:
// on loud notes the loop's shaper holds the resonant peak lower.
class EnvResponseGraph : public GraphPanel
{
public:
    struct Shape
    {
        bool bandPass = true;
        bool deep = false; // 4-pole low-pass
        double resonance = 0.0, saturation = 0.0, bassKeep = 1.0; // Settings units (0-8+, 0-1, 0-1)
        bool operator==(const Shape& o) const noexcept
        {
            return bandPass == o.bandPass && deep == o.deep && resonance == o.resonance && saturation == o.saturation
                   && bassKeep == o.bassKeep;
        }
    };
    EnvResponseGraph();
    void set(const Shape& shape, double restHz, double openHz, double nowHz);
    double getNowHz() const noexcept { return nowHz; }
    double getRestHz() const noexcept { return restHz; }
    double getOpenHz() const noexcept { return openHz; }
    // The wet gain (dB) at hz with the filter at cutoffHz.
    static double magnitudeDb(double hz, double cutoffHz, const Shape& shape);

protected:
    void paintGraph(juce::Graphics&, juce::Rectangle<float> plot) override;

private:
    Shape shape;
    double restHz = 300.0, openHz = 2400.0, nowHz = 0.0;
};

// The two bands around the Split (LR2/LR4) with the sum-health prediction along Split.
class SplitGraph : public GraphPanel
{
public:
    SplitGraph();
    // prediction: (Hz, notch dB) pairs where the phase fit predicts a notch.
    void set(double splitHz, bool lr4, int mode, const juce::String& healthText,
             std::vector<std::pair<double, double>> prediction);

protected:
    void paintGraph(juce::Graphics&, juce::Rectangle<float> plot) override;

private:
    double splitHz = 150.0;
    bool lr4 = true;
    int mode = 0;
    juce::String healthText;
    std::vector<std::pair<double, double>> prediction;
};

// The amp band's voicing from the engine's own filters at the engine rate (engine::SplitPath): Grunt (low shelf at
// 250 Hz), Attack (high shelf at 2.5 kHz) and the Fizz low-pass (12 dB/oct) while it is engaged.
class AmpVoicingGraph : public GraphPanel
{
public:
    AmpVoicingGraph();
    void set(double gruntDb, double attackDb, bool fizzOn, double fizzHz);
    static double magnitudeDb(double hz, double gruntDb, double attackDb, bool fizzOn, double fizzHz);
    double getGruntDb() const noexcept { return gruntDb; }
    double getAttackDb() const noexcept { return attackDb; }
    bool isFizzOn() const noexcept { return fizzOn; }
    double getFizzHz() const noexcept { return fizzHz; }

protected:
    void paintGraph(juce::Graphics&, juce::Rectangle<float> plot) override;

private:
    double gruntDb = 0.0, attackDb = 0.0, fizzHz = 5500.0;
    bool fizzOn = true;
};

// A phone speaker's response (the Phone preview's own model), with what a phone can't play shaded, the Split and
// Translate's Range marked.
class PhoneGraph : public GraphPanel
{
public:
    PhoneGraph();
    void set(double rangeHz, double splitHz, double amount);
    // The Phone preview's speaker model (dsp::translate::PhonePreview), as an analogue magnitude.
    static double phoneDb(double hz);

protected:
    void paintGraph(juce::Graphics&, juce::Rectangle<float> plot) override;

private:
    double rangeHz = 1500.0, splitHz = 150.0, amount = 0.0;
};
} // namespace umbriel::ui::graphs
