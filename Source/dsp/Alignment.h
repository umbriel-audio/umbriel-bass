// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <vector>

#include "DspCore.h"

// Phase tools for band alignment (14 §3.2, 09 §2.3): fractional delay, polarity, 1st- and 2nd-order allpass.
namespace umbriel::dsp
{
// Fractional delay, 0-2 ms, by 3rd-order Lagrange interpolation over a ring buffer.
//
// Why Lagrange rather than a Thiran allpass: the alignment delay glides (auto-fit coefficient ramps,
// interpolation between grid fits while Split is dragged). Lagrange is FIR, so a moving delay has no
// recursive state to disturb and can't ring or go unstable, and integer delays are exact. Its cost is a
// small high-frequency magnitude droop at half-sample fractions (about -0.002 dB at 2 kHz and -0.2 dB at
// 8 kHz at 44.1 kHz); phase delay is accurate across Split +-1 octave, which is where alignment matters.
// Thiran keeps magnitude exactly flat but its recursion transients smear a moving delay.
// Delays of 1 sample or more use centred taps (d-1 .. d+2); below 1 sample there is no past sample to
// centre on (that would need lookahead, i.e. latency), so taps 0..3 are used instead.
class FractionalDelay
{
public:
    static constexpr double maxDelayMs = 2.0;
    static constexpr double smoothingSeconds = 0.015;

    void prepare(double sampleRateToUse, int /*maxBlockSize*/)
    {
        sampleRate = sampleRateToUse;
        maxDelaySamples = maxDelayMs * 0.001 * sampleRate;
        size_t size = 1;
        while (size < (size_t) std::ceil(maxDelaySamples) + 4)
            size <<= 1;
        buffer.assign(size, 0.0);
        mask = size - 1;
        delay.prepare(sampleRate, smoothingSeconds, 1.0e-6);
        delay.snapTo(std::clamp(requestedMs * 0.001 * sampleRate, 0.0, maxDelaySamples));
        reset();
    }

    void setDelayMs(double ms) noexcept
    {
        if (!std::isfinite(ms))
            return;
        requestedMs = ms;
        delay.setTarget(std::clamp(ms * 0.001 * sampleRate, 0.0, maxDelaySamples));
    }

    void setDelayMsImmediate(double ms) noexcept
    {
        setDelayMs(ms);
        delay.snapToTarget();
    }

    double getCurrentDelaySamples() const noexcept { return delay.getCurrent(); }
    double getMaxDelaySamples() const noexcept { return maxDelaySamples; }

    void reset() noexcept
    {
        std::fill(buffer.begin(), buffer.end(), 0.0);
        writeIndex = 0;
    }

    void process(float* io, int numSamples) noexcept
    {
        for (int i = 0; i < numSamples; ++i)
        {
            buffer[writeIndex] = io[i];
            const double d = delay.next();
            const auto whole = (size_t) d;
            const double frac = d - (double) whole;
            // Taps sit at delays base .. base+3; u is the read point relative to base.
            const size_t base = whole == 0 ? 0 : whole - 1;
            const double u = whole == 0 ? frac : frac + 1.0;
            const double c0 = -(u - 1.0) * (u - 2.0) * (u - 3.0) / 6.0;
            const double c1 = u * (u - 2.0) * (u - 3.0) / 2.0;
            const double c2 = -u * (u - 1.0) * (u - 3.0) / 2.0;
            const double c3 = u * (u - 1.0) * (u - 2.0) / 6.0;
            const size_t r = writeIndex - base;
            io[i] = (float) (c0 * buffer[r & mask] + c1 * buffer[(r - 1) & mask] + c2 * buffer[(r - 2) & mask]
                             + c3 * buffer[(r - 3) & mask]);
            writeIndex = (writeIndex + 1) & mask;
        }
    }

    int latencySamples() const noexcept { return 0; }

private:
    double sampleRate = 48000.0, maxDelaySamples = 0.0, requestedMs = 0.0;
    std::vector<double> buffer = std::vector<double>(1, 0.0);
    size_t mask = 0, writeIndex = 0;
    Smoother delay;
};

// Polarity switch. A flip ramps the gain linearly through zero over rampSeconds instead of jumping,
// so switching while playing doesn't click.
class Polarity
{
public:
    static constexpr double rampSeconds = 0.005;

    void prepare(double sampleRate, int /*maxBlockSize*/)
    {
        step = 2.0 / std::max(1.0, rampSeconds * sampleRate);
        gain = target;
    }

    void setInverted(bool shouldInvert) noexcept { target = shouldInvert ? -1.0 : 1.0; }
    void setInvertedImmediate(bool shouldInvert) noexcept
    {
        setInverted(shouldInvert);
        gain = target;
    }

    bool isInverted() const noexcept { return target < 0.0; }
    void reset() noexcept { gain = target; }

    void process(float* io, int numSamples) noexcept
    {
        for (int i = 0; i < numSamples; ++i)
        {
            if (gain != target)
                gain = target > gain ? std::min(target, gain + step) : std::max(target, gain - step);
            io[i] = (float) (gain * io[i]);
        }
    }

    int latencySamples() const noexcept { return 0; }

private:
    double gain = 1.0, target = 1.0, step = 1.0;
};

// First-order allpass, H = (1 - s)/(1 + s): phase 0 at DC, -90 deg at the corner, -180 deg at Nyquist.
// "Phase rotate" uses setPhaseAt(): it picks the corner that gives exactly -degrees at a given frequency.
// The integrator gain g is smoothed per sample in log space.
class Allpass1
{
public:
    static constexpr double smoothingSeconds = 0.015;

    void prepare(double sampleRateToUse, int /*maxBlockSize*/)
    {
        sampleRate = sampleRateToUse;
        logG.prepare(sampleRate, smoothingSeconds, 1.0e-6);
        logG.snapTo(targetLogG());
        updateCoeffs();
        reset();
    }

    void setCornerHz(double hz) noexcept
    {
        if (!std::isfinite(hz))
            return;
        byPhase = false;
        requestHz = hz;
        logG.setTarget(targetLogG());
    }

    // Phase shift of -degrees (clamped to 0.01..179.99) at hz.
    void setPhaseAt(double degrees, double hz) noexcept
    {
        if (!std::isfinite(degrees) || !std::isfinite(hz))
            return;
        byPhase = true;
        requestDegrees = std::clamp(degrees, 0.01, 179.99);
        requestHz = hz;
        logG.setTarget(targetLogG());
    }

    void snapToTarget() noexcept
    {
        logG.snapToTarget();
        updateCoeffs();
    }

    double getCornerHz() const noexcept { return std::atan(std::exp(logG.getCurrent())) * sampleRate / pi; }

    void reset() noexcept { state.reset(); }

    void process(float* io, int numSamples) noexcept
    {
        for (int i = 0; i < numSamples; ++i)
        {
            if (logG.isSmoothing())
            {
                logG.next();
                updateCoeffs();
            }
            const auto v = state.tick(gain, io[i]);
            io[i] = (float) (v.low - v.high);
        }
    }

    int latencySamples() const noexcept { return 0; }

private:
    double targetLogG() const noexcept
    {
        if (sampleRate <= 0.0)
            return 0.0;
        const double g = prewarp(requestHz, sampleRate);
        return std::log(byPhase ? g / std::tan(0.5 * requestDegrees * pi / 180.0) : g);
    }

    void updateCoeffs() noexcept
    {
        const double g = std::exp(logG.getCurrent());
        gain = g / (1.0 + g);
    }

    double sampleRate = 0.0, requestHz = 150.0, requestDegrees = 90.0, gain = 0.5;
    bool byPhase = false;
    Smoother logG;
    OnePoleState state;
};

// Second-order allpass, H = (s^2 - k s + 1)/(s^2 + k s + 1): -180 deg at the corner, k = 1/Q sets how fast
// the phase turns. Corner smoothed per sample in octaves, Q in log (N13: a Q step while playing, e.g. auto-align moving
// between two grid fits, would otherwise jump the output by 2 dk times the band state: a click).
class Allpass2
{
public:
    static constexpr double smoothingSeconds = 0.015;

    void prepare(double sampleRateToUse, int /*maxBlockSize*/)
    {
        sampleRate = sampleRateToUse;
        logCorner.prepare(sampleRate, smoothingSeconds, 1.0e-6);
        logCorner.snapToTarget();
        logQ.prepare(sampleRate, smoothingSeconds, 1.0e-6);
        logQ.snapToTarget();
        updateCoeffs();
        reset();
    }

    void setCornerHz(double hz) noexcept
    {
        if (std::isfinite(hz))
            logCorner.setTarget(std::log2(std::max(1.0, hz)));
    }

    void setQ(double newQ) noexcept
    {
        if (!std::isfinite(newQ))
            return;
        logQ.setTarget(std::log(std::max(0.05, newQ)));
        if (sampleRate <= 0.0)
            logQ.snapToTarget(); // not prepared yet: nothing to glide from
    }

    void snapToTarget() noexcept
    {
        logCorner.snapToTarget();
        logQ.snapToTarget();
        updateCoeffs();
    }

    void reset() noexcept { state.reset(); }

    void process(float* io, int numSamples) noexcept
    {
        for (int i = 0; i < numSamples; ++i)
        {
            if (logCorner.isSmoothing() || logQ.isSmoothing())
            {
                logCorner.next();
                logQ.next();
                updateCoeffs();
            }
            const double x = io[i];
            io[i] = (float) (x - 2.0 * coeffs.k * state.tick(coeffs, x).band);
        }
    }

    int latencySamples() const noexcept { return 0; }

private:
    void updateCoeffs() noexcept
    {
        if (sampleRate > 0.0)
            coeffs = SvfCoeffs::make(std::exp2(logCorner.getCurrent()), std::exp(logQ.getCurrent()), sampleRate);
    }

    double sampleRate = 0.0;
    Smoother logCorner { std::log2(150.0) }, logQ { std::log(1.0 / std::sqrt(2.0)) };
    SvfCoeffs coeffs;
    SvfState state;
};
} // namespace umbriel::dsp
