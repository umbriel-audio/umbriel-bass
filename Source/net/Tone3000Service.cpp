// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "net/Tone3000Service.h"

#include <cstring>
#include <map>
#include <mutex>

#include <juce_events/juce_events.h>

#include "net/HostPolicy.h"
#include "net/LoopbackListener.h"
#include "net/Pkce.h"
#include "state/ModelStore.h"

namespace umbriel::net
{
namespace
{
constexpr juce::int64 maxApiResponseBytes = 4 * 1024 * 1024;
constexpr juce::int64 refreshMarginMs = 60 * 1000;

juce::int64 nowMs() { return juce::Time::currentTimeMillis(); }

juce::String formEncode(const std::initializer_list<std::pair<const char*, juce::String>>& fields)
{
    juce::StringArray parts;
    for (const auto& [key, value] : fields)
        parts.add(juce::String(key) + "=" + juce::URL::addEscapeChars(value, true, false));
    return parts.joinIntoString("&");
}

juce::int64 parseId(const juce::String& text)
{
    return text.isNotEmpty() && text.length() < 16 && text.containsOnly("0123456789") ? text.getLargeIntValue() : 0;
}

T3kOutcome fail(T3kError error, const juce::String& message) { return { error, message }; }

T3kOutcome transportFailure(HttpResponse::Failure failure)
{
    switch (failure)
    {
        case HttpResponse::Failure::cancelled: return fail(T3kError::cancelled, "Cancelled.");
        case HttpResponse::Failure::timedOut: return fail(T3kError::timedOut, "TONE3000 didn't answer in time.");
        case HttpResponse::Failure::tooLarge:
            return fail(T3kError::tooLarge, "The download is larger than the 16 MB limit for a model, so it was stopped.");
        case HttpResponse::Failure::sinkFailed: return fail(T3kError::storeFailed, "Couldn't write the download to disk.");
        case HttpResponse::Failure::incomplete:
            return fail(T3kError::network, "The connection to TONE3000 dropped before the transfer finished.");
        case HttpResponse::Failure::connect:
        case HttpResponse::Failure::none:
        default: return fail(T3kError::network, "Couldn't reach TONE3000. Check the internet connection.");
    }
}

T3kOutcome statusOutcome(int status)
{
    if (status >= 200 && status < 300)
        return {};
    if (status == 401)
        return fail(T3kError::signInRequired, "TONE3000 needs you to sign in again.");
    if (status == 403 || status == 404)
        return fail(T3kError::accessLost, "This tone is private, deleted, or not available to your account.");
    if (status == 429)
        return fail(T3kError::rateLimited, "TONE3000 is limiting requests right now. Try again in a minute.");
    return fail(T3kError::badResponse, "TONE3000 answered with HTTP " + juce::String(status) + ".");
}

// ".nam" for a NAM model file, ".wav" for a RIFF/WAVE file, otherwise empty. Decided by content, never by a name or
// a Content-Type header.
juce::String sniffModelType(const juce::MemoryBlock& bytes)
{
    const auto* data = static_cast<const char*>(bytes.getData());
    const auto size = bytes.getSize();
    if (size >= 12 && std::memcmp(data, "RIFF", 4) == 0 && std::memcmp(data + 8, "WAVE", 4) == 0)
        return ".wav";
    size_t first = 0;
    while (first < size && (data[first] == ' ' || data[first] == '\t' || data[first] == '\r' || data[first] == '\n'))
        ++first;
    if (first >= size || data[first] != '{')
        return {};
    juce::var json;
    if (juce::JSON::parse(juce::String::fromUTF8(data, (int) size), json).failed() || !json.isObject())
        return {};
    if (json.getProperty("architecture", {}).isString() && json.getProperty("config", {}).isObject()
        && json.getProperty("weights", {}).isArray())
        return ".nam";
    return {};
}

// For the store's informational index only (never a path): printable, short.
juce::String displayName(const Model& model)
{
    auto name = model.name.retainCharacters(
        "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789 _-()+,");
    name = name.trim().substring(0, 80);
    return name.isNotEmpty() ? name : "TONE3000 model " + juce::String(model.id);
}

// Store imports from every service instance in this process, one at a time: concurrent downloads would otherwise race
// to create the store folder and lose each other's entries in its index (each import uses its own ModelStore object,
// whose lock covers only that object).
std::mutex& importMutex()
{
    static std::mutex mutex;
    return mutex;
}
} // namespace

bool ensureDirectory(const juce::File& folder)
{
    // Another thread (a parallel download) may create a level between JUCE's existence check and its create call,
    // which then fails with "already exists", at the folder itself or at any parent (where JUCE then gives up without
    // creating the rest). So each level is created separately, parents first, and a lost race counts as created.
    if (folder.isDirectory())
        return true;
    const auto parent = folder.getParentDirectory();
    if (parent != folder && !ensureDirectory(parent))
        return false;
    return folder.createDirectory().wasOk() || folder.isDirectory();
}

//==============================================================================
struct Tone3000Service::Shared : std::enable_shared_from_this<Shared>
{
    Tone3000Config config;
    Dependencies deps;

    std::recursive_mutex lifeMutex; // held while a callback runs; the destructor takes it to stop all callbacks
    bool alive = true;

    std::mutex tokenMutex; // single-flight token refresh; held across the refresh round trip, so signOut never takes it
    TokenSet cached;
    juce::uint64 cachedEpoch = 0; // the sign-out epoch `cached` belongs to (tokenMutex)
    std::atomic<juce::uint64> signOutEpoch { 0 }; // bumped by signOut(): work begun before it can't store tokens

    std::mutex activeMutex;
    std::map<int, CancelToken> active;
    int nextId = 0;

    std::mutex secretsMutex;
    juce::StringArray secrets;

    //--------------------------------------------------------------------------
    void post(std::function<void()> fn)
    {
        if (!deps.dispatcher)
            return;
        // Weak: a queued callback must not keep the service's state alive (or form a cycle through the dispatcher).
        deps.dispatcher([weak = weak_from_this(), fn = std::move(fn)]
                        {
                            const auto self = weak.lock();
                            if (self == nullptr)
                                return;
                            std::lock_guard lock(self->lifeMutex);
                            if (self->alive)
                                fn();
                        });
    }

    void addSecret(const juce::String& secret)
    {
        if (secret.length() < 4)
            return;
        std::lock_guard lock(secretsMutex);
        secrets.addIfNotAlreadyThere(secret);
    }

    void log(const juce::String& line)
    {
        if (!deps.log)
            return;
        auto text = line;
        {
            std::lock_guard lock(secretsMutex);
            for (const auto& secret : secrets)
                text = text.replace(secret, "[redacted]");
        }
        deps.log("TONE3000: " + text);
    }

    bool isConfigured() const { return config.publishableKey.trim().isNotEmpty(); }

    //--------------------------------------------------------------------------
    // POST /oauth/token. `invalidGrant` is set when the server refused the code or refresh token itself.
    T3kOutcome tokenRequest(const juce::String& body, const juce::String& previousRefresh, const CancelToken& cancel,
                            TokenSet& out, bool& invalidGrant)
    {
        invalidGrant = false;
        HttpRequest request;
        request.method = "POST";
        request.url = config.apiBase + "/oauth/token";
        request.contentType = "application/x-www-form-urlencoded";
        request.headers.set("Accept", "application/json");
        request.body.append(body.toRawUTF8(), body.getNumBytesAsUTF8());
        request.connectTimeoutMs = config.connectTimeoutMs;
        request.deadlineMs = config.apiDeadlineMs;
        request.maxResponseBytes = 64 * 1024;

        const auto result = sendWithPolicy(*deps.transport, request, cancel);
        if (result.refusal.isNotEmpty())
            return fail(T3kError::hostNotAllowed, "Blocked: " + result.refusal + ".");
        if (!result.response.arrived())
            return transportFailure(result.response.failure);
        log("token request: HTTP " + juce::String(result.response.status));

        const auto json = juce::JSON::parse(result.response.body.toString());
        if (result.response.status != 200)
        {
            if (json.getProperty("error", {}).toString() == "invalid_grant")
            {
                invalidGrant = true;
                return fail(T3kError::signInRequired, "Your TONE3000 sign-in has expired. Sign in again.");
            }
            const auto outcome = statusOutcome(result.response.status);
            return outcome.ok() ? fail(T3kError::badResponse, "TONE3000 refused the sign-in.") : outcome;
        }
        juce::String error;
        auto tokens = parseTokenResponse(json, nowMs(), previousRefresh, error);
        if (!tokens)
            return fail(T3kError::badResponse, error);
        out = *tokens;
        addSecret(out.accessToken);
        addSecret(out.refreshToken);
        return {};
    }

    // Drops tokens cached before the latest sign-out (signOut can't clear `cached` itself while a refresh holds the lock).
    void syncEpochLocked()
    {
        const auto epoch = signOutEpoch.load();
        if (cachedEpoch != epoch)
        {
            cached = {};
            cachedEpoch = epoch;
        }
    }

    // Stores tokens obtained by work that began in sign-out epoch `epoch`; false (and nothing kept) if a sign-out came
    // since. Save first, then check: signOut bumps the epoch before it removes the stored tokens, so either it removes
    // our save or we see its bump and remove it ourselves. A sign-out always wins.
    bool storeTokensLocked(const TokenSet& tokens, juce::uint64 epoch)
    {
        if (signOutEpoch.load() != epoch)
            return false;
        cached = tokens;
        cachedEpoch = epoch;
        if (!deps.tokens || !deps.tokens->save(tokens.toJson()))
            log("tokens kept in memory only (no secure store on this platform)");
        if (signOutEpoch.load() == epoch)
            return true;
        clearTokensLocked();
        return false;
    }

    static T3kOutcome signedOut() { return fail(T3kError::signInRequired, "Signed out of TONE3000."); }

    TokenSet loadStoredTokens()
    {
        auto stored = deps.tokens ? TokenSet::fromJson(deps.tokens->load()) : TokenSet();
        addSecret(stored.accessToken);
        addSecret(stored.refreshToken);
        return stored;
    }

    void clearTokensLocked()
    {
        cached = {};
        if (deps.tokens)
            deps.tokens->remove();
    }

    // A usable access token, refreshing it first when it's within a minute of expiry (or when forced after a 401).
    juce::String accessToken(const CancelToken& cancel, bool forceRefresh, T3kOutcome& outcome)
    {
        std::lock_guard lock(tokenMutex);
        syncEpochLocked();
        const auto epoch = cachedEpoch;
        if (!cached.isValid())
            cached = loadStoredTokens();
        if (!cached.isValid())
        {
            outcome = fail(T3kError::signInRequired, "Sign in to TONE3000 first.");
            return {};
        }
        if (!forceRefresh && nowMs() < cached.expiresAtMs - refreshMarginMs)
            return cached.accessToken;

        if (cached.refreshToken.isEmpty())
        {
            clearTokensLocked();
            outcome = fail(T3kError::signInRequired, "Your TONE3000 sign-in has expired. Sign in again.");
            return {};
        }
        TokenSet fresh;
        bool invalidGrant = false;
        outcome = tokenRequest(formEncode({ { "grant_type", "refresh_token" },
                                            { "refresh_token", cached.refreshToken },
                                            { "client_id", config.publishableKey } }),
                               cached.refreshToken, cancel, fresh, invalidGrant);
        if (invalidGrant)
        {
            // Another instance (or process) may have refreshed first and rotated the refresh token: adopt its tokens.
            const auto stored = loadStoredTokens();
            if (stored.isValid() && stored.refreshToken != cached.refreshToken
                && nowMs() < stored.expiresAtMs - refreshMarginMs && signOutEpoch.load() == epoch)
            {
                cached = stored;
                outcome = {};
                return cached.accessToken;
            }
            clearTokensLocked();
            return {};
        }
        if (!outcome.ok())
            return {};
        if (!storeTokensLocked(fresh, epoch))
        {
            outcome = signedOut();
            return {};
        }
        return cached.accessToken;
    }

    // A request with the user's Bearer token (allow-listed hosts only), retried once after a forced refresh on 401.
    T3kOutcome authorized(HttpRequest request, const CancelToken& cancel, const BodySink& sink,
                          const ProgressFn& progress, PolicyResult& result)
    {
        for (int attempt = 0; attempt < 2; ++attempt)
        {
            T3kOutcome outcome;
            const auto token = accessToken(cancel, attempt == 1, outcome);
            if (!outcome.ok())
                return outcome;
            request.headers.set("Authorization", "Bearer " + token);
            result = sendWithPolicy(*deps.transport, request, cancel, sink, progress);
            if (result.refusal.isNotEmpty())
            {
                log("blocked " + withoutQuery(request.url) + ": " + result.refusal);
                return fail(T3kError::hostNotAllowed, "Blocked: " + result.refusal + ".");
            }
            if (!result.response.arrived())
                return transportFailure(result.response.failure);
            log(request.method + " " + withoutQuery(result.finalUrl) + " -> HTTP " + juce::String(result.response.status));
            if (result.response.status == 401 && attempt == 0)
                continue;
            break;
        }
        return statusOutcome(result.response.status);
    }

    T3kOutcome getJson(const juce::String& url, const CancelToken& cancel, juce::var& json)
    {
        HttpRequest request;
        request.url = url;
        request.headers.set("Accept", "application/json");
        request.connectTimeoutMs = config.connectTimeoutMs;
        request.deadlineMs = config.apiDeadlineMs;
        request.maxResponseBytes = maxApiResponseBytes;
        PolicyResult result;
        auto outcome = authorized(request, cancel, {}, {}, result);
        if (!outcome.ok())
            return outcome;
        if (juce::JSON::parse(result.response.body.toString(), json).failed())
            return fail(T3kError::badResponse, "TONE3000 sent a response that isn't valid JSON.");
        return {};
    }

    //--------------------------------------------------------------------------
    SelectResult select(const SelectOptions& options, const CancelToken& cancel)
    {
        SelectResult result;
        auto set = [&result](const T3kOutcome& o)
        {
            static_cast<T3kOutcome&>(result) = o;
            return result;
        };
        if (!isConfigured())
            return set(fail(T3kError::notConfigured, notConfiguredMessage()));

        const auto epoch = signOutEpoch.load();
        const auto verifier = pkce::createVerifier();
        const auto state = pkce::createState();
        if (verifier.isEmpty() || state.isEmpty())
            return set(fail(T3kError::network, "The system's secure random source failed; sign-in can't start."));
        addSecret(verifier);
        addSecret(state);

        LoopbackListener listener;
        if (!listener.open())
            return set(fail(T3kError::network, "Couldn't open the local sign-in listener."));
        log("waiting for the browser on 127.0.0.1:" + juce::String(listener.getPort()));

        const auto url = buildAuthorizeUrl(config, options, listener.redirectUri(), pkce::challengeFor(verifier), state);
        if (!deps.launchBrowser || !deps.launchBrowser(url))
            return set(fail(T3kError::network, "Couldn't open the system browser."));

        const auto callback = listener.awaitCallback(state, config.callbackTimeoutMs, cancel);
        using Outcome = LoopbackListener::Callback::Outcome;
        switch (callback.outcome)
        {
            case Outcome::code: break;
            case Outcome::denied:
                log("callback: " + callback.error);
                return set(fail(T3kError::deniedByUser, "Sign-in didn't complete (" + callback.error + ")."));
            case Outcome::canceledByUser: return set(fail(T3kError::deniedByUser, "Canceled on TONE3000."));
            case Outcome::timedOut: return set(fail(T3kError::timedOut, "No answer from the browser in time."));
            case Outcome::cancelled: return set(fail(T3kError::cancelled, "Cancelled."));
            case Outcome::failed:
            default: return set(fail(T3kError::network, "The local sign-in listener failed."));
        }
        addSecret(callback.code);
        log("callback received");

        TokenSet tokens;
        bool invalidGrant = false;
        const auto exchanged = tokenRequest(formEncode({ { "grant_type", "authorization_code" },
                                                         { "code", callback.code },
                                                         { "code_verifier", verifier },
                                                         { "redirect_uri", listener.redirectUri() },
                                                         { "client_id", config.publishableKey } }),
                                            {}, cancel, tokens, invalidGrant);
        if (!exchanged.ok())
            return set(exchanged);
        {
            std::lock_guard lock(tokenMutex);
            syncEpochLocked();
            if (!storeTokensLocked(tokens, epoch))
                return set(signedOut());
        }

        result.toneId = parseId(callback.toneId);
        if (result.toneId == 0 && options.prompt.isNotEmpty()) // a plain sign-in (N22) picks no tone
            return set(fail(T3kError::badResponse, "TONE3000 didn't say which tone was picked."));
        return result;
    }

    ToneResult tone(juce::int64 toneId, const CancelToken& cancel)
    {
        ToneResult result;
        if (!isConfigured())
        {
            static_cast<T3kOutcome&>(result) = fail(T3kError::notConfigured, notConfiguredMessage());
            return result;
        }
        juce::var json;
        static_cast<T3kOutcome&>(result) = getJson(config.apiBase + "/tones/" + juce::String(toneId), cancel, json);
        if (!result.ok())
            return result;
        juce::String error;
        if (auto parsed = parseTone(json, error))
            result.tone = *parsed;
        else
            static_cast<T3kOutcome&>(result) = fail(T3kError::badResponse, error);
        return result;
    }

    ModelsResult models(juce::int64 toneId, const CancelToken& cancel)
    {
        ModelsResult result;
        if (!isConfigured())
        {
            static_cast<T3kOutcome&>(result) = fail(T3kError::notConfigured, notConfiguredMessage());
            return result;
        }
        juce::var json;
        static_cast<T3kOutcome&>(result) =
            getJson(config.apiBase + "/models?tone_id=" + juce::String(toneId) + "&page_size=300", cancel, json);
        if (!result.ok())
            return result;
        juce::String error;
        if (auto parsed = parseModels(json, error))
            result.models = *parsed;
        else
            static_cast<T3kOutcome&>(result) = fail(T3kError::badResponse, error);
        return result;
    }

    DownloadResult download(const Model& model, const CancelToken& cancel,
                            std::function<void(juce::int64, juce::int64)> progress)
    {
        DownloadResult result;
        auto set = [&result](const T3kOutcome& o)
        {
            static_cast<T3kOutcome&>(result) = o;
            return result;
        };
        if (!isConfigured())
            return set(fail(T3kError::notConfigured, notConfiguredMessage()));
        if (const auto refusal = checkUrl(model.modelUrl); refusal.isNotEmpty())
            return set(fail(T3kError::hostNotAllowed, "Blocked: " + refusal + "."));

        const auto folder = config.downloadFolder != juce::File()
                                ? config.downloadFolder
                                : juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("umbriel-t3k");
        if (!ensureDirectory(folder))
            return set(fail(T3kError::storeFailed, "Couldn't create the download folder."));
        const auto temp = folder.getChildFile("t3k-" + juce::Uuid().toString() + ".part"); // our name, not the server's

        juce::MemoryBlock bytes;
        {
            auto out = std::make_unique<juce::FileOutputStream>(temp);
            if (!out->openedOk())
                return set(fail(T3kError::storeFailed, "Couldn't create a temporary download file."));
            HttpRequest request;
            request.url = model.modelUrl;
            request.connectTimeoutMs = config.connectTimeoutMs;
            request.deadlineMs = config.downloadDeadlineMs;
            request.maxResponseBytes = state::ModelStore::maxFileBytes;
            juce::int64 lastReported = -1;
            auto onProgress = [this, &lastReported, progress](juce::int64 received, juce::int64 total)
            {
                if (!progress || (lastReported >= 0 && received - lastReported < 64 * 1024 && received != total))
                    return;
                lastReported = received;
                post([progress, received, total] { progress(received, total); });
            };
            PolicyResult sent;
            auto* stream = out.get();
            const auto outcome = authorized(request, cancel,
                                            [stream](const void* data, size_t size) { return stream->write(data, size); },
                                            onProgress, sent);
            out->flush();
            const bool writeFailed = out->getStatus().failed();
            out.reset(); // closed before reading or deleting (Windows can't delete an open file)
            if (!outcome.ok() || writeFailed)
            {
                temp.deleteFile();
                return set(outcome.ok() ? fail(T3kError::storeFailed, "Couldn't write the download to disk.") : outcome);
            }
        }
        const bool read = temp.loadFileAsData(bytes);
        temp.deleteFile();
        if (!read || bytes.getSize() == 0)
            return set(fail(T3kError::wrongType, "The download was empty."));
        if ((juce::int64) bytes.getSize() > state::ModelStore::maxFileBytes)
            return set(fail(T3kError::tooLarge, "The download is larger than the 16 MB limit for a model."));

        const auto extension = sniffModelType(bytes);
        if (extension.isEmpty())
            return set(fail(T3kError::wrongType, "The download isn't a NAM model or a WAV impulse response."));

        const auto sha = state::ModelStore::hashBytes(bytes);
        state::ModelStore::ImportResult imported;
        {
            std::lock_guard lock(importMutex());
            const auto root = config.storeRoot != juce::File() ? config.storeRoot : state::ModelStore::defaultRoot();
            ensureDirectory(root); // the store creates it too, but not robustly against another process doing the same
            state::ModelStore store(root);
            imported = store.importBytes(bytes, extension, displayName(model) + extension, state::sources::tone3000, sha);
        }
        if (!imported.ok())
            return set(fail(T3kError::storeFailed, "Couldn't add the model to the model store: " + imported.error));
        log("model " + juce::String(model.id) + " stored (" + juce::String((juce::int64) bytes.getSize()) + " bytes)");

        result.sha256 = imported.sha256;
        result.file = imported.file;
        result.source = imported.source;
        return result;
    }
};

//==============================================================================
Tone3000Config Tone3000Config::fromEnvironment()
{
    Tone3000Config config;
#ifdef UMBRIEL_T3K_PUBLISHABLE_KEY
    config.publishableKey = juce::String(UMBRIEL_T3K_PUBLISHABLE_KEY).trim();
#endif
    if (config.publishableKey.isEmpty())
        config.publishableKey = juce::SystemStats::getEnvironmentVariable("T3K_PUBLISHABLE_KEY", {}).trim();
    return config;
}

Tone3000Service::Dependencies Tone3000Service::defaultDependencies()
{
    Dependencies deps;
    deps.transport = std::make_shared<JuceTransport>();
    deps.tokens = std::make_shared<SecureStore>();
    deps.launchBrowser = [](const juce::String& url)
    {
        juce::MessageManager::callAsync([url] { juce::URL(url).launchInDefaultBrowser(); });
        return true;
    };
    deps.dispatcher = [](std::function<void()> fn) { juce::MessageManager::callAsync(std::move(fn)); };
    return deps;
}

Tone3000Service::Tone3000Service(Tone3000Config config, Dependencies dependencies)
    : shared(std::make_shared<Shared>()),
      pool(std::make_unique<juce::ThreadPool>(juce::ThreadPoolOptions {}.withThreadName("TONE3000").withNumberOfThreads(3)))
{
    shared->config = std::move(config);
    shared->deps = std::move(dependencies);
    if (!shared->deps.tokens)
        shared->deps.tokens = std::make_shared<MemoryTokenStore>();
    if (!shared->deps.transport)
        shared->deps.transport = std::make_shared<JuceTransport>();
}

Tone3000Service::~Tone3000Service()
{
    {
        // From here on no callback runs, including ones already queued on the dispatcher. A callback running right
        // now on another thread finishes first (we wait for its lock); one that destroys us from inside itself
        // re-enters the recursive lock.
        std::lock_guard lock(shared->lifeMutex);
        shared->alive = false;
    }
    cancelAll();
    // Every job ends within milliseconds of its cancel: the transport interrupts a blocked connect or read, the
    // loopback wait polls every 50 ms. JUCE's ThreadPool destructor force-kills a thread still running after its own
    // timeouts, and killing one inside the OS network stack can leave that stack's locks held for the rest of the host
    // process. So if a job ever outlives this bound, the pool is leaked on purpose instead: its job keeps the shared
    // state alive and ends at its own timeout.
    if (!pool->removeAllJobs(true, 5000))
    {
        shared->log("a request didn't stop in time; leaving its thread to finish on its own");
        [[maybe_unused]] auto* leaked = pool.release();
        return;
    }
    pool.reset();
}

bool Tone3000Service::isConfigured() const { return shared->isConfigured(); }

juce::String Tone3000Service::notConfiguredMessage()
{
    return "TONE3000 isn't configured in this build: set T3K_PUBLISHABLE_KEY (run time) or UMBRIEL_T3K_PUBLISHABLE_KEY "
           "(build time).";
}

bool Tone3000Service::hasStoredSignIn() const
{
    std::unique_lock lock(shared->tokenMutex, std::try_to_lock);
    if (!lock.owns_lock())
        return true; // a refresh is running, so tokens exist; never block the caller on the network
    shared->syncEpochLocked();
    return shared->cached.isValid() || shared->loadStoredTokens().isValid();
}

RequestHandle Tone3000Service::start(std::function<void(const CancelToken&)> job)
{
    CancelToken token;
    int id = 0;
    {
        std::lock_guard lock(shared->activeMutex);
        id = shared->nextId++;
        shared->active.emplace(id, token);
    }
    pool->addJob([s = shared, token, id, job = std::move(job)]
                 {
                     job(token);
                     std::lock_guard lock(s->activeMutex);
                     s->active.erase(id);
                 });
    return RequestHandle(token);
}

RequestHandle Tone3000Service::selectTone(const SelectOptions& options, std::function<void(SelectResult)> done)
{
    return start([s = shared, options, done](const CancelToken& token)
                 {
                     auto result = s->select(options, token);
                     s->post([done, result] { if (done) done(result); });
                 });
}

RequestHandle Tone3000Service::fetchTone(juce::int64 toneId, std::function<void(ToneResult)> done)
{
    return start([s = shared, toneId, done](const CancelToken& token)
                 {
                     auto result = s->tone(toneId, token);
                     s->post([done, result] { if (done) done(result); });
                 });
}

RequestHandle Tone3000Service::fetchModels(juce::int64 toneId, std::function<void(ModelsResult)> done)
{
    return start([s = shared, toneId, done](const CancelToken& token)
                 {
                     auto result = s->models(toneId, token);
                     s->post([done, result] { if (done) done(result); });
                 });
}

RequestHandle Tone3000Service::download(const Model& model, std::function<void(juce::int64, juce::int64)> progress,
                                        std::function<void(DownloadResult)> done)
{
    return start([s = shared, model, progress, done](const CancelToken& token)
                 {
                     auto result = s->download(model, token, progress);
                     s->post([done, result] { if (done) done(result); });
                 });
}

void Tone3000Service::signOut()
{
    // Called from the UI, so it must not wait for tokenMutex: a refresh holds it for a whole network round trip. The
    // epoch bump comes first, so a refresh finishing later can neither store nor hand out its tokens (see
    // storeTokensLocked); then in-flight requests stop and the stored tokens go.
    shared->signOutEpoch.fetch_add(1);
    cancelAll();
    if (shared->deps.tokens)
        shared->deps.tokens->remove();
    // Again after the removal: tokens a request loaded from the store between the first bump and the removal are
    // tagged with the first bump's epoch, so this makes them stale too.
    shared->signOutEpoch.fetch_add(1);
    std::unique_lock lock(shared->tokenMutex, std::try_to_lock);
    if (lock.owns_lock())
        shared->syncEpochLocked(); // otherwise the lock's holder or the next caller drops the stale cache
    shared->log("signed out");
}

void Tone3000Service::cancelAll()
{
    std::lock_guard lock(shared->activeMutex);
    for (auto& [id, token] : shared->active)
        token.cancel();
}

juce::String Tone3000Service::buildAuthorizeUrl(const Tone3000Config& config, const SelectOptions& options,
                                                const juce::String& redirectUri, const juce::String& challenge,
                                                const juce::String& state)
{
    juce::StringArray params;
    auto add = [&params](const char* key, const juce::String& value)
    {
        if (value.isNotEmpty())
            params.add(juce::String(key) + "=" + juce::URL::addEscapeChars(value, true, false));
    };
    add("client_id", config.publishableKey);
    add("redirect_uri", redirectUri);
    add("response_type", "code");
    add("code_challenge", challenge);
    add("code_challenge_method", "S256");
    add("state", state);
    add("prompt", options.prompt);
    if (options.prompt == "load_tone") // N22: re-verify a saved tone (or let the user pick a replacement)
        add("tone_id", options.toneId > 0 ? juce::String(options.toneId) : juce::String());
    if (options.prompt.isNotEmpty()) // the picker's filters; a plain sign-in shows no picker
    {
        add("gears", options.gears);
        add("format", options.format);
        add("architecture", options.architecture);
        add("preview", options.preview ? "true" : "");
        add("menubar", options.menubar ? "true" : "");
    }
    return config.apiBase + "/oauth/authorize?" + params.joinIntoString("&");
}
} // namespace umbriel::net
