// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

// The EQ page's curve editor: the EQ's exact response (dsp::BassEq::magnitudeResponseDb) with four numbered points,
// Bass, Low-mid, High-mid and Treble. A point is a mirror of its parameters, not a bound control: a drag is one host
// gesture per parameter (gain up/down, frequency left/right; the Bass corner snaps to 40/80/100 Hz, Treble's corner
// is fixed). Keyboard: 1-4 pick a point, Up/Down nudge its gain (0.5 dB, Shift 0.1 dB), Left/Right its frequency,
// each nudge one gesture.

#include <array>

#include "../../ThemeLookAndFeel.h"
#include "../../UiModel.h"

namespace umbriel::ui::graphs
{
class EqCurveEditor : public juce::Component
{
public:
    explicit EqCurveEditor(UiModel& model);

    struct Point
    {
        const char* gainId;
        const char* freqId; // null: fixed (Treble)
        juce::String name;
    };
    static constexpr int numPoints = 4;
    const Point& getPoint(int index) const { return points[(size_t) index]; }
    // Where a point sits, in this component's coordinates.
    juce::Point<float> getPointPosition(int index) const;
    int getSelectedPoint() const noexcept { return selected; }
    void selectPoint(int index);
    // Re-reads the parameters (the page's UI tick); repaints only on a change.
    void refresh();

    void paint(juce::Graphics&) override;
    void mouseDown(const juce::MouseEvent&) override;
    void mouseDrag(const juce::MouseEvent&) override;
    void mouseUp(const juce::MouseEvent&) override;
    bool keyPressed(const juce::KeyPress&) override;
    std::unique_ptr<juce::AccessibilityHandler> createAccessibilityHandler() override;

private:
    juce::Rectangle<float> plotArea() const;
    float xForHz(double hz) const;
    double hzForX(float x) const;
    float yForDb(double db) const;
    double dbForY(float y) const;
    double pointHz(int index) const;
    void writeFrequency(int index, double hz);
    void nudge(int index, double gainStep, int freqDirection);

    UiModel& model;
    std::array<Point, numPoints> points;
    int selected = 0, dragging = -1;
    std::array<float, 10> shown {}; // the values the curve was last drawn from
    std::vector<double> frequencies;
};
} // namespace umbriel::ui::graphs
