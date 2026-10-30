// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

// Soak, lifecycle and perf harness (N30): long-running checks that the per-push gates don't run. Built into the
// UmbrielBassSoak target only (EXCLUDE_FROM_ALL); run with ./build.ps1 -Soak or the nightly workflow.

#include <cmath>
#include <cstdint>
#include <functional>
#include <vector>

#include <juce_audio_processors/juce_audio_processors.h>

// Sanitizers slow everything several-fold, so timing budgets only apply to plain Release builds (as in AlignmentTests).
#if defined(__has_feature)
    #if __has_feature(address_sanitizer) || __has_feature(realtime_sanitizer)
        #define UMBRIEL_SANITIZED_BUILD 1
    #endif
#endif
#if defined(__SANITIZE_ADDRESS__)
    #define UMBRIEL_SANITIZED_BUILD 1
#endif
#ifndef UMBRIEL_SANITIZED_BUILD
    #define UMBRIEL_SANITIZED_BUILD 0
#endif

namespace soak
{
// Deliberate faults, so each check can be shown to fail (the SelfTest category).
enum class Inject
{
    none,
    noModel,     // skip loading the capture and cab: the precondition check must fail
    glitch,          // an over-budget block every 50th block of the second half (1% of all): the glitch rate must fail
    periodicGlitch,  // one over-budget block in every 200 (0.5%, a steady dropout): the glitchy-seconds check must fail
    clusteredGlitch, // 24 over-budget blocks, every other block (~63 ms): the glitch-cluster check must fail
    allocation,  // new/delete inside the tracked audio section once: the allocation check must fail
    nan,         // a NaN in the output once: the finite-output check must fail
    leak,        // hold 64 MB more at each memory sample: the memory drift check must fail
    slowSilence  // perf only: extra work on silent blocks: the L5 (silence vs playing) check must fail
};

// Process-wide settings from the command line (see SoakTests.cpp main()).
struct Options
{
    double soakSeconds = 60.0;     // audio seconds; the nightly runs 3600
    double glitchFactor = 1.0;     // a glitch is a block slower than (64 / 48000 s) x glitchFactor
    double maxGlitchRate = 1.0e-3; // glitches / blocks allowed before the soak fails (shared CI runners preempt)
    // Steady or bunched glitches are dropouts even when the overall rate is low. A "glitchy second" is a 1 s window of
    // audio (750 blocks) holding at least one glitch; the share allowed is of all such windows (never fewer than
    // minGlitchySecondsAllowed, so a short run isn't failed by one hiccup). A cluster is the most glitches in any
    // sliding 1 s window.
    double maxGlitchySeconds = 0.10;
    int maxGlitchesPerSecond = 8;
    double memoryDriftMb = 32.0;   // soak: working-set growth allowed between the warm-up and the end
    double lifecycleDriftMb = 16.0;
    double cpuBudgetPercent = 8.0; // C1: default rig at 48 kHz / 64 samples, % of one core
    double l5Tolerance = 0.10;     // L5: CPU in silence <= CPU playing x (1 + tolerance)
    int lifecycleInstances = 1000;
    int lifecycleEditors = 500;
    double perfSeconds = 5.0;      // per measured chunk
    int perfRepeats = 6;           // chunks per condition; the best (minimum) counts
    double perfDecaySeconds = 60.0;
    juce::File outputDir;          // JSON + Markdown reports; none written when unset
};
Options& options();

// Timing verdicts need an optimised, unsanitised build; memory verdicts need a heap without ASan's quarantine.
bool timingIsMeaningful();
bool memoryIsMeaningful();
juce::String buildDescription();

// Per-run scratch folder (removed at exit) and the model store redirected into it.
const juce::File& runDirectory();
juce::File exampleModel(const juce::String& name);
juce::File writeTestIr(int numSamples);
std::vector<float> bassSignal(double sampleRate, double seconds);
void setParameter(juce::AudioProcessor& processor, const juce::String& id, float plainValue);

// Process memory, in bytes (0 when the platform doesn't say). Implemented in SoakProcessMemory.cpp.
std::uint64_t workingSetBytes();
std::uint64_t privateBytes();
inline double toMb(std::uint64_t bytes) { return (double) bytes / (1024.0 * 1024.0); }
// A rounded whole number (juce::String(double, 0) would print every digit).
inline juce::String whole(double v) { return juce::String((juce::int64) std::llround(v)); }

// Per-block processing times in a preallocated histogram (1 us bins), so recording never allocates.
class BlockTimes
{
public:
    BlockTimes() : bins(maxMicros + 1, 0) {}
    void add(double micros);
    std::int64_t count() const { return total; }
    double meanMicros() const { return total > 0 ? sumMicros / (double) total : 0.0; }
    double maxObserved() const { return maxSeen; }
    double percentile(double p) const;
    std::int64_t countAbove(double micros) const;

private:
    static constexpr int maxMicros = 100000;
    std::vector<std::int64_t> bins;
    std::int64_t total = 0;
    double sumMicros = 0.0, maxSeen = 0.0;
};

void busyWaitMicros(double micros);

constexpr std::int64_t minGlitchySecondsAllowed = 3;
// A short run shortens the event intervals so each event (swap, editor, state restore + memory sample) happens at least
// this often; the nightly's hour keeps the configured intervals.
constexpr int minEventsPerRun = 4;

struct SoakConfig
{
    double sampleRate = 48000.0;
    int blockSize = 64;
    double audioSeconds = 60.0;
    double swapEvery = 10.0, editorEvery = 30.0, stateEvery = 60.0; // audio seconds
    Inject inject = Inject::none;
    double glitchFactor = 1.0, maxGlitchRate = 1.0e-3, memoryDriftMb = 32.0;
    double maxGlitchySeconds = 0.10;
    int maxGlitchesPerSecond = 8;
    bool evaluateTiming = true, evaluateMemory = true;
    std::uint32_t seed = 20261030;
};

struct SoakReport
{
    std::int64_t blocks = 0;
    double audioSeconds = 0.0, wallSeconds = 0.0;
    std::int64_t nonFiniteSamples = 0;
    int nanTrips = 0;
    std::int64_t allocations = 0;
    std::int64_t glitches = 0, nearMisses = 0; // > budget x factor; > half the budget
    std::int64_t seconds = 0, glitchySeconds = 0; // 1 s windows of audio; those holding a glitch
    int worstSecondGlitches = 0;                  // most glitches in any sliding 1 s window
    int injectedGlitches = 0;                     // over-budget blocks a self-test injected
    double swapEvery = 0.0, editorEvery = 0.0, stateEvery = 0.0; // event intervals used (audio seconds)
    double budgetMicros = 0.0, meanMicros = 0.0, p50Micros = 0.0, p99Micros = 0.0, p999Micros = 0.0, maxMicros = 0.0;
    double meanCpuPercent = 0.0;
    int swaps = 0, editorOpens = 0, editorCloses = 0, stateRestores = 0, parameterChanges = 0;
    bool editorOnScreen = false;
    double outputRms = 0.0;
    std::vector<double> workingSetMb, privateMb;
    double memoryDriftMb = 0.0;
    bool memoryEvaluated = false, timingEvaluated = false;
    juce::String memoryVerdict; // "judged (allowed N MB)" or "not judged: <reason>", in every report
    juce::StringArray failures, notes;

    bool passed() const { return failures.isEmpty(); }
    bool failedWith(const juce::String& key) const;
    juce::var toJson() const;
    juce::String toMarkdown() const;
};

using Log = std::function<void(const juce::String&)>;
SoakReport runSoak(const SoakConfig& config, const Log& log);

void writeReport(const juce::String& baseName, const juce::var& json, const juce::String& markdown);
bool hasDisplay();
} // namespace soak
