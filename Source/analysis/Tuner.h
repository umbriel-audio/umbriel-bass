// SPDX-FileCopyrightText: 2026 TONE3000
// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: MIT AND AGPL-3.0-or-later
//
// Adapted from TONE3000's TunerDetector (plugin/include/TunerDetector.h and plugin/src/TunerDetector.cpp in
// https://github.com/tone-3000/tone3000-plugin at commit ab5e5ae4388753184687d67816815aa481f2cea9), used under the
// MIT License below. The YIN detector is theirs; Umbriel's changes: the audio thread pushes into a juce::AbstractFifo
// (overflow drops and is counted) instead of writing a shared ring, a full-rate normalised-correlation refinement of the
// period, note/cents mapping with an adjustable A4, a 25 Hz floor, and the tuner-mute flag.
//
// MIT License
//
// Copyright (c) 2026 TONE3000.
//
// Permission is hereby granted, free of charge, to any person obtaining a copy
// of this software and associated documentation files (the "Software"), to deal
// in the Software without restriction, including without limitation the rights
// to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
// copies of the Software, and to permit persons to whom the Software is
// furnished to do so, subject to the following conditions:
//
// The above copyright notice and this permission notice shall be included in all
// copies or substantial portions of the Software.
//
// THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
// IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
// FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
// AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
// LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
// OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
// SOFTWARE.

#pragma once

#include <atomic>
#include <cstdint>
#include <vector>

#include <juce_core/juce_core.h>

// Monophonic tuner (15 §4.8). Threads:
//   audio thread      pushSamples(): copies into a lock-free FIFO; when it is full the rest is dropped and counted.
//   one consumer      analyse(): drains the FIFO into its own history and runs the detector over the newest window
//                     (a worker thread or a message-thread timer at ~30 Hz; only one thread may call it).
//   any thread        reference A4, enable and the tuner-mute flag (atomics).
//   prepare()         allocates; only while neither of the others runs.
namespace umbriel::analysis
{
struct TunerReading
{
    bool hasNote = false;
    double hz = 0.0;         // detected fundamental, 0 when there is no reliable pitch
    double confidence = 0.0; // 0..1 (1 - the YIN dip)
    double levelDb = -120.0; // RMS of the analysis window
    int midiNote = -1;       // nearest equal-tempered note against the reference
    const char* noteName = ""; // "C", "C#", ... "B"
    int octave = 0;          // scientific pitch notation: A4 = 440 Hz reference, A0 = 27.5 Hz
    double cents = 0.0;      // -50..+50 from midiNote
};

class Tuner
{
public:
    static constexpr double minFrequency = 25.0;   // below A0 (27.5 Hz), drop-A on a 5-string
    static constexpr double maxFrequency = 1500.0;
    static constexpr double defaultReferenceHz = 440.0, minReferenceHz = 400.0, maxReferenceHz = 480.0;

    Tuner();

    void prepare(double sampleRate);

    // Audio thread. No allocation, locks or waits. Does nothing while disabled.
    void pushSamples(const float* samples, int numSamples) noexcept;

    // Consumer thread. Doesn't allocate.
    TunerReading analyse() noexcept;

    void setEnabled(bool shouldBeEnabled) noexcept { enabled.store(shouldBeEnabled, std::memory_order_relaxed); }
    bool isEnabled() const noexcept { return enabled.load(std::memory_order_relaxed); }

    // Ignores NaN/Inf; clamps to 400..480 Hz.
    void setReferenceHz(double hz) noexcept;
    double getReferenceHz() const noexcept { return referenceHz.load(std::memory_order_relaxed); }

    // Tuner mute (15 §5): the engine mutes its output while this is set and keeps everything else running.
    void setOutputMuted(bool shouldMute) noexcept { outputMuted.store(shouldMute, std::memory_order_relaxed); }
    bool isOutputMuted() const noexcept { return outputMuted.load(std::memory_order_relaxed); }

    // Samples the audio thread had to drop because the consumer fell behind (since prepare()).
    std::uint64_t getDroppedSamples() const noexcept { return droppedSamples.load(std::memory_order_relaxed); }
    int getFifoCapacity() const noexcept { return fifoCapacity; }

    // Nearest note, octave and cents for a frequency against an A4 reference.
    static void describeNote(TunerReading& reading, double referenceHz) noexcept;

private:
    bool detect(TunerReading& reading) noexcept;
    double refinePeriod(double coarsePeriod) noexcept;

    // From TONE3000: 2048 decimated samples per analysis at ~12 kHz, YIN threshold 0.15, -55 dBFS silence floor.
    static constexpr int windowSize = 2048;
    static constexpr int maxDecimation = 16;
    static constexpr double targetAnalysisRate = 12000.0;
    static constexpr double silenceDb = -55.0;
    static constexpr double yinThreshold = 0.15;
    static constexpr int filterWarmup = 1024; // raw samples run through the refinement low-pass before the window

    double sampleRate = 48000.0;
    int decimation = 4;

    juce::AbstractFifo fifo { 1 };
    std::vector<float> fifoBuffer;
    int fifoCapacity = 0;
    std::atomic<std::uint64_t> droppedSamples { 0 };
    std::atomic<bool> enabled { true }, outputMuted { false };
    std::atomic<double> referenceHz { defaultReferenceHz };

    // Consumer-thread state, all sized in prepare().
    std::vector<float> history; // power-of-two ring of the newest input
    int historyMask = 0, historyWrite = 0;
    std::vector<float> rawWindow, window, yin;
    std::vector<double> filtered;
};
} // namespace umbriel::analysis
