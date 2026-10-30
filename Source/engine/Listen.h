// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <vector>

#include <juce_core/juce_core.h>

#include "../dsp/DspCore.h"

// N33W: the Listen row's helpers (15 §4.3) and the sonar tap (15 §2: the pre-compression analysis tap).
namespace engine
{
// The Listen row: momentary auditions, never saved (the processor's ListenMode, in the same order).
enum class Listen
{
    off = 0,
    soloClean = 1,
    soloAmp = 2,
    xray = 3
};

// X-ray: the summed signal band-passed +-1 octave around Split, 4th-order Butterworth high-pass at Split / 2 and
// low-pass at Split * 2 (TPT state-variable filters, so moving Split while it plays is stable). Zero latency.
// Audio thread only; prepare() doesn't allocate.
class XrayFilter
{
public:
    static constexpr double octaves = 1.0;

    void prepare(double rate) noexcept
    {
        sampleRate = rate;
        lastSplitHz = -1.0;
        reset();
    }

    void reset() noexcept
    {
        for (auto* s : { &hp1, &hp2, &lp1, &lp2 })
            s->reset();
    }

    // Once per block: the coefficients follow Split.
    void setSplitHz(double splitHz) noexcept
    {
        if (!std::isfinite(splitHz) || splitHz == lastSplitHz || sampleRate <= 0.0)
            return;
        lastSplitHz = splitHz;
        const double nyquistGuard = 0.45 * sampleRate;
        const double low = std::clamp(splitHz * std::exp2(-octaves), 10.0, nyquistGuard);
        const double high = std::clamp(splitHz * std::exp2(octaves), 10.0, nyquistGuard);
        using umbriel::dsp::SvfCoeffs;
        const double q1 = 1.0 / (2.0 * std::sin(umbriel::dsp::pi / 8.0)), q2 = 1.0 / (2.0 * std::sin(3.0 * umbriel::dsp::pi / 8.0));
        hpA = SvfCoeffs::make(low, q1, sampleRate);
        hpB = SvfCoeffs::make(low, q2, sampleRate);
        lpA = SvfCoeffs::make(high, q1, sampleRate);
        lpB = SvfCoeffs::make(high, q2, sampleRate);
    }

    float tick(float x) noexcept
    {
        double y = hp1.tick(hpA, x).high;
        y = hp2.tick(hpB, y).high;
        y = lp1.tick(lpA, y).low;
        y = lp2.tick(lpB, y).low;
        return (float) y;
    }

private:
    double sampleRate = 0.0, lastSplitHz = -1.0;
    umbriel::dsp::SvfCoeffs hpA, hpB, lpA, lpB;
    umbriel::dsp::SvfState hp1, hp2, lp1, lp2;
};

// The sonar tap: a single-producer (audio thread) / single-consumer (message thread) lock-free FIFO of engine-rate
// mono samples. The buffer is allocated at construction; push() never allocates or blocks, and what doesn't fit is
// dropped and counted (the consumer fell behind).
class SonarFifo
{
public:
    static constexpr int capacity = 16384; // 341 ms at 48 kHz (>= 250 ms)

    SonarFifo() : buffer((size_t) capacity, 0.0f) {}

    void push(const float* data, int numSamples) noexcept
    {
        int start1 = 0, size1 = 0, start2 = 0, size2 = 0;
        fifo.prepareToWrite(numSamples, start1, size1, start2, size2);
        if (size1 > 0)
            std::copy(data, data + size1, buffer.begin() + start1);
        if (size2 > 0)
            std::copy(data + size1, data + size1 + size2, buffer.begin() + start2);
        fifo.finishedWrite(size1 + size2);
        if (const int lost = numSamples - (size1 + size2); lost > 0)
            dropped.fetch_add((std::uint64_t) lost, std::memory_order_relaxed);
    }

    // Copies up to maxSamples of the oldest samples into dest; returns how many.
    int read(float* dest, int maxSamples) noexcept
    {
        if (dest == nullptr || maxSamples <= 0)
            return 0;
        int start1 = 0, size1 = 0, start2 = 0, size2 = 0;
        fifo.prepareToRead(maxSamples, start1, size1, start2, size2);
        if (size1 > 0)
            std::copy(buffer.begin() + start1, buffer.begin() + start1 + size1, dest);
        if (size2 > 0)
            std::copy(buffer.begin() + start2, buffer.begin() + start2 + size2, dest + size1);
        fifo.finishedRead(size1 + size2);
        return size1 + size2;
    }

    int getNumReady() const noexcept { return fifo.getNumReady(); }
    std::uint64_t getDroppedCount() const noexcept { return dropped.load(std::memory_order_relaxed); }

private:
    juce::AbstractFifo fifo { capacity };
    std::vector<float> buffer;
    std::atomic<std::uint64_t> dropped { 0 };
};
} // namespace engine
