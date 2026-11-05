// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

// The TONE3000 entry flow's UI-free logic (N22); Tone3000Dialog shows it, the tests drive it headlessly.
//
//   browse:  [partnership splash, when not signed in] -> Select page in the browser ("Waiting for browser...") ->
//            tone details + model choice (the pack's first A2 model, else its first) -> download -> the capture slot.
//   signIn:  [splash] -> plain sign-in (Settings).
//   restore: a session's TONE3000 model missing from the store. Signed in: the saved tone and model again ("Download
//            again"); signed out: [splash] -> load_tone for the saved tone ("Sign in to restore"). A tone that is gone
//            (403/404) offers "Find a replacement": load_tone, where TONE3000 lets the player pick another tone.
//
// Everything network runs in the shared service (worker threads); results arrive on the message thread. Cancel at
// any stage leaves the slot as it was. Destroying the flow cancels its request and returns at once; a result that
// arrives afterwards is dropped (the flow's callbacks hold only a weak reference to it). Message thread only.

#include <memory>
#include <vector>

#include "UiModel.h"

namespace umbriel::ui
{
class Tone3000Flow
{
public:
    enum class Stage
    {
        idle,
        splash,            // the partnership splash, before sign-in
        waitingForBrowser, // the Select / sign-in page is open in the system browser
        fetching,          // tone details and its models
        choosingModel,
        downloading,
        done,
        failed
    };
    enum class Purpose
    {
        browse,
        signIn,
        restore,
        replace
    };

    Tone3000Flow(UiModel& model, UiModel::Slot slot);
    ~Tone3000Flow();

    // Called after every change of stage or progress.
    std::function<void()> onChange;

    void browse();
    void signIn();
    void restore();
    void findReplacement(); // after accessLost, for the tone that was lost (or the one being loaded)
    void continueFromSplash();
    void chooseModel(int index);
    void startDownload();
    void retry(); // a failed stage: the same entry again
    // Stops whatever runs, quietly; the slot is unchanged.
    void cancel();

    Stage getStage() const noexcept { return stage; }
    Purpose getPurpose() const noexcept { return purpose; }
    const umbriel::net::Tone& getTone() const noexcept { return tone; }
    const std::vector<umbriel::net::Model>& getModels() const noexcept { return models; }
    int getChosenModel() const noexcept { return chosen; }
    juce::int64 getBytesReceived() const noexcept { return received; }
    juce::int64 getBytesTotal() const noexcept { return total; }
    umbriel::net::T3kError getError() const noexcept { return error; }
    const juce::String& getErrorText() const noexcept { return errorText; }
    bool canFindReplacement() const noexcept;
    // One readable line for the current stage (the splash's copy, "Waiting for browser...", progress, ...).
    juce::String getStatusText() const;

    // The pack's first A2 model, else its first; -1 when there are none.
    static int defaultModelIndex(const std::vector<umbriel::net::Model>& models);
    // Readable text for a failure; empty for none and for cancelled (a cancel is quiet). Never a token, code or
    // verifier: fixed wording, plus the refused host for hostNotAllowed and the service's own (redacted) detail.
    static juce::String describe(const umbriel::net::T3kOutcome& outcome);
    static juce::String splashText();

private:
    using Ticket = int;
    void setStage(Stage next);
    void fail(const umbriel::net::T3kOutcome& outcome);
    bool begin(Purpose next); // false (and failed) when this build has no TONE3000
    void openBrowser(const umbriel::net::SelectOptions& options);
    void fetchDetails(juce::int64 toneId, juce::int64 wantedModelId);
    void install(const umbriel::net::DownloadResult& result);
    // Wraps a result callback: runs it only while this flow exists and the request is still the current one.
    template <typename Result>
    std::function<void(Result)> guarded(std::function<void(Tone3000Flow&, const Result&)> fn);

    UiModel& model;
    UiModel::Slot slot;
    Stage stage = Stage::idle;
    Purpose purpose = Purpose::browse;
    UiModel::Tone3000Recovery recovery; // restore / replace: the session's reference
    juce::int64 lostToneId = 0;
    umbriel::net::Tone tone;
    std::vector<umbriel::net::Model> models;
    int chosen = -1;
    juce::int64 received = 0, total = -1;
    umbriel::net::T3kError error = umbriel::net::T3kError::none;
    juce::String errorText;

    umbriel::net::RequestHandle request;
    Ticket ticket = 0;
    std::shared_ptr<Tone3000Flow*> self;
};
} // namespace umbriel::ui
