// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <algorithm>
#include <atomic>
#include <cmath>

#include "DspCore.h"

// Phone preview (15 §4.9): a monitoring-only small-speaker simulation, plus the "audible on phone" estimate. A pure
// DSP block, mono (the engine feeds it the mono fold-down), in place, zero added latency. The engine (N33W) runs it on
// the output after everything, behind a runtime toggle that is never saved (a plugin can't tell monitoring from a
// render, so while the toggle is on it affects the output, whatever the host does with it).
//
// Speaker model: 4th-order Butterworth high-pass at 350 Hz (24 dB/oct: the small driver plus the phone's own bass
// protection; a 41 Hz fundamental comes out 74 dB down), the driver's resonance as a +5 dB bell at 900 Hz (Q 1.4),
// and a 2nd-order Butterworth top roll-off at 9 kHz. Starting values, to be checked by ear against a phone.
//
// Audible on phone: the power that survives the preview re the power that went in, each averaged by a one-pole with
// a 300 ms time constant, in dB (0 dB = everything survives). A bare low-E sine reads -74 dB; with Translate at 50 %
// added it reads -42 dB. Below -90 dBFS input (nothing playing) it reads minAudibilityDb. toMeter() maps -60..0 dB
// to 0-1 for a UI. getAudibilityDb() is a relaxed atomic published at the end of each process() call, so an editor
// may poll it from any thread.
//
// Threading: prepare() doesn't allocate but resets; call it while nothing is processing. process() and reset() are
// real-time safe and belong to the audio thread.
namespace umbriel::dsp::translate
{
class PhonePreview
{
public:
    static constexpr double highPassHz = 350.0;
    static constexpr double resonanceHz = 900.0, resonanceDb = 5.0, resonanceQ = 1.4;
    static constexpr double topRollOffHz = 9000.0;
    static constexpr double averagingSeconds = 0.3;
    static constexpr double minAudibilityDb = -80.0, meterFloorDb = -60.0;
    static constexpr double silencePower = 1.0e-9; // -90 dBFS

    static double toMeter(double audibilityDb) noexcept
    {
        return std::clamp(1.0 - audibilityDb / meterFloorDb, 0.0, 1.0);
    }

    void prepare(double sampleRate, int /*maxBlockSize*/)
    {
        const double g = prewarp(highPassHz, sampleRate);
        hp1 = SvfCoeffs::fromG(g, 2.0 * std::sin(pi / 8.0));
        hp2 = SvfCoeffs::fromG(g, 2.0 * std::sin(3.0 * pi / 8.0));
        const double a = std::pow(10.0, resonanceDb / 40.0);
        bell = SvfCoeffs::fromG(prewarp(resonanceHz, sampleRate), 1.0 / (resonanceQ * a));
        bellBandGain = bell.k * (a * a - 1.0);
        top = SvfCoeffs::make(topRollOffHz, 1.0 / std::sqrt(2.0), sampleRate);
        powerCoeff = std::exp(-1.0 / (averagingSeconds * sampleRate));
        reset();
    }

    void reset() noexcept
    {
        s1.reset();
        s2.reset();
        sBell.reset();
        sTop.reset();
        powerIn = powerOut = 0.0;
        audibilityDb.store((float) minAudibilityDb, std::memory_order_relaxed);
    }

    void process(float* io, int numSamples) noexcept
    {
        for (int i = 0; i < numSamples; ++i)
        {
            const double x = io[i];
            if (!std::isfinite(x))
            {
                s1.reset();
                s2.reset();
                sBell.reset();
                sTop.reset();
                io[i] = 0.0f;
                continue;
            }
            double y = s1.tick(hp1, x).high;
            y = s2.tick(hp2, y).high;
            y += bellBandGain * sBell.tick(bell, y).band;
            y = sTop.tick(top, y).low;
            powerIn = flushDenormal(x * x + powerCoeff * (powerIn - x * x));
            powerOut = flushDenormal(y * y + powerCoeff * (powerOut - y * y));
            io[i] = (float) y;
        }
        audibilityDb.store((float) currentAudibilityDb(), std::memory_order_relaxed);
    }

    // dB of preview output power re input power; any thread.
    double getAudibilityDb() const noexcept { return audibilityDb.load(std::memory_order_relaxed); }

    int latencySamples() const noexcept { return 0; }

private:
    double currentAudibilityDb() const noexcept
    {
        if (!(powerIn > silencePower))
            return minAudibilityDb;
        return std::clamp(10.0 * std::log10(std::max(powerOut, 1.0e-30) / powerIn), minAudibilityDb, 12.0);
    }

    SvfCoeffs hp1, hp2, bell, top;
    double bellBandGain = 0.0, powerCoeff = 0.0, powerIn = 0.0, powerOut = 0.0;
    SvfState s1, s2, sBell, sTop;
    std::atomic<float> audibilityDb { (float) minAudibilityDb };
};
} // namespace umbriel::dsp::translate
