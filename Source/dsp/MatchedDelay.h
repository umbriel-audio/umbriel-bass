// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <vector>

#include "DspCore.h"

// A delay that matches another path's delay, which can change in steps (the split's clean band follows the amp
// slot, whose capture may run its own inner resampler with a fractional delay). It reads two taps from one ring
// buffer and crossfades them with the weights the other path uses for its own crossfade, so while the amp slot fades
// from a model with delay A to one with delay B, clean@A + model A and clean@B + model B are mixed in the same
// proportions and the two bands sum without a comb at any point of the fade.
// Taps are 3rd-order Lagrange (as FractionalDelay): integer delays are exact; below 1 sample taps 0..3 are used.
namespace umbriel::dsp
{
class MatchedDelay
{
public:
    // The crossfade the delayed path follows: from `from` samples to `to` samples, raised cosine over `length`
    // samples, `position` samples in at the start of the block. Not fading: the delay is `to`.
    struct Fade
    {
        double from = 0.0, to = 0.0;
        bool fading = false;
        int position = 0, length = 1;
    };

    // Weight of the `to` tap `position` samples into a raised-cosine fade of `length` samples (the slot's law).
    static double weight(int position, int length) noexcept
    {
        return position >= length ? 1.0 : 0.5 - 0.5 * std::cos(pi * (double) position / (double) length);
    }

    void prepare(int maxDelaySamplesToUse)
    {
        maxDelay = std::max(0, maxDelaySamplesToUse);
        size_t size = 1;
        while (size < (size_t) maxDelay + 8)
            size <<= 1;
        buffer.assign(size, 0.0);
        mask = size - 1;
        reset();
    }

    void reset() noexcept
    {
        std::fill(buffer.begin(), buffer.end(), 0.0);
        writeIndex = 0;
    }

    int getMaxDelaySamples() const noexcept { return maxDelay; }

    void process(float* io, int numSamples, const Fade& fade) noexcept
    {
        const double to = clampDelay(fade.to), from = clampDelay(fade.from);
        const bool plain = !fade.fading || from == to;
        for (int i = 0; i < numSamples; ++i)
        {
            buffer[writeIndex] = io[i];
            double y = read(to);
            if (!plain)
            {
                const double w = weight(fade.position + i, fade.length);
                if (w < 1.0)
                {
                    const double old = read(from);
                    y = old + w * (y - old);
                }
            }
            io[i] = (float) y;
            writeIndex = (writeIndex + 1) & mask;
        }
    }

private:
    double clampDelay(double d) const noexcept { return std::isfinite(d) ? std::clamp(d, 0.0, (double) maxDelay) : 0.0; }

    double read(double d) const noexcept
    {
        const auto whole = (size_t) d;
        const double frac = d - (double) whole;
        if (frac == 0.0)
            return buffer[(writeIndex - whole) & mask];
        const size_t base = whole == 0 ? 0 : whole - 1;
        const double u = whole == 0 ? frac : frac + 1.0;
        const double c0 = -(u - 1.0) * (u - 2.0) * (u - 3.0) / 6.0;
        const double c1 = u * (u - 2.0) * (u - 3.0) / 2.0;
        const double c2 = -u * (u - 1.0) * (u - 3.0) / 2.0;
        const double c3 = u * (u - 1.0) * (u - 2.0) / 6.0;
        const size_t r = writeIndex - base;
        return c0 * buffer[r & mask] + c1 * buffer[(r - 1) & mask] + c2 * buffer[(r - 2) & mask]
               + c3 * buffer[(r - 3) & mask];
    }

    std::vector<double> buffer = std::vector<double>(8, 0.0);
    size_t mask = 7, writeIndex = 0;
    int maxDelay = 0;
};
} // namespace umbriel::dsp
