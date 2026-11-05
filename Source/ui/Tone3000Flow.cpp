// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "Tone3000Flow.h"

namespace umbriel::ui
{
namespace net = umbriel::net;
using net::T3kError;

template <typename Result>
std::function<void(Result)> Tone3000Flow::guarded(std::function<void(Tone3000Flow&, const Result&)> fn)
{
    return [weak = std::weak_ptr<Tone3000Flow*>(self), expected = ticket, fn = std::move(fn)](Result result)
    {
        const auto alive = weak.lock();
        if (alive == nullptr || *alive == nullptr || (*alive)->ticket != expected)
            return; // the flow is gone, or this request was cancelled or replaced
        fn(**alive, result);
    };
}

Tone3000Flow::Tone3000Flow(UiModel& m, UiModel::Slot s)
    : model(m), slot(s), self(std::make_shared<Tone3000Flow*>(this))
{
}

Tone3000Flow::~Tone3000Flow()
{
    // Never waits: the service stops the request on its own threads, and its result finds no flow.
    *self = nullptr;
    request.cancel();
}

// PLACEHOLDER COPY (for Peter): TONE3000's API page provides recommended partnership-splash copy; replace this text
// with it verbatim once we have it (docs/features/tone3000.md lists it as pending).
juce::String Tone3000Flow::splashText()
{
    return "Umbriel works with TONE3000, the community library of amp, pedal and cab captures. Sign in with your free "
           "TONE3000 account in your browser to pick a capture; Umbriel downloads it and loads it here. Creator names "
           "and licences are shown as TONE3000 provides them.";
}

int Tone3000Flow::defaultModelIndex(const std::vector<net::Model>& list)
{
    for (size_t i = 0; i < list.size(); ++i)
        if (list[i].architectureVersion.trim() == "2")
            return (int) i;
    return list.empty() ? -1 : 0;
}

juce::String Tone3000Flow::describe(const net::T3kOutcome& outcome)
{
    switch (outcome.error)
    {
        case T3kError::none:
        case T3kError::cancelled: return {};
        case T3kError::notConfigured: return "TONE3000 isn't configured in this build. Loading your own files works as usual.";
        case T3kError::signInRequired: return "Sign in to TONE3000 to continue.";
        case T3kError::accessLost: return "This tone is private, deleted, or no longer available to your account.";
        case T3kError::deniedByUser: return "Sign-in was cancelled on the TONE3000 page.";
        case T3kError::rateLimited: return "TONE3000 is limiting requests right now. Try again in a minute.";
        case T3kError::timedOut: return "TONE3000 didn't answer in time. Check the connection and try again.";
        case T3kError::network: return "Couldn't reach TONE3000. Check the internet connection and try again.";
        case T3kError::hostNotAllowed:
        {
            // The service's text is "Blocked: refused ... (<host>)." and never carries a query string.
            auto detail = outcome.message.fromFirstOccurrenceOf("Blocked: ", false, false).trim();
            if (detail.isEmpty())
                detail = "refused a server outside tone3000.com.";
            return "Stopped for safety: Umbriel " + detail + " Umbriel only sends your sign-in to tone3000.com.";
        }
        case T3kError::tooLarge: return "The model is larger than the 16 MB limit, so the download was stopped.";
        case T3kError::wrongType: return "The download isn't a NAM capture or a WAV impulse response, so it wasn't loaded.";
        case T3kError::storeFailed: return "Couldn't save the model on this computer. " + outcome.message;
        case T3kError::badResponse:
        default: return "TONE3000 sent an unexpected answer. " + outcome.message;
    }
}

bool Tone3000Flow::canFindReplacement() const noexcept
{
    return stage == Stage::failed && error == T3kError::accessLost && lostToneId > 0;
}

juce::String Tone3000Flow::getStatusText() const
{
    switch (stage)
    {
        case Stage::idle: return {};
        case Stage::splash: return splashText();
        case Stage::waitingForBrowser:
            return "Waiting for browser... Finish on the TONE3000 page, then come back here.";
        case Stage::fetching: return "Getting the tone from TONE3000...";
        case Stage::choosingModel: return "Choose a model, then Download.";
        case Stage::downloading:
        {
            auto text = juce::String("Downloading");
            if (chosen >= 0 && chosen < (int) models.size())
                text << " " << models[(size_t) chosen].name;
            if (total > 0)
                text << " (" << juce::roundToInt(100.0 * (double) received / (double) total) << "%)";
            return text + "...";
        }
        case Stage::done:
            if (purpose == Purpose::signIn)
                return "Signed in to TONE3000.";
            return "Loaded " + (tone.title.isNotEmpty() ? tone.title : juce::String("the tone"))
                   + (chosen >= 0 && chosen < (int) models.size() ? " (" + models[(size_t) chosen].name + ")" : juce::String())
                   + ".";
        case Stage::failed: return errorText;
    }
    return {};
}

void Tone3000Flow::setStage(Stage next)
{
    stage = next;
    if (onChange)
        onChange();
}

void Tone3000Flow::fail(const net::T3kOutcome& outcome)
{
    request = {};
    if (outcome.error == T3kError::cancelled)
    {
        cancel();
        return;
    }
    error = outcome.error;
    errorText = describe(outcome);
    setStage(Stage::failed);
}

bool Tone3000Flow::begin(Purpose next)
{
    ++ticket; // stops what ran before without passing through idle (which would close the dialog)
    request.cancel();
    request = {};
    purpose = next;
    error = T3kError::none;
    errorText = {};
    tone = {};
    models.clear();
    chosen = -1;
    received = 0;
    total = -1;
    if (next == Purpose::restore || next == Purpose::replace)
        recovery = model.getTone3000Recovery(slot);
    if (!model.isTone3000Configured() || model.getTone3000Service() == nullptr)
    {
        // Never touches the network without a publishable key.
        fail({ T3kError::notConfigured, {} });
        return false;
    }
    return true;
}

void Tone3000Flow::browse()
{
    if (!begin(Purpose::browse))
        return;
    if (model.isTone3000SignedIn())
        continueFromSplash();
    else
        setStage(Stage::splash);
}

void Tone3000Flow::signIn()
{
    if (!begin(Purpose::signIn))
        return;
    setStage(Stage::splash);
}

void Tone3000Flow::restore()
{
    if (!begin(Purpose::restore))
        return;
    if (!recovery.available)
    {
        fail({ T3kError::badResponse, "The slot has no TONE3000 model to restore." });
        return;
    }
    lostToneId = recovery.toneId;
    if (model.isTone3000SignedIn())
        fetchDetails(recovery.toneId, recovery.modelId); // "Download again"
    else
        setStage(Stage::splash); // "Sign in to restore": load_tone for the saved tone
}

void Tone3000Flow::findReplacement()
{
    const auto toneId = lostToneId;
    if (!begin(Purpose::replace))
        return;
    lostToneId = toneId;
    if (toneId <= 0)
    {
        fail({ T3kError::badResponse, "There's no tone to replace." });
        return;
    }
    openBrowser(net::SelectOptions::loadTone(toneId));
}

void Tone3000Flow::continueFromSplash()
{
    switch (purpose)
    {
        case Purpose::browse: openBrowser({}); break;
        case Purpose::signIn: openBrowser(net::SelectOptions::signInOnly()); break;
        case Purpose::restore:
        case Purpose::replace: openBrowser(net::SelectOptions::loadTone(lostToneId)); break;
    }
}

void Tone3000Flow::openBrowser(const net::SelectOptions& options)
{
    auto* service = model.getTone3000Service();
    if (service == nullptr)
    {
        fail({ T3kError::notConfigured, {} });
        return;
    }
    ++ticket;
    const auto toneOfInterest = options.toneId;
    request = service->selectTone(options, guarded<net::SelectResult>(
                                               [toneOfInterest](Tone3000Flow& flow, const net::SelectResult& result)
                                               {
                                                   if (!result.ok())
                                                   {
                                                       flow.fail(result);
                                                       return;
                                                   }
                                                   if (flow.purpose == Purpose::signIn)
                                                   {
                                                       flow.request = {};
                                                       flow.setStage(Stage::done);
                                                       return;
                                                   }
                                                   // load_tone that came back with the saved tone: its saved model.
                                                   const bool sameTone = toneOfInterest > 0 && result.toneId == toneOfInterest
                                                                         && flow.purpose == Purpose::restore;
                                                   flow.fetchDetails(result.toneId, sameTone ? flow.recovery.modelId : 0);
                                               }));
    setStage(Stage::waitingForBrowser);
}

void Tone3000Flow::fetchDetails(juce::int64 toneId, juce::int64 wantedModelId)
{
    auto* service = model.getTone3000Service();
    if (service == nullptr)
    {
        fail({ T3kError::notConfigured, {} });
        return;
    }
    ++ticket;
    lostToneId = toneId;
    request = service->fetchTone(toneId, guarded<net::ToneResult>(
                                             [toneId, wantedModelId](Tone3000Flow& flow, const net::ToneResult& result)
                                             {
                                                 if (!result.ok())
                                                 {
                                                     flow.fail(result);
                                                     return;
                                                 }
                                                 flow.tone = result.tone;
                                                 auto* s = flow.model.getTone3000Service();
                                                 if (s == nullptr)
                                                 {
                                                     flow.fail({ T3kError::notConfigured, {} });
                                                     return;
                                                 }
                                                 ++flow.ticket;
                                                 flow.request = s->fetchModels(
                                                     toneId, flow.guarded<net::ModelsResult>(
                                                                 [wantedModelId](Tone3000Flow& f, const net::ModelsResult& models)
                                                                 {
                                                                     if (!models.ok())
                                                                     {
                                                                         f.fail(models);
                                                                         return;
                                                                     }
                                                                     f.request = {};
                                                                     f.models = models.models;
                                                                     if (f.models.empty())
                                                                     {
                                                                         f.fail({ T3kError::badResponse,
                                                                                  "This tone has no models to download." });
                                                                         return;
                                                                     }
                                                                     if (wantedModelId != 0)
                                                                     {
                                                                         for (size_t i = 0; i < f.models.size(); ++i)
                                                                             if (f.models[i].id == wantedModelId)
                                                                             {
                                                                                 f.chosen = (int) i;
                                                                                 f.startDownload();
                                                                                 return;
                                                                             }
                                                                         // The saved model left the pack: treat it as lost.
                                                                         f.fail({ T3kError::accessLost, {} });
                                                                         return;
                                                                     }
                                                                     f.chosen = defaultModelIndex(f.models);
                                                                     f.setStage(Stage::choosingModel);
                                                                 }));
                                             }));
    setStage(Stage::fetching);
}

void Tone3000Flow::chooseModel(int index)
{
    if (stage == Stage::choosingModel && index >= 0 && index < (int) models.size())
    {
        chosen = index;
        if (onChange)
            onChange();
    }
}

void Tone3000Flow::startDownload()
{
    if (chosen < 0 || chosen >= (int) models.size())
        return;
    auto* service = model.getTone3000Service();
    if (service == nullptr)
    {
        fail({ T3kError::notConfigured, {} });
        return;
    }
    ++ticket;
    received = 0;
    total = -1;
    const auto expected = ticket;
    auto progress = [weak = std::weak_ptr<Tone3000Flow*>(self), expected](juce::int64 got, juce::int64 size)
    {
        const auto alive = weak.lock();
        if (alive == nullptr || *alive == nullptr || (*alive)->ticket != expected)
            return;
        auto& flow = **alive;
        flow.received = got;
        flow.total = size;
        if (flow.onChange)
            flow.onChange();
    };
    request = service->download(models[(size_t) chosen], progress,
                                guarded<net::DownloadResult>([](Tone3000Flow& flow, const net::DownloadResult& result)
                                                             {
                                                                 if (!result.ok())
                                                                 {
                                                                     flow.fail(result);
                                                                     return;
                                                                 }
                                                                 flow.install(result);
                                                             }));
    setStage(Stage::downloading);
}

void Tone3000Flow::install(const net::DownloadResult& result)
{
    if (chosen < 0 || chosen >= (int) models.size())
        return; // only reachable if a stale result slipped past the ticket check: never index out of range
    request = {};
    const auto& picked = models[(size_t) chosen];
    // A restore or replacement compares with the session's hash: a different file shows the existing note.
    const auto saved = (purpose == Purpose::restore || purpose == Purpose::replace) ? recovery.sha256 : juce::String();
    const auto loadError = model.loadTone3000(slot, result.file, tone, picked, saved);
    if (loadError.isNotEmpty())
    {
        error = T3kError::storeFailed;
        errorText = "The model downloaded but didn't load: " + loadError;
        setStage(Stage::failed);
        return;
    }
    setStage(Stage::done);
}

void Tone3000Flow::retry()
{
    switch (purpose)
    {
        case Purpose::browse: browse(); break;
        case Purpose::signIn: signIn(); break;
        case Purpose::restore: restore(); break;
        case Purpose::replace: findReplacement(); break;
    }
}

void Tone3000Flow::cancel()
{
    ++ticket; // a result already queued for the old request is dropped
    request.cancel();
    request = {};
    if (stage != Stage::idle)
        setStage(Stage::idle);
}
} // namespace umbriel::ui
