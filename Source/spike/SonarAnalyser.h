// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

// UI spike (N17): message-thread side of the sonar. Drains SonarFeed, keeps the last 2048 samples, and turns them into
// one spectrogram column of log-spaced bands (30 Hz .. 8 kHz, the bass-relevant range) plus a peak level, both in 0..1.
// Both editors call update() from their 30 fps timer, so the measured editor CPU includes the same analysis work.

#include <algorithm>
#include <array>
#include <cmath>

#include <juce_dsp/juce_dsp.h>

#include "SonarFeed.h"

namespace umbriel::spike
{
class SonarAnalyser
{
public:
    static constexpr int fftOrder = 11;
    static constexpr int fftSize = 1 << fftOrder;
    static constexpr int numBands = 64;

    explicit SonarAnalyser(double sampleRate = 48000.0) : rate(sampleRate)
    {
        for (int i = 0; i < fftSize; ++i)
            window[(size_t) i] = 0.5f - 0.5f * std::cos(juce::MathConstants<float>::twoPi * (float) i / (float) fftSize);
        for (int b = 0; b <= numBands; ++b)
            bandEdgesHz[(size_t) b] = 30.0 * std::pow(8000.0 / 30.0, (double) b / numBands);
    }

    void update(SonarFeed& feed)
    {
        std::array<float, 4096> incoming {};
        for (int got; (got = feed.pull(incoming.data(), (int) incoming.size())) > 0;)
            for (int i = 0; i < got; ++i, writePos = (writePos + 1) % fftSize)
                history[(size_t) writePos] = incoming[(size_t) i];

        for (int i = 0; i < fftSize; ++i)
            fftData[(size_t) i] = history[(size_t) ((writePos + i) % fftSize)] * window[(size_t) i];
        std::fill(fftData.begin() + fftSize, fftData.end(), 0.0f);
        fft.performFrequencyOnlyForwardTransform(fftData.data(), true);

        const double binHz = rate / fftSize;
        for (int b = 0; b < numBands; ++b)
        {
            const int lo = juce::jlimit(1, fftSize / 2 - 1, (int) (bandEdgesHz[(size_t) b] / binHz));
            const int hi = juce::jlimit(lo + 1, fftSize / 2, (int) (bandEdgesHz[(size_t) b + 1] / binHz) + 1);
            float magnitude = 0.0f;
            for (int k = lo; k < hi; ++k)
                magnitude = std::max(magnitude, fftData[(size_t) k]);
            // Hann window coherent gain is 0.5: a full-scale sine reads 0 dB.
            bands[(size_t) b] = toUnit(juce::Decibels::gainToDecibels(magnitude * 4.0f / fftSize, -120.0f));
        }

        peak = toUnit(juce::Decibels::gainToDecibels(feed.takePeak(), -120.0f));
    }

    const std::array<float, numBands>& getBands() const noexcept { return bands; }
    float getPeak() const noexcept { return peak; } // 0..1 over -60..0 dBFS

private:
    static float toUnit(float db, float floorDb = -60.0f) { return juce::jlimit(0.0f, 1.0f, (db - floorDb) / -floorDb); }

    double rate;
    juce::dsp::FFT fft { fftOrder };
    std::array<float, fftSize> window {}, history {};
    std::array<float, fftSize * 2> fftData {};
    std::array<double, numBands + 1> bandEdgesHz {};
    std::array<float, numBands> bands {};
    float peak = 0.0f;
    int writePos = 0;
};
} // namespace umbriel::spike
