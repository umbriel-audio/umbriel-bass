// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

// TONE3000 service (N21): PKCE, loopback redirect, allow-list, tokens, capped downloads into the model store,
// cancellation and unload with requests in flight. Category "Tone3000". No network: every service HTTP exchange goes
// to a scripted transport; the only sockets are on 127.0.0.1 (the loopback listener, and a local HTTP server that
// stalls on purpose for the production transport's cancel tests).

#include <atomic>
#include <cmath>
#include <condition_variable>
#include <cstring>
#include <map>
#include <mutex>
#include <thread>
#include <vector>

#include <juce_audio_processors/juce_audio_processors.h>

#include "PluginProcessor.h"
#include "net/HostPolicy.h"
#include "net/LoopbackListener.h"
#include "net/Pkce.h"
#include "net/SecureStore.h"
#include "net/Tone3000Service.h"
#include "state/ModelStore.h"

#if !JUCE_WINDOWS && !(JUCE_MAC || JUCE_IOS)
    #include <sys/stat.h>
#endif

// Sanitizers slow everything several-fold, so timing budgets only apply to plain Release builds.
#if defined(__has_feature)
    #if __has_feature(address_sanitizer) || __has_feature(realtime_sanitizer)
        #define UMBRIEL_SANITIZED_BUILD 1
    #endif
#endif
#ifndef UMBRIEL_SANITIZED_BUILD
    #define UMBRIEL_SANITIZED_BUILD 0
#endif

namespace
{
namespace net = umbriel::net;
namespace state = umbriel::state;
using net::HttpRequest;
using net::HttpResponse;
using net::T3kError;

#if defined(NDEBUG) && !defined(__SANITIZE_ADDRESS__) && !UMBRIEL_SANITIZED_BUILD
constexpr double promptMs = 1000.0;
#else
constexpr double promptMs = 10000.0; // a safety net only; sanitized and Debug builds are much slower
#endif
// Far below the transport tests' 20 s receive timeout, far above any real cancel latency even in sanitized builds:
// it tells "interrupted" apart from "ran into the timeout", so it isn't a speed budget.
constexpr double interruptedWithinMs = 5000.0;

const juce::File exampleModels { UMBRIEL_EXAMPLE_MODELS };
const juce::File t3kFixtures { UMBRIEL_T3K_FIXTURES };

const juce::File& scratch()
{
    static const auto dir = []
    {
        auto d = juce::File::getSpecialLocation(juce::File::tempDirectory)
                     .getChildFile("umbriel-t3k-tests-" + juce::Uuid().toDashedString());
        d.createDirectory();
        return d;
    }();
    return dir;
}

juce::File freshFolder(const juce::String& prefix)
{
    return scratch().getChildFile(prefix + "-" + juce::Uuid().toDashedString());
}

double now() { return juce::Time::getMillisecondCounterHiRes(); }

juce::MemoryBlock fileBytes(const juce::File& file)
{
    juce::MemoryBlock block;
    file.loadFileAsData(block);
    return block;
}

juce::MemoryBlock textBytes(const juce::String& text)
{
    return juce::MemoryBlock(text.toRawUTF8(), text.getNumBytesAsUTF8());
}

juce::String queryParam(const juce::String& urlOrBody, const juce::String& key)
{
    const auto query = urlOrBody.containsChar('?') ? urlOrBody.fromFirstOccurrenceOf("?", false, false) : urlOrBody;
    for (const auto& pair : juce::StringArray::fromTokens(query, "&", ""))
        if (pair.upToFirstOccurrenceOf("=", false, false) == key)
            return juce::URL::removeEscapeChars(pair.fromFirstOccurrenceOf("=", false, false).replaceCharacter('+', ' '));
    return {};
}

//==============================================================================
// The scripted transport: a handler answers each request; every request is recorded. It keeps the Transport
// contract (no redirects followed, cap enforced while streaming, only 2xx bodies to the sink, cancel per chunk).
struct ScriptedTransport : net::Transport
{
    using Handler = std::function<HttpResponse(const HttpRequest&, const net::CancelToken&)>;

    Handler handler;
    std::mutex mutex;
    std::vector<HttpRequest> requests;
    std::atomic<juce::int64> lastBytesStreamed { 0 };
    // Plays a response that had fully arrived before a cancel: the scripted body streams regardless of the token.
    std::atomic<bool> ignoreCancelWhileStreaming { false };

    static HttpResponse respond(int status, const juce::MemoryBlock& body, const juce::StringPairArray& headers = {})
    {
        HttpResponse r;
        r.failure = HttpResponse::Failure::none;
        r.status = status;
        // JUCE's MemoryBlock::operator= memcpy's from null for an empty block (UBSan); its copy constructor doesn't.
        if (body.getSize() > 0)
            r.body = body;
        r.headers = headers;
        return r;
    }
    static HttpResponse json(int status, const juce::String& text) { return respond(status, textBytes(text)); }
    static HttpResponse redirect(const juce::String& location)
    {
        juce::StringPairArray headers;
        headers.set("Location", location);
        return respond(302, {}, headers);
    }
    static HttpResponse stallUntilCancelled(const net::CancelToken& cancel, std::atomic<int>* entered = nullptr)
    {
        if (entered != nullptr)
            ++*entered;
        while (!cancel.isCancelled())
            juce::Thread::sleep(2);
        HttpResponse r;
        r.failure = HttpResponse::Failure::cancelled;
        return r;
    }

    std::vector<HttpRequest> recorded()
    {
        std::lock_guard lock(mutex);
        return requests;
    }
    int count(const juce::String& urlPart)
    {
        int n = 0;
        for (const auto& r : recorded())
            n += r.url.contains(urlPart) ? 1 : 0;
        return n;
    }

    HttpResponse perform(const HttpRequest& request, const net::CancelToken& cancel, const net::BodySink& sink,
                         const net::ProgressFn& progress) override
    {
        {
            std::lock_guard lock(mutex);
            requests.push_back(request);
        }
        if (cancel.isCancelled())
        {
            HttpResponse r;
            r.failure = HttpResponse::Failure::cancelled;
            return r;
        }
        auto scripted = handler ? handler(request, cancel) : json(500, "{}");
        if (!scripted.arrived())
            return scripted;

        // Stream the scripted body as a real transport would: chunks, cap, sink for 2xx, cancel per chunk.
        HttpResponse out = scripted;
        out.body.reset();
        const bool toSink = sink != nullptr && scripted.status >= 200 && scripted.status < 300;
        const auto* data = static_cast<const char*>(scripted.body.getData());
        const auto total = (juce::int64) scripted.body.getSize();
        juce::int64 done = 0;
        lastBytesStreamed = 0;
        while (done < total)
        {
            if (cancel.isCancelled() && !ignoreCancelWhileStreaming)
            {
                out.failure = HttpResponse::Failure::cancelled;
                return out;
            }
            const auto chunk = juce::jmin((juce::int64) 65536, total - done);
            if (done + chunk > request.maxResponseBytes)
            {
                out.failure = HttpResponse::Failure::tooLarge;
                return out;
            }
            if (toSink)
            {
                if (!sink(data + done, (size_t) chunk))
                {
                    out.failure = HttpResponse::Failure::sinkFailed;
                    return out;
                }
            }
            else
            {
                out.body.append(data + done, (size_t) chunk);
            }
            done += chunk;
            lastBytesStreamed = done;
            if (progress)
                progress(done, total);
        }
        return out;
    }
};

// Callbacks land here; the test thread drains them, standing in for the message thread.
struct Queue
{
    std::mutex mutex;
    std::vector<std::function<void()>> items;

    net::Tone3000Service::Dispatcher dispatcher()
    {
        return [this](std::function<void()> fn)
        {
            std::lock_guard lock(mutex);
            items.push_back(std::move(fn));
        };
    }
    int pending()
    {
        std::lock_guard lock(mutex);
        return (int) items.size();
    }
    int drain()
    {
        std::vector<std::function<void()>> batch;
        {
            std::lock_guard lock(mutex);
            batch.swap(items);
        }
        for (auto& fn : batch)
            fn();
        return (int) batch.size();
    }
    template <typename Predicate>
    bool drainUntil(Predicate done, double timeoutMs = 10000.0)
    {
        const auto end = now() + timeoutMs;
        while (now() < end)
        {
            drain();
            if (done())
                return true;
            juce::Thread::sleep(2);
        }
        drain();
        return done();
    }
};

// Plays the browser: answers the authorize URL by calling the loopback redirect from another thread.
struct FakeBrowser
{
    std::mutex mutex;
    std::vector<std::thread> threads;
    juce::StringArray opened;
    std::function<juce::StringArray(const juce::String& redirect, const juce::String& state)> targets;
    juce::StringArray statusLines;

    ~FakeBrowser() { join(); }
    void join()
    {
        std::vector<std::thread> running;
        {
            std::lock_guard lock(mutex);
            running.swap(threads);
        }
        for (auto& t : running)
            t.join();
    }

    net::Tone3000Service::BrowserLauncher launcher()
    {
        return [this](const juce::String& url)
        {
            std::lock_guard lock(mutex);
            opened.add(url);
            if (targets)
            {
                const auto redirect = queryParam(url, "redirect_uri");
                const auto list = targets(redirect, queryParam(url, "state"));
                threads.emplace_back([this, redirect, list]
                                     {
                                         for (const auto& target : list)
                                         {
                                             const auto line = get(redirect, target);
                                             std::lock_guard l(mutex);
                                             statusLines.add(line);
                                         }
                                     });
            }
            return true;
        };
    }

    // GET http://127.0.0.1:<port><pathAndQuery>; returns the response's status line, or "NO CONNECTION"/"NO RESPONSE".
    static juce::String get(const juce::String& redirectUri, const juce::String& pathAndQuery)
    {
        const auto port = redirectUri.fromFirstOccurrenceOf("127.0.0.1:", false, false).getIntValue();
        juce::StreamingSocket socket;
        if (!socket.connect("127.0.0.1", port, 2000))
            return "NO CONNECTION";
        const auto request = "GET " + pathAndQuery + " HTTP/1.1\r\nHost: 127.0.0.1\r\n\r\n";
        if (socket.write(request.toRawUTF8(), (int) request.getNumBytesAsUTF8()) < 0)
            return "NO CONNECTION";
        juce::MemoryBlock reply;
        const auto end = now() + 4000.0;
        char buffer[1024];
        while (now() < end)
        {
            const int ready = socket.waitUntilReady(true, 50);
            if (ready < 0)
                break;
            if (ready == 0)
                continue;
            const int got = socket.read(buffer, (int) sizeof(buffer), false);
            if (got <= 0)
                break;
            reply.append(buffer, (size_t) got);
        }
        const auto text = reply.toString();
        return text.isEmpty() ? juce::String("NO RESPONSE") : text.upToFirstOccurrenceOf("\r\n", false, false);
    }
};

// Plays a blocking OS call (a WinINet read): it never polls the token and wakes only through its cancel callback,
// or after a safety timeout so a broken build fails instead of hanging.
struct Blocker
{
    juce::WaitableEvent woken { true }; // manual reset: one cancel may wake several blocked requests
    std::atomic<int> entered { 0 };
    std::atomic<bool> wokenByCancel { false };

    static HttpResponse block(const net::CancelToken& cancel, const std::shared_ptr<Blocker>& b)
    {
        ++b->entered;
        {
            const auto registration = cancel.onCancel([b]
                                                      {
                                                          b->wokenByCancel = true;
                                                          b->woken.signal();
                                                      });
            b->woken.wait(15000);
        }
        HttpResponse r;
        r.failure = HttpResponse::Failure::cancelled;
        return r;
    }
};

// A one-connection HTTP server on 127.0.0.1 for the production transport: reads the request, writes `reply`, then
// either closes or holds the connection open without another byte until it's destroyed (a stalled server).
struct LoopbackHttpServer
{
    juce::StreamingSocket listener;
    std::thread thread;
    juce::String reply;
    bool closeAfterReply = false;
    std::atomic<bool> stop { false }, gotRequest { false }, replied { false };

    bool start(const juce::String& replyText, bool closeWhenSent)
    {
        reply = replyText;
        closeAfterReply = closeWhenSent;
        if (!listener.createListener(0, "127.0.0.1"))
            return false;
        thread = std::thread([this] { run(); });
        return true;
    }
    juce::String url() const { return "http://127.0.0.1:" + juce::String(listener.getBoundPort()) + "/stall"; }

    template <typename Predicate>
    static bool waitFor(Predicate done, double timeoutMs)
    {
        const auto end = now() + timeoutMs;
        while (!done() && now() < end)
            juce::Thread::sleep(2);
        return done();
    }

    void run()
    {
        std::unique_ptr<juce::StreamingSocket> client;
        while (!stop && client == nullptr)
            if (listener.waitUntilReady(true, 20) > 0)
                client.reset(listener.waitForNextConnection());
        if (client == nullptr)
            return;
        juce::MemoryBlock request;
        char buffer[1024];
        while (!stop && !request.toString().contains("\r\n\r\n"))
        {
            const int ready = client->waitUntilReady(true, 20);
            if (ready < 0)
                return;
            if (ready == 0)
                continue;
            const int got = client->read(buffer, (int) sizeof(buffer), false);
            if (got <= 0)
                return;
            request.append(buffer, (size_t) got);
        }
        gotRequest = true;
        if (reply.isNotEmpty())
            client->write(reply.toRawUTF8(), (int) reply.getNumBytesAsUTF8());
        replied = true;
        if (closeAfterReply)
        {
            client->close();
            return;
        }
        while (!stop)
            juce::Thread::sleep(5);
    }

    ~LoopbackHttpServer()
    {
        stop = true;
        if (thread.joinable())
            thread.join();
        listener.close();
    }
};

// A memory token store that runs hooks inside save() (before the value lands), load() (after the value is read) and
// remove() (before it goes): lets a test land a sign-out exactly while a refresh is storing its tokens, or a request
// load the stored tokens in the middle of a sign-out.
// The hooks are set from the test thread while a pool thread may be calling them, so each is set and read under a lock
// (a call runs a copy, outside the lock).
struct HookedTokenStore : net::MemoryTokenStore
{
    using Hook = std::function<void()>;
    void setBeforeSave(Hook hook) { set(beforeSave, std::move(hook)); }
    void setAfterLoad(Hook hook) { set(afterLoad, std::move(hook)); }
    void setBeforeRemove(Hook hook) { set(beforeRemove, std::move(hook)); }

    bool save(const juce::String& secret) override
    {
        run(beforeSave);
        return net::MemoryTokenStore::save(secret);
    }
    juce::String load() override
    {
        auto value = net::MemoryTokenStore::load();
        run(afterLoad);
        return value;
    }
    bool remove() override
    {
        run(beforeRemove);
        return net::MemoryTokenStore::remove();
    }

private:
    void set(Hook& slot, Hook hook)
    {
        std::lock_guard lock(hookMutex);
        slot = std::move(hook);
    }
    void run(const Hook& slot)
    {
        Hook hook;
        {
            std::lock_guard lock(hookMutex);
            hook = slot;
        }
        if (hook)
            hook();
    }
    std::mutex hookMutex;
    Hook beforeSave, afterLoad, beforeRemove;
};

// How long a test waits for another thread to reach a point it scripted (a refresh in flight, a save, a removal).
// Generous on purpose: on a loaded machine (several gate runs at once) a ready thread can wait seconds for a core, and
// a 5 s wait then failed with nothing wrong. A thread that never gets there still fails the test, only later.
constexpr int progressWaitMs = 60000;

juce::String tokenJson(const juce::String& access, const juce::String& refresh, int expiresIn = 3600)
{
    return "{\"access_token\":\"" + access + "\",\"refresh_token\":\"" + refresh
           + "\",\"token_type\":\"bearer\",\"expires_in\":" + juce::String(expiresIn) + ",\"scope\":\"\"}";
}

// A service wired to a scripted transport, a memory token store, a fake browser and a drainable queue.
struct Rig
{
    std::shared_ptr<ScriptedTransport> transport = std::make_shared<ScriptedTransport>();
    std::shared_ptr<net::MemoryTokenStore> tokens = std::make_shared<net::MemoryTokenStore>();
    FakeBrowser browser;
    Queue queue;
    std::mutex logMutex;
    juce::StringArray logLines;
    net::Tone3000Config config;
    std::unique_ptr<net::Tone3000Service> service;

    explicit Rig(const juce::String& key = "pk_test_fixture")
    {
        config.publishableKey = key;
        config.storeRoot = freshFolder("store");
        config.downloadFolder = freshFolder("downloads");
        config.callbackTimeoutMs = 5000;
    }

    net::Tone3000Service& make()
    {
        net::Tone3000Service::Dependencies deps;
        deps.transport = transport;
        deps.tokens = tokens;
        deps.launchBrowser = browser.launcher();
        deps.dispatcher = queue.dispatcher();
        deps.log = [this](const juce::String& line)
        {
            std::lock_guard lock(logMutex);
            logLines.add(line);
        };
        service = std::make_unique<net::Tone3000Service>(config, deps);
        return *service;
    }

    void signIn(const juce::String& access = "ACCESS-valid-0001", const juce::String& refresh = "REFRESH-valid-0001",
                juce::int64 expiresAtMs = juce::Time::currentTimeMillis() + 3600 * 1000)
    {
        net::TokenSet set;
        set.accessToken = access;
        set.refreshToken = refresh;
        set.expiresAtMs = expiresAtMs;
        tokens->save(set.toJson());
    }

    juce::StringArray logs()
    {
        std::lock_guard lock(logMutex);
        return logLines;
    }

    ~Rig()
    {
        service.reset();
        browser.join();
    }
};

net::Model modelAt(const juce::String& url, const juce::String& name = "Gain 3")
{
    net::Model m;
    m.id = 555;
    m.toneId = 84925;
    m.name = name;
    m.modelUrl = url;
    return m;
}

const juce::String goodModelUrl { "https://www.tone3000.com/api/v1/models/555/download" };

// Every file under a folder, recursively.
juce::Array<juce::File> filesUnder(const juce::File& folder)
{
    return folder.findChildFiles(juce::File::findFiles, true, "*");
}

// Captures juce::Logger output while alive (the service must never write secrets anywhere, including there).
struct CapturingLogger : juce::Logger
{
    juce::StringArray lines;
    std::mutex mutex;
    juce::Logger* previous = juce::Logger::getCurrentLogger();
    CapturingLogger() { juce::Logger::setCurrentLogger(this); }
    ~CapturingLogger() override { juce::Logger::setCurrentLogger(previous); }
    void logMessage(const juce::String& message) override
    {
        std::lock_guard lock(mutex);
        lines.add(message);
    }
};

//==============================================================================
class Tone3000Tests : public juce::UnitTest
{
public:
    Tone3000Tests() : juce::UnitTest("TONE3000 service", "Tone3000") {}

    void runTest() override
    {
        pkceTests();
        cancelTokenTests();
        transportTests();
        allowListTests();
        loopbackTests();
        selectFlowTests();
        tokenTests();
        metadataTests();
        downloadTests();
        lifecycleTests();
        secureStoreTests();
        noSecretsInLogsTest();
        scratch().deleteRecursively();
    }

private:
    //--------------------------------------------------------------------------
    void cancelTokenTests()
    {
        beginTest("CancelToken: callbacks run once, at once when already cancelled, never after unregistering");
        {
            net::CancelToken token;
            const auto copy = token; // copies share the flag and the callbacks
            int calls = 0, dropped = 0;
            const auto kept = token.onCancel([&calls] { ++calls; });
            {
                const auto gone = token.onCancel([&dropped] { ++dropped; });
            }
            expect(!token.isCancelled() && calls == 0);
            copy.cancel();
            copy.cancel();
            expect(token.isCancelled());
            expectEquals(calls, 1, "a callback runs exactly once");
            expectEquals(dropped, 0, "an unregistered callback never runs");
            int late = 0;
            const auto after = token.onCancel([&late] { ++late; });
            expectEquals(late, 1, "registering on a cancelled token runs the callback right away");
        }
        {
            // Unregistering waits for a callback that's running right now on the cancelling thread, so whatever the
            // callback touches (a stream) can be destroyed safely afterwards.
            net::CancelToken token;
            juce::WaitableEvent started;
            std::atomic<bool> finished { false };
            auto registration = std::make_unique<net::CancelToken::Registration>(token.onCancel(
                [&]
                {
                    started.signal();
                    juce::Thread::sleep(200);
                    finished = true;
                }));
            std::thread canceller([&token] { token.cancel(); });
            expect(started.wait(5000), "precondition: the callback should start");
            registration.reset();
            expect(finished.load(), "unregistering returned while the callback was still running");
            canceller.join();
        }
    }

    //--------------------------------------------------------------------------
    // The production transport against a local server: proves a cancel interrupts a blocked connect or read. Without
    // that, WinINet applies the connect timeout (20 s here) to every receive and the call sits there that long.
    void transportTests()
    {
        beginTest("JuceTransport: a complete response over loopback arrives intact");
        {
            LoopbackHttpServer server;
            expect(server.start("HTTP/1.1 200 OK\r\nContent-Length: 5\r\nConnection: close\r\n\r\nhello", true),
                   "precondition: loopback server");
            net::JuceTransport transport;
            HttpRequest request;
            request.url = server.url();
            const auto response = transport.perform(request, {}, {}, {});
            expect(response.arrived(), "failure " + juce::String((int) response.failure));
            expectEquals(response.status, 200);
            expectEquals(response.body.toString(), juce::String("hello"));
        }

        const auto stalled = [this](const juce::String& reply, const juce::String& phase)
        {
            LoopbackHttpServer server;
            expect(server.start(reply, false), "precondition: loopback server");
            net::JuceTransport transport;
            HttpRequest request;
            request.url = server.url();
            request.connectTimeoutMs = 20000;
            request.deadlineMs = 60000;
            net::CancelToken cancel;
            HttpResponse response;
            std::atomic<bool> finished { false };
            std::thread client([&]
                               {
                                   response = transport.perform(request, cancel, {}, {});
                                   finished = true;
                               });
            expect(LoopbackHttpServer::waitFor([&] { return server.replied.load(); }, 10000.0),
                   "precondition: the request should reach the server (" + phase + ")");
            juce::Thread::sleep(300); // let the client settle into its blocking call
            expect(!finished.load(), "precondition: the request should be stalled (" + phase + ")");
            const auto start = now();
            cancel.cancel();
            LoopbackHttpServer::waitFor([&] { return finished.load(); }, 30000.0);
            const auto took = now() - start;
            client.join();
            expect(response.failure == HttpResponse::Failure::cancelled,
                   phase + ": expected cancelled, got failure " + juce::String((int) response.failure));
            expect(took < interruptedWithinMs, phase + ": the cancel took " + juce::String(took, 0) + " ms");
        };

        beginTest("JuceTransport: a cancel interrupts a server stalled before its headers");
        stalled({}, "headers");

        beginTest("JuceTransport: a cancel interrupts a body stalled mid-transfer");
        stalled("HTTP/1.1 200 OK\r\nContent-Length: 1000000\r\n\r\n" + juce::String::repeatedString("x", 1000), "body");

        beginTest("JuceTransport: a body cut short of its Content-Length is incomplete, never complete");
        {
            LoopbackHttpServer server;
            expect(server.start("HTTP/1.1 200 OK\r\nContent-Length: 2000\r\nConnection: close\r\n\r\n"
                                    + juce::String::repeatedString("y", 100),
                                true),
                   "precondition: loopback server");
            net::JuceTransport transport;
            HttpRequest request;
            request.url = server.url();
            request.connectTimeoutMs = 5000;
            const auto response = transport.perform(request, {}, {}, {});
            expect(server.gotRequest.load(), "precondition: the request should reach the server");
            expect(response.failure == HttpResponse::Failure::incomplete,
                   "expected incomplete, got failure " + juce::String((int) response.failure));
        }
    }

    //--------------------------------------------------------------------------
    void pkceTests()
    {
        beginTest("PKCE: RFC 7636 Appendix B vector, verifier shape, OS CSPRNG");
        {
            // RFC 7636 Appendix B: these 32 octets -> this verifier -> this S256 challenge.
            static const unsigned char octets[32] = { 116, 24, 223, 180, 151, 153, 224, 37, 79, 250, 96,
                                                      125, 216, 173, 187, 186, 22, 212, 37, 77, 105, 214,
                                                      191, 240, 91, 88, 5, 88, 83, 132, 141, 121 };
            auto fixed = [](void* dest, size_t n)
            {
                std::memcpy(dest, octets, juce::jmin(n, sizeof(octets)));
                return true;
            };
            const auto verifier = net::pkce::createVerifier(fixed);
            expectEquals(verifier, juce::String("dBjftJeZ4CVP-mB92K27uhbUJU1p1r_wW1gFWFOEjXk"));
            expectEquals(net::pkce::challengeFor(verifier), juce::String("E9Melhoa2OwvFrEMTJguCHaoeK1t8URWbuGJSstw-cM"));

            // A failing random source yields nothing usable (sign-in then refuses to start).
            expect(net::pkce::createVerifier([](void*, size_t) { return false; }).isEmpty());
            expect(net::pkce::createState([](void*, size_t) { return false; }).isEmpty());

            // The default source is the OS CSPRNG: reseeding juce::Random (which a weak implementation would use)
            // must not repeat a verifier or a state.
            juce::StringArray seen;
            for (int i = 0; i < 64; ++i)
            {
                juce::Random::getSystemRandom().setSeed(1234);
                const auto v = net::pkce::createVerifier();
                expect(net::pkce::isValidVerifier(v) && v.length() == 43, "verifier shape: " + juce::String(v.length()));
                expect(!seen.contains(v), "a verifier repeated after reseeding juce::Random");
                seen.add(v);
                juce::Random::getSystemRandom().setSeed(1234);
                const auto s = net::pkce::createState();
                expect(s.length() == 43 && !seen.contains(s), "state repeated or malformed");
                seen.add(s);
            }
#if JUCE_WINDOWS
            expectEquals(juce::String(net::pkce::osSecureRandomName()), juce::String("BCryptGenRandom"));
#elif JUCE_MAC
            expectEquals(juce::String(net::pkce::osSecureRandomName()), juce::String("arc4random_buf"));
#else
            expectEquals(juce::String(net::pkce::osSecureRandomName()), juce::String("getrandom"));
#endif
            expect(!net::pkce::constantTimeEquals("abc", "abd") && net::pkce::constantTimeEquals("abc", "abc")
                   && !net::pkce::constantTimeEquals("", ""));
        }

        beginTest("Authorize URL: S256 challenge, state, loopback redirect, Select prompt, key from config");
        {
            net::Tone3000Config config;
            config.publishableKey = "pk_test_fixture";
            const auto url = net::Tone3000Service::buildAuthorizeUrl(config, {}, "http://127.0.0.1:5555/callback",
                                                                     "CHALLENGE", "STATE");
            expect(url.startsWith("https://www.tone3000.com/api/v1/oauth/authorize?"));
            expectEquals(queryParam(url, "client_id"), juce::String("pk_test_fixture"));
            expectEquals(queryParam(url, "redirect_uri"), juce::String("http://127.0.0.1:5555/callback"));
            expectEquals(queryParam(url, "response_type"), juce::String("code"));
            expectEquals(queryParam(url, "code_challenge"), juce::String("CHALLENGE"));
            expectEquals(queryParam(url, "code_challenge_method"), juce::String("S256"));
            expectEquals(queryParam(url, "state"), juce::String("STATE"));
            expectEquals(queryParam(url, "prompt"), juce::String("select_tone"));
            expectEquals(queryParam(url, "format"), juce::String("nam"));
        }
    }

    //--------------------------------------------------------------------------
    void allowListTests()
    {
        beginTest("Allow-list: only HTTPS to tone3000.com hosts, strict parsing");
        {
            for (const auto* ok : { "https://www.tone3000.com/api/v1/tones/1", "https://tone3000.com/x",
                                    "https://cdn.tone3000.com/models/1.nam", "https://WWW.TONE3000.COM/api",
                                    "https://www.tone3000.com:443/api" })
                expect(net::checkUrl(ok).isEmpty(), juce::String("should be allowed: ") + ok);

            for (const auto* bad : { "http://www.tone3000.com/api", "https://tone3000.com.evil.example/x",
                                     "https://eviltone3000.com/x", "https://www.tone3000.com@evil.example/x",
                                     "https://evil.example\\@www.tone3000.com/x", "https://www.tone3000.com:8443/x",
                                     "https://127.0.0.1/x", "https://www.tone3000.com%2eevil.example/x",
                                     "ftp://www.tone3000.com/x", "https://www.tone3000.com./x", "https:///x",
                                     "https://-x.tone3000.com/x", "https://evil.example/www.tone3000.com",
                                     "https://www.tone3000.com /x", "//www.tone3000.com/x" })
                expect(net::checkUrl(bad).isNotEmpty(), juce::String("should be refused: ") + bad);

            expectEquals(net::resolveLocation("https://www.tone3000.com/api/v1/models/1", "/files/a.nam"),
                         juce::String("https://www.tone3000.com/files/a.nam"));
            expectEquals(net::resolveLocation("https://www.tone3000.com/api/v1/models/1", "//cdn.example/a"),
                         juce::String("https://cdn.example/a"));
        }

        beginTest("Allow-list: off-list model URLs and redirects never get a request or the token");
        {
            Rig rig;
            rig.signIn();
            auto& service = rig.make();
            rig.transport->handler = [](const HttpRequest& r, const net::CancelToken&)
            {
                if (r.url.contains("/models/555/download"))
                    return ScriptedTransport::redirect("https://storage.example.com/bucket/555.nam");
                if (r.url.contains("/models/556/download"))
                    return ScriptedTransport::redirect("http://www.tone3000.com/files/556.nam");
                return ScriptedTransport::respond(200, fileBytes(exampleModels.getChildFile("A2.nam")));
            };

            std::map<juce::String, net::DownloadResult> results;
            for (const auto& url : { juce::String("https://evil.example/model.nam"), juce::String("http://www.tone3000.com/m.nam"),
                                     goodModelUrl, juce::String("https://www.tone3000.com/api/v1/models/556/download") })
                service.download(modelAt(url), {}, [&results, url](net::DownloadResult r) { results[url] = r; });
            expect(rig.queue.drainUntil([&] { return results.size() == 4; }), "downloads didn't finish");

            for (const auto& [url, result] : results)
                expect(result.error == T3kError::hostNotAllowed, "should be blocked: " + url + " (" + result.message + ")");
            expectEquals(rig.transport->count("evil.example"), 0, "an off-list model URL must never be requested");
            expectEquals(rig.transport->count("http://"), 0, "plain HTTP must never be requested");
            for (const auto& r : rig.transport->recorded())
            {
                expect(net::isAllowedHost(net::parseUrl(r.url).host), "a request left the allow-list: " + r.url);
                expect(r.url.startsWith("https://"), "a non-HTTPS request was sent: " + r.url);
            }
            expectEquals(rig.transport->count("storage.example.com"), 0, "the token followed an off-list redirect");
            expect(filesUnder(rig.config.storeRoot).isEmpty(), "nothing may reach the store");

            // An on-list redirect is followed, with the token, to the end.
            rig.transport->handler = [](const HttpRequest& r, const net::CancelToken&)
            {
                if (r.url.contains("/models/555/download"))
                    return ScriptedTransport::redirect("https://files.tone3000.com/555.nam");
                return ScriptedTransport::respond(200, fileBytes(exampleModels.getChildFile("A2.nam")));
            };
            net::DownloadResult followed;
            bool done = false;
            service.download(modelAt(goodModelUrl), {}, [&](net::DownloadResult r) { followed = r; done = true; });
            expect(rig.queue.drainUntil([&] { return done; }));
            expect(followed.ok(), followed.message);
            const auto last = rig.transport->recorded().back();
            expectEquals(last.url, juce::String("https://files.tone3000.com/555.nam"));
            expect(last.headers["Authorization"].startsWith("Bearer "), "on-list hops carry the token");
        }
    }

    //--------------------------------------------------------------------------
    void loopbackTests()
    {
        beginTest("Loopback: accepts exactly one valid callback; other paths and wrong states are rejected");
        {
            net::LoopbackListener listener;
            expect(listener.open() && listener.getPort() > 0, "listener should bind 127.0.0.1");
            const auto redirect = listener.redirectUri();
            expect(redirect.startsWith("http://127.0.0.1:"));

            juce::StringArray lines;
            std::thread client([&]
                               {
                                   lines.add(FakeBrowser::get(redirect, "/favicon.ico"));
                                   lines.add(FakeBrowser::get(redirect, "/callback?code=EVIL&state=WRONG&tone_id=1"));
                                   lines.add(FakeBrowser::get(redirect, "/callback?code=EVIL&state=GOOD-STATE&state=GOOD-STATE"));
                                   lines.add(FakeBrowser::get(redirect, "/callback?code=EVIL&tone_id=1"));
                                   lines.add(FakeBrowser::get(redirect, "/callback?code=THE-CODE&state=GOOD-STATE&tone_id=84925"));
                                   lines.add(FakeBrowser::get(redirect, "/callback?code=SECOND&state=GOOD-STATE&tone_id=2"));
                               });
            const auto result = listener.awaitCallback("GOOD-STATE", 10000, {});
            client.join();

            expect(result.outcome == net::LoopbackListener::Callback::Outcome::code, "a valid callback should succeed");
            expectEquals(result.code, juce::String("THE-CODE"), "only the valid callback's code is taken");
            expectEquals(result.toneId, juce::String("84925"));
            expectEquals(listener.getRejectedCount(), 4);
            expect(lines[0].contains("404") && lines[1].contains("400") && lines[2].contains("400")
                       && lines[3].contains("400") && lines[4].contains("200"),
                   lines.joinIntoString(" | "));
            expect(!lines[5].contains("200"), "a second callback must find nothing listening: " + lines[5]);
        }

        beginTest("Loopback: times out, and a cancel ends the wait promptly");
        {
            net::LoopbackListener listener;
            expect(listener.open());
            auto start = now();
            const auto timedOut = listener.awaitCallback("STATE", 200, {});
            expect(timedOut.outcome == net::LoopbackListener::Callback::Outcome::timedOut);
            expect(now() - start >= 190.0 && now() - start < 200.0 + promptMs,
                   "timeout took " + juce::String(now() - start) + " ms");
            expect(!FakeBrowser::get(listener.redirectUri(), "/callback?code=X&state=STATE").contains("200"),
                   "closed after the timeout");

            net::LoopbackListener second;
            expect(second.open());
            net::CancelToken cancel;
            std::thread canceller([cancel]
                                  {
                                      juce::Thread::sleep(100);
                                      cancel.cancel();
                                  });
            start = now();
            const auto cancelled = second.awaitCallback("STATE", 60000, cancel);
            canceller.join();
            expect(cancelled.outcome == net::LoopbackListener::Callback::Outcome::cancelled);
            expect(now() - start < 100.0 + promptMs, "cancel took " + juce::String(now() - start) + " ms");
        }
    }

    //--------------------------------------------------------------------------
    void selectFlowTests()
    {
        beginTest("Select flow: PKCE round trip, code exchanged once, tokens stored, picked tone returned");
        {
            Rig rig;
            rig.browser.targets = [](const juce::String&, const juce::String& state)
            {
                return juce::StringArray { "/callback?code=CODE-select-0001&state=" + state + "&tone_id=84925" };
            };
            rig.transport->handler = [](const HttpRequest& r, const net::CancelToken&)
            {
                if (r.url.endsWith("/oauth/token"))
                    return ScriptedTransport::json(200, tokenJson("ACCESS-select-0001", "REFRESH-select-0001"));
                return ScriptedTransport::json(404, "{}");
            };
            auto& service = rig.make();
            net::SelectResult result;
            bool done = false;
            service.selectTone({}, [&](net::SelectResult r) { result = r; done = true; });
            expect(rig.queue.drainUntil([&] { return done; }), "select didn't finish");
            expect(result.ok(), result.message);
            expectEquals(result.toneId, (juce::int64) 84925);

            expectEquals(rig.browser.opened.size(), 1);
            const auto opened = rig.browser.opened[0];
            const auto requests = rig.transport->recorded();
            expectEquals((int) requests.size(), 1, "exactly one request: the code exchange");
            const auto body = requests[0].body.toString();
            expectEquals(requests[0].method, juce::String("POST"));
            expectEquals(requests[0].contentType, juce::String("application/x-www-form-urlencoded"));
            expectEquals(queryParam(body, "grant_type"), juce::String("authorization_code"));
            expectEquals(queryParam(body, "code"), juce::String("CODE-select-0001"));
            expectEquals(queryParam(body, "client_id"), juce::String("pk_test_fixture"));
            expectEquals(queryParam(body, "redirect_uri"), queryParam(opened, "redirect_uri"));
            const auto verifier = queryParam(body, "code_verifier");
            expect(net::pkce::isValidVerifier(verifier), "verifier sent");
            expectEquals(net::pkce::challengeFor(verifier), queryParam(opened, "code_challenge"),
                         "the verifier must match the challenge the browser got");
            expect(opened.contains("code_challenge_method=S256"));
            expect(!opened.contains(verifier), "the verifier itself never goes to the browser");

            const auto stored = net::TokenSet::fromJson(rig.tokens->load());
            expectEquals(stored.accessToken, juce::String("ACCESS-select-0001"));
            expectEquals(stored.refreshToken, juce::String("REFRESH-select-0001"));
            expect(service.hasStoredSignIn());
        }

        beginTest("Select flow: a callback with the wrong state is never exchanged");
        {
            Rig rig;
            rig.config.callbackTimeoutMs = 1500;
            rig.browser.targets = [](const juce::String&, const juce::String& state)
            {
                return juce::StringArray { "/callback?code=CODE-forged&state=forged" + state.substring(6) + "&tone_id=1",
                                           "/callback?code=CODE-forged&tone_id=1" };
            };
            rig.transport->handler = [](const HttpRequest&, const net::CancelToken&)
            { return ScriptedTransport::json(200, tokenJson("ACCESS-forged", "REFRESH-forged")); };
            auto& service = rig.make();
            net::SelectResult result;
            bool done = false;
            service.selectTone({}, [&](net::SelectResult r) { result = r; done = true; });
            expect(rig.queue.drainUntil([&] { return done; }));
            expect(result.error == T3kError::timedOut, "expected a timeout, got: " + result.message);
            expectEquals((int) rig.transport->recorded().size(), 0, "a forged callback must not reach the token endpoint");
            expect(rig.tokens->load().isEmpty(), "no tokens from a forged callback");
            rig.browser.join();
            expect(rig.browser.statusLines.size() == 2 && rig.browser.statusLines[0].contains("400")
                       && rig.browser.statusLines[1].contains("400"),
                   rig.browser.statusLines.joinIntoString(" | "));
        }

        beginTest("Select flow: denied and canceled callbacks report readable errors");
        {
            for (const auto* query : { "error=access_denied", "canceled=true" })
            {
                Rig rig;
                rig.browser.targets = [query](const juce::String&, const juce::String& state)
                { return juce::StringArray { "/callback?" + juce::String(query) + "&state=" + state }; };
                auto& service = rig.make();
                net::SelectResult result;
                bool done = false;
                service.selectTone({}, [&](net::SelectResult r) { result = r; done = true; });
                expect(rig.queue.drainUntil([&] { return done; }));
                expect(result.error == T3kError::deniedByUser && result.message.isNotEmpty(), result.message);
                expectEquals((int) rig.transport->recorded().size(), 0);
            }
        }

        beginTest("Not configured: no key means no network, no browser, a clear message");
        {
            Rig rig("");
            auto& service = rig.make();
            expect(!service.isConfigured());
            int finished = 0;
            juce::StringArray messages;
            service.selectTone({}, [&](net::SelectResult r)
                               {
                                   ++finished;
                                   expect(r.error == T3kError::notConfigured);
                                   messages.add(r.message);
                               });
            service.fetchTone(1, [&](net::ToneResult r) { ++finished; expect(r.error == T3kError::notConfigured); });
            service.fetchModels(1, [&](net::ModelsResult r) { ++finished; expect(r.error == T3kError::notConfigured); });
            service.download(modelAt(goodModelUrl), {},
                             [&](net::DownloadResult r) { ++finished; expect(r.error == T3kError::notConfigured); });
            expect(rig.queue.drainUntil([&] { return finished == 4; }));
            expectEquals((int) rig.transport->recorded().size(), 0, "nothing may be sent without a key");
            expectEquals(rig.browser.opened.size(), 0, "no browser without a key");
            expect(messages[0].contains("T3K_PUBLISHABLE_KEY"), messages[0]);

#ifndef UMBRIEL_T3K_PUBLISHABLE_KEY
            // The key comes from the environment at run time (never from the repository).
            const auto previous = juce::SystemStats::getEnvironmentVariable("T3K_PUBLISHABLE_KEY", {});
            setEnv("T3K_PUBLISHABLE_KEY", "pk_from_environment");
            expectEquals(net::Tone3000Config::fromEnvironment().publishableKey, juce::String("pk_from_environment"));
            setEnv("T3K_PUBLISHABLE_KEY", "");
            expectEquals(net::Tone3000Config::fromEnvironment().publishableKey, juce::String());
            if (previous.isNotEmpty())
                setEnv("T3K_PUBLISHABLE_KEY", previous);
#endif
        }
    }

    static void setEnv(const char* name, const juce::String& value)
    {
#if JUCE_WINDOWS
        _wputenv_s(juce::String(name).toWideCharPointer(), value.toWideCharPointer());
#else
        if (value.isEmpty())
            unsetenv(name);
        else
            setenv(name, value.toRawUTF8(), 1);
#endif
    }

    //--------------------------------------------------------------------------
    void tokenTests()
    {
        beginTest("Tokens: refresh before expiry, rotate, retry once on 401, invalid_grant means sign in again");
        {
            // Expired access token -> refresh first, then the request with the new token.
            Rig rig;
            rig.signIn("ACCESS-old-0001", "REFRESH-old-0001", juce::Time::currentTimeMillis() - 1000);
            rig.transport->handler = [](const HttpRequest& r, const net::CancelToken&)
            {
                if (r.url.endsWith("/oauth/token"))
                    return ScriptedTransport::json(200, tokenJson("ACCESS-new-0002", "REFRESH-new-0002"));
                if (r.headers["Authorization"] == "Bearer ACCESS-new-0002")
                    return ScriptedTransport::respond(200, fileBytes(t3kFixtures.getChildFile("tone.json")));
                return ScriptedTransport::json(401, "{}");
            };
            auto& service = rig.make();
            net::ToneResult tone;
            bool done = false;
            service.fetchTone(84925, [&](net::ToneResult r) { tone = r; done = true; });
            expect(rig.queue.drainUntil([&] { return done; }));
            expect(tone.ok(), tone.message);
            const auto requests = rig.transport->recorded();
            expectEquals((int) requests.size(), 2);
            expectEquals(queryParam(requests[0].body.toString(), "grant_type"), juce::String("refresh_token"));
            expectEquals(queryParam(requests[0].body.toString(), "refresh_token"), juce::String("REFRESH-old-0001"));
            expectEquals(queryParam(requests[0].body.toString(), "client_id"), juce::String("pk_test_fixture"));
            const auto stored = net::TokenSet::fromJson(rig.tokens->load());
            expectEquals(stored.refreshToken, juce::String("REFRESH-new-0002"), "the rotated refresh token is stored");
            expect(stored.expiresAtMs > juce::Time::currentTimeMillis() + 3000 * 1000);
        }
        {
            // A 401 on a fresh-looking token forces exactly one refresh and one retry.
            Rig rig;
            rig.signIn("ACCESS-revoked-0001", "REFRESH-ok-0001");
            std::atomic<int> refreshes { 0 };
            rig.transport->handler = [&refreshes](const HttpRequest& r, const net::CancelToken&)
            {
                if (r.url.endsWith("/oauth/token"))
                {
                    ++refreshes;
                    return ScriptedTransport::json(200, tokenJson("ACCESS-retry-0002", ""));
                }
                if (r.headers["Authorization"] == "Bearer ACCESS-retry-0002")
                    return ScriptedTransport::respond(200, fileBytes(t3kFixtures.getChildFile("models.json")));
                return ScriptedTransport::json(401, "{}");
            };
            auto& service = rig.make();
            net::ModelsResult models;
            bool done = false;
            service.fetchModels(84925, [&](net::ModelsResult r) { models = r; done = true; });
            expect(rig.queue.drainUntil([&] { return done; }));
            expect(models.ok(), models.message);
            expectEquals(refreshes.load(), 1);
            expectEquals(net::TokenSet::fromJson(rig.tokens->load()).refreshToken, juce::String("REFRESH-ok-0001"),
                         "a refresh response without a refresh token keeps the old one");
        }
        {
            // invalid_grant: tokens are cleared and the caller is told to sign in again.
            Rig rig;
            rig.signIn("ACCESS-old-0001", "REFRESH-dead-0001", juce::Time::currentTimeMillis() - 1000);
            rig.transport->handler = [](const HttpRequest&, const net::CancelToken&)
            { return ScriptedTransport::json(400, "{\"error\":\"invalid_grant\"}"); };
            auto& service = rig.make();
            net::ToneResult tone;
            bool done = false;
            service.fetchTone(84925, [&](net::ToneResult r) { tone = r; done = true; });
            expect(rig.queue.drainUntil([&] { return done; }));
            expect(tone.error == T3kError::signInRequired, tone.message);
            expect(rig.tokens->load().isEmpty(), "dead tokens are removed");
            expect(!service.hasStoredSignIn());
        }

        beginTest("Sign out: never waits for a refresh in flight, and that refresh can't put tokens back");
        {
            // The refresh round trip is still running when the user signs out; its answer then arrives anyway.
            Rig rig;
            rig.signIn("ACCESS-old-0001", "REFRESH-old-0001", juce::Time::currentTimeMillis() - 1000);
            struct Gate
            {
                juce::WaitableEvent entered, release;
                std::atomic<bool> releasedByTest { false };
            };
            auto gate = std::make_shared<Gate>();
            rig.transport->ignoreCancelWhileStreaming = true;
            rig.transport->handler = [gate](const HttpRequest& r, const net::CancelToken&)
            {
                if (r.url.endsWith("/oauth/token"))
                {
                    gate->entered.signal();
                    // Only the test's release (after signOut returned) ends the round trip in time; a sign-out that
                    // waited for it would sit here until the wait gives up, and releasedByTest says so.
                    gate->releasedByTest = gate->release.wait(progressWaitMs);
                    return ScriptedTransport::json(200, tokenJson("ACCESS-new-0002", "REFRESH-new-0002"));
                }
                return ScriptedTransport::respond(200, fileBytes(t3kFixtures.getChildFile("tone.json")));
            };
            auto& service = rig.make();
            net::ToneResult tone;
            bool done = false;
            service.fetchTone(84925, [&](net::ToneResult r) { tone = r; done = true; });
            expect(gate->entered.wait(progressWaitMs), "precondition: the refresh should be in flight");
            service.signOut(); // a blocking sign-out waits here until the transport gives up
            gate->release.signal();
            expect(rig.queue.drainUntil([&] { return done; }, progressWaitMs));
            expect(gate->releasedByTest.load(), "signOut blocked until the refresh round trip ended");
            expect(tone.error == T3kError::signInRequired || tone.error == T3kError::cancelled,
                   "a request begun before the sign-out mustn't succeed: " + tone.message);
            expect(rig.tokens->load().isEmpty(), "the refresh put tokens back after the sign-out");
            expect(!service.hasStoredSignIn());
            expectEquals(rig.transport->count("/tones/"), 0, "no request may go out with the refreshed token");
        }
        {
            // The sign-out lands while the refresh is writing its tokens to the store.
            Rig rig;
            auto store = std::make_shared<HookedTokenStore>();
            rig.tokens = store;
            rig.signIn("ACCESS-old-0001", "REFRESH-old-0001", juce::Time::currentTimeMillis() - 1000);
            struct Points
            {
                juce::WaitableEvent saving, signedOut;
            };
            auto points = std::make_shared<Points>(); // shared: the hook may still run on the pool after a failure
            store->setBeforeSave([points]
                                 {
                                     points->saving.signal();
                                     points->signedOut.wait(progressWaitMs);
                                 });
            rig.transport->handler = [](const HttpRequest& r, const net::CancelToken&)
            {
                if (r.url.endsWith("/oauth/token"))
                    return ScriptedTransport::json(200, tokenJson("ACCESS-new-0002", "REFRESH-new-0002"));
                return ScriptedTransport::respond(200, fileBytes(t3kFixtures.getChildFile("tone.json")));
            };
            auto& service = rig.make();
            net::ToneResult tone;
            bool done = false;
            service.fetchTone(84925, [&](net::ToneResult r) { tone = r; done = true; });
            expect(points->saving.wait(progressWaitMs), "precondition: the refresh should reach the store");
            service.signOut();
            points->signedOut.signal();
            expect(rig.queue.drainUntil([&] { return done; }, progressWaitMs));
            store->setBeforeSave(nullptr);
            expect(!tone.ok(), "a request begun before the sign-out mustn't succeed");
            expect(rig.tokens->load().isEmpty(), "the refresh's save outlived the sign-out");
            expect(!service.hasStoredSignIn());
        }
        {
            // A request starts in the middle of a sign-out: after its first epoch bump (so the request's cache is
            // tagged with that epoch) and loads the stored tokens before the sign-out removes them. The second bump
            // must leave that cache stale, or the tokens outlive the sign-out in memory.
            Rig rig;
            auto store = std::make_shared<HookedTokenStore>();
            rig.tokens = store;
            rig.signIn("ACCESS-mid-0001", "REFRESH-mid-0001"); // fresh: no refresh, so the cache is the stored tokens
            struct Points
            {
                std::atomic<bool> removalReached { false }, loadedBeforeRemoval { false };
                juce::WaitableEvent removing, loaded;
            };
            auto points = std::make_shared<Points>(); // shared: a hook may still run on another thread after a failure
            store->setAfterLoad([points]
                                {
                                    if (points->removalReached)
                                        points->loaded.signal();
                                });
            store->setBeforeRemove([points]
                                   {
                                       points->removalReached = true;
                                       points->removing.signal();
                                       points->loadedBeforeRemoval = points->loaded.wait(progressWaitMs);
                                   });
            rig.transport->handler = [](const HttpRequest&, const net::CancelToken&)
            { return ScriptedTransport::respond(200, fileBytes(t3kFixtures.getChildFile("tone.json"))); };
            auto& service = rig.make();

            std::thread signingOut([&service] { service.signOut(); });
            const bool reachedRemoval = points->removing.wait(progressWaitMs);
            expect(reachedRemoval, "precondition: the sign-out reached the removal");
            net::ToneResult during;
            bool duringDone = false;
            service.fetchTone(84925, [&](net::ToneResult r) { during = r; duringDone = true; });
            signingOut.join();
            expect(rig.queue.drainUntil([&] { return duringDone; }, progressWaitMs), "precondition: the request finished");
            store->setAfterLoad(nullptr);
            store->setBeforeRemove(nullptr);
            expect(points->loadedBeforeRemoval.load(),
                   "precondition: the request loaded the stored tokens before the removal");
            expect(rig.tokens->load().isEmpty(), "precondition: the sign-out removed the stored tokens");

            expect(!service.hasStoredSignIn(), "tokens loaded mid-sign-out outlived the sign-out in the cache");
            const int sentBefore = rig.transport->count("/tones/");
            net::ToneResult after;
            bool afterDone = false;
            service.fetchTone(84925, [&](net::ToneResult r) { after = r; afterDone = true; });
            expect(rig.queue.drainUntil([&] { return afterDone; }));
            expect(after.error == T3kError::signInRequired, "the next request after the sign-out must ask to sign in: "
                                                                 + (after.ok() ? juce::String("it succeeded") : after.message));
            expectEquals(rig.transport->count("/tones/"), sentBefore, "no request goes out with the signed-out tokens");
        }
    }

    //--------------------------------------------------------------------------
    void metadataTests()
    {
        beginTest("Metadata: tone and models parse into plain structs with attribution fields");
        {
            Rig rig;
            rig.signIn();
            rig.transport->handler = [](const HttpRequest& r, const net::CancelToken&)
            {
                if (r.url.contains("/tones/84925"))
                    return ScriptedTransport::respond(200, fileBytes(t3kFixtures.getChildFile("tone.json")));
                if (r.url.contains("/models?tone_id=84925"))
                    return ScriptedTransport::respond(200, fileBytes(t3kFixtures.getChildFile("models.json")));
                if (r.url.contains("/tones/404"))
                    return ScriptedTransport::json(404, "{}");
                if (r.url.contains("/tones/429"))
                    return ScriptedTransport::json(429, "{}");
                return ScriptedTransport::json(200, "not json");
            };
            auto& service = rig.make();
            std::map<juce::int64, net::ToneResult> tones;
            net::ModelsResult models;
            bool modelsDone = false;
            for (juce::int64 id : { 84925, 404, 429, 7 })
                service.fetchTone(id, [&tones, id](net::ToneResult r) { tones[id] = r; });
            service.fetchModels(84925, [&](net::ModelsResult r) { models = r; modelsDone = true; });
            expect(rig.queue.drainUntil([&] { return tones.size() == 4 && modelsDone; }));

            const auto& tone = tones[84925];
            expect(tone.ok(), tone.message);
            expectEquals(tone.tone.id, (juce::int64) 84925);
            expectEquals(tone.tone.title, juce::String("Fixture SVT gain stages"));
            expectEquals(tone.tone.creator.name(), juce::String("Low End Lab"));
            expectEquals(tone.tone.creator.username, juce::String("lowend_lab"));
            expectEquals(tone.tone.gear, juce::String("amp"));
            expectEquals(tone.tone.format, juce::String("nam"));
            expectEquals(tone.tone.license, juce::String("t3k"));
            expectEquals(tone.tone.url, juce::String("https://www.tone3000.com/tones/fixture-svt-gain-stages-84925"));
            expect(tone.tone.tags.contains("bass") && tone.tone.sizes.contains("lite") && tone.tone.images.size() == 1);

            expect(tones[404].error == T3kError::accessLost && tones[404].message.isNotEmpty());
            expect(tones[429].error == T3kError::rateLimited);
            expect(tones[7].error == T3kError::badResponse);

            expect(models.ok(), models.message);
            expectEquals((int) models.models.size(), 2, "a model without a URL isn't offered");
            expectEquals(models.models[0].name, juce::String("Gain 3"));
            expectEquals(models.models[1].size, juce::String("lite"));
            expectEquals(models.models[0].architectureVersion, juce::String("2"));
            expectEquals(models.models[0].toneId, (juce::int64) 84925);
        }
    }

    //--------------------------------------------------------------------------
    net::DownloadResult runDownload(Rig& rig, const net::Model& model, std::vector<juce::int64>* progress = nullptr)
    {
        net::DownloadResult result;
        bool done = false;
        rig.service->download(model,
                              [progress](juce::int64 received, juce::int64)
                              {
                                  if (progress != nullptr)
                                      progress->push_back(received);
                              },
                              [&](net::DownloadResult r) { result = r; done = true; });
        expect(rig.queue.drainUntil([&] { return done; }), "download didn't finish");
        return result;
    }

    void downloadTests()
    {
        beginTest("Downloads: oversized and wrong-type files are rejected and leave nothing behind");
        {
            Rig rig;
            rig.signIn();
            rig.make();
            const auto cap = state::ModelStore::maxFileBytes;

            juce::MemoryBlock huge((size_t) cap + 1, true);
            rig.transport->handler = [&huge](const HttpRequest&, const net::CancelToken&)
            { return ScriptedTransport::respond(200, huge); };
            auto result = runDownload(rig, modelAt(goodModelUrl));
            expect(result.error == T3kError::tooLarge, result.message);
            expect(rig.transport->recorded().back().maxResponseBytes == cap, "the cap is the store's file cap");
            expect(rig.transport->lastBytesStreamed.load() <= cap, "reading must stop at the cap");

            const auto a2 = fileBytes(exampleModels.getChildFile("A2.nam"));
            const juce::String notModels[] = { "<html><body>Sign in</body></html>", "{\"architecture\":\"WaveNet\"}",
                                               "{ \"config\": {}, \"weights\": [1, 2] }", "RIFF....JUNK", "" };
            for (const auto& body : notModels)
            {
                rig.transport->handler = [body](const HttpRequest&, const net::CancelToken&)
                { return ScriptedTransport::json(200, body); };
                result = runDownload(rig, modelAt(goodModelUrl));
                expect(result.error == T3kError::wrongType, "should be refused as the wrong type: " + body.substring(0, 20));
            }
            // An error page is never stored either.
            rig.transport->handler = [&a2](const HttpRequest&, const net::CancelToken&)
            { return ScriptedTransport::respond(500, a2); };
            result = runDownload(rig, modelAt(goodModelUrl));
            expect(result.error == T3kError::badResponse, result.message);

            expect(filesUnder(rig.config.storeRoot).isEmpty(), "nothing may reach the store");
            expect(filesUnder(rig.config.downloadFolder).isEmpty(), "no partial download may be left behind");
        }

        beginTest("Downloads: a good one lands in the store as tone3000, named by its hash, and is never embedded");
        {
            Rig rig;
            rig.signIn();
            rig.make();
            const auto a2File = exampleModels.getChildFile("A2.nam");
            const auto a2 = fileBytes(a2File);
            rig.transport->handler = [&a2](const HttpRequest& r, const net::CancelToken&)
            {
                juce::StringPairArray headers;
                headers.set("Content-Disposition", "attachment; filename=\"../../../escaped.nam\"");
                return r.headers["Authorization"] == "Bearer ACCESS-valid-0001"
                           ? ScriptedTransport::respond(200, a2, headers)
                           : ScriptedTransport::json(401, "{}");
            };
            std::vector<juce::int64> progress;
            const auto result = runDownload(rig, modelAt(goodModelUrl, "../../../escaped"), &progress);
            expect(result.ok(), result.message);
            expect(!progress.empty() && progress.back() == (juce::int64) a2.getSize(), "progress reaches the total");

            const auto sha = state::ModelStore::hashBytes(a2);
            expectEquals(result.sha256, sha, "the entry is the downloaded bytes");
            expectEquals(result.source, juce::String(state::sources::tone3000));
            expect(result.file.getParentDirectory() == rig.config.storeRoot, "the entry lives in the store root");
            expectEquals(result.file.getFileName(), sha + ".nam", "named by content, never by the server");
            state::ModelStore store(rig.config.storeRoot);
            expect(store.find(sha) == result.file, "the store finds the intact entry");
            expectEquals(store.info(sha).source, juce::String(state::sources::tone3000));
            for (const auto& file : filesUnder(scratch()))
                expect(!file.getFileName().containsIgnoreCase("escaped"), "a server name escaped: " + file.getFullPathName());
            expect(filesUnder(rig.config.downloadFolder).isEmpty(), "the temporary file is gone");

            // The processor plays it but never embeds it, even with embedding on.
            auto processor = std::make_unique<UmbrielProcessor>();
            processor->getModelStore().setRoot(rig.config.storeRoot);
            processor->setRateAndBufferSizeDetails(48000.0, 512);
            processor->prepareToPlay(48000.0, 512);
            processor->setEmbedModelsInSession(true);
            expectEquals(processor->loadFile(UmbrielProcessor::Slot::model, result.file), juce::String());
            expectEquals(processor->getSlotStatus(UmbrielProcessor::Slot::model).source,
                         juce::String(state::sources::tone3000));
            juce::MemoryBlock blob;
            processor->getStateInformation(blob);
            int embedded = 0;
            if (auto xml = juce::AudioProcessor::getXmlFromBinary(blob.getData(), (int) blob.getSize()))
                for (auto* slot : xml->getChildWithTagNameIterator("Slot"))
                    embedded += slot->getChildByName("Embedded") != nullptr ? 1 : 0;
            else
                expect(false, "precondition: the session should be XML");
            expectEquals(embedded, 0, "a TONE3000 download must never be embedded in a session");
        }

        beginTest("Downloads: a folder another thread creates at the same moment counts as created");
        {
            // Eight threads create the same fresh, nested folder at once; JUCE's createDirectory fails for whoever
            // loses the race between its existence check and its create call.
            constexpr int threadCount = 8;
            int failures = 0, rounds = 0;
            for (; rounds < 40; ++rounds)
            {
                const auto folder = freshFolder("mkdir").getChildFile("a").getChildFile("b").getChildFile("c");
                // One File object per thread, as each download job has: JUCE caches a path's UTF-16 form inside the
                // String object, so threads must never share one File object.
                const std::vector<juce::File> copies((size_t) threadCount, folder);
                std::atomic<int> ready { 0 };
                std::atomic<int> failed { 0 };
                std::vector<std::thread> threads;
                for (int t = 0; t < threadCount; ++t)
                    threads.emplace_back([&, t]
                                         {
                                             ++ready;
                                             while (ready.load() < threadCount)
                                                 std::this_thread::yield();
                                             if (!net::ensureDirectory(copies[(size_t) t]))
                                                 ++failed;
                                         });
                for (auto& t : threads)
                    t.join();
                failures += failed.load();
                expect(folder.isDirectory(), "precondition: the folder should exist");
            }
            expectEquals(failures, 0, "a create that lost the race was reported as a failure");
        }

        beginTest("Downloads: parallel downloads into fresh folders all reach the store and its index");
        {
            int failures = 0, unindexed = 0;
            juce::String firstError;
            for (int round = 0; round < 20; ++round)
            {
                Rig rig;
                const auto base = freshFolder("parallel");
                rig.config.storeRoot = base.getChildFile("x").getChildFile("y").getChildFile("store");
                rig.config.downloadFolder = base.getChildFile("p").getChildFile("q").getChildFile("partial");
                rig.signIn();
                // All three requests are answered together, so the downloads reach the store at the same moment.
                struct Barrier
                {
                    std::mutex mutex;
                    std::condition_variable cv;
                    int arrived = 0;
                };
                auto barrier = std::make_shared<Barrier>();
                rig.transport->handler = [barrier](const HttpRequest& r, const net::CancelToken&)
                {
                    {
                        std::unique_lock lock(barrier->mutex);
                        ++barrier->arrived;
                        barrier->cv.notify_all();
                        barrier->cv.wait_for(lock, std::chrono::seconds(5), [&] { return barrier->arrived >= 3; });
                    }
                    // A tiny valid-looking NAM file, different per model so each gets its own store entry.
                    const auto id = r.url.fromFirstOccurrenceOf("/models/", false, false).upToFirstOccurrenceOf("/", false, false);
                    return ScriptedTransport::json(200, "{\"architecture\":\"WaveNet\",\"config\":{},\"weights\":[" + id + "]}");
                };
                rig.make();
                std::vector<net::DownloadResult> results;
                for (int i = 0; i < 3; ++i)
                {
                    auto model = modelAt("https://www.tone3000.com/api/v1/models/" + juce::String(900 + i) + "/download",
                                         "Parallel " + juce::String(i));
                    model.id = 900 + i;
                    rig.service->download(model, {}, [&results](net::DownloadResult r) { results.push_back(r); });
                }
                expect(rig.queue.drainUntil([&] { return results.size() == 3; }), "downloads didn't finish");
                state::ModelStore store(rig.config.storeRoot);
                for (const auto& r : results)
                {
                    if (!r.ok())
                    {
                        ++failures;
                        firstError = firstError.isEmpty() ? r.message : firstError;
                    }
                    else if (store.info(r.sha256).originalName.isEmpty())
                    {
                        ++unindexed;
                    }
                }
            }
            expectEquals(failures, 0, "a good download failed: " + firstError);
            expectEquals(unindexed, 0, "a stored download lost its index entry to a parallel one");
        }
    }

    //--------------------------------------------------------------------------
    void lifecycleTests()
    {
        beginTest("Cancellation: every request kind stops promptly and reports cancelled");
        {
            Rig rig;
            rig.signIn();
            std::atomic<int> entered { 0 };
            rig.transport->handler = [&entered](const HttpRequest&, const net::CancelToken& cancel)
            { return ScriptedTransport::stallUntilCancelled(cancel, &entered); };
            auto& service = rig.make();
            int cancelled = 0;
            auto tone = service.fetchTone(1, [&](net::ToneResult r) { cancelled += r.error == T3kError::cancelled; });
            auto models = service.fetchModels(1, [&](net::ModelsResult r) { cancelled += r.error == T3kError::cancelled; });
            auto download = service.download(modelAt(goodModelUrl), {},
                                             [&](net::DownloadResult r) { cancelled += r.error == T3kError::cancelled; });
            expect(rig.queue.drainUntil([&] { return entered.load() == 3; }), "requests should be in flight");
            const auto start = now();
            tone.cancel();
            models.cancel();
            download.cancel();
            expect(rig.queue.drainUntil([&] { return cancelled == 3; }), "all three should report cancelled");
            expect(now() - start < promptMs, "cancel took " + juce::String(now() - start) + " ms");
            expect(filesUnder(rig.config.downloadFolder).isEmpty(), "a cancelled download leaves nothing");

            // Sign-in waiting for the browser cancels too.
            rig.browser.targets = nullptr;
            bool selectCancelled = false;
            auto select = service.selectTone({}, [&](net::SelectResult r) { selectCancelled = r.error == T3kError::cancelled; });
            expect(rig.queue.drainUntil([&] { return rig.browser.opened.size() == 1; }), "browser should open");
            select.cancel();
            expect(rig.queue.drainUntil([&] { return selectCancelled; }), "select should report cancelled");
        }

        beginTest("Unload in flight: destroying the service returns promptly and never calls back afterwards");
        {
            Rig rig;
            rig.signIn();
            std::atomic<int> entered { 0 };
            rig.transport->handler = [&entered](const HttpRequest& r, const net::CancelToken& cancel)
            {
                if (r.url.contains("/tones/1"))
                    return ScriptedTransport::respond(200, fileBytes(t3kFixtures.getChildFile("tone.json")));
                return ScriptedTransport::stallUntilCancelled(cancel, &entered);
            };
            rig.browser.targets = nullptr;
            auto& service = rig.make();

            // Counts every callback that reaches the (by then destroyed) owner.
            std::atomic<int> callbacks { 0 };
            auto touch = [&callbacks] { ++callbacks; };
            // One finished request whose callback is queued but not yet delivered...
            service.fetchTone(1, [touch](net::ToneResult) { touch(); });
            const auto queuedBy = now() + 5000.0;
            while (now() < queuedBy && rig.queue.pending() == 0)
                juce::Thread::sleep(2);
            expect(rig.queue.pending() == 1, "precondition: a finished callback is waiting on the dispatcher");
            // ...a stalled download with progress, stalled metadata, and a sign-in waiting for the browser.
            service.download(modelAt(goodModelUrl), [touch](juce::int64, juce::int64) { touch(); },
                             [touch](net::DownloadResult) { touch(); });
            service.fetchModels(2, [touch](net::ModelsResult) { touch(); });
            service.selectTone({}, [touch](net::SelectResult) { touch(); });
            const auto inFlightBy = now() + 5000.0;
            while (now() < inFlightBy && (entered.load() < 2 || rig.browser.opened.size() < 1))
                juce::Thread::sleep(2);
            expect(entered.load() == 2 && rig.browser.opened.size() == 1, "precondition: requests in flight");

            const auto start = now();
            rig.service.reset();
            const auto took = now() - start;
            expect(took < promptMs, "destruction took " + juce::String(took) + " ms");

            rig.queue.drain();
            juce::Thread::sleep(50);
            rig.queue.drain();
            expectEquals(callbacks.load(), 0, "no callback may run after the service is destroyed");
        }

        beginTest("Unload in flight: requests blocked inside the transport are interrupted, not waited out or killed");
        {
            // The transport plays a blocking OS read: only the cancel callback wakes it (else after 15 s). Destroying
            // the service must wake it through that callback, well before the pool's own shutdown timeouts.
            Rig rig;
            rig.signIn();
            auto blocker = std::make_shared<Blocker>();
            rig.transport->handler = [blocker](const HttpRequest&, const net::CancelToken& cancel)
            { return Blocker::block(cancel, blocker); };
            auto& service = rig.make();
            service.fetchModels(2, {});
            service.download(modelAt(goodModelUrl), {}, {});
            expect(LoopbackHttpServer::waitFor([&] { return blocker->entered.load() == 2; }, 5000.0),
                   "precondition: two requests blocked in the transport");
            const auto start = now();
            rig.service.reset();
            const auto took = now() - start;
            expect(blocker->wokenByCancel.load(), "the blocked transport call was never interrupted");
            expect(took < interruptedWithinMs, "destruction took " + juce::String(took, 0) + " ms");
        }

        beginTest("Unload: a worker still winding down its last job (slow to exit) is waited for, never killed");
        {
            // juce::ThreadPool's destructor gives an idle worker 500 ms to exit, then kills it (TerminateThread on
            // Windows). On a loaded machine a worker can still be cleaning up its last job, or be inside its OS exit
            // under the loader lock, by then; a kill there leaves that lock held and every later thread start or exit
            // in the process hangs (seen as the sign-out tests timing out, then hanging, under parallel gate runs).
            // This plays a worker whose clean-up takes 1.5 s: the request's callback owns a probe that, destroyed on
            // a worker, sleeps first. Its copy in the dispatcher is destroyed on this thread and doesn't sleep.
            struct SlowOnWorker
            {
                std::shared_ptr<std::atomic<int>> finished;
                std::thread::id owner = std::this_thread::get_id();
                explicit SlowOnWorker(std::shared_ptr<std::atomic<int>> f) : finished(std::move(f)) {}
                SlowOnWorker(const SlowOnWorker&) = default;
                SlowOnWorker(SlowOnWorker&& other) noexcept : finished(std::move(other.finished)), owner(other.owner) {}
                SlowOnWorker& operator=(const SlowOnWorker&) = delete;
                ~SlowOnWorker()
                {
                    if (finished != nullptr && std::this_thread::get_id() != owner)
                    {
                        juce::Thread::sleep(1500);
                        ++*finished;
                    }
                }
            };
            Rig rig;
            rig.signIn();
            rig.transport->handler = [](const HttpRequest&, const net::CancelToken&)
            { return ScriptedTransport::respond(200, fileBytes(t3kFixtures.getChildFile("tone.json"))); };
            auto& service = rig.make();
            auto finished = std::make_shared<std::atomic<int>>(0);
            bool done = false;
            {
                SlowOnWorker probe(finished);
                service.fetchTone(84925, [probe, &done](net::ToneResult) { done = true; });
            }
            expect(rig.queue.drainUntil([&] { return done; }, progressWaitMs), "precondition: the request finished");
            const int beforeUnload = finished->load(); // 0 unless this thread was delayed past the worker's clean-up
            rig.service.reset(); // the worker is still destroying the finished job
            expectEquals(finished->load(), 1, "the worker's clean-up was cut short: it was killed, not waited for");
            if (beforeUnload == 1)
                logMessage("(the worker had already finished its clean-up: this run didn't exercise the wait)");
        }
    }

    //--------------------------------------------------------------------------
    void secureStoreTests()
    {
        beginTest("SecureStore: round trip under a test-only name, large secrets, removal");
        {
            const auto folder = freshFolder("credentials");
            net::SecureStore store("Umbriel Bass Tests/" + juce::Uuid().toDashedString(), folder);
            if (!store.isPersistent())
            {
                logMessage(juce::String("SecureStore not persistent on this platform: ") + net::SecureStore::backendName());
                expect(!store.save("x") && store.load().isEmpty());
                return;
            }
            net::TokenSet set;
            set.accessToken = "ACCESS-store-" + juce::String::repeatedString("a", 3000);
            set.refreshToken = "REFRESH-store-" + juce::String::repeatedString("b", 3000);
            set.expiresAtMs = 1234567890123;
            expect(store.save(set.toJson()), juce::String("save failed: ") + net::SecureStore::backendName());
            const auto back = net::TokenSet::fromJson(store.load());
            expectEquals(back.accessToken, set.accessToken);
            expectEquals(back.refreshToken, set.refreshToken);
            expectEquals(back.expiresAtMs, set.expiresAtMs);

            expect(store.save("short"));
            expectEquals(store.load(), juce::String("short"), "a smaller secret replaces a larger one");

#if !JUCE_WINDOWS && !(JUCE_MAC || JUCE_IOS)
            struct stat info {};
            expect(::stat(store.fallbackFile().getFullPathName().toRawUTF8(), &info) == 0);
            expectEquals((int) (info.st_mode & 0777), 0600, "the fallback file is owner-only");
            expect(::stat(folder.getFullPathName().toRawUTF8(), &info) == 0);
            expectEquals((int) (info.st_mode & 0777), 0700, "the fallback folder is owner-only");
            ::chmod(store.fallbackFile().getFullPathName().toRawUTF8(), 0644);
            expect(store.load().isEmpty(), "a file others can read is refused");
#endif
            expect(store.remove());
            expect(store.load().isEmpty(), "removed");
            folder.deleteRecursively();
        }
    }

    //--------------------------------------------------------------------------
    void noSecretsInLogsTest()
    {
        beginTest("No token, code, verifier or state in any log or message");
        {
            CapturingLogger logger;
            Rig rig;
            juce::StringArray secrets { "ACCESS-secret-0001", "REFRESH-secret-0001", "CODE-secret-0001",
                                        "ACCESS-secret-0002", "REFRESH-secret-0002" };
            juce::String state;
            rig.browser.targets = [&state](const juce::String&, const juce::String& s)
            {
                state = s;
                return juce::StringArray { "/callback?code=CODE-secret-0001&state=" + s + "&tone_id=84925" };
            };
            std::atomic<int> tokenCalls { 0 };
            const auto a2 = fileBytes(exampleModels.getChildFile("A2.nam"));
            rig.transport->handler = [&](const HttpRequest& r, const net::CancelToken&)
            {
                if (r.url.endsWith("/oauth/token"))
                    return ScriptedTransport::json(200, ++tokenCalls == 1
                                                            ? tokenJson("ACCESS-secret-0001", "REFRESH-secret-0001", 30)
                                                            : tokenJson("ACCESS-secret-0002", "REFRESH-secret-0002"));
                if (r.url.contains("/tones/"))
                    return ScriptedTransport::respond(200, fileBytes(t3kFixtures.getChildFile("tone.json")));
                if (r.url.contains("/models?"))
                    return ScriptedTransport::json(403, "{\"error\":\"forbidden\"}");
                return ScriptedTransport::respond(200, a2);
            };
            auto& service = rig.make();
            juce::StringArray messages;
            int finished = 0;
            service.selectTone({}, [&](net::SelectResult r) { messages.add(r.message); ++finished; });
            expect(rig.queue.drainUntil([&] { return finished == 1; }));
            // expires_in 30 s is inside the refresh margin: the next request refreshes first.
            service.fetchTone(84925, [&](net::ToneResult r) { messages.add(r.message); ++finished; });
            expect(rig.queue.drainUntil([&] { return finished == 2; }));
            service.fetchModels(84925, [&](net::ModelsResult r) { messages.add(r.message); ++finished; });
            service.download(modelAt(goodModelUrl), {}, [&](net::DownloadResult r) { messages.add(r.message); ++finished; });
            expect(rig.queue.drainUntil([&] { return finished == 4; }));
            expectEquals(tokenCalls.load(), 2, "precondition: a code exchange and a refresh happened");
            service.signOut();
            rig.service.reset();

            secrets.add(state);
            const auto verifier = queryParam(rig.transport->recorded().front().body.toString(), "code_verifier");
            expect(net::pkce::isValidVerifier(verifier), "precondition: the exchange carried the verifier");
            secrets.add(verifier);
            const auto logs = rig.logs();
            expect(logs.size() >= 6, "precondition: the flows logged (" + juce::String(logs.size()) + " lines)");
            juce::StringArray everything(logs);
            everything.addArray(logger.lines);
            everything.addArray(messages);
            for (const auto& line : everything)
                for (const auto& secret : secrets)
                    expect(!line.contains(secret), "a secret leaked into: " + line.replace(secret, "<SECRET>"));
            expect(rig.tokens->load().isEmpty(), "signed out");
        }
    }
};

Tone3000Tests tone3000Tests;
} // namespace
