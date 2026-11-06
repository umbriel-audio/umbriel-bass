// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <functional>
#include <memory>

#include "net/SecureStore.h"
#include "net/Tone3000Types.h"
#include "net/Transport.h"
#include "net/WorkerPool.h"

// The TONE3000 service (N21): sign-in and tone selection through TONE3000's hosted Select flow (OAuth 2.0 + PKCE,
// system browser, loopback redirect), tone and model metadata, and capped model downloads into the local model
// store with source "tone3000" (never embedded in sessions). No UI and no processor wiring here; that's N22.
//
// Threads: every request runs on the service's own worker threads, never on the message or audio thread. Results
// and progress are delivered through the Dispatcher (production: the JUCE message thread). Every request returns a
// handle that cancels it. Destroying the service cancels everything, returns within a bounded time (a cancel
// interrupts a blocked connect or read inside the transport, the loopback wait ends at its next 50 ms poll; no
// thread is ever force-killed), and from that moment no callback ever runs, including ones already queued on the
// dispatcher. signOut() never blocks: it stops in-flight requests, and a token refresh that finishes afterwards
// can't store its tokens.
//
// Configuration: the publishable key is never in the repository. It comes from the build define
// UMBRIEL_T3K_PUBLISHABLE_KEY (supplied by CI from a secret) or, failing that, the environment variable
// T3K_PUBLISHABLE_KEY at run time. Without one the service reports "not configured" and never touches the network.
namespace umbriel::net
{
struct Tone3000Config
{
    juce::String publishableKey;
    juce::String apiBase { "https://www.tone3000.com/api/v1" };
    juce::File storeRoot; // the model store; empty = state::ModelStore::defaultRoot()
    juce::File downloadFolder; // partial downloads; empty = the system temp folder
    int callbackTimeoutMs = 5 * 60 * 1000;
    int connectTimeoutMs = 15000;
    int apiDeadlineMs = 30000;
    int downloadDeadlineMs = 120000;

    static Tone3000Config fromEnvironment();
};

enum class T3kError
{
    none,
    notConfigured,
    cancelled,
    timedOut,
    signInRequired, // no tokens, or the refresh token was refused (invalid_grant): sign in again
    accessLost, // 403/404: the tone is private, deleted or not available (N22 offers load_tone)
    deniedByUser, // the browser callback carried an error, or the user closed the Select page
    rateLimited,
    network,
    badResponse,
    hostNotAllowed,
    tooLarge,
    wrongType,
    storeFailed
};

struct T3kOutcome
{
    T3kError error = T3kError::none;
    juce::String message; // readable, never contains a token, code or verifier
    bool ok() const { return error == T3kError::none; }
};

struct SelectResult : T3kOutcome
{
    juce::int64 toneId = 0;
};
struct ToneResult : T3kOutcome
{
    Tone tone;
};
struct ModelsResult : T3kOutcome
{
    std::vector<Model> models;
};
struct DownloadResult : T3kOutcome
{
    juce::String sha256;
    juce::File file; // the store entry (<root>/<sha256>.nam|.wav), never a server-chosen name
    juce::String source; // "tone3000"
};

struct SelectOptions
{
    juce::String gears { "amp_amp-cab_cab_pedal" };
    juce::String format { "nam" };
    juce::String architecture; // empty = any (our loader plays A1 and A2)
    bool preview = true;
    bool menubar = true;
    // N22: "select_tone" (the hosted picker), "load_tone" (re-verify access to `toneId`; if the tone is private or
    // deleted TONE3000 lets the user pick a replacement; the callback carries the tone to load), or empty (plain
    // sign-in: no tone comes back, so the result's toneId is 0).
    juce::String prompt { "select_tone" };
    juce::int64 toneId = 0; // load_tone only

    static SelectOptions loadTone(juce::int64 toneIdToLoad)
    {
        SelectOptions options;
        options.prompt = "load_tone";
        options.toneId = toneIdToLoad;
        return options;
    }
    static SelectOptions signInOnly()
    {
        SelectOptions options;
        options.prompt = {};
        return options;
    }
};

class RequestHandle
{
public:
    RequestHandle() = default;
    explicit RequestHandle(CancelToken t) : token(std::move(t)) {}
    void cancel() const { token.cancel(); }
    bool isCancelled() const { return token.isCancelled(); }

private:
    CancelToken token;
};

class Tone3000Service
{
public:
    using Dispatcher = std::function<void(std::function<void()>)>;
    using BrowserLauncher = std::function<bool(const juce::String& url)>;
    using LogSink = std::function<void(const juce::String&)>;

    struct Dependencies
    {
        std::shared_ptr<Transport> transport;
        std::shared_ptr<TokenStore> tokens;
        BrowserLauncher launchBrowser;
        Dispatcher dispatcher;
        LogSink log; // optional; lines never carry secrets
    };
    // JuceTransport, SecureStore, the system browser (opened from the message thread), MessageManager::callAsync.
    static Dependencies defaultDependencies();

    Tone3000Service(Tone3000Config config, Dependencies dependencies);
    ~Tone3000Service();

    bool isConfigured() const;
    static juce::String notConfiguredMessage();
    bool hasStoredSignIn() const; // tokens exist (they may still need a refresh)

    // Sign in (if needed) and let the user pick a tone on TONE3000's Select page. Done = the picked tone's id.
    RequestHandle selectTone(const SelectOptions& options, std::function<void(SelectResult)> done);
    RequestHandle fetchTone(juce::int64 toneId, std::function<void(ToneResult)> done);
    RequestHandle fetchModels(juce::int64 toneId, std::function<void(ModelsResult)> done);
    // Progress: bytes so far and total (-1 unknown), throttled.
    RequestHandle download(const Model& model, std::function<void(juce::int64, juce::int64)> progress,
                           std::function<void(DownloadResult)> done);

    void signOut(); // deletes the stored tokens and cancels in-flight requests; never blocks
    void cancelAll();

    // The authorize URL the Select flow opens (exposed for tests and docs).
    static juce::String buildAuthorizeUrl(const Tone3000Config& config, const SelectOptions& options,
                                          const juce::String& redirectUri, const juce::String& challenge,
                                          const juce::String& state);

    struct Shared;

private:
    RequestHandle start(std::function<void(const CancelToken&)> job);

    std::shared_ptr<Shared> shared;
    std::unique_ptr<WorkerPool> pool; // not juce::ThreadPool, which force-kills a worker slow to exit (WorkerPool.h)
};

// Creates `folder` (and its parents); true also when another thread created it first, which makes JUCE's
// File::createDirectory fail with "already exists". Exposed for tests.
bool ensureDirectory(const juce::File& folder);
} // namespace umbriel::net
