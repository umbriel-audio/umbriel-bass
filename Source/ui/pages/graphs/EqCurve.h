// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

// The EQ page's curve editor: the EQ's exact response (dsp::BassEq::magnitudeResponseDb) with four numbered points,
// Bass, Low-mid, High-mid and Treble. A point is a mirror of its parameters, not a bound control: a drag is one host
// gesture per parameter (gain up/down, frequency left/right; the Bass corner snaps to 40/80/100 Hz, Treble's corner
// is fixed). Keyboard: 1-4 pick a point, Up/Down nudge its gain (0.5 dB, Shift 0.1 dB), Left/Right its frequency,
// each nudge one gesture.

#include <array>
#include <complex>
#include <vector>

#include "../../ThemeLookAndFeel.h"
#include "../../UiModel.h"

namespace umbriel::ui::graphs
{
// F2: the live spectrum drawn faintly under the curve: the EQ's output (UiModel::readEqSpectrumTap()), a 4096-point
// Hann FFT of the newest samples (85 ms at 48 kHz), read at each display frequency as the loudest bin within +-1/12
// octave (1/6-octave smoothing; interpolated between bins where the band is narrower than one), then smoothed in time
// (fast attack, slower release). In dBFS, calibrated so a sine of amplitude A reads 20 log10 A. Every buffer is sized at
// construction: push() and analyse() never allocate.
class EqSpectrumAnalyser
{
public:
    static constexpr int fftOrder = 12, fftSize = 1 << fftOrder;
    static constexpr float floorDb = -96.0f, ceilingDb = 0.0f;
    static constexpr float attack = 0.6f, release = 0.2f; // per frame, toward the new reading

    EqSpectrumAnalyser(std::vector<double> frequencies, double sampleRate);
    void push(const float* samples, int count) noexcept;
    void pushSilence(int count) noexcept;
    // Forgets the held samples and the smoothed levels (back to silence at the floor).
    void reset() noexcept;
    void analyse() noexcept;
    // Per display frequency (the constructor's), dBFS, floorDb..ceilingDb.
    const std::vector<float>& getLevelsDb() const noexcept { return levels; }
    // The level at the display frequency nearest hz (tests).
    float levelDbAt(double hz) const noexcept;
    bool isAtFloor() const noexcept;

private:
    std::vector<double> frequencies;
    std::vector<float> ring, window, magnitude, lowBin, highBin, levels;
    std::vector<std::complex<float>> buffer, twiddles;
    std::vector<int> bitReversed;
    int writeIndex = 0;
};

class EqCurveEditor : public juce::Component, private juce::Timer
{
public:
    explicit EqCurveEditor(UiModel& model);
    ~EqCurveEditor() override;

    // ==== F2 spectrum ====
    // What the spectrum shows, as drawn on the graph (the tap is the EQ's output).
    static constexpr const char* spectrumLabel = "spectrum after the EQ";
    static constexpr int maxFps = 30;
    static constexpr int readChunk = 2048;
    // The engine pushes every block, silent or not: a chunk peaking below this goes in as exact zeros. -102 dBFS: a
    // signal peaking there reads at most 2x its peak in any bin, still below the -96 dB floor.
    static constexpr float silenceFloor = 7.9433e-6f;
    // One frame if one is due at nowMs (paced to maxFps whoever calls it): drains the tap; FFT unless the tap is silent
    // and nothing is drawn; repaint only if a spectrum was or is drawn. Returns whether a frame was due. The timer calls
    // it while the curve is showing; tests call it directly.
    bool advanceSpectrum(double nowMs);
    // Starts the frame timer while the curve is showing, stops it otherwise (the page's tick, visibility changes).
    // Starting it throws away what waited in the tap meanwhile (old audio) and starts the picture from the floor.
    void updateSpectrumRunning();
    bool isSpectrumRunning() const noexcept { return isTimerRunning(); }
    const EqSpectrumAnalyser& getSpectrum() const noexcept { return spectrum; }
    int getSpectrumFrames() const noexcept { return spectrumFrames; }     // analyses run
    int getSpectrumRepaints() const noexcept { return spectrumRepaints; } // repaints asked for by the spectrum
    // ==== end F2 spectrum ====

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
    void visibilityChanged() override { updateSpectrumRunning(); }
    void parentHierarchyChanged() override { updateSpectrumRunning(); }

private:
    void timerCallback() override;
    void resumeSpectrum();
    void paintSpectrum(juce::Graphics& g, juce::Rectangle<float> plot);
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
    // F2 spectrum: the analyser, the read scratch and the frame pacing.
    EqSpectrumAnalyser spectrum;
    std::vector<float> scratch;
    double nextFrameMs = 0.0;
    int spectrumFrames = 0, spectrumRepaints = 0;
    bool spectrumShown = false; // something above the floor was drawn last frame
};
} // namespace umbriel::ui::graphs
