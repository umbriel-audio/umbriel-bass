// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

// The hero display's sonar (N19; 14 §6): a scrolling low-end spectrogram of the pre-comp signal on a log frequency
// axis, 25 Hz-2 kHz, newest row on top. The analysis runs on the message thread from the editor's own frame timer
// (capped at 30 fps, stopped whenever the display isn't showing), reads the UiModel's sonar tap, and allocates only
// when the display is resized: a frame (read, FFT, one new row) touches only buffers sized in advance, and its paint
// is one image blit plus rectangles (JUCE's renderer allocates a clip region per blit; nothing else does).

#include <array>
#include <complex>
#include <vector>

#include "ThemeLookAndFeel.h"
#include "UiModel.h"

namespace umbriel::ui
{
// The display's log frequency axis: x in [left, left + width) maps to [lowHz, highHz].
struct FrequencyAxis
{
    static constexpr double lowHz = 25.0, highHz = 2000.0;
    float left = 0.0f, width = 1.0f;

    float xAt(double hz) const noexcept;
    double hzAt(float x) const noexcept;
};

// Spectrum of the latest fftSize samples (Hann window), mapped to display columns as 0..1 levels
// (floorDb..ceilingDb dBFS for a sine). setColumns() allocates; push() and analyse() don't.
class SonarAnalyser
{
public:
    static constexpr int fftOrder = 12, fftSize = 1 << fftOrder; // 4096 at 48 kHz: 11.7 Hz bins, ~85 ms
    static constexpr float floorDb = -84.0f, ceilingDb = -6.0f;

    SonarAnalyser();
    void setColumns(int columns, double sampleRate);
    void push(const float* samples, int count) noexcept;
    void pushSilence(int count) noexcept;
    void analyse() noexcept;
    const std::vector<float>& getLevels() const noexcept { return levels; }
    // The level of the column that holds hz (tests).
    float levelAt(double hz) const noexcept;

private:
    std::vector<float> ring, window, magnitude;
    std::vector<std::complex<float>> buffer, twiddles;
    std::vector<int> bitReversed;
    std::vector<float> columnLowBin, columnHighBin, levels;
    int writeIndex = 0;
    double sampleRate = 48000.0;
};

class SonarView : public juce::Component, private juce::Timer
{
public:
    static constexpr int maxFps = 30;
    // The timer never runs faster than maxFps; advance() also paces itself to maxFps whoever calls it.
    static constexpr int frameIntervalMs = (1000 + maxFps - 1) / maxFps;
    static constexpr int readChunk = 2048;

    explicit SonarView(UiModel& model);
    ~SonarView() override;

    // What the display draws over the spectrogram, in this component's pixels (-1: not drawn).
    struct Overlay
    {
        int splitX = -1;
        bool splitActive = true; // false in Blend / Amp / DI: the line is drawn ghosted
        int cleanLevelY = -1, ampLevelY = -1;
        std::array<int, 5> stringX { -1, -1, -1, -1, -1 };
        int litString = -1; // the open string the tuner hears
        // Band tint: the fraction of the amp colour per side of the line (Split 0 | 1, Blend: the Blend amount
        // both sides, Amp 1 | 1, DI 0 | 0).
        float ampBelow = 0.0f, ampAbove = 1.0f;
        bool operator==(const Overlay&) const = default;
    };
    void setOverlay(const Overlay& overlay);
    const Overlay& getOverlay() const noexcept { return overlay; }

    // The sum-health curve: the predicted notch (dB, >= 0) per column, NaN where there is no prediction; drawn as a
    // dip in a strip along the bottom of the plot. Copies into a buffer sized at resize.
    static constexpr int healthStripHeight = 22;
    static constexpr float healthFullScaleDb = 6.0f;
    void setHealthCurve(const std::vector<float>& notchDbPerColumn, juce::Colour colour);
    void clearHealthCurve();
    int healthCurveY(int column) const noexcept; // -1 where not drawn (tests)

    // Runs the timer while the display shows; the owner also calls it from the editor's tick (a restored window
    // sends no callback). Stops when hidden, minimised or detached.
    void updateRunning();
    bool isRunning() const noexcept { return isTimerRunning(); }
    int getFrameIntervalMs() const noexcept { return getTimerInterval(); }
    // One timer tick: stops the timer if the display isn't showing, else advance(now).
    void timerTick();
    // Takes a frame if one is due at nowMs (at most maxFps a second): drains the tap, analyses, adds a row. Once the
    // tap has been silent (nothing, or nothing above silenceFloor) for longer than the visible history, so the
    // picture is blank, a frame only drains the tap: no analysis, no row, no repaint, until a sample above the floor.
    bool advance(double nowMs);
    static constexpr float silenceFloor = 3.1623e-5f; // -90 dBFS, below the analyser's -84 dB floor
    int getFramesDrawn() const noexcept { return framesDrawn; } // frames that added a row and repainted
    const juce::Image& getSpectrogram() const noexcept { return spectrogram; }
    const SonarAnalyser& getAnalyser() const noexcept { return analyser; }

    void paint(juce::Graphics&) override;
    void resized() override;
    void visibilityChanged() override { updateRunning(); }
    void parentHierarchyChanged() override { updateRunning(); }
    void lookAndFeelChanged() override { clearSpectrogram(); }

private:
    void timerCallback() override { timerTick(); }
    void drawFrame();
    void clearSpectrogram();

    UiModel& model;
    SonarAnalyser analyser;
    std::vector<float> scratch;
    std::vector<int> healthY;
    juce::Colour healthColour;
    juce::Image spectrogram;
    Overlay overlay;
    double nextFrameMs = 0.0;
    bool frameDue = true;
    int framesDrawn = 0;
    int silentRows = 0; // consecutive blank rows drawn; past the image height the picture is blank

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(SonarView)
};
} // namespace umbriel::ui
