// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <array>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <utility>
#include <vector>

#include <juce_core/juce_core.h>

#include "../dsp/Compressor.h"
#include "../dsp/Crossover.h"

// Calibration (15 §4.2, 13 §4.1): "play your loudest note" (~2 s) and an optional "play normally" take (~10 s),
// recorded at the engine input (after Input trim, before the calibration gain) and analysed off the audio thread.
//
// Levels are in detector units, measured by replaying the snippet through offline copies of the real detectors
// (comp::Compressor per Style, comp::LowGlue after the LR4 low-pass), so "Amount = gain reduction on the loudest note"
// holds by construction. LN starts at the detector maximum and is refined (down by at most maxRefineDb) until the
// Style at its defaults really puts refineAmountDb on the snippet: on spiky input (a pick, a beating chord) the attack
// can't reach a peak that lasts only the hold time. The snippet's mean (DC) is removed first; clipping is checked on
// the raw input. The calibration gain moves the loudest note's sample peak to referencePeakDb (-12 dBFS,
// the uncalibrated assumption), so Drive's 0 dB point and every rig mean the same on every bass.
//
// Gain order in the chain: calibration gain -> Comp (Pre) -> Drive.
namespace umbriel::analysis
{
// Index into the per-Style arrays: Smooth, Punch, Clean (the order of 15 §4.4).
inline constexpr std::array<dsp::comp::Character, 3> calibrationStyles {
    dsp::comp::Character::smooth, dsp::comp::Character::punch, dsp::comp::Character::clean
};
int styleIndex(dsp::comp::Character c) noexcept;

enum class CalibrationStatus
{
    ok,
    noSignal, // nothing above the silence floor
    tooQuiet, // a signal, but too quiet to calibrate reliably
    tooHot,   // the input clipped
    tooShort, // fewer samples than minLoudestSeconds
};

enum class TakeStatus
{
    skipped,     // no "play normally" take: typical = LN - 6 dB
    ok,
    tooFewNotes, // fewer than minNotes notes found: falls back to LN - 6 dB
    noSignal,
    tooHot,
};

const char* toString(CalibrationStatus s) noexcept;
const char* toString(TakeStatus s) noexcept;

struct CalibrationResult
{
    static constexpr double referencePeakDb = dsp::comp::Compressor::uncalibratedLoudestNoteDb; // -12 dBFS
    static constexpr double typicalBelowLoudestDb = dsp::comp::Compressor::defaultTypicalBelowLoudestDb; // -6 dB

    CalibrationStatus status = CalibrationStatus::noSignal;
    TakeStatus takeStatus = TakeStatus::skipped;

    // All in input units (before the calibration gain).
    double peakDb = -200.0;                        // sample peak of the loudest note, DC removed
    double gainDb = 0.0;                           // calibration gain: referencePeakDb - peakDb
    std::array<double, 3> loudestNoteDb {};        // LN per Style, through that Style's Comp detector
    double loudestNoteLowDb = -200.0;              // LN-low, through the Low Glue detector after the low-pass
    double lowPassHz = 0.0;                        // the LR4 low-pass corner LN-low was measured at
    std::array<double, 3> typicalDb {};            // typical (median note) level per Style
    int notesFound = 0;                            // notes in the "play normally" take
    double dcOffset = 0.0;                         // mean of the loudest-note snippet (removed before analysis)
    int clippedSamples = 0;

    bool isUsable() const noexcept { return status == CalibrationStatus::ok; }
    bool hasDcOffset() const noexcept { return std::abs(dcOffset) > 1.0e-3; }

    // After the calibration gain: what the Compressor / Low Glue get as LN, LN-low and the typical level.
    double calibratedLoudestNoteDb(dsp::comp::Character c) const noexcept { return loudestNoteDb[(size_t) styleIndex(c)] + gainDb; }
    double calibratedLoudestNoteLowDb() const noexcept { return loudestNoteLowDb + gainDb; }
    double calibratedTypicalDb(dsp::comp::Character c) const noexcept { return typicalDb[(size_t) styleIndex(c)] + gainDb; }

    // One line for the wizard, e.g. "Calibrated: loudest note -21.3 dBFS peak, gain +9.3 dB".
    juce::String statusText() const;
    juce::String takeStatusText() const;
    // Multi-line readable summary (for the log and the profile view).
    juce::String describe() const;
};

// Offline analysis. Message thread or a worker; allocates.
class CalibrationAnalyser
{
public:
    static constexpr double minLoudestSeconds = 0.5;
    static constexpr double silenceDb = -60.0;      // peak below this: no signal
    static constexpr double tooQuietDb = -40.0;     // peak below this: too quiet (would need > +28 dB of gain)
    static constexpr float clipLevel = 0.989f;      // -0.1 dBFS
    static constexpr int maxClippedSamples = 2;     // more samples at or above clipLevel: too hot
    static constexpr double maxGainDb = 36.0;
    static constexpr int minNotes = 3;
    static constexpr double noteRiseDb = 3.0, noteFallDb = 3.0; // note segmentation hysteresis
    static constexpr double noteGateBelowPeakDb = 40.0;         // notes quieter than take peak - this are ignored
    // LN-low is recomputed when the low-pass corner moves by more than this (13 §4.1).
    static constexpr double lowRecomputeOctaves = 1.0 / 3.0;
    // LN is refined so the Style at its defaults puts this Amount on the snippet, moving it down by at most maxRefineDb.
    static constexpr double refineAmountDb = 6.0, maxRefineDb = 6.0;

    struct Options
    {
        double sampleRate = 48000.0;
        double lowPassHz = dsp::LinkwitzRileyCrossover::defaultSplitHz;
        bool lowGuardOn = true;   // the Comp's Low Guard (sidechain HPF), as in its defaults
        double lowGuardHz = 80.0;
    };

    // take may be empty (the "play normally" step was skipped).
    static CalibrationResult analyse(const std::vector<float>& loudestNote, const std::vector<float>& take,
                                     const Options& options);

    // Re-measures LN-low only, for a new low-pass corner. result must come from analyse() on the same snippet.
    static void recomputeLow(CalibrationResult& result, const std::vector<float>& loudestNote, double lowPassHz,
                             double sampleRate);

    static bool needsLowRecompute(double measuredAtHz, double currentHz) noexcept;

    // Detector-level envelope (dB, one value per control interval of 16 samples) of a Comp Style. Exposed for tests.
    static std::vector<double> compEnvelope(const std::vector<float>& signal, dsp::comp::Character c,
                                            const Options& options);
};

// RT-safe recorder for the wizard. Threads:
//   audio thread   push(): copies into a lock-free FIFO while armed; when it is full the rest is dropped and counted.
//   one consumer   start(), drain(), getTake(): a message-thread timer (only one thread may call these).
//   prepare()      allocates; only while push() can't run.
// start() disarms, discards whatever is queued and re-arms, so at most one in-flight block from before start()
// can land in the new take.
class CalibrationRecorder
{
public:
    static constexpr double fifoSeconds = 0.35;

    void prepare(double sampleRate, double maxTakeSeconds);

    // Audio thread. No allocation, locks or waits.
    void push(const float* samples, int numSamples) noexcept;

    // Consumer thread.
    void start(double seconds) noexcept;
    void stop() noexcept { armed.store(false, std::memory_order_relaxed); }
    // Moves queued samples into the take; disarms once the take is full. Returns true when the take is complete.
    bool drain() noexcept;
    bool isRecording() const noexcept { return armed.load(std::memory_order_relaxed); }
    bool isComplete() const noexcept { return target > 0 && taken >= target; }
    std::vector<float> getTake() const { return { take.begin(), take.begin() + (std::ptrdiff_t) taken }; }
    double getProgress() const noexcept { return target > 0 ? (double) taken / (double) target : 0.0; }
    // N14b: the sample peak (linear) of what drain() moved since the last call, for the wizard's level meter.
    float takeDrainedPeak() noexcept { return std::exchange(drainedPeak, 0.0f); }

    std::uint64_t getDroppedSamples() const noexcept { return droppedSamples.load(std::memory_order_relaxed); }
    int getFifoCapacity() const noexcept { return fifoCapacity; }

private:
    double sampleRate = 48000.0;
    juce::AbstractFifo fifo { 1 };
    std::vector<float> fifoBuffer;
    int fifoCapacity = 0;
    std::atomic<std::uint64_t> droppedSamples { 0 };
    std::atomic<bool> armed { false };

    std::vector<float> take;
    size_t taken = 0, target = 0;
    float drainedPeak = 0.0f;
};
} // namespace umbriel::analysis
