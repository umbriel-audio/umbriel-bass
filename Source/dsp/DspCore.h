// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <algorithm>
#include <cmath>

// Shared kernels for the DSP block library (Source/dsp). Pure maths: no JUCE plugin types, no heap.
//
// Block contract (09 §2.1): prepare(sampleRate, maxBlockSize) may allocate and runs off the audio thread;
// process() and every setter are real-time safe (no allocation, locks, exceptions or I/O); reset() clears
// the signal state. Every setter ignores NaN and infinite values and keeps its previous setting (std::clamp
// passes NaN through, and one NaN target would wedge a smoother and poison the filter state). All smoothing is per sample, so output never depends on how the host chunks blocks.
// State is kept in double: the crossover and sub HPF corners sit far below the sample rate, where float
// state loses precision. Filters use the TPT (topology-preserving transform) state-variable form, which is
// the prewarped bilinear transform of the analog filter and stays well behaved under per-sample modulation.
namespace umbriel::dsp
{
constexpr double pi = 3.14159265358979323846;

// Signal state this small (-300 dB) is set to zero, so decaying tails never become subnormal
// whether or not the host enables flush-to-zero.
constexpr double denormalThreshold = 1.0e-15;

inline double flushDenormal(double x) noexcept
{
    return std::abs(x) < denormalThreshold ? 0.0 : x;
}

// Keeps a cutoff safely below Nyquist (tan() blows up at fs/2).
inline double clampCutoff(double hz, double sampleRate) noexcept
{
    return std::clamp(hz, 1.0, 0.49 * sampleRate);
}

// Prewarped integrator gain for the TPT forms.
inline double prewarp(double hz, double sampleRate) noexcept
{
    return std::tan(pi * clampCutoff(hz, sampleRate) / sampleRate);
}

// One-pole exponential smoother, advanced once per sample. It snaps to the target once within `epsilon`,
// so a settled smoother stops recomputing coefficients.
class Smoother
{
public:
    explicit Smoother(double initial = 0.0) noexcept : current(initial), target(initial) {}

    void prepare(double sampleRate, double timeConstantSeconds, double epsilonToUse)
    {
        coeff = timeConstantSeconds > 0.0 ? std::exp(-1.0 / (timeConstantSeconds * sampleRate)) : 0.0;
        epsilon = epsilonToUse;
        current = target;
    }

    void setTarget(double value) noexcept
    {
        if (std::isfinite(value))
            target = value;
    }

    void snapTo(double value) noexcept
    {
        if (std::isfinite(value))
            target = current = value;
    }

    void snapToTarget() noexcept { current = target; }
    bool isSmoothing() const noexcept { return current != target; }
    double getCurrent() const noexcept { return current; }
    double getTarget() const noexcept { return target; }

    double next() noexcept
    {
        if (current != target)
        {
            current = target + coeff * (current - target);
            if (std::abs(current - target) < epsilon)
                current = target;
        }
        return current;
    }

private:
    double current = 0.0, target = 0.0, coeff = 0.0, epsilon = 1.0e-6;
};

// Coefficients of the TPT state-variable filter (Zavalishin; Simper's "SvfLinearTrapOptimised2").
// k = 1/Q. Analog prototype: LP = 1/(s^2 + k s + 1), BP = s/(...), HP = s^2/(...), s normalised to g.
struct SvfCoeffs
{
    double g = 0.0, k = 1.0, a1 = 1.0, a2 = 0.0, a3 = 0.0;

    static SvfCoeffs fromG(double g, double k) noexcept
    {
        SvfCoeffs c;
        c.g = g;
        c.k = k;
        c.a1 = 1.0 / (1.0 + g * (g + k));
        c.a2 = g * c.a1;
        c.a3 = g * c.a2;
        return c;
    }

    static SvfCoeffs make(double hz, double q, double sampleRate) noexcept
    {
        return fromG(prewarp(hz, sampleRate), 1.0 / q);
    }
};

struct SvfOut
{
    double low, band, high;
};

class SvfState
{
public:
    SvfOut tick(const SvfCoeffs& c, double v0) noexcept
    {
        const double v3 = v0 - ic2;
        const double v1 = c.a1 * ic1 + c.a2 * v3;
        const double v2 = ic2 + c.a2 * ic1 + c.a3 * v3;
        ic1 = 2.0 * v1 - ic1;
        ic2 = 2.0 * v2 - ic2;
        // Flush both together: zeroing one state alone leaves the other on a pole near DC (with g ~ 1e-3 its
        // tail would hang at -280 dB for tens of seconds).
        if (std::abs(ic1) + std::abs(ic2) < denormalThreshold)
            ic1 = ic2 = 0.0;
        return { v2, v1, v0 - c.k * v1 - v2 };
    }

    void reset() noexcept { ic1 = ic2 = 0.0; }

private:
    double ic1 = 0.0, ic2 = 0.0;
};

// TPT one-pole: low = H(s) = 1/(1 + s), high = s/(1 + s), allpass = (1 - s)/(1 + s), s normalised to g.
struct OnePoleOut
{
    double low, high;
};

class OnePoleState
{
public:
    OnePoleOut tick(double gOverOnePlusG, double x) noexcept
    {
        const double v = (x - s) * gOverOnePlusG;
        const double low = v + s;
        s = flushDenormal(low + v);
        return { low, x - low };
    }

    void reset() noexcept { s = 0.0; }

private:
    double s = 0.0;
};
} // namespace umbriel::dsp
