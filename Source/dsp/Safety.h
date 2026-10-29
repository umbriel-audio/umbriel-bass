// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <atomic>

#include "DspCore.h"

// Output safety stage (09 §2.1, 15 §4.10): zero-latency limiter at -1 dBFS, then the NaN/Inf guard.
namespace umbriel::dsp
{
// Zero-latency peak limiter with a soft knee. The envelope has instant attack (it is never below |x|) and an
// exponential release; the static curve is linear up to ceiling - knee, bends smoothly over 2 x knee and is flat
// at the ceiling above that (ratio infinity). Because |x| <= envelope and curve(envelope) <= ceiling, the output
// can't exceed the ceiling; a final clamp guards against rounding. Below the knee the gain is exactly 1, so
// signals under -3 dBFS pass bit-identical. With no lookahead the first sample of a sudden over is shaped by
// the knee (a soft clip), and the release then rides the gain instead of clipping each cycle.
class OutputLimiter
{
public:
    static constexpr double ceilingDb = -1.0, kneeDb = 2.0, releaseSeconds = 0.08;

    void prepare(double sampleRate, int /*maxBlockSize*/)
    {
        release = std::exp(-1.0 / (releaseSeconds * sampleRate));
        reset();
    }

    void reset() noexcept
    {
        envelope = 0.0;
        lastBlockReductionDb = 0.0f;
    }

    static double ceilingGain() noexcept { return std::pow(10.0, ceilingDb / 20.0); }

    void process(float* io, int numSamples) noexcept
    {
        const double ceiling = ceilingLinear;
        double maxReduction = 0.0;
        for (int i = 0; i < numSamples; ++i)
        {
            const double x = io[i];
            envelope = std::max(std::abs(x), flushDenormal(envelope * release));
            if (!(envelope <= 1.0e30)) // NaN or Inf: let it through for the NaN guard; don't keep it
            {
                envelope = 0.0;
                continue;
            }
            if (envelope <= kneeStartLinear)
                continue;

            const double inDb = 20.0 * std::log10(envelope);
            const double over = inDb - (ceilingDb - kneeDb);
            const double outDb = over >= 2.0 * kneeDb ? ceilingDb : inDb - over * over / (4.0 * kneeDb);
            const double reductionDb = inDb - outDb;
            maxReduction = std::max(maxReduction, reductionDb);
            io[i] = (float) std::clamp(x * std::pow(10.0, -reductionDb / 20.0), -ceiling, ceiling);
        }
        lastBlockReductionDb = (float) maxReduction;
    }

    // Largest gain reduction in the last processed block, for the limiter indicator.
    float getLastBlockReductionDb() const noexcept { return lastBlockReductionDb; }

    int latencySamples() const noexcept { return 0; }

private:
    // The float ceiling, rounded down so the float output never exceeds -1 dBFS.
    static inline const double ceilingLinear = (double) std::nextafter((float) ceilingGain(), 0.0f);
    static inline const double kneeStartLinear = std::pow(10.0, (ceilingDb - kneeDb) / 20.0);
    double release = 0.0, envelope = 0.0;
    float lastBlockReductionDb = 0.0f;
};

// NaN/Inf guard: if a block holds any non-finite sample (or a runaway one beyond +-runawayLimit), it mutes the
// whole block, resets the blocks it is given (so a poisoned filter state can't keep producing NaN), raises a
// flag for the UI, holds the mute for holdSeconds and then fades back in over fadeSeconds.
class NanGuard
{
public:
    static constexpr double holdSeconds = 0.05, fadeSeconds = 0.01;
    static constexpr float runawayLimit = 1.0e4f; // +80 dBFS: no legitimate signal gets here

    // What the guard lets through: finite and within the runaway limit.
    static bool isSane(float x) noexcept { return std::abs(x) <= runawayLimit; } // false for NaN too

    void prepare(double sampleRate, int /*maxBlockSize*/)
    {
        holdSamples = std::max(1, (int) std::lround(holdSeconds * sampleRate));
        fadeStep = 1.0 / std::max(1.0, fadeSeconds * sampleRate);
        reset();
    }

    void reset() noexcept
    {
        holdRemaining = 0;
        gain = 1.0;
    }

    // Returns true if this block tripped the guard. blocksToReset are reset in order on a trip.
    template <typename... Blocks>
    bool process(float* io, int numSamples, Blocks&... blocksToReset) noexcept
    {
        bool bad = false;
        for (int i = 0; i < numSamples; ++i)
            bad |= !isSane(io[i]);

        if (bad)
        {
            std::fill(io, io + numSamples, 0.0f);
            (blocksToReset.reset(), ...);
            holdRemaining = holdSamples;
            gain = 0.0;
            tripCount.fetch_add(1, std::memory_order_relaxed);
            tripped.store(true, std::memory_order_release);
            return true;
        }

        for (int i = 0; i < numSamples && gain < 1.0; ++i)
        {
            if (holdRemaining > 0)
                --holdRemaining;
            else
                gain = std::min(1.0, gain + fadeStep);
            io[i] = (float) (gain * io[i]);
        }
        return false;
    }

    // For the UI: true once after any trip since the last call.
    bool consumeTripped() noexcept { return tripped.exchange(false, std::memory_order_acq_rel); }
    int getTripCount() const noexcept { return tripCount.load(std::memory_order_relaxed); }
    bool isMuted() const noexcept { return gain < 1.0; }

    int latencySamples() const noexcept { return 0; }

private:
    int holdSamples = 1, holdRemaining = 0;
    double gain = 1.0, fadeStep = 1.0;
    std::atomic<bool> tripped { false };
    std::atomic<int> tripCount { 0 };
};
} // namespace umbriel::dsp
