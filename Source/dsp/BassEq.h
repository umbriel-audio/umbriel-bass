// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <complex>
#include <vector>

#include "DspCore.h"

// Post-sum "preamp-style" bass EQ (15 §4.6): Bass shelf, Low-mid peak, High-mid peak, Treble shelf, On/off and a
// live response curve for the UI.
//
// Ranges (all gains -15..+15 dB, 0 dB = exactly flat):
//   Bass     low shelf, corner switchable 40 / 80 / 100 Hz (default 80), Q 1/sqrt 2 (no overshoot).
//   Low-mid  peak, 150 Hz..1 kHz (default 400 Hz), Q 0.5..4 (default 0.7).
//   High-mid peak, 500 Hz..4 kHz (default 1.5 kHz), Q 0.5..4 (default 0.7).
//   Treble   high shelf, corner 4 kHz (fixed), Q 1/sqrt 2.
// The shelf corner is the half-gain point (+7.5 dB there for +15 dB); the peak gain is exact at the centre and Q is
// the RBJ-cookbook peaking Q (boost and cut are mirror images). Every band is the RBJ analog prototype mapped through
// the prewarped bilinear transform, realised as a TPT state-variable filter (Simper's SVF bell / shelves, DspCore.h),
// which stays well behaved under modulation.
//
// Smoothing: targets move smoothers (gain in dB, frequency and Q in octaves) on a fixed 16-sample control grid that
// the block counts itself, so output is bit-identical for any host block size. At each grid point the band
// coefficients are designed (tan/pow here only); between grid points g, k and the output mix are interpolated
// linearly per sample, so a sweep never steps. Changing the Bass corner glides too.
// On/off is a 20 ms linear ramp of every band's gain towards 0 dB (where each band is exactly the identity); the
// filters keep running while off, so turning back on starts from settled state. Fully off, input passes untouched.
//
// Contract as the rest of Source/dsp: prepare() off the audio thread; process() and every setter are real-time safe
// and ignore NaN/Inf. responseCurveDb() is for the message thread (it allocates) and touches no audio-thread state.
namespace umbriel::dsp
{
class BassEq
{
public:
    enum class Band
    {
        bass,
        lowMid,
        highMid,
        treble
    };
    static constexpr int numBands = 4;

    enum class BassCorner
    {
        hz40,
        hz80,
        hz100
    };

    static constexpr double minGainDb = -15.0, maxGainDb = 15.0;
    static constexpr double lowMidMinHz = 150.0, lowMidMaxHz = 1000.0, lowMidDefaultHz = 400.0;
    static constexpr double highMidMinHz = 500.0, highMidMaxHz = 4000.0, highMidDefaultHz = 1500.0;
    static constexpr double trebleHz = 4000.0;
    static constexpr double minQ = 0.5, maxQ = 4.0, defaultQ = 0.7;
    static constexpr double shelfQ = 0.70710678118654752;
    static constexpr int controlInterval = 16;
    static constexpr double smoothingSeconds = 0.02, bypassRampSeconds = 0.02;

    static double bassCornerHz(BassCorner corner) noexcept
    {
        switch (corner)
        {
            case BassCorner::hz40: return 40.0;
            case BassCorner::hz100: return 100.0;
            case BassCorner::hz80:
            default: return 80.0;
        }
    }

    // The user-facing settings (targets). The UI builds one from its parameter values for responseCurveDb().
    struct Settings
    {
        bool enabled = true;
        BassCorner bassCorner = BassCorner::hz80;
        double bassDb = 0.0, trebleDb = 0.0;
        double lowMidDb = 0.0, lowMidHz = lowMidDefaultHz, lowMidQ = defaultQ;
        double highMidDb = 0.0, highMidHz = highMidDefaultHz, highMidQ = defaultQ;
    };

    BassEq() { pushTargets(); }

    void prepare(double sampleRateToUse, int /*maxBlockSize*/)
    {
        sampleRate = sampleRateToUse;
        const double controlRate = sampleRate / controlInterval;
        for (int b = 0; b < numBands; ++b)
        {
            gainDb[(size_t) b].prepare(controlRate, smoothingSeconds, 1.0e-5);
            logHz[(size_t) b].prepare(controlRate, smoothingSeconds, 1.0e-6);
            logQ[(size_t) b].prepare(controlRate, smoothingSeconds, 1.0e-6);
        }
        enableStep = controlInterval / (bypassRampSeconds * sampleRate);
        enableAmount = previousEnableAmount = enableTarget;
        for (int b = 0; b < numBands; ++b)
            next[(size_t) b] = design((Band) b, std::exp2(logHz[(size_t) b].getCurrent()),
                                      gainDb[(size_t) b].getCurrent() * enableAmount,
                                      std::exp2(logQ[(size_t) b].getCurrent()), sampleRate);
        current = next;
        nextSvf = svfOf(next);
        moving = false;
        phase = 0;
        reset();
    }

    void reset() noexcept
    {
        for (auto& s : state)
            s.reset();
    }

    // ---- setters (real-time safe; non-finite values are ignored) ----
    void setSettings(const Settings& s) noexcept
    {
        target = sanitise(s, target);
        pushTargets();
    }

    void setEnabled(bool shouldBeEnabled) noexcept
    {
        target.enabled = shouldBeEnabled;
        pushTargets();
    }

    void setGainDb(Band band, double db) noexcept
    {
        if (!std::isfinite(db))
            return;
        gainField(target, band) = std::clamp(db, minGainDb, maxGainDb);
        pushTargets();
    }

    void setBassCorner(BassCorner corner) noexcept
    {
        target.bassCorner = sanitiseCorner(corner);
        pushTargets();
    }

    // Low-mid / High-mid centre; ignored for the shelves.
    void setFrequencyHz(Band band, double hz) noexcept
    {
        if (!std::isfinite(hz))
            return;
        if (band == Band::lowMid)
            target.lowMidHz = std::clamp(hz, lowMidMinHz, lowMidMaxHz);
        else if (band == Band::highMid)
            target.highMidHz = std::clamp(hz, highMidMinHz, highMidMaxHz);
        pushTargets();
    }

    // Low-mid / High-mid Q; ignored for the shelves.
    void setQ(Band band, double q) noexcept
    {
        if (!std::isfinite(q))
            return;
        if (band == Band::lowMid)
            target.lowMidQ = std::clamp(q, minQ, maxQ);
        else if (band == Band::highMid)
            target.highMidQ = std::clamp(q, minQ, maxQ);
        pushTargets();
    }

    // The (sanitised) targets. Same-thread use only; the UI should keep its own copy of the parameter values.
    const Settings& getSettings() const noexcept { return target; }

    // True once fully off and the ramp has finished: process() then leaves the buffer untouched.
    bool isFullyBypassed() const noexcept { return enableAmount == 0.0 && previousEnableAmount == 0.0; }

    int latencySamples() const noexcept { return 0; }

    void process(float* io, int numSamples) noexcept
    {
        for (int i = 0; i < numSamples; ++i)
        {
            if (phase == 0)
                controlTick();
            double y = io[i];
            if (moving)
            {
                const double t = (double) (phase + 1) / controlInterval;
                for (size_t b = 0; b < (size_t) numBands; ++b)
                {
                    const auto& c0 = current[b];
                    const auto& c1 = next[b];
                    const auto svf = SvfCoeffs::fromG(c0.g + (c1.g - c0.g) * t, c0.k + (c1.k - c0.k) * t);
                    const auto v = state[b].tick(svf, y);
                    y = (c0.m0 + (c1.m0 - c0.m0) * t) * y + (c0.m1 + (c1.m1 - c0.m1) * t) * v.band
                        + (c0.m2 + (c1.m2 - c0.m2) * t) * v.low;
                }
            }
            else
            {
                for (size_t b = 0; b < (size_t) numBands; ++b)
                {
                    const auto& c = next[b];
                    const auto v = state[b].tick(nextSvf[b], y);
                    y = c.m0 * y + c.m1 * v.band + c.m2 * v.low;
                }
            }
            if (!isFullyBypassed())
                io[i] = (float) y;
            phase = (phase + 1) % controlInterval;
        }
    }

    // ---- live curve (message thread) ----
    // Combined magnitude in dB of the settled response for `settings` at each of `frequencies`. This is the exact
    // response of the digital filters process() runs (the TPT SVF is the bilinear transform of its prototype).
    static void magnitudeResponseDb(const Settings& settings, double sampleRateToUse, const double* frequencies,
                                    double* outDb, int numPoints) noexcept
    {
        const auto s = sanitise(settings, Settings {});
        std::array<BandCoeffs, numBands> c;
        for (int b = 0; b < numBands; ++b)
            c[(size_t) b] = design((Band) b, bandHz(s, (Band) b), s.enabled ? gainField(s, (Band) b) : 0.0,
                                   bandQ(s, (Band) b), sampleRateToUse);
        for (int i = 0; i < numPoints; ++i)
        {
            const double hz = std::isfinite(frequencies[i]) ? std::clamp(frequencies[i], 1.0, 0.4999 * sampleRateToUse)
                                                            : 1.0;
            const double w = std::tan(pi * hz / sampleRateToUse);
            double magnitude = 1.0;
            for (const auto& band : c)
            {
                const std::complex<double> sn(0.0, w / band.g);
                const auto h = band.m0 + (band.m1 * sn + band.m2) / (sn * sn + band.k * sn + 1.0);
                magnitude *= std::abs(h);
            }
            outDb[i] = 20.0 * std::log10(std::max(magnitude, 1.0e-30));
        }
    }

    // numPoints log-spaced frequencies from lowHz to highHz inclusive.
    static std::vector<double> curveFrequencies(int numPoints, double lowHz = 20.0, double highHz = 20000.0)
    {
        std::vector<double> f((size_t) std::max(numPoints, 0));
        for (int i = 0; i < numPoints; ++i)
        {
            const double t = numPoints > 1 ? (double) i / (numPoints - 1) : 0.0;
            f[(size_t) i] = lowHz * std::pow(highHz / lowHz, t);
        }
        return f;
    }

    static std::vector<double> responseCurveDb(const Settings& settings, double sampleRateToUse, int numPoints,
                                               double lowHz = 20.0, double highHz = 20000.0)
    {
        const auto f = curveFrequencies(numPoints, lowHz, highHz);
        std::vector<double> db(f.size());
        magnitudeResponseDb(settings, sampleRateToUse, f.data(), db.data(), (int) f.size());
        return db;
    }

private:
    // One band: SVF corner g and damping k, and the output mix y = m0 x + m1 band + m2 low.
    struct BandCoeffs
    {
        double g = 1.0, k = 1.0, m0 = 1.0, m1 = 0.0, m2 = 0.0;
    };

    static BandCoeffs design(Band band, double hz, double db, double q, double rate) noexcept
    {
        BandCoeffs c;
        const double g = prewarp(hz, rate);
        const double a = std::pow(10.0, db / 40.0);
        switch (band)
        {
            case Band::bass: // low shelf, corner moved by 1/sqrt A so the half-gain point sits at hz
                c.g = g / std::sqrt(a);
                c.k = 1.0 / shelfQ;
                c.m1 = c.k * (a - 1.0);
                c.m2 = a * a - 1.0;
                break;
            case Band::treble: // high shelf, mirrored
                c.g = g * std::sqrt(a);
                c.k = 1.0 / shelfQ;
                c.m0 = a * a;
                c.m1 = c.k * (1.0 - a) * a;
                c.m2 = 1.0 - a * a;
                break;
            case Band::lowMid:
            case Band::highMid:
            default: // bell: (s^2 + s A/Q + 1) / (s^2 + s/(A Q) + 1)
                c.g = g;
                c.k = 1.0 / (q * a);
                c.m1 = c.k * (a * a - 1.0);
                break;
        }
        return c;
    }

    static std::array<SvfCoeffs, numBands> svfOf(const std::array<BandCoeffs, numBands>& c) noexcept
    {
        std::array<SvfCoeffs, numBands> s;
        for (size_t b = 0; b < (size_t) numBands; ++b)
            s[b] = SvfCoeffs::fromG(c[b].g, c[b].k);
        return s;
    }

    void controlTick() noexcept
    {
        current = next;
        bool changed = enableAmount != enableTarget;
        for (int b = 0; b < numBands && !changed; ++b)
            changed = gainDb[(size_t) b].isSmoothing() || logHz[(size_t) b].isSmoothing() || logQ[(size_t) b].isSmoothing();
        previousEnableAmount = enableAmount;
        moving = changed;
        if (!changed)
            return;

        if (enableAmount < enableTarget)
            enableAmount = std::min(enableTarget, enableAmount + enableStep);
        else if (enableAmount > enableTarget)
            enableAmount = std::max(enableTarget, enableAmount - enableStep);
        for (int b = 0; b < numBands; ++b)
            next[(size_t) b] = design((Band) b, std::exp2(logHz[(size_t) b].next()),
                                      gainDb[(size_t) b].next() * enableAmount, std::exp2(logQ[(size_t) b].next()),
                                      sampleRate);
        nextSvf = svfOf(next);
    }

    void pushTargets() noexcept
    {
        enableTarget = target.enabled ? 1.0 : 0.0;
        for (int b = 0; b < numBands; ++b)
        {
            gainDb[(size_t) b].setTarget(gainField(target, (Band) b));
            logHz[(size_t) b].setTarget(std::log2(bandHz(target, (Band) b)));
            logQ[(size_t) b].setTarget(std::log2(bandQ(target, (Band) b)));
        }
    }

    static BassCorner sanitiseCorner(BassCorner c) noexcept
    {
        return c == BassCorner::hz40 || c == BassCorner::hz100 ? c : BassCorner::hz80;
    }

    // Clamps every field to its range; a non-finite field keeps the fallback's value.
    static Settings sanitise(const Settings& s, const Settings& fallback) noexcept
    {
        const auto pick = [](double v, double fb, double lo, double hi) { return std::clamp(std::isfinite(v) ? v : fb, lo, hi); };
        Settings r;
        r.enabled = s.enabled;
        r.bassCorner = sanitiseCorner(s.bassCorner);
        r.bassDb = pick(s.bassDb, fallback.bassDb, minGainDb, maxGainDb);
        r.trebleDb = pick(s.trebleDb, fallback.trebleDb, minGainDb, maxGainDb);
        r.lowMidDb = pick(s.lowMidDb, fallback.lowMidDb, minGainDb, maxGainDb);
        r.lowMidHz = pick(s.lowMidHz, fallback.lowMidHz, lowMidMinHz, lowMidMaxHz);
        r.lowMidQ = pick(s.lowMidQ, fallback.lowMidQ, minQ, maxQ);
        r.highMidDb = pick(s.highMidDb, fallback.highMidDb, minGainDb, maxGainDb);
        r.highMidHz = pick(s.highMidHz, fallback.highMidHz, highMidMinHz, highMidMaxHz);
        r.highMidQ = pick(s.highMidQ, fallback.highMidQ, minQ, maxQ);
        return r;
    }

    template <typename S>
    static auto gainField(S& s, Band band) noexcept -> decltype((s.bassDb))
    {
        switch (band)
        {
            case Band::bass: return s.bassDb;
            case Band::lowMid: return s.lowMidDb;
            case Band::highMid: return s.highMidDb;
            case Band::treble:
            default: return s.trebleDb;
        }
    }

    static double bandHz(const Settings& s, Band band) noexcept
    {
        switch (band)
        {
            case Band::bass: return bassCornerHz(s.bassCorner);
            case Band::lowMid: return s.lowMidHz;
            case Band::highMid: return s.highMidHz;
            case Band::treble:
            default: return trebleHz;
        }
    }

    static double bandQ(const Settings& s, Band band) noexcept
    {
        switch (band)
        {
            case Band::lowMid: return s.lowMidQ;
            case Band::highMid: return s.highMidQ;
            default: return shelfQ;
        }
    }

    double sampleRate = 48000.0;
    Settings target;
    std::array<Smoother, numBands> gainDb, logHz, logQ;
    double enableTarget = 1.0, enableAmount = 1.0, previousEnableAmount = 1.0, enableStep = 1.0;
    std::array<BandCoeffs, numBands> current {}, next {};
    std::array<SvfCoeffs, numBands> nextSvf {};
    std::array<SvfState, numBands> state {};
    bool moving = false;
    int phase = 0;
};
} // namespace umbriel::dsp
