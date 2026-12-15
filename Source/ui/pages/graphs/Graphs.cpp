// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "Graphs.h"

#include <cmath>
#include <complex>

#include "../../../dsp/Compressor.h"
#include "../../../dsp/EnvelopeFilter.h"
#include "../../../dsp/Filters.h"
#include "../../../dsp/PhonePreview.h"

namespace umbriel::ui::graphs
{
namespace
{
constexpr float headingHeight = 30.0f;

juce::String hzText(double hz)
{
    return hz >= 1000.0 ? juce::String(hz / 1000.0, hz >= 10000.0 ? 0 : 1) + "k" : juce::String(juce::roundToInt(hz));
}

// "320 Hz", "1.5 kHz".
juce::String hzWithUnit(double hz)
{
    return hz >= 1000.0 ? juce::String(hz / 1000.0, hz >= 10000.0 ? 0 : 1) + " kHz" : juce::String(juce::roundToInt(hz)) + " Hz";
}

// A label inside a plot, on a small backing in the plot's ground colour so a curve or line passing behind it never
// strikes through the text. `anchor` is the text's left end, right end or centre (per `side`) at its mid-height;
// the tag is kept inside `bounds`. Uses the graphics context's current font.
void drawTag(juce::Graphics& g, const juce::String& text, juce::Point<float> anchor, juce::Justification side, juce::Colour ink,
             juce::Colour ground, juce::Rectangle<float> bounds)
{
    const float width = juce::GlyphArrangement::getStringWidth(g.getCurrentFont(), text) + 10.0f;
    const float height = g.getCurrentFont().getHeight() + 4.0f;
    const float x = side.testFlags(juce::Justification::left) ? anchor.x - 5.0f
                    : side.testFlags(juce::Justification::right) ? anchor.x - width + 5.0f : anchor.x - width * 0.5f;
    const auto tag = juce::Rectangle<float>(x, anchor.y - height * 0.5f, width, height).constrainedWithin(bounds);
    g.setColour(ground.withAlpha(0.88f));
    g.fillRoundedRectangle(tag, 2.0f);
    g.setColour(ink);
    g.drawText(text, tag, juce::Justification::centred, false);
}

juce::Path curvePath(juce::Rectangle<float> plot, const FreqAxis& axis, int points, const std::function<float(double)>& yForHz)
{
    juce::Path p;
    for (int i = 0; i < points; ++i)
    {
        const float x = plot.getX() + plot.getWidth() * (float) i / (float) (points - 1);
        const float y = juce::jlimit(plot.getY(), plot.getBottom(), yForHz(axis.toHz(x)));
        if (i == 0)
            p.startNewSubPath(x, y);
        else
            p.lineTo(x, y);
    }
    return p;
}
} // namespace

float FreqAxis::toX(double hz) const
{
    const double t = std::log(juce::jmax(hz, 1.0e-3) / lowHz) / std::log(highHz / lowHz);
    return x0 + (x1 - x0) * (float) t;
}

double FreqAxis::toHz(float x) const
{
    const double t = (double) (x - x0) / (double) juce::jmax(1.0f, x1 - x0);
    return lowHz * std::pow(highHz / lowHz, t);
}

// ---- GraphPanel --------------------------------------------------------------------------------------------------
GraphPanel::GraphPanel(const juce::String& h, const juce::String& sub) : heading(h), subheading(sub)
{
    setTitle(h);
    setInterceptsMouseClicks(false, false);
}

void GraphPanel::paint(juce::Graphics& g)
{
    auto area = getLocalBounds().toFloat();
    g.setColour(colour(Token::surfaceSunken));
    g.fillRoundedRectangle(area, cornerRadius);
    g.setColour(colour(Token::outline));
    g.drawRoundedRectangle(area.reduced(0.5f), cornerRadius, 1.0f);

    auto head = area.reduced(16.0f, 0.0f).removeFromTop(headingHeight + 6.0f).withTrimmedTop(6.0f);
    g.setFont(juce::FontOptions(13.0f, juce::Font::bold));
    g.setColour(colour(Token::ink));
    const float headWidth = juce::GlyphArrangement::getStringWidth(g.getCurrentFont(), heading) + 14.0f;
    g.drawText(heading, head.removeFromLeft(headWidth), juce::Justification::centredLeft);
    g.setFont(juce::FontOptions(13.0f));
    g.setColour(colour(Token::inkMuted));
    g.drawText(subheading, head, juce::Justification::centredLeft);

    auto plot = area.withTrimmedTop(headingHeight + 14.0f).reduced(16.0f, 0.0f).withTrimmedLeft(34.0f).withTrimmedBottom(28.0f);
    if (plot.getWidth() > 20.0f && plot.getHeight() > 20.0f)
        paintGraph(g, plot);
}

void GraphPanel::drawFreqGrid(juce::Graphics& g, juce::Rectangle<float> plot, const FreqAxis& axis)
{
    g.setFont(juce::FontOptions(13.0f));
    for (double hz : { 50.0, 100.0, 200.0, 500.0, 1000.0, 2000.0, 5000.0, 10000.0 })
    {
        if (hz <= axis.lowHz || hz >= axis.highHz)
            continue;
        const float x = axis.toX(hz);
        g.setColour(colour(Token::outline).withAlpha(0.6f));
        g.drawVerticalLine(juce::roundToInt(x), plot.getY(), plot.getBottom());
        g.setColour(colour(Token::inkMuted));
        g.drawText(hzText(hz), juce::Rectangle<float>(x - 24.0f, plot.getBottom() + 4.0f, 48.0f, 18.0f),
                   juce::Justification::centred);
    }
}

// ---- HistoryGraph ------------------------------------------------------------------------------------------------
HistoryGraph::HistoryGraph(const juce::String& h, const juce::String& sub, float minV, float maxV, bool logs,
                           std::function<juce::String(float)> fmt, int cap)
    : GraphPanel(h, sub), minValue(minV), maxValue(maxV), logScale(logs), format(std::move(fmt)),
      capacity((size_t) juce::jmax(2, cap))
{
    values.reserve(capacity);
}

void HistoryGraph::push(float value)
{
    if (!std::isfinite(value))
        value = minValue;
    // Values within a hair of the run's first value draw (and read) the same.
    if (!values.empty() && drawsSame(value, runAnchor))
        ++sameRun;
    else
    {
        runAnchor = value;
        sameRun = 1;
    }
    if (values.size() == capacity)
        values.erase(values.begin());
    values.push_back(value);
    // A full buffer that held only this value before the push draws exactly what it drew (idle: no repaints).
    if (values.size() == capacity && sameRun > capacity)
        return;
    ++repaintRequests;
    repaint();
}

float HistoryGraph::position(float value) const
{
    if (logScale)
        return juce::jlimit(0.0f, 1.0f, std::log(juce::jmax(value, minValue) / minValue) / std::log(maxValue / minValue));
    return juce::jlimit(0.0f, 1.0f, (value - minValue) / (maxValue - minValue));
}

bool HistoryGraph::drawsSame(float a, float b) const
{
    return std::abs(position(a) - position(b)) < 1.0e-3f && (!format || format(a) == format(b));
}

void HistoryGraph::setMarker(std::optional<float> value, const juce::String& label)
{
    if (marker == value && markerLabel == label)
        return;
    marker = value;
    markerLabel = label;
    repaint();
}

float HistoryGraph::toY(float value, juce::Rectangle<float> plot) const
{
    float t;
    if (logScale)
        t = std::log(juce::jmax(value, minValue) / minValue) / std::log(maxValue / minValue);
    else
        t = (value - minValue) / (maxValue - minValue);
    return plot.getBottom() - plot.getHeight() * juce::jlimit(0.0f, 1.0f, t);
}

void HistoryGraph::paintGraph(juce::Graphics& g, juce::Rectangle<float> plot)
{
    g.setFont(juce::FontOptions(13.0f));
    for (float v : { minValue, maxValue })
    {
        const float y = toY(v, plot);
        g.setColour(colour(Token::outline).withAlpha(0.6f));
        g.drawHorizontalLine(juce::roundToInt(y), plot.getX(), plot.getRight());
        g.setColour(colour(Token::inkMuted));
        g.drawText(format(v), juce::Rectangle<float>(plot.getX() - 50.0f, y - 9.0f, 46.0f, 18.0f),
                   juce::Justification::centredRight);
    }
    g.drawText("now", juce::Rectangle<float>(plot.getRight() - 40.0f, plot.getBottom() + 4.0f, 40.0f, 18.0f),
               juce::Justification::centredRight);
    g.drawText("-3 s", juce::Rectangle<float>(plot.getX(), plot.getBottom() + 4.0f, 40.0f, 18.0f),
               juce::Justification::centredLeft);
    if (marker)
    {
        const float y = toY(*marker, plot);
        g.setColour(colour(Token::accentStrong).withAlpha(0.7f));
        const float dashes[] { 4.0f, 4.0f };
        g.drawDashedLine(juce::Line<float>(plot.getX(), y, plot.getRight(), y), dashes, 2, 1.0f);
    }
    if (values.size() >= 2)
    {
        juce::Path p;
        const float step = plot.getWidth() / (float) (capacity - 1);
        const float start = plot.getRight() - step * (float) (values.size() - 1);
        for (size_t i = 0; i < values.size(); ++i)
        {
            const juce::Point<float> pt { start + step * (float) i, toY(values[i], plot) };
            if (i == 0)
                p.startNewSubPath(pt);
            else
                p.lineTo(pt);
        }
        g.setColour(colour(lineToken));
        g.strokePath(p, juce::PathStrokeType(2.0f, juce::PathStrokeType::curved));
    }
    // The labels go on last, on backings: the line runs behind them, never through them.
    const auto ground = colour(Token::surfaceSunken);
    if (marker)
        drawTag(g, markerLabel, { plot.getX() + 8.0f, toY(*marker, plot) - 12.0f }, juce::Justification::left,
                colour(Token::accentStrong).withAlpha(0.85f), ground, plot);
    if (values.size() >= 2)
    {
        g.setFont(juce::FontOptions(14.0f));
        drawTag(g, format(values.back()), { plot.getRight() - 4.0f, plot.getY() + 10.0f }, juce::Justification::right,
                colour(lineToken), ground, plot);
    }
}

// ---- CompTransferGraph ------------------------------------------------------------------------------------------
CompTransferGraph::CompTransferGraph() : GraphPanel("TRANSFER", "output against input, re your loudest note") {}

void CompTransferGraph::set(double amount, double r, double knee, bool isOn, float gr)
{
    if (amount == amountDb && r == ratio && knee == kneeDb && isOn == on && std::abs(gr - grNowDb) < 0.05f)
        return;
    amountDb = amount;
    ratio = r;
    kneeDb = knee;
    on = isOn;
    grNowDb = gr;
    repaint();
}

double CompTransferGraph::outputDb(double inputDb, double amount, double r, double knee)
{
    using Engine = umbriel::dsp::comp::Engine;
    const double effectiveRatio = r >= umbriel::params::compRatioInfinity ? Engine::limitRatio : r;
    const double thresholdRel = Engine::thresholdRelForGr(amount, effectiveRatio, knee);
    return inputDb + Engine::staticGainDb(inputDb, thresholdRel, effectiveRatio, knee);
}

void CompTransferGraph::paintGraph(juce::Graphics& g, juce::Rectangle<float> plot)
{
    constexpr float lo = -40.0f, hi = 6.0f;
    auto xFor = [&](double db) { return plot.getX() + plot.getWidth() * (float) ((db - lo) / (hi - lo)); };
    auto yFor = [&](double db) { return plot.getBottom() - plot.getHeight() * (float) ((db - lo) / (hi - lo)); };
    g.setFont(juce::FontOptions(13.0f));
    for (float db : { -36.0f, -24.0f, -12.0f, 0.0f })
    {
        g.setColour(colour(Token::outline).withAlpha(0.6f));
        g.drawVerticalLine(juce::roundToInt(xFor(db)), plot.getY(), plot.getBottom());
        g.drawHorizontalLine(juce::roundToInt(yFor(db)), plot.getX(), plot.getRight());
        g.setColour(colour(Token::inkMuted));
        g.drawText(juce::String(juce::roundToInt(db)), juce::Rectangle<float>(xFor(db) - 20.0f, plot.getBottom() + 4.0f, 40.0f, 18.0f),
                   juce::Justification::centred);
    }
    g.drawText("LN", juce::Rectangle<float>(xFor(0.0) + 4.0f, plot.getY(), 30.0f, 18.0f), juce::Justification::centredLeft);
    // Unity (dashed) and the curve.
    g.setColour(colour(Token::knobTrack));
    const float dashes[] { 4.0f, 4.0f };
    g.drawDashedLine(juce::Line<float>(xFor(lo), yFor(lo), xFor(hi), yFor(hi)), dashes, 2, 1.0f);
    juce::Path p;
    for (int i = 0; i <= 92; ++i)
    {
        const double in = lo + (hi - lo) * i / 92.0;
        const double out = on ? outputDb(in, amountDb, ratio, kneeDb) : in;
        const juce::Point<float> pt { xFor(in), juce::jlimit(plot.getY(), plot.getBottom(), yFor(out)) };
        if (i == 0)
            p.startNewSubPath(pt);
        else
            p.lineTo(pt);
    }
    g.setColour(colour(on ? Token::accent : Token::inkMuted));
    g.strokePath(p, juce::PathStrokeType(2.2f));
    // The live reduction, as a bar down from unity at the loudest note.
    if (on && std::abs(grNowDb) > 0.05f)
    {
        const float x = xFor(0.0);
        g.setColour(colour(Token::accentStrong));
        g.fillRect(juce::Rectangle<float>(x - 3.0f, yFor(0.0), 6.0f, yFor(-std::abs(grNowDb)) - yFor(0.0)));
    }
    g.setColour(colour(Token::ink));
    g.setFont(juce::FontOptions(14.0f));
    g.drawText(on ? "-" + juce::String(amountDb, 1) + " dB at your loudest note" : "Comp off",
               plot.reduced(6.0f).removeFromBottom(20.0f), juce::Justification::centredRight);
}

// ---- EnvResponseGraph -------------------------------------------------------------------------------------------
EnvResponseGraph::EnvResponseGraph() : GraphPanel("RESPONSE", "the wet signal, quiet notes: at rest, fully open and now") {}

void EnvResponseGraph::set(const Shape& s, double rest, double open, double now)
{
    if (s == shape && rest == restHz && open == openHz && std::abs(now - nowHz) < 0.5)
        return;
    shape = s;
    restHz = rest;
    openHz = open;
    nowHz = now;
    repaint();
}

double EnvResponseGraph::magnitudeDb(double hz, double cutoffHz, const Shape& s)
{
    using Filter = umbriel::dsp::envf::EnvelopeFilter;
    constexpr double rate = engine::Engine::engineRate;
    const double fc = juce::jlimit(Filter::minCutoffHz, juce::jmin(Filter::maxCutoffHz, 0.25 * rate), cutoffHz);
    const double k = juce::jmin(Filter::feedbackForResonance(s.resonance), Filter::ringCapFeedback(fc));
    // The TPT loop is the bilinear transform of the analog ladder, prewarped at the cutoff.
    const std::complex<double> sn(0.0, std::tan(juce::MathConstants<double>::pi * juce::jlimit(1.0, 0.49 * rate, hz) / rate)
                                           / umbriel::dsp::prewarp(fc, rate));
    const std::complex<double> h1 = 1.0 / (1.0 + sn), h2 = h1 * h1, h4 = h2 * h2;
    const std::complex<double> loop = 1.0 + k * h4;
    const double keep = 1.0 + juce::jlimit(0.0, 1.0, s.bassKeep) * k;
    const std::complex<double> tap = s.bandPass ? 2.0 * (h1 - h2) : keep * (s.deep ? h4 : h2);
    const double magnitude = std::abs(tap / loop) * Filter::makeupFor(juce::jlimit(0.0, 1.0, s.saturation), k);
    return 20.0 * std::log10(juce::jmax(magnitude, 1.0e-6));
}

void EnvResponseGraph::paintGraph(juce::Graphics& g, juce::Rectangle<float> plot)
{
    const FreqAxis axis { 30.0, 5000.0, plot.getX(), plot.getRight() };
    auto yFor = [&](double db) { return plot.getY() + plot.getHeight() * (float) ((18.0 - db) / 48.0); };
    drawFreqGrid(g, plot, axis);
    g.setFont(juce::FontOptions(13.0f));
    for (double db : { 12.0, 0.0, -12.0, -24.0 })
    {
        g.setColour(colour(Token::outline).withAlpha(db == 0.0 ? 1.0f : 0.5f));
        g.drawHorizontalLine(juce::roundToInt(yFor(db)), plot.getX(), plot.getRight());
        g.setColour(colour(Token::inkMuted));
        g.drawText((db > 0 ? "+" : "") + juce::String(juce::roundToInt(db)),
                   juce::Rectangle<float>(plot.getX() - 40.0f, yFor(db) - 9.0f, 36.0f, 18.0f), juce::Justification::centredRight);
    }
    const float x0 = axis.toX(juce::jmin(restHz, openHz)), x1 = axis.toX(juce::jmax(restHz, openHz));
    g.setColour(colour(Token::accent).withAlpha(0.07f));
    g.fillRect(juce::Rectangle<float>(x0, plot.getY(), juce::jmax(1.0f, x1 - x0), plot.getHeight()));

    auto curve = [&](double fc) { return curvePath(plot, axis, 200, [&](double hz) { return yFor(magnitudeDb(hz, fc, shape)); }); };
    const float dashRest[] { 5.0f, 4.0f }, dashOpen[] { 1.5f, 3.5f };
    juce::Path dashed;
    g.setColour(colour(Token::inkMuted));
    juce::PathStrokeType(1.2f).createDashedStroke(dashed, curve(restHz), dashRest, 2);
    g.fillPath(dashed);
    dashed.clear();
    juce::PathStrokeType(1.2f).createDashedStroke(dashed, curve(openHz), dashOpen, 2);
    g.fillPath(dashed);
    // The sweep's two ends are named at the foot of its band, out of the way of the peaks; the live cutoff is named
    // at its dot (beside it when the peak leaves no room above).
    const auto ground = colour(Token::surfaceSunken);
    g.setFont(juce::FontOptions(13.0f));
    const float footY = plot.getBottom() - 12.0f;
    drawTag(g, "at rest " + hzWithUnit(juce::jmin(restHz, openHz)), { x0 - 6.0f, footY }, juce::Justification::right,
            colour(Token::inkMuted), ground, plot);
    drawTag(g, "fully open " + hzWithUnit(juce::jmax(restHz, openHz)), { x1 + 6.0f, footY }, juce::Justification::left,
            colour(Token::inkMuted), ground, plot);
    if (nowHz > 0.0)
    {
        g.setColour(colour(Token::accent));
        g.strokePath(curve(nowHz), juce::PathStrokeType(2.2f));
        const float x = axis.toX(nowHz);
        const float y = juce::jlimit(plot.getY(), plot.getBottom(), yFor(magnitudeDb(nowHz, nowHz, shape)));
        g.fillEllipse(x - 3.6f, y - 3.6f, 7.2f, 7.2f);
        g.setFont(juce::FontOptions(14.0f));
        const auto text = "now " + hzWithUnit(nowHz);
        if (y - 28.0f >= plot.getY())
            drawTag(g, text, { x, y - 16.0f }, juce::Justification::centred, colour(Token::accent), ground, plot);
        else if (x < plot.getCentreX())
            drawTag(g, text, { x + 14.0f, y + 4.0f }, juce::Justification::left, colour(Token::accent), ground, plot);
        else
            drawTag(g, text, { x - 14.0f, y + 4.0f }, juce::Justification::right, colour(Token::accent), ground, plot);
    }
}

// ---- AmpVoicingGraph ---------------------------------------------------------------------------------------------
AmpVoicingGraph::AmpVoicingGraph() : GraphPanel("AMP VOICING", "Grunt and Attack around the capture, and the Fizz low-pass") {}

void AmpVoicingGraph::set(double grunt, double attack, bool fizz, double hz)
{
    if (grunt == gruntDb && attack == attackDb && fizz == fizzOn && hz == fizzHz)
        return;
    gruntDb = grunt;
    attackDb = attack;
    fizzOn = fizz;
    fizzHz = hz;
    repaint();
}

double AmpVoicingGraph::magnitudeDb(double hz, double grunt, double attack, bool fizz, double cutoffHz)
{
    // The engine's filters (dsp::Shelf, dsp::FizzLpf: Simper SVFs) are bilinear with the corner prewarped, so their
    // response is the analog prototype's at the warped frequency.
    constexpr double rate = engine::Engine::engineRate;
    const double k = std::sqrt(2.0);
    const double w = std::tan(juce::MathConstants<double>::pi * juce::jlimit(1.0, 0.49 * rate, hz) / rate);
    auto shelf = [&](double db, double cornerHz, bool low)
    {
        const double a = std::pow(10.0, db / 40.0), g = umbriel::dsp::prewarp(cornerHz, rate);
        const std::complex<double> s(0.0, w / (low ? g / std::sqrt(a) : g * std::sqrt(a)));
        const std::complex<double> d = s * s + k * s + 1.0;
        return low ? (s * s + k * a * s + a * a) / d : (a * a * s * s + k * a * s + 1.0) / d;
    };
    std::complex<double> h = shelf(grunt, engine::SplitPath::gruntHz, true) * shelf(attack, engine::SplitPath::attackHz, false);
    if (fizz)
    {
        const double fc = juce::jlimit(umbriel::dsp::FizzLpf::minHz, umbriel::dsp::FizzLpf::maxHz, cutoffHz);
        const std::complex<double> s(0.0, w / umbriel::dsp::prewarp(fc, rate));
        h /= s * s + k * s + 1.0;
    }
    return 20.0 * std::log10(juce::jmax(std::abs(h), 1.0e-6));
}

void AmpVoicingGraph::paintGraph(juce::Graphics& g, juce::Rectangle<float> plot)
{
    const FreqAxis axis { 30.0, 20000.0, plot.getX(), plot.getRight() };
    auto yFor = [&](double db) { return plot.getY() + plot.getHeight() * (float) ((12.0 - db) / 30.0); };
    drawFreqGrid(g, plot, axis);
    g.setFont(juce::FontOptions(13.0f));
    for (double db : { 6.0, 0.0, -12.0 })
    {
        g.setColour(colour(Token::outline).withAlpha(db == 0.0 ? 1.0f : 0.5f));
        g.drawHorizontalLine(juce::roundToInt(yFor(db)), plot.getX(), plot.getRight());
        g.setColour(colour(Token::inkMuted));
        g.drawText((db > 0 ? "+" : "") + juce::String(juce::roundToInt(db)),
                   juce::Rectangle<float>(plot.getX() - 40.0f, yFor(db) - 9.0f, 36.0f, 18.0f), juce::Justification::centredRight);
    }
    g.setColour(colour(Token::bandAmp)); // the amp band's colour, as in the window and on the chain row
    g.strokePath(curvePath(plot, axis, 200, [&](double hz) { return yFor(magnitudeDb(hz, gruntDb, attackDb, fizzOn, fizzHz)); }),
                 juce::PathStrokeType(2.2f));
    drawTag(g, fizzOn ? "Fizz " + hzWithUnit(juce::jlimit(umbriel::dsp::FizzLpf::minHz, umbriel::dsp::FizzLpf::maxHz, fizzHz))
                      : juce::String("Fizz off"),
            { plot.getRight() - 4.0f, plot.getY() + 10.0f }, juce::Justification::right, colour(Token::inkMuted),
            colour(Token::surfaceSunken), plot); // above the curve's 0 dB line
}

// ---- SplitGraph --------------------------------------------------------------------------------------------------
SplitGraph::SplitGraph() : GraphPanel("BAND SPLIT", "clean below, amp above, and how they add back up") {}

void SplitGraph::set(double hz, bool isLr4, int m, const juce::String& text, std::vector<std::pair<double, double>> pred)
{
    if (hz == splitHz && isLr4 == lr4 && m == mode && text == healthText && pred == prediction)
        return;
    splitHz = hz;
    lr4 = isLr4;
    mode = m;
    healthText = text;
    prediction = std::move(pred);
    repaint();
}

void SplitGraph::paintGraph(juce::Graphics& g, juce::Rectangle<float> plot)
{
    const FreqAxis axis { 20.0, 5000.0, plot.getX(), plot.getRight() };
    auto yFor = [&](double db) { return plot.getY() + plot.getHeight() * (float) ((6.0 - db) / 36.0); };
    drawFreqGrid(g, plot, axis);
    // Linkwitz-Riley: a squared Butterworth, -6 dB at the Split.
    const double order = lr4 ? 4.0 : 2.0;
    auto lowDb = [&](double hz) { return -20.0 * std::log10(1.0 + std::pow(hz / splitHz, order)); };
    auto highDb = [&](double hz) { return -20.0 * std::log10(1.0 + std::pow(splitHz / hz, order)); };
    const bool split = mode == umbriel::params::modeSplit;
    if (split || mode == umbriel::params::modeBlend)
    {
        g.setColour(colour(Token::bandClean));
        g.strokePath(curvePath(plot, axis, 160, [&](double hz) { return yFor(split ? lowDb(hz) : 0.0); }), juce::PathStrokeType(2.0f));
        g.setColour(colour(Token::bandAmp));
        g.strokePath(curvePath(plot, axis, 160, [&](double hz) { return yFor(split ? highDb(hz) : -1.0); }), juce::PathStrokeType(2.0f));
    }
    if (split)
    {
        const float x = axis.toX(splitHz);
        g.setColour(colour(Token::ink));
        g.drawVerticalLine(juce::roundToInt(x), plot.getY(), plot.getBottom());
        g.setFont(juce::FontOptions(14.0f));
        drawTag(g, hzWithUnit(splitHz), { x + 8.0f, plot.getY() + 11.0f }, juce::Justification::left, colour(Token::ink),
                colour(Token::surfaceSunken), plot);
    }
    // The sum-health prediction along Split: how deep a notch the fit predicts at each Split.
    if (!prediction.empty())
    {
        juce::Path p;
        bool started = false;
        for (const auto& [hz, notch] : prediction)
        {
            const juce::Point<float> pt { axis.toX(hz), juce::jlimit(plot.getY(), plot.getBottom(), yFor(-std::abs(notch))) };
            if (!started)
                p.startNewSubPath(pt);
            else
                p.lineTo(pt);
            started = true;
        }
        g.setColour(colour(Token::warning).withAlpha(0.8f));
        g.strokePath(p, juce::PathStrokeType(1.4f));
    }
    g.setFont(juce::FontOptions(14.0f));
    g.setColour(colour(Token::ink));
    g.drawText(healthText, plot.reduced(6.0f).removeFromBottom(20.0f), juce::Justification::centredRight);
}

// ---- PhoneGraph --------------------------------------------------------------------------------------------------
PhoneGraph::PhoneGraph() : GraphPanel("ON A PHONE", "the phone speaker the preview uses, and what it can't play") {}

void PhoneGraph::set(double range, double split, double amt)
{
    if (range == rangeHz && split == splitHz && amt == amount)
        return;
    rangeHz = range;
    splitHz = split;
    amount = amt;
    repaint();
}

double PhoneGraph::phoneDb(double hz)
{
    using umbriel::dsp::translate::PhonePreview;
    const double hp = PhonePreview::highPassHz, top = PhonePreview::topRollOffHz;
    const double highPass = -10.0 * std::log10(1.0 + std::pow(hp / hz, 8.0));
    const double lowPass = -10.0 * std::log10(1.0 + std::pow(hz / top, 4.0));
    const double octaves = std::log2(hz / PhonePreview::resonanceHz);
    const double bell = PhonePreview::resonanceDb * std::exp(-0.5 * juce::square(octaves * PhonePreview::resonanceQ * 1.2));
    return highPass + lowPass + bell;
}

void PhoneGraph::paintGraph(juce::Graphics& g, juce::Rectangle<float> plot)
{
    using umbriel::dsp::translate::PhonePreview;
    const FreqAxis axis { 25.0, 10000.0, plot.getX(), plot.getRight() };
    auto yFor = [&](double db) { return plot.getY() + plot.getHeight() * (float) ((8.0 - db) / 56.0); };
    // What a phone can't play: below its speaker's high-pass corner.
    const float xph = axis.toX(PhonePreview::highPassHz);
    g.setColour(colour(Token::ink).withAlpha(0.05f));
    g.fillRect(juce::Rectangle<float>(plot.getX(), plot.getY(), xph - plot.getX(), plot.getHeight()));
    g.setColour(colour(Token::inkMuted));
    g.setFont(juce::FontOptions(13.0f));
    g.drawText("a phone can't play this", juce::Rectangle<float>(plot.getX() + 6.0f, plot.getY() + 4.0f, xph - plot.getX(), 18.0f),
               juce::Justification::centredLeft);
    drawFreqGrid(g, plot, axis);
    for (double db : { 0.0, -24.0, -48.0 })
    {
        g.setColour(colour(Token::outline).withAlpha(0.6f));
        g.drawHorizontalLine(juce::roundToInt(yFor(db)), plot.getX(), plot.getRight());
        g.setColour(colour(Token::inkMuted));
        g.drawText(juce::String(juce::roundToInt(db)), juce::Rectangle<float>(plot.getX() - 40.0f, yFor(db) - 9.0f, 36.0f, 18.0f),
                   juce::Justification::centredRight);
    }
    const float dashes[] { 2.0f, 3.0f };
    g.setColour(colour(Token::bandClean));
    const float xs = axis.toX(splitHz);
    g.drawDashedLine(juce::Line<float>(xs, plot.getY() + 24.0f, xs, plot.getBottom()), dashes, 2, 1.0f);
    g.drawText("split", juce::Rectangle<float>(xs + 4.0f, plot.getY() + 24.0f, 50.0f, 18.0f), juce::Justification::centredLeft);
    // Translate adds harmonics of the clean band up to its Range.
    const float xr = axis.toX(rangeHz);
    g.setColour(colour(Token::accent).withAlpha(amount > 0.0 ? 0.14f : 0.05f));
    g.fillRect(juce::Rectangle<float>(xph, plot.getY(), juce::jmax(0.0f, xr - xph), plot.getHeight()));
    g.setColour(colour(Token::accent));
    g.drawVerticalLine(juce::roundToInt(xr), plot.getY(), plot.getBottom());
    g.setColour(colour(Token::ink));
    juce::Path dashed;
    const float speakerDashes[] { 5.0f, 4.0f };
    juce::PathStrokeType(1.4f).createDashedStroke(
        dashed, curvePath(plot, axis, 200, [&](double hz) { return yFor(phoneDb(hz)); }), speakerDashes, 2);
    g.fillPath(dashed);
    // Labels last, on backings. Translate's reads up to its Range line, so it ends there.
    const auto ground = colour(Token::surfaceSunken);
    g.setFont(juce::FontOptions(13.0f));
    drawTag(g, "phone speaker", { axis.toX(4000.0), yFor(2.0) - 14.0f }, juce::Justification::centred, colour(Token::ink), ground, plot);
    g.setFont(juce::FontOptions(14.0f));
    drawTag(g, amount > 0.0 ? "Translate adds up to " + hzWithUnit(rangeHz) : juce::String("Translate is off (Amount 0 %)"),
            { xr - 8.0f, plot.getBottom() - 14.0f }, juce::Justification::right, colour(Token::accent), ground, plot);
}
} // namespace umbriel::ui::graphs
