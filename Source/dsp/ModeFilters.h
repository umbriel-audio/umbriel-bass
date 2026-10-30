// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "Crossover.h"
#include "DspCore.h"

// Filters for the split amp's modes (N11b; 14 §2, §3.2): the crossover's matching allpass, the Blend-mode Clean LPF
// and Amp HPF, and a linear ramp for mode crossfades. process() and setters are real-time safe.
namespace umbriel::dsp
{
// The allpass a Linkwitz-Riley crossover's bands sum to at Overlap 0, at the same (smoothed) Split frequency:
//   LR4: LP2^2 + HP2^2 = (s^2 - sqrt2 s + 1) / (s^2 + sqrt2 s + 1)  (an SVF's low - k band + high, k = sqrt 2)
//   LR2: LP - HP (k = 2)            = (1 - s^2) / (1 + s)^2 = (1 - s) / (1 + s)
// Both are the same prewarped bilinear transform as the crossover's, so a signal through this allpass equals the
// crossover's band sum (to rounding) and the two can be crossfaded without the cancellation a raw signal would
// cause against the sum (-1 at Split for LR4). Both slopes always run; the caller blends them like the bands.
// The Split smoothing is the crossover's, so the allpass tracks a Split drag sample for sample.
class CrossoverAllpass
{
public:
    void prepare(double sampleRateToUse, int /*maxBlockSize*/)
    {
        sampleRate = sampleRateToUse;
        logSplit.prepare(sampleRate, LinkwitzRileyCrossover::smoothingSeconds, 1.0e-6);
        logSplit.snapToTarget();
        updateCoeffs();
        reset();
    }

    void setSplitHz(double hz) noexcept
    {
        if (std::isfinite(hz))
            logSplit.setTarget(std::log2(std::clamp(hz, LinkwitzRileyCrossover::minSplitHz,
                                                    LinkwitzRileyCrossover::maxSplitHz)));
    }

    void setSplitHzImmediate(double hz) noexcept
    {
        setSplitHz(hz);
        logSplit.snapToTarget();
        updateCoeffs();
    }

    void reset() noexcept
    {
        state2.reset();
        state4.reset();
    }

    // out2 / out4: the LR2 / LR4 allpass of in. in may alias neither.
    void process(const float* in, float* out2, float* out4, int numSamples) noexcept
    {
        for (int i = 0; i < numSamples; ++i)
        {
            if (logSplit.isSmoothing())
            {
                logSplit.next();
                updateCoeffs();
            }
            const double x = in[i];
            const auto a = state2.tick(c2, x);
            const auto b = state4.tick(c4, x);
            out2[i] = (float) (a.low - a.high);
            out4[i] = (float) (b.low - c4.k * b.band + b.high);
        }
    }

private:
    void updateCoeffs() noexcept
    {
        if (sampleRate <= 0.0)
            return;
        const double g = prewarp(std::exp2(logSplit.getCurrent()), sampleRate);
        c2 = SvfCoeffs::fromG(g, 2.0);
        c4 = SvfCoeffs::fromG(g, std::sqrt(2.0));
    }

    double sampleRate = 0.0;
    Smoother logSplit { std::log2(LinkwitzRileyCrossover::defaultSplitHz) };
    SvfCoeffs c2, c4;
    SvfState state2, state4;
};

// 2nd-order Butterworth low- or high-pass (12 dB/oct) with its cutoff smoothed per sample in octaves: the Blend-mode
// Clean LPF and Amp HPF. "Off" is the caller's: it crossfades the filter out (the filter keeps running, warm).
class ModeFilter
{
public:
    enum class Type
    {
        lowPass,
        highPass
    };

    static constexpr double smoothingSeconds = 0.015;

    explicit ModeFilter(Type typeToUse, double initialHz) noexcept : type(typeToUse), logCutoff(std::log2(initialHz)) {}

    void prepare(double sampleRateToUse, int /*maxBlockSize*/)
    {
        sampleRate = sampleRateToUse;
        logCutoff.prepare(sampleRate, smoothingSeconds, 1.0e-6);
        logCutoff.snapToTarget();
        updateCoeffs();
        reset();
    }

    void setCutoff(double hz) noexcept
    {
        if (std::isfinite(hz) && hz > 0.0)
            logCutoff.setTarget(std::log2(hz));
    }

    void setCutoffImmediate(double hz) noexcept
    {
        setCutoff(hz);
        logCutoff.snapToTarget();
        updateCoeffs();
    }

    void reset() noexcept { state.reset(); }

    // in may alias out.
    void process(const float* in, float* out, int numSamples) noexcept
    {
        for (int i = 0; i < numSamples; ++i)
        {
            if (logCutoff.isSmoothing())
            {
                logCutoff.next();
                updateCoeffs();
            }
            const auto y = state.tick(coeffs, in[i]);
            out[i] = (float) (type == Type::lowPass ? y.low : y.high);
        }
    }

private:
    void updateCoeffs() noexcept
    {
        if (sampleRate > 0.0)
            coeffs = SvfCoeffs::make(std::exp2(logCutoff.getCurrent()), 1.0 / std::sqrt(2.0), sampleRate);
    }

    Type type;
    double sampleRate = 0.0;
    Smoother logCutoff;
    SvfCoeffs coeffs;
    SvfState state;
};

// A linear ramp to a target over a number of samples chosen per change (mode crossfades are 40 ms, capture loads and
// Safe DI 20 ms). Setting the target it already has does nothing, so per-block calls don't restart a ramp, and the
// result doesn't depend on how blocks are chunked. Non-finite targets are ignored.
class LinearRamp
{
public:
    void snapTo(float value) noexcept
    {
        if (!std::isfinite(value))
            return;
        current = target = value;
        remaining = 0;
    }

    void setTarget(float value, int rampSamples) noexcept
    {
        if (!std::isfinite(value) || value == target)
            return;
        target = value;
        remaining = std::max(1, rampSamples);
        step = (target - current) / (float) remaining;
    }

    float getNextValue() noexcept
    {
        if (remaining > 0)
        {
            current = --remaining == 0 ? target : current + step;
        }
        return current;
    }

    void skip(int numSamples) noexcept
    {
        if (remaining <= 0)
            return;
        if (numSamples >= remaining)
        {
            current = target;
            remaining = 0;
        }
        else
        {
            current += step * (float) numSamples;
            remaining -= numSamples;
        }
    }

    bool isSmoothing() const noexcept { return remaining > 0; }
    float getTarget() const noexcept { return target; }
    float getCurrent() const noexcept { return current; }

private:
    float current = 0.0f, target = 0.0f, step = 0.0f;
    int remaining = 0;
};
} // namespace umbriel::dsp
