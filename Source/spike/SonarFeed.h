// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

// UI spike (N17, never shipped): the audio thread's feed to the editor's meter and "sonar-lite" spectrogram.
// push() runs on the audio thread: a lock-free single-producer/single-consumer juce::AbstractFifo over a fixed
// buffer, so it never allocates, locks or waits. When the editor isn't draining (closed, or stalled), new samples are
// dropped and counted rather than blocking. The peak meter is a separate atomic so it survives FIFO overflow.

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>

#include <juce_core/juce_core.h>

namespace umbriel::spike
{
class SonarFeed
{
public:
    static constexpr int capacity = 1 << 14; // ~0.34 s at 48 kHz; the UI drains every ~33 ms

    // Audio thread.
    void push(const float* samples, int numSamples) noexcept
    {
        if (numSamples <= 0)
            return;

        float peak = 0.0f;
        for (int i = 0; i < numSamples; ++i)
            peak = std::max(peak, std::abs(samples[i]));
        // Keep the loudest value until the UI reads it.
        float previous = blockPeak.load(std::memory_order_relaxed);
        while (peak > previous && !blockPeak.compare_exchange_weak(previous, peak, std::memory_order_relaxed))
        {
        }

        int start1 = 0, size1 = 0, start2 = 0, size2 = 0;
        fifo.prepareToWrite(numSamples, start1, size1, start2, size2);
        std::copy(samples, samples + size1, buffer.data() + start1);
        std::copy(samples + size1, samples + size1 + size2, buffer.data() + start2);
        fifo.finishedWrite(size1 + size2);

        if (const int lost = numSamples - size1 - size2; lost > 0)
            dropped.fetch_add((std::uint64_t) lost, std::memory_order_relaxed);
    }

    // Message thread: copies up to maxSamples into dest, oldest first; returns how many.
    int pull(float* dest, int maxSamples) noexcept
    {
        int start1 = 0, size1 = 0, start2 = 0, size2 = 0;
        fifo.prepareToRead(juce::jmin(maxSamples, fifo.getNumReady()), start1, size1, start2, size2);
        std::copy(buffer.data() + start1, buffer.data() + start1 + size1, dest);
        std::copy(buffer.data() + start2, buffer.data() + start2 + size2, dest + size1);
        fifo.finishedRead(size1 + size2);
        return size1 + size2;
    }

    // Message thread: the loudest absolute sample since the last call.
    float takePeak() noexcept { return blockPeak.exchange(0.0f, std::memory_order_relaxed); }

    std::uint64_t droppedSamples() const noexcept { return dropped.load(std::memory_order_relaxed); }
    int numReady() const noexcept { return fifo.getNumReady(); }

private:
    juce::AbstractFifo fifo { capacity };
    std::array<float, (size_t) capacity> buffer {};
    std::atomic<float> blockPeak { 0.0f };
    std::atomic<std::uint64_t> dropped { 0 };
};
} // namespace umbriel::spike
