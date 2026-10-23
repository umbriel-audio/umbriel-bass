// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "DspCore.h"

// Linkwitz-Riley crossover for the Split (14 §3.2): LR2 (12 dB/oct) or LR4 (24 dB/oct), TPT SVF form,
// Split frequency and Overlap smoothed per sample so drags and automation don't click or zipper.
//
// Overlap (octaves, -1..+1) moves the two corners symmetrically around Split: the low band's low-pass sits at
// split * 2^(+overlap/2) and the high band's high-pass at split * 2^(-overlap/2). Positive overlap spreads them
// apart so the bands overlap; negative leaves a gap. At Overlap = 0 the bands sum to an allpass (flat magnitude):
//   LR4: low = LP2^2, high = HP2^2 (Butterworth, k = sqrt 2), low + high = (s^2 - sqrt2 s + 1)/(s^2 + sqrt2 s + 1).
//   LR2: low = LP (k = 2, i.e. two cascaded 1st-order poles), high = -HP. The sign flip is needed: without it
//        the bands sum to (1 + s^2)/(1 + s)^2, a notch at Split. So the LR2 high band is polarity-inverted.
// Changing slope resets the band filters, which can click: the engine should fade around a slope change.
namespace umbriel::dsp
{
class LinkwitzRileyCrossover
{
public:
    enum class Slope
    {
        lr2,
        lr4
    };

    static constexpr double minSplitHz = 50.0, maxSplitHz = 1000.0, defaultSplitHz = 150.0;
    static constexpr double maxOverlapOct = 1.0;
    // Time constant of the per-sample smoothing of Split (in octaves) and Overlap.
    static constexpr double smoothingSeconds = 0.015;

    void prepare(double sampleRateToUse, int /*maxBlockSize*/)
    {
        sampleRate = sampleRateToUse;
        logSplit.prepare(sampleRate, smoothingSeconds, 1.0e-6);
        overlap.prepare(sampleRate, smoothingSeconds, 1.0e-6);
        logSplit.snapToTarget();
        overlap.snapToTarget();
        updateCoeffs();
        reset();
    }

    void setSplitHz(double hz) noexcept
    {
        if (std::isfinite(hz))
            logSplit.setTarget(std::log2(std::clamp(hz, minSplitHz, maxSplitHz)));
    }

    void setOverlapOct(double octaves) noexcept
    {
        if (std::isfinite(octaves))
            overlap.setTarget(std::clamp(octaves, -maxOverlapOct, maxOverlapOct));
    }

    // Jumps without smoothing (state restore, first setup).
    void setSplitHzImmediate(double hz) noexcept
    {
        setSplitHz(hz);
        logSplit.snapToTarget();
        updateCoeffs();
    }

    void setOverlapOctImmediate(double octaves) noexcept
    {
        setOverlapOct(octaves);
        overlap.snapToTarget();
        updateCoeffs();
    }

    void setSlope(Slope newSlope) noexcept
    {
        if (newSlope == slope)
            return;
        slope = newSlope;
        updateCoeffs();
        reset();
    }

    Slope getSlope() const noexcept { return slope; }
    double getCurrentSplitHz() const noexcept { return std::exp2(logSplit.getCurrent()); }
    double getCurrentOverlapOct() const noexcept { return overlap.getCurrent(); }
    double getLowCornerHz() const noexcept { return std::exp2(logSplit.getCurrent() + 0.5 * overlap.getCurrent()); }
    double getHighCornerHz() const noexcept { return std::exp2(logSplit.getCurrent() - 0.5 * overlap.getCurrent()); }

    void reset() noexcept
    {
        lowA.reset();
        lowB.reset();
        highA.reset();
        highB.reset();
    }

    // in may alias low or high.
    void process(const float* in, float* low, float* high, int numSamples) noexcept
    {
        for (int i = 0; i < numSamples; ++i)
        {
            if (logSplit.isSmoothing() || overlap.isSmoothing())
            {
                logSplit.next();
                overlap.next();
                updateCoeffs();
            }

            const double x = in[i];
            double lo, hi;
            if (slope == Slope::lr4)
            {
                lo = lowB.tick(lowCoeffs, lowA.tick(lowCoeffs, x).low).low;
                hi = highB.tick(highCoeffs, highA.tick(highCoeffs, x).high).high;
            }
            else
            {
                lo = lowA.tick(lowCoeffs, x).low;
                hi = -highA.tick(highCoeffs, x).high;
            }
            low[i] = (float) lo;
            high[i] = (float) hi;
        }
    }

    int latencySamples() const noexcept { return 0; }

private:
    void updateCoeffs() noexcept
    {
        if (sampleRate <= 0.0)
            return;
        const double k = slope == Slope::lr4 ? std::sqrt(2.0) : 2.0;
        lowCoeffs = SvfCoeffs::fromG(prewarp(getLowCornerHz(), sampleRate), k);
        highCoeffs = SvfCoeffs::fromG(prewarp(getHighCornerHz(), sampleRate), k);
    }

    double sampleRate = 0.0;
    Slope slope = Slope::lr4;
    Smoother logSplit { std::log2(defaultSplitHz) };
    Smoother overlap;
    SvfCoeffs lowCoeffs, highCoeffs;
    SvfState lowA, lowB, highA, highB;
};
} // namespace umbriel::dsp
