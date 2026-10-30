// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "CalibrationFlow.h"

#include <chrono>

namespace umbriel::ui
{
using umbriel::analysis::CalibrationAnalyser;
using umbriel::analysis::CalibrationResult;

const char* CalibrationFlow::toString(State s) noexcept
{
    switch (s)
    {
        case State::idle: return "idle";
        case State::countIn: return "count-in";
        case State::recordingLoudest: return "recording loudest note";
        case State::analysingLoudest: return "analysing loudest note";
        case State::takePrompt: return "play-normally prompt";
        case State::recordingTake: return "recording take";
        case State::analysing: return "analysing";
        case State::result: return "result";
        case State::error: return "error";
        case State::saved: return "saved";
    }
    return "";
}

CalibrationFlow::CalibrationFlow(UiModel& m, Timing t, Clock c) : model(m), timing(t), clock(std::move(c))
{
    if (!clock)
        clock = [] { return juce::Time::getMillisecondCounterHiRes() * 0.001; };
}

CalibrationFlow::~CalibrationFlow()
{
    if (state == State::countIn || state == State::recordingLoudest || state == State::recordingTake)
        model.stopCalibrationRecording();
    if (analysis.valid())
        analysis.wait(); // the analysis owns copies of its inputs; it only needs to finish
}

void CalibrationFlow::setState(State s)
{
    state = s;
    if (onStateChanged)
        onStateChanged();
}

void CalibrationFlow::begin(umbriel::state::Pickups p)
{
    if (state != State::idle && state != State::result && state != State::error && state != State::saved)
        return;
    if (analysis.valid())
        analysis = {}; // a cancelled run's analysis: wait for it (well under a second) and drop it
    pickups = p;
    loudest.clear();
    result = {};
    statusText = {};
    savedId = {};
    progress = 0.0;
    if (timing.countInSeconds > 0.0)
    {
        phaseStart = now();
        phaseSeconds = timing.countInSeconds;
        secondsLeft = phaseSeconds;
        setState(State::countIn);
        return;
    }
    startRecording(State::recordingLoudest, timing.loudestSeconds);
}

void CalibrationFlow::retry()
{
    if (state == State::error || state == State::result)
        begin(pickups);
}

void CalibrationFlow::startRecording(State recordingState, double seconds)
{
    model.startCalibrationRecording(seconds);
    phaseStart = now();
    phaseSeconds = seconds;
    progress = 0.0;
    secondsLeft = seconds;
    setState(recordingState);
}

void CalibrationFlow::recordTake()
{
    if (state == State::takePrompt)
        startRecording(State::recordingTake, timing.takeSeconds);
}

void CalibrationFlow::skipTake()
{
    if (state == State::recordingTake)
        model.stopCalibrationRecording();
    if (state != State::takePrompt && state != State::recordingTake)
        return;
    // The loudest-note analysis already holds everything; typical stays LN - 6 dB.
    statusText = result.statusText() + "\n" + result.takeStatusText();
    setState(State::result);
}

void CalibrationFlow::startAnalysis(State analysingState, std::vector<float> take)
{
    analysis = std::async(std::launch::async,
                          [loudestNote = loudest, take = std::move(take), options = model.calibrationAnalysisOptions()]
                          { return CalibrationAnalyser::analyse(loudestNote, take, options); });
    setState(analysingState);
}

void CalibrationFlow::fail(const juce::String& text)
{
    statusText = text;
    setState(State::error);
}

bool CalibrationFlow::save(const juce::String& name)
{
    if (state != State::result)
        return false;
    const auto trimmed = name.trim();
    juce::String id;
    if (const auto error = model.saveCalibratedProfile(trimmed.isNotEmpty() ? trimmed : juce::String(defaultName), pickups,
                                                       result, loudest, &id);
        error.isNotEmpty())
    {
        statusText = "Couldn't save the profile: " + error;
        if (onStateChanged)
            onStateChanged();
        return false;
    }
    savedId = id;
    statusText = "Saved and selected: " + model.getActiveProfileName();
    setState(State::saved);
    return true;
}

void CalibrationFlow::cancel()
{
    if (state == State::countIn || state == State::recordingLoudest || state == State::recordingTake)
        model.stopCalibrationRecording();
    // A running analysis finishes on its own; its result is dropped when the next one starts or the flow ends.
    progress = 0.0;
    statusText = {};
    setState(State::idle);
}

bool CalibrationFlow::waitForAnalysis(int timeoutMs)
{
    if (analysis.valid() && analysis.wait_for(std::chrono::milliseconds(timeoutMs)) != std::future_status::ready)
        return false;
    tick();
    return !analysis.valid();
}

void CalibrationFlow::tick()
{
    // Meter decay between drains (about 20 dB/s at 30 Hz).
    levelDb = juce::jmax(engine::Engine::meterFloorDb, levelDb - 0.7f);

    if (analysis.valid() && analysis.wait_for(std::chrono::seconds(0)) == std::future_status::ready)
    {
        auto analysed = analysis.get();
        if (state == State::analysingLoudest)
        {
            result = analysed;
            if (!result.isUsable())
                fail(result.statusText());
            else
            {
                statusText = result.statusText();
                setState(State::takePrompt);
            }
        }
        else if (state == State::analysing)
        {
            // The loudest note was already good; the take only refines the typical level.
            result = analysed.isUsable() ? analysed : result;
            statusText = result.statusText() + "\n" + result.takeStatusText();
            setState(State::result);
        }
        return; // a result for a cancelled flow is simply dropped
    }

    const double elapsed = now() - phaseStart;
    switch (state)
    {
        case State::countIn:
            secondsLeft = juce::jmax(0.0, phaseSeconds - elapsed);
            if (elapsed >= phaseSeconds)
                startRecording(State::recordingLoudest, timing.loudestSeconds);
            break;

        case State::recordingLoudest:
        case State::recordingTake:
        {
            const auto r = model.drainCalibrationRecording();
            levelDb = juce::jmax(levelDb, r.peakDb);
            progress = r.progress;
            secondsLeft = juce::jmax(0.0, (1.0 - progress) * phaseSeconds);
            if (r.droppedSamples > 0)
            {
                model.stopCalibrationRecording();
                if (state == State::recordingLoudest)
                    fail("The recording dropped audio (the computer was busy). Try again.");
                else
                    skipTake();
                break;
            }
            if (r.complete)
            {
                auto take = model.getCalibrationTake();
                if (state == State::recordingLoudest)
                {
                    loudest = std::move(take);
                    startAnalysis(State::analysingLoudest, {});
                }
                else
                {
                    startAnalysis(State::analysing, std::move(take));
                }
                break;
            }
            if (elapsed > phaseSeconds + timing.slackSeconds)
            {
                model.stopCalibrationRecording();
                if (state == State::recordingLoudest)
                    fail("No audio is reaching Umbriel Bass. Check the audio device and the input, then try again.");
                else
                    skipTake();
            }
            break;
        }

        case State::idle:
        case State::analysingLoudest:
        case State::takePrompt:
        case State::analysing:
        case State::result:
        case State::error:
        case State::saved:
            break;
    }
}

juce::String CalibrationFlow::getPrompt() const
{
    switch (state)
    {
        case State::idle: return "Choose your bass's pickups, then press Start. It takes under a minute.";
        case State::countIn: return "Get ready to play your loudest note...";
        case State::recordingLoudest: return "Play your loudest note now and let it ring.";
        case State::analysingLoudest: return "Checking your loudest note...";
        case State::takePrompt:
            return "Got it. Now play normally for 10 seconds (a few notes the way you usually play), or skip this step.";
        case State::recordingTake: return "Play normally...";
        case State::analysing: return "Analysing...";
        case State::result: return "Name this bass and save it.";
        case State::error: return "That didn't work:";
        case State::saved: return "Done. Comp, Low Glue and Drive now follow this bass.";
    }
    return {};
}

juce::String CalibrationFlow::getStatusText() const
{
    return statusText;
}
} // namespace umbriel::ui
