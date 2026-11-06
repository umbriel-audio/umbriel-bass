// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "EqCurve.h"

#include "../../../dsp/BassEq.h"

namespace umbriel::ui::graphs
{
namespace
{
namespace pid = umbriel::params;
using Eq = umbriel::dsp::BassEq;
constexpr double lowHz = 20.0, highHz = 20000.0, rangeDb = 18.0;
constexpr std::array<double, 3> bassCorners { 40.0, 80.0, 100.0 };
const char* const shownIds[] { pid::eqOn,    pid::eqBass,       pid::eqBassFreq, pid::eqLowMid,     pid::eqLowMidFreq,
                               pid::eqLowMidQ, pid::eqHighMid, pid::eqHighMidFreq, pid::eqHighMidQ, pid::eqTreble };
} // namespace

EqCurveEditor::EqCurveEditor(UiModel& m)
    : model(m),
      points { { { pid::eqBass, pid::eqBassFreq, "Bass" },
                 { pid::eqLowMid, pid::eqLowMidFreq, "Low-mid" },
                 { pid::eqHighMid, pid::eqHighMidFreq, "High-mid" },
                 { pid::eqTreble, nullptr, "Treble" } } },
      frequencies(Eq::curveFrequencies(240, lowHz, highHz))
{
    setTitle("EQ curve");
    setDescription("Drag a numbered point: up and down for its gain, left and right for its frequency. Keys: 1 to 4 pick "
                   "a point, arrows nudge it.");
    setWantsKeyboardFocus(true);
    refresh();
}

juce::Rectangle<float> EqCurveEditor::plotArea() const
{
    return getLocalBounds().toFloat().reduced(16.0f, 0.0f).withTrimmedTop(44.0f).withTrimmedBottom(28.0f).withTrimmedLeft(30.0f);
}

float EqCurveEditor::xForHz(double hz) const
{
    const auto p = plotArea();
    return p.getX() + p.getWidth() * (float) (std::log(hz / lowHz) / std::log(highHz / lowHz));
}

double EqCurveEditor::hzForX(float x) const
{
    const auto p = plotArea();
    const double t = juce::jlimit(0.0, 1.0, (double) (x - p.getX()) / (double) juce::jmax(1.0f, p.getWidth()));
    return lowHz * std::pow(highHz / lowHz, t);
}

float EqCurveEditor::yForDb(double db) const
{
    const auto p = plotArea();
    return p.getCentreY() - p.getHeight() * 0.5f * (float) (db / rangeDb);
}

double EqCurveEditor::dbForY(float y) const
{
    const auto p = plotArea();
    return -(double) (y - p.getCentreY()) / (double) juce::jmax(1.0f, p.getHeight() * 0.5f) * rangeDb;
}

double EqCurveEditor::pointHz(int index) const
{
    switch (index)
    {
        case 0: return bassCorners[(size_t) juce::jlimit(0, 2, juce::roundToInt(model.getValue(pid::eqBassFreq)))];
        case 1: return model.getValue(pid::eqLowMidFreq);
        case 2: return model.getValue(pid::eqHighMidFreq);
        default: return Eq::trebleHz;
    }
}

juce::Point<float> EqCurveEditor::getPointPosition(int index) const
{
    return { xForHz(pointHz(index)), yForDb(model.getValue(points[(size_t) index].gainId)) };
}

void EqCurveEditor::selectPoint(int index)
{
    selected = juce::jlimit(0, numPoints - 1, index);
    repaint();
}

void EqCurveEditor::refresh()
{
    bool changed = false;
    for (size_t i = 0; i < shown.size(); ++i)
    {
        const float v = model.getValue(shownIds[i]);
        if (v != shown[i])
        {
            shown[i] = v;
            changed = true;
        }
    }
    if (changed)
        repaint();
}

void EqCurveEditor::writeFrequency(int index, double hz)
{
    const auto* id = points[(size_t) index].freqId;
    if (id == nullptr)
        return;
    if (index == 0) // the Bass corner is a choice: the nearest of 40/80/100 Hz (in octaves)
    {
        int best = 0;
        for (int i = 1; i < 3; ++i)
            if (std::abs(std::log(hz / bassCorners[(size_t) i])) < std::abs(std::log(hz / bassCorners[(size_t) best])))
                best = i;
        model.setValueInGesture(id, (float) best);
        return;
    }
    model.setValueInGesture(id, (float) hz);
}

void EqCurveEditor::mouseDown(const juce::MouseEvent& e)
{
    dragging = -1;
    float nearest = 18.0f;
    for (int i = 0; i < numPoints; ++i)
        if (const float d = getPointPosition(i).getDistanceFrom(e.position); d < nearest)
        {
            nearest = d;
            dragging = i;
        }
    if (dragging < 0 || !model.hasParameter(points[(size_t) dragging].gainId))
    {
        dragging = -1;
        return;
    }
    selectPoint(dragging);
    model.beginGesture(points[(size_t) dragging].gainId);
    if (const auto* id = points[(size_t) dragging].freqId)
        model.beginGesture(id);
}

void EqCurveEditor::mouseDrag(const juce::MouseEvent& e)
{
    if (dragging < 0)
        return;
    const auto& point = points[(size_t) dragging];
    model.setValueInGesture(point.gainId, (float) juce::jlimit(Eq::minGainDb, Eq::maxGainDb, dbForY(e.position.y)));
    writeFrequency(dragging, hzForX(e.position.x));
    refresh();
}

void EqCurveEditor::mouseUp(const juce::MouseEvent&)
{
    if (dragging < 0)
        return;
    const auto& point = points[(size_t) dragging];
    model.endGesture(point.gainId);
    if (point.freqId != nullptr)
        model.endGesture(point.freqId);
    dragging = -1;
}

void EqCurveEditor::nudge(int index, double gainStep, int freqDirection)
{
    const auto& point = points[(size_t) index];
    if (gainStep != 0.0 && model.hasParameter(point.gainId))
    {
        model.beginGesture(point.gainId);
        model.setValueInGesture(point.gainId, (float) juce::jlimit(Eq::minGainDb, Eq::maxGainDb,
                                                                   (double) model.getValue(point.gainId) + gainStep));
        model.endGesture(point.gainId);
    }
    if (freqDirection != 0 && point.freqId != nullptr && model.hasParameter(point.freqId))
    {
        model.beginGesture(point.freqId);
        if (index == 0)
            model.setValueInGesture(point.freqId, (float) juce::jlimit(0, 2, juce::roundToInt(model.getValue(point.freqId)) + freqDirection));
        else
            model.setValueInGesture(point.freqId, (float) (pointHz(index) * std::pow(2.0, freqDirection / 12.0)));
        model.endGesture(point.freqId);
    }
    refresh();
}

bool EqCurveEditor::keyPressed(const juce::KeyPress& key)
{
    const int c = key.getTextCharacter() != 0 ? (int) key.getTextCharacter() : key.getKeyCode();
    if (c >= '1' && c <= '4' && !key.getModifiers().isAnyModifierKeyDown())
    {
        selectPoint(c - '1');
        return true;
    }
    const double step = key.getModifiers().isShiftDown() ? 0.1 : 0.5;
    if (key.getKeyCode() == juce::KeyPress::upKey)
        nudge(selected, step, 0);
    else if (key.getKeyCode() == juce::KeyPress::downKey)
        nudge(selected, -step, 0);
    else if (key.getKeyCode() == juce::KeyPress::rightKey)
        nudge(selected, 0.0, 1);
    else if (key.getKeyCode() == juce::KeyPress::leftKey)
        nudge(selected, 0.0, -1);
    else
        return false;
    return true;
}

std::unique_ptr<juce::AccessibilityHandler> EqCurveEditor::createAccessibilityHandler()
{
    return std::make_unique<juce::AccessibilityHandler>(*this, juce::AccessibilityRole::group);
}

void EqCurveEditor::paint(juce::Graphics& g)
{
    auto area = getLocalBounds().toFloat();
    g.setColour(tokenColour(*this, Token::surfaceSunken));
    g.fillRoundedRectangle(area, cornerRadius);
    g.setColour(tokenColour(*this, Token::outline));
    g.drawRoundedRectangle(area.reduced(0.5f), cornerRadius, 1.0f);
    g.setFont(juce::FontOptions(13.0f, juce::Font::bold));
    g.setColour(tokenColour(*this, Token::ink));
    g.drawText("CURVE", area.reduced(16.0f, 0.0f).removeFromTop(36.0f), juce::Justification::centredLeft);
    g.setFont(juce::FontOptions(13.0f));
    g.setColour(tokenColour(*this, Token::inkMuted));
    g.drawText("drag a point; 1-4 and the arrows on the keyboard", area.reduced(16.0f, 0.0f).removeFromTop(36.0f).withTrimmedLeft(70.0f),
               juce::Justification::centredLeft);

    const auto plot = plotArea();
    for (double db : { 12.0, 6.0, 0.0, -6.0, -12.0 })
    {
        g.setColour(tokenColour(*this, Token::outline).withAlpha(db == 0.0 ? 1.0f : 0.5f));
        g.drawHorizontalLine(juce::roundToInt(yForDb(db)), plot.getX(), plot.getRight());
        g.setColour(tokenColour(*this, Token::inkMuted));
        g.drawText((db > 0 ? "+" : "") + juce::String(juce::roundToInt(db)),
                   juce::Rectangle<float>(plot.getX() - 36.0f, yForDb(db) - 9.0f, 32.0f, 18.0f), juce::Justification::centredRight);
    }
    for (double hz : { 50.0, 100.0, 200.0, 500.0, 1000.0, 2000.0, 5000.0, 10000.0 })
    {
        g.setColour(tokenColour(*this, Token::outline).withAlpha(0.5f));
        g.drawVerticalLine(juce::roundToInt(xForHz(hz)), plot.getY(), plot.getBottom());
        g.setColour(tokenColour(*this, Token::inkMuted));
        g.drawText(hz >= 1000.0 ? juce::String(juce::roundToInt(hz / 1000.0)) + "k" : juce::String(juce::roundToInt(hz)),
                   juce::Rectangle<float>(xForHz(hz) - 20.0f, plot.getBottom() + 4.0f, 40.0f, 18.0f), juce::Justification::centred);
    }

    Eq::Settings s;
    s.enabled = model.getValue(pid::eqOn) > 0.5f;
    s.bassCorner = (Eq::BassCorner) juce::jlimit(0, 2, juce::roundToInt(model.getValue(pid::eqBassFreq)));
    s.bassDb = model.getValue(pid::eqBass);
    s.lowMidDb = model.getValue(pid::eqLowMid);
    s.lowMidHz = model.getValue(pid::eqLowMidFreq);
    s.lowMidQ = model.getValue(pid::eqLowMidQ);
    s.highMidDb = model.getValue(pid::eqHighMid);
    s.highMidHz = model.getValue(pid::eqHighMidFreq);
    s.highMidQ = model.getValue(pid::eqHighMidQ);
    s.trebleDb = model.getValue(pid::eqTreble);
    std::vector<double> db(frequencies.size());
    Eq::magnitudeResponseDb(s, 48000.0, frequencies.data(), db.data(), (int) db.size());
    juce::Path curve;
    for (size_t i = 0; i < db.size(); ++i)
    {
        const juce::Point<float> pt { xForHz(frequencies[i]), juce::jlimit(plot.getY(), plot.getBottom(), yForDb(db[i])) };
        if (i == 0)
            curve.startNewSubPath(pt);
        else
            curve.lineTo(pt);
    }
    g.setColour(tokenColour(*this, s.enabled ? Token::accent : Token::inkMuted));
    g.strokePath(curve, juce::PathStrokeType(2.2f));

    for (int i = 0; i < numPoints; ++i)
    {
        const auto pt = getPointPosition(i);
        const bool isSelected = i == selected;
        g.setColour(tokenColour(*this, isSelected ? Token::accentStrong : Token::surfaceRaised));
        g.fillEllipse(pt.x - 10.0f, pt.y - 10.0f, 20.0f, 20.0f);
        g.setColour(tokenColour(*this, Token::accent));
        g.drawEllipse(pt.x - 10.0f, pt.y - 10.0f, 20.0f, 20.0f, 1.4f);
        g.setColour(tokenColour(*this, isSelected ? Token::surface : Token::ink));
        g.setFont(juce::FontOptions(13.0f, juce::Font::bold));
        g.drawText(juce::String(i + 1), juce::Rectangle<float>(pt.x - 10.0f, pt.y - 10.0f, 20.0f, 20.0f), juce::Justification::centred);
    }
    if (hasKeyboardFocus(false))
    {
        g.setColour(tokenColour(*this, Token::accentStrong));
        g.drawRoundedRectangle(area.reduced(1.5f), cornerRadius, 2.0f);
    }
}
} // namespace umbriel::ui::graphs
