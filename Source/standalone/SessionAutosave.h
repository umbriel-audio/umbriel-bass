// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <cstdint>
#include <functional>
#include <optional>

#include <juce_core/juce_core.h>

// Standalone autosave and crash recovery (market G1: "autosave and crash recovery of the session").
//
// Everything lives in one folder, <user app data>/Umbriel Audio/Umbriel Bass/standalone/ by default (injectable, so
// tests use a temp folder):
//   autosave.umbriel       newest autosave        autosave.prev.umbriel  the last good copy before it
//   autosave.tmp           a write in progress    running.marker         exists while the app runs
// Each autosave wraps the processor's state blob in a small header (magic, sequence number, time, size, FNV-1a hash),
// so a truncated or damaged file is detected before the processor ever sees it. Writes go to the temp file and are
// then moved over the newest one, after copying a valid newest to the previous copy: a failed write never touches the
// files already there. Message thread only; nothing here runs on the audio thread.
namespace umbriel::standalone
{
struct Autosave
{
    juce::MemoryBlock state;  // the processor's getStateInformation blob
    std::uint64_t sequence = 0; // orders autosaves; never the clock, which can jump
    juce::Time savedAt;       // shown to the player
    juce::File file;
};

// Why the app is (or isn't) restoring an autosave at launch.
struct RecoveryPlan
{
    enum class Action
    {
        none,           // clean exit last time (or first launch): JUCE restores the session saved at quit
        restore,        // unclean exit: restore autosave (newest valid copy)
        defaults,       // unclean exit, but no autosave is usable: start from default settings
        crashLoopGuard, // the previous launch crashed right after recovering: start from defaults, don't retry
    };

    Action action = Action::none;
    std::optional<Autosave> autosave;
    bool usedPreviousCopy = false; // the newest autosave was unusable, so this is the copy before it

    // The dismissible notice to show, or empty for none.
    juce::String notice() const;
};

class SessionAutosave
{
public:
    enum class TickResult
    {
        unchanged, // state equals the last autosave: nothing written
        deferred,  // changed, but the minimum interval since the last write hasn't passed yet
        written,
        failed,    // the write failed; the existing files are untouched and it retries after the interval
    };

    // Simulated failures for tests: the temp write, or the final move over the newest autosave.
    enum class FailAt
    {
        nothing,
        tempWrite,
        replace,
    };

    using Validator = std::function<bool(const juce::MemoryBlock&)>;

    static constexpr int defaultMinIntervalMs = 3000;
    static constexpr int stableAfterMs = 30000; // a recovered session that runs this long isn't a crash loop

    // validator: whether a payload is a state blob the processor accepts (it already passed the header checks).
    explicit SessionAutosave(juce::File rootDirectory, Validator validator = {},
                             int minIntervalMs = defaultMinIntervalMs);

    static juce::File defaultDirectory();
    const juce::File& getDirectory() const noexcept { return root; }
    juce::File newestFile() const { return root.getChildFile("autosave.umbriel"); }
    juce::File previousFile() const { return root.getChildFile("autosave.prev.umbriel"); }
    juce::File tempFile() const { return root.getChildFile("autosave.tmp"); }
    juce::File markerFile() const { return root.getChildFile("running.marker"); }

    // ---- Session lifetime ----
    // Call once at launch, before restoring anything: works out whether the last run exited cleanly, creates the
    // running marker and returns what to restore. Seeds the change detection with the newest valid autosave.
    RecoveryPlan beginSession();
    // A recovered session has run long enough (stableAfterMs) that it isn't crashing on its state.
    void markSessionStable();
    // Start of a clean exit: writes the final state if it changed (ignoring the interval). The marker stays, so a
    // crash or hang in the rest of the teardown (audio driver close, settings save) still recovers this state. A
    // session that got this far isn't crash-looping on its state, so a "recovering" marker becomes "running".
    TickResult flushFinalState(const juce::MemoryBlock& finalState, juce::int64 nowMs);
    // The very last step of a clean exit, once everything else is torn down and saved: removes the marker.
    void markCleanExit();

    // ---- Autosave ----
    // Call periodically (e.g. every second) with the current state; writes when it changed and at most every
    // minIntervalMs.
    TickResult tick(const juce::MemoryBlock& state, juce::int64 nowMs);
    // The newest autosave that passes the header checks and the validator, falling back to the previous copy.
    std::optional<Autosave> newestValid(bool* usedPrevious = nullptr) const;
    // Reads and checks one file; empty if it's missing, damaged or rejected by the validator.
    std::optional<Autosave> read(const juce::File& file) const;

    void simulateFailureForTesting(FailAt where) { failAt = where; }

    static std::uint64_t hash(const void* data, size_t size) noexcept;

private:
    bool write(const juce::MemoryBlock& state);
    bool writeMarker(const juce::String& status);

    juce::File root;
    Validator validator;
    int minIntervalMs;
    FailAt failAt = FailAt::nothing;

    std::optional<std::uint64_t> lastWrittenHash;
    std::uint64_t lastSequence = 0;
    std::optional<juce::int64> lastAttemptMs;
};

// The clean-exit order the app follows: flush the final state, run the teardown, and remove the marker only after
// it. The teardown closes the audio device and saves the session JUCE restores after a clean exit; it returns
// whether that save succeeded. A crash or hang before the end, or a failed save, leaves the marker, so the next
// launch recovers the flushed autosave instead of an older saved session.
void shutDownCleanly(SessionAutosave& autosave, const juce::MemoryBlock& finalState, juce::int64 nowMs,
                     const std::function<bool()>& teardown);
} // namespace umbriel::standalone
