// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

// The Calibrate dialog's logic (15 §4.2), with no UI so the tests drive it headlessly: bass type (passive/active)
// -> a short count-in -> "play your loudest note" (~2 s, level meter and countdown) -> analysis off the message thread
// -> optional "play normally" (~10 s, skippable) -> result (or a readable error with retry) -> name and save, which
// selects the new profile. Under 60 s end to end with the default timing. Message thread only; tick() at ~30 Hz.

#include <functional>
#include <future>
#include <vector>

#include "UiModel.h"

namespace umbriel::ui
{
// At namespace scope (not nested in CalibrationFlow) so `Timing timing = {}` default arguments compile under clang.
struct CalibrationTiming
{
    double countInSeconds = 3.0;
    double loudestSeconds = 2.0;
    double takeSeconds = 10.0;
    double slackSeconds = 3.0; // a recording that hasn't finished this long after it should have: no audio
};

class CalibrationFlow
{
public:
    enum class State
    {
        idle,             // choose passive/active, then begin()
        countIn,          // "get ready": countInSeconds before the loudest note is recorded
        recordingLoudest, // "play your loudest note"
        analysingLoudest, // checking the loudest note (too quiet / too hot / no signal end here)
        takePrompt,       // the loudest note is good: record "play normally" or skip
        recordingTake,    // "play normally"
        analysing,        // the full analysis with the take
        result,           // a usable calibration: name it and save
        error,            // a readable reason, with retry
        saved,            // saved to the store and selected
    };
    static const char* toString(State s) noexcept;

    using Timing = CalibrationTiming;
    using Clock = std::function<double()>; // seconds; defaults to the high-resolution millisecond counter

    explicit CalibrationFlow(UiModel& model, Timing timing = {}, Clock clock = {});
    ~CalibrationFlow();
    CalibrationFlow(const CalibrationFlow&) = delete;
    CalibrationFlow& operator=(const CalibrationFlow&) = delete;

    void begin(umbriel::state::Pickups pickups); // idle, result or error -> count-in
    void recordTake();                           // takePrompt -> recordingTake
    void skipTake();                             // takePrompt (or recordingTake) -> result, typical = LN - 6 dB
    void retry();                                // error or result -> count-in, same pickups
    // result -> saved (and selected). On failure stays in result and getStatusText() says why; returns false.
    bool save(const juce::String& name);
    void cancel(); // any -> idle; stops the recorder
    void tick();

    State getState() const noexcept { return state; }
    umbriel::state::Pickups getPickups() const noexcept { return pickups; }
    juce::String getPrompt() const;     // what the player should do now
    juce::String getStatusText() const; // the result, the error, or the save outcome
    double getProgress() const noexcept { return progress; }        // of the current recording, 0..1
    double getSecondsLeft() const noexcept { return secondsLeft; }  // count-in or recording countdown
    float getLevelDb() const noexcept { return levelDb; }           // input peak (decaying), for the meter
    const umbriel::analysis::CalibrationResult& getResult() const noexcept { return result; }
    const std::vector<float>& getLoudestNote() const noexcept { return loudest; }
    juce::String getSavedProfileId() const { return savedId; }
    static constexpr const char* defaultName = "My bass";

    // Tests: blocks until a running analysis finishes, then applies it (tick()); true if none is running.
    bool waitForAnalysis(int timeoutMs);

    std::function<void()> onStateChanged;

private:
    void setState(State s);
    void startRecording(State recordingState, double seconds);
    void startAnalysis(State analysingState, std::vector<float> take);
    void fail(const juce::String& text);
    double now() const { return clock(); }

    UiModel& model;
    Timing timing;
    Clock clock;
    State state = State::idle;
    umbriel::state::Pickups pickups = umbriel::state::Pickups::passive;
    double phaseStart = 0.0, phaseSeconds = 0.0, progress = 0.0, secondsLeft = 0.0;
    float levelDb = engine::Engine::meterFloorDb;
    std::vector<float> loudest;
    umbriel::analysis::CalibrationResult result;
    std::future<umbriel::analysis::CalibrationResult> analysis;
    juce::String statusText, savedId;
};
} // namespace umbriel::ui
