// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "DspCore.h"

// Fixed-function filters of the signal chain (09 §2.1, 14 §3.2): sub HPF, DC blocker, Grunt/Attack shelves
// and the fizz LPF. All are TPT forms (see DspCore.h); process() and setters are real-time safe.
namespace umbriel::dsp
{
// Butterworth sub high-pass, 2nd (12 dB/oct) or 4th order (24 dB/oct), at one of the Sub HPF settings.
// Setting changes apply at once (they are discrete switch positions); no smoothing is needed because the
// SVF state stays valid across a coefficient change.
class SubHpf
{
public:
    static constexpr double defaultHz = 24.0;

    void prepare(double sampleRateToUse, int /*maxBlockSize*/)
    {
        sampleRate = sampleRateToUse;
        updateCoeffs();
        reset();
    }

    // hz is meant to be one of 20 / 24 / 30 / 35 Hz; order is 2 or 4.
    void setCutoff(double hz) noexcept
    {
        if (!std::isfinite(hz))
            return;
        cutoff = hz;
        updateCoeffs();
    }

    void setOrder(int newOrder) noexcept
    {
        const int o = newOrder >= 4 ? 4 : 2;
        if (o == 4 && order != 4)
            second.reset();
        order = o;
        updateCoeffs();
    }

    double getCutoff() const noexcept { return cutoff; }
    int getOrder() const noexcept { return order; }

    void reset() noexcept
    {
        first.reset();
        second.reset();
    }

    void process(float* io, int numSamples) noexcept
    {
        for (int i = 0; i < numSamples; ++i)
        {
            double y = first.tick(c1, io[i]).high;
            if (order == 4)
                y = second.tick(c2, y).high;
            io[i] = (float) y;
        }
    }

    int latencySamples() const noexcept { return 0; }

private:
    void updateCoeffs() noexcept
    {
        if (sampleRate <= 0.0)
            return;
        const double g = prewarp(cutoff, sampleRate);
        if (order == 4)
        {
            // 4th-order Butterworth = two biquads with k = 2 sin(pi/8) and 2 sin(3 pi/8).
            c1 = SvfCoeffs::fromG(g, 2.0 * std::sin(pi / 8.0));
            c2 = SvfCoeffs::fromG(g, 2.0 * std::sin(3.0 * pi / 8.0));
        }
        else
        {
            c1 = SvfCoeffs::fromG(g, std::sqrt(2.0));
        }
    }

    double sampleRate = 0.0, cutoff = defaultHz;
    int order = 2;
    SvfCoeffs c1, c2;
    SvfState first, second;
};

// First-order DC blocker (high-pass at 5 Hz: -0.11 dB at low B, 30.9 Hz).
class DcBlocker
{
public:
    static constexpr double cutoffHz = 5.0;

    void prepare(double sampleRate, int /*maxBlockSize*/)
    {
        const double g = prewarp(cutoffHz, sampleRate);
        gain = g / (1.0 + g);
        reset();
    }

    void reset() noexcept { state.reset(); }

    void process(float* io, int numSamples) noexcept
    {
        for (int i = 0; i < numSamples; ++i)
            io[i] = (float) state.tick(gain, io[i]).high;
    }

    int latencySamples() const noexcept { return 0; }

private:
    double gain = 0.0;
    OnePoleState state;
};

// Low or high shelf (Simper's SVF shelves; Q = 1/sqrt 2, no overshoot). Gain in dB is smoothed per sample,
// so Grunt / Attack can be moved while playing. The gain at the corner frequency is half the shelf gain in dB.
// Analog prototype (s normalised to the corner): low shelf  H = (s^2 + k A s + A^2) / (s^2 + k s + 1) with the
// corner scaled by 1/sqrt A; high shelf mirrors it. A = 10^(dB/40).
class Shelf
{
public:
    enum class Type
    {
        low,
        high
    };

    static constexpr double smoothingSeconds = 0.01;

    explicit Shelf(Type typeToUse = Type::low, double cornerHz = 250.0) : type(typeToUse), corner(cornerHz) {}

    void prepare(double sampleRateToUse, int /*maxBlockSize*/)
    {
        sampleRate = sampleRateToUse;
        gainDb.prepare(sampleRate, smoothingSeconds, 1.0e-5);
        gainDb.snapToTarget();
        updateCoeffs(gainDb.getCurrent());
        reset();
    }

    void setGainDb(double db) noexcept
    {
        if (std::isfinite(db))
            gainDb.setTarget(db);
    }

    void setGainDbImmediate(double db) noexcept
    {
        if (!std::isfinite(db))
            return;
        gainDb.snapTo(db);
        updateCoeffs(db);
    }

    void setCornerHz(double hz) noexcept
    {
        if (!std::isfinite(hz))
            return;
        corner = hz;
        updateCoeffs(gainDb.getCurrent());
    }

    double getCornerHz() const noexcept { return corner; }
    Type getType() const noexcept { return type; }

    void reset() noexcept { state.reset(); }

    void process(float* io, int numSamples) noexcept
    {
        for (int i = 0; i < numSamples; ++i)
        {
            if (gainDb.isSmoothing())
                updateCoeffs(gainDb.next());
            const double x = io[i];
            const auto v = state.tick(coeffs, x);
            io[i] = (float) (m0 * x + m1 * v.band + m2 * v.low);
        }
    }

    int latencySamples() const noexcept { return 0; }

private:
    void updateCoeffs(double db) noexcept
    {
        if (sampleRate <= 0.0)
            return;
        const double a = std::pow(10.0, db / 40.0);
        const double k = std::sqrt(2.0);
        const double g = prewarp(corner, sampleRate);
        if (type == Type::low)
        {
            coeffs = SvfCoeffs::fromG(g / std::sqrt(a), k);
            m0 = 1.0;
            m1 = k * (a - 1.0);
            m2 = a * a - 1.0;
        }
        else
        {
            coeffs = SvfCoeffs::fromG(g * std::sqrt(a), k);
            m0 = a * a;
            m1 = k * (1.0 - a) * a;
            m2 = 1.0 - a * a;
        }
    }

    Type type;
    double sampleRate = 0.0, corner;
    double m0 = 1.0, m1 = 0.0, m2 = 0.0;
    Smoother gainDb;
    SvfCoeffs coeffs;
    SvfState state;
};

// Fizz low-pass: 2nd-order Butterworth (12 dB/oct), 2-20 kHz, cutoff smoothed per sample in octaves.
// The cutoff is kept below 0.49 x the sample rate (clampCutoff), which only bites below 40.8 kHz, so never at
// the supported rates. "Off" and "Auto" are the engine's decision: it bypasses this block or picks the cutoff.
class FizzLpf
{
public:
    static constexpr double minHz = 2000.0, maxHz = 20000.0, defaultHz = 5500.0;
    static constexpr double smoothingSeconds = 0.01;

    void prepare(double sampleRateToUse, int /*maxBlockSize*/)
    {
        sampleRate = sampleRateToUse;
        logCutoff.prepare(sampleRate, smoothingSeconds, 1.0e-6);
        logCutoff.snapToTarget();
        updateCoeffs(logCutoff.getCurrent());
        reset();
    }

    void setCutoff(double hz) noexcept
    {
        if (std::isfinite(hz))
            logCutoff.setTarget(std::log2(std::clamp(hz, minHz, maxHz)));
    }

    void setCutoffImmediate(double hz) noexcept
    {
        if (!std::isfinite(hz))
            return;
        logCutoff.snapTo(std::log2(std::clamp(hz, minHz, maxHz)));
        updateCoeffs(logCutoff.getCurrent());
    }

    // The cutoff actually in use (after clamping below Nyquist).
    double getEffectiveCutoff() const noexcept { return clampCutoff(std::exp2(logCutoff.getCurrent()), sampleRate); }

    void reset() noexcept { state.reset(); }

    void process(float* io, int numSamples) noexcept
    {
        for (int i = 0; i < numSamples; ++i)
        {
            if (logCutoff.isSmoothing())
                updateCoeffs(logCutoff.next());
            io[i] = (float) state.tick(coeffs, io[i]).low;
        }
    }

    int latencySamples() const noexcept { return 0; }

private:
    void updateCoeffs(double log2Hz) noexcept
    {
        if (sampleRate > 0.0)
            coeffs = SvfCoeffs::make(std::exp2(log2Hz), 1.0 / std::sqrt(2.0), sampleRate);
    }

    double sampleRate = 0.0;
    Smoother logCutoff { std::log2(defaultHz) };
    SvfCoeffs coeffs;
    SvfState state;
};
} // namespace umbriel::dsp
