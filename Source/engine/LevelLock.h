// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <atomic>
#include <condition_variable>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <thread>
#include <vector>

#include "../NamModel.h"
#include "SplitPath.h"

// Level lock (15 §3; 14 §2): per-mode makeup gains so that every mode, and every Blend setting, plays at the loudness
// of Split at Blend 50 %. Computed off the audio thread by rendering a built-in, deterministic synthetic bass phrase
// through the split path, a shadow instance of the capture (never the playing one) and the cab (its impulse response,
// at its placement), then handed to the engine (Engine::setLevelLockGains()), whose mode weights ramp to them. Not
// real-time: everything here allocates.
namespace engine::levellock
{
// The phrase: E1, A1, D2, G2 (a G2 first, to warm up the capture and Low Glue; not measured), 0.6 s each, saw-like
// (band-limited harmonics up to 6 kHz, 1/n) with a 5 ms attack and a 0.5 s decay, through a 2 kHz one-pole low-pass,
// peaking at -12 dBFS (before the input gain), at the engine rate.
std::vector<float> phrase(double sampleRate);
inline constexpr double noteSeconds = 0.6;
inline constexpr int warmupNotes = 1;

// Bass-weighted loudness: RMS in dB of the signal band-limited to 30 Hz-5 kHz (2nd-order Butterworth high- and low-pass),
// so the low end counts fully (unlike K-weighting) and fizz above 5 kHz doesn't.
double loudnessDb(const std::vector<float>& signal, double sampleRate, size_t from);

// What the gains depend on besides the capture (the processor recomputes when any of it changes).
struct Inputs
{
    SplitParameters split;
    float inputGain = 1.0f;   // linear: the phrase plays at the level the capture sees
    float captureGain = 1.0f; // the capture's normalisation gain as the slot applies it (1 with Normalize off)
    bool cabInPath = false;   // an enabled cab is loaded (Fizz Auto follows it)
    // A shadow instance of that cab (prepared at the render rate and block; only the render uses it), or null to
    // leave the cab out. It is rendered as its impulse response, at its placement (split.cabWholeRig): on the DI and
    // the amp band (High band) or on the sum (Whole rig), as the engine places it.
    std::shared_ptr<NamModel> cab;
    // N13: the fitted phase corrections, so each mode renders with the correction it plays with (split.align carries
    // the manual Phase controls).
    autoalign::Table alignment;

    // Whether two sets of inputs give the same gains (Mode, Blend and Level lock itself don't change the table).
    bool sameTableAs(const Inputs& other) const noexcept;
};

// The cab's impulse response at the engine rate (a -12 dBFS impulse, scaled back; it ends where the response has
// decayed to nothing, at most maxCabResponseSeconds), or nothing if `cancel` was raised. Resets the cab's state.
std::optional<std::vector<float>> cabResponse(NamModel& cab, double sampleRate, int maxBlockSize,
                                              const std::atomic<bool>* cancel = nullptr);
inline constexpr double maxCabResponseSeconds = 0.75;

// Renders the phrase through each mode's configuration of a fresh SplitPath around `capture` (prepared at
// sampleRate, used only here; it is re-prepared, which resets it), and through the cab when inputs.cab is set
// (`cabImpulse`: its cabResponse() if already known, else it is measured here), and returns the gains, or nothing if
// `cancel` was raised. A mode whose rendering is silent or non-finite keeps gain 1. Gains are limited to +/-24 dB.
std::optional<LevelLockGains> compute(NamModel& capture, const Inputs& inputs, double sampleRate, int maxBlockSize,
                                      const std::atomic<bool>* cancel = nullptr,
                                      const std::vector<float>* cabImpulse = nullptr);

// Runs compute() on its own thread, newest request wins: a request made while one renders cancels it. Results go to
// `deliver` on the worker thread with the request's generation; the owner ignores stale generations.
class Worker
{
public:
    using Deliver = std::function<void(const LevelLockGains&, int generation)>;

    explicit Worker(Deliver deliverToUse);
    ~Worker();
    Worker(const Worker&) = delete;
    Worker& operator=(const Worker&) = delete;

    void request(std::shared_ptr<NamModel> shadow, const Inputs& inputs, double sampleRate, int maxBlockSize,
                 int generation);
    // Drops the pending request and cancels the running one (returns at once).
    void cancel();
    // Blocks until nothing is pending or running, or the timeout passes; true if idle.
    bool waitUntilIdle(int timeoutMs);
    bool isBusy();

private:
    struct Job
    {
        std::shared_ptr<NamModel> shadow;
        Inputs inputs;
        double sampleRate = 48000.0;
        int maxBlockSize = 512;
        int generation = 0;
    };

    void run();

    Deliver deliver;
    std::mutex mutex;
    std::condition_variable wake, idle;
    std::optional<Job> pending;
    bool running = false, quit = false;
    std::atomic<bool> cancelRunning { false };
    std::thread thread;
};
} // namespace engine::levellock
