// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <algorithm>
#include <atomic>
#include <cmath>
#include <vector>

#include <juce_core/juce_core.h> // jassert only

#include "DspCore.h"

// Noise gate (15 §4.7, 13 §4.4), split in two so the engine can place the halves at different points:
//   GateDetector     runs on the pre-split, pre-compression tap. It follows the input level, decides open/closed with
//                    hysteresis and writes one gain per sample (1 = open, the Range floor = closed).
//   GateGainApplier  multiplies the post-sum signal by those gains, delayed by the latency between the two taps, so
//                    the clean sub never rings on after the amp band is gated.
//
// Detector: the envelope is the peak over the last 40..80 ms (two 40 ms segments, each longer than one period of A0,
// 27.5 Hz), so a sustained or slowly decaying low note never dips between cycles; when that peak falls the envelope
// follows it with a 20 ms decay. It opens when the envelope rises above the threshold and closes when
// it falls below threshold - hysteresis. The gain moves along a raised-cosine curve (zero slope at both ends, so no
// click): from floor to 1 in 1 ms when opening, from 1 to floor in exactly the release time when closing. A reversal
// part-way continues from the current gain.
//
// Settings are latched on a fixed 16-sample control grid counted by the detector itself, and Range is smoothed per
// sample, so output is bit-identical for any host block size. Setters ignore NaN/Inf and clamp to their range.
namespace umbriel::dsp
{
// The gains one GateDetector::process() call wrote. The applier processes at most `count` samples, so it can never
// read past what the detector wrote, whatever block size the caller passes.
struct GateGains
{
    const float* data = nullptr;
    int count = 0;
};

class GateDetector
{
public:
    static constexpr int controlInterval = 16;
    static constexpr double attackSeconds = 0.001, segmentSeconds = 0.040, decaySeconds = 0.020;
    static constexpr double rangeSmoothingSeconds = 0.020;

    static constexpr double minThresholdDb = -96.0, maxThresholdDb = 0.0, defaultThresholdDb = -60.0;
    static constexpr double minHysteresisDb = 0.0, maxHysteresisDb = 24.0, defaultHysteresisDb = 6.0;
    static constexpr double minReleaseSeconds = 0.1, maxReleaseSeconds = 4.0, defaultReleaseSeconds = 0.25;
    static constexpr double minRangeDb = -96.0, maxRangeDb = 0.0, defaultRangeDb = -80.0;

    GateDetector() = default;
    GateDetector(const GateDetector&) = delete;
    GateDetector& operator=(const GateDetector&) = delete;

    void prepare(double sampleRateToUse, int maxBlockSize)
    {
        sampleRate = sampleRateToUse;
        gains.assign((size_t) std::max(1, maxBlockSize), 1.0f);
        written = 0;
        attackStep = 1.0 / std::max(1.0, attackSeconds * sampleRate);
        segmentSamples = std::max(1, (int) std::lround(segmentSeconds * sampleRate));
        decay = std::exp(-1.0 / (decaySeconds * sampleRate));
        floorSmoother.prepare(sampleRate, rangeSmoothingSeconds, 1.0e-9);
        reset();
    }

    // Starts open, holding the threshold level for one segment, so a running signal isn't cut while the gate settles;
    // on silence it closes after the hold, decay and release.
    void reset() noexcept
    {
        latchSettings();
        floorSmoother.snapTo(floorTarget);
        envelope = openLevel;
        previousSegmentPeak = openLevel;
        segmentPeak = 0.0;
        segmentLeft = segmentSamples;
        position = 1.0;
        openState = true;
        controlCountdown = 0;
        open.store(true, std::memory_order_relaxed);
    }

    void setThresholdDb(double db) noexcept { setClamped(pendingThresholdDb, db, minThresholdDb, maxThresholdDb); }
    void setHysteresisDb(double db) noexcept { setClamped(pendingHysteresisDb, db, minHysteresisDb, maxHysteresisDb); }
    void setReleaseSeconds(double s) noexcept { setClamped(pendingReleaseSeconds, s, minReleaseSeconds, maxReleaseSeconds); }
    void setRangeDb(double db) noexcept { setClamped(pendingRangeDb, db, minRangeDb, maxRangeDb); }

    // Writes gains for the first min(numSamples, maxBlockSize) samples and returns them (also readable through
    // getGains() until the next call). The caller must chunk to maxBlockSize; a longer block is a bug, asserted.
    GateGains process(const float* input, int numSamples) noexcept
    {
        jassert(numSamples >= 0 && numSamples <= (int) gains.size());
        numSamples = std::clamp(numSamples, 0, (int) gains.size());
        written = numSamples;
        for (int i = 0; i < numSamples; ++i)
        {
            if (controlCountdown == 0)
            {
                latchSettings();
                controlCountdown = controlInterval;
            }
            --controlCountdown;

            double x = std::abs((double) input[i]);
            if (!(x <= 1.0e30)) // NaN/Inf input: don't let it into the envelope
                x = 0.0;

            segmentPeak = std::max(segmentPeak, x);
            if (--segmentLeft <= 0)
            {
                previousSegmentPeak = segmentPeak;
                segmentPeak = 0.0;
                segmentLeft = segmentSamples;
            }
            envelope = std::max(std::max(segmentPeak, previousSegmentPeak), flushDenormal(envelope * decay));

            if (!openState && envelope > openLevel)
                openState = true;
            else if (openState && envelope < closeLevel)
                openState = false;

            position = openState ? std::min(1.0, position + attackStep) : std::max(0.0, position - releaseStep);

            const double floor = floorSmoother.next();
            const double shape = position >= 1.0 ? 1.0 : (position <= 0.0 ? 0.0 : 0.5 - 0.5 * std::cos(pi * position));
            gains[(size_t) i] = (float) (floor + (1.0 - floor) * shape);
        }
        open.store(openState, std::memory_order_relaxed);
        return getGains();
    }

    GateGains getGains() const noexcept { return { gains.data(), written }; }

    // For the UI lamp; any thread. Updated at the end of each process() call.
    bool isOpen() const noexcept { return open.load(std::memory_order_relaxed); }

    double getReleaseSeconds() const noexcept { return activeReleaseSeconds; }

    int latencySamples() const noexcept { return 0; }

private:
    static void setClamped(double& target, double value, double lo, double hi) noexcept
    {
        if (std::isfinite(value))
            target = std::clamp(value, lo, hi);
    }

    void latchSettings() noexcept
    {
        openLevel = std::pow(10.0, pendingThresholdDb / 20.0);
        closeLevel = std::pow(10.0, (pendingThresholdDb - pendingHysteresisDb) / 20.0);
        activeReleaseSeconds = pendingReleaseSeconds;
        releaseStep = 1.0 / std::max(1.0, activeReleaseSeconds * sampleRate);
        floorTarget = std::pow(10.0, pendingRangeDb / 20.0);
        floorSmoother.setTarget(floorTarget);
    }

    double sampleRate = 48000.0;
    std::vector<float> gains;
    int written = 0;

    double pendingThresholdDb = defaultThresholdDb, pendingHysteresisDb = defaultHysteresisDb;
    double pendingReleaseSeconds = defaultReleaseSeconds, pendingRangeDb = defaultRangeDb;

    double openLevel = 0.0, closeLevel = 0.0, floorTarget = 0.0, activeReleaseSeconds = defaultReleaseSeconds;
    double attackStep = 1.0, releaseStep = 1.0, decay = 0.0;
    int segmentSamples = 0;
    Smoother floorSmoother;

    double envelope = 0.0, position = 1.0;
    double segmentPeak = 0.0, previousSegmentPeak = 0.0;
    int segmentLeft = 1, controlCountdown = 0;
    bool openState = true;
    std::atomic<bool> open { true };
};

// Applies the detector's gains to the post-sum signal, delayed by delaySamples (the latency between the detector tap
// and the applier tap), so the gain lines up with the audio it was computed from. Adds no latency itself.
class GateGainApplier
{
public:
    // maxDelaySamples is the largest delay setDelaySamples() will accept.
    void prepare(int maxDelaySamples)
    {
        ring.assign((size_t) std::max(0, maxDelaySamples) + 1, 1.0f);
        delay = std::min(delay, (int) ring.size() - 1);
        reset();
    }

    // Matches the detector's reset() state (open).
    void reset() noexcept
    {
        std::fill(ring.begin(), ring.end(), 1.0f);
        writePosition = 0;
    }

    // Real-time safe. Meant for latency changes (rare); a change re-reads older or newer gains, so it isn't smoothed.
    void setDelaySamples(int samples) noexcept { delay = std::clamp(samples, 0, std::max(0, (int) ring.size() - 1)); }
    int getDelaySamples() const noexcept { return delay; }

    // Gates min(numSamples, gains.count) samples of io and returns that count: it never reads past the gains the
    // detector wrote nor past io. The two counts differ only if the caller didn't chunk (a bug, asserted); the
    // samples beyond the shorter count are left as they were.
    int process(float* io, int numSamples, GateGains gains) noexcept
    {
        jassert(numSamples == gains.count);
        const int size = (int) ring.size();
        if (size == 0 || gains.data == nullptr)
            return 0;
        const int count = std::max(0, std::min(numSamples, gains.count));
        for (int i = 0; i < count; ++i)
        {
            ring[(size_t) writePosition] = gains.data[i];
            int readPosition = writePosition - delay;
            if (readPosition < 0)
                readPosition += size;
            io[i] *= ring[(size_t) readPosition];
            if (++writePosition == size)
                writePosition = 0;
        }
        return count;
    }

    int latencySamples() const noexcept { return 0; }

private:
    std::vector<float> ring;
    int writePosition = 0, delay = 0;
};
} // namespace umbriel::dsp
