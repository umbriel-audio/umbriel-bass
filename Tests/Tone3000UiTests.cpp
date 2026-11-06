// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

// TONE3000 in the plugin (N22): the shared service, the capture slot's entry flow (splash, Select, tone, model,
// download, install), Cancel at every stage, teardown mid-download, the disabled no-key state, toneId/modelId in
// sessions, never embedding TONE3000 bytes, recovery of a missing model (store hit offline, re-download, load_tone,
// placeholder), sign-out, readable errors without secrets, and accessible names. Category "Tone3000Ui".
// No network: every service HTTP exchange goes to a scripted transport; the only sockets are the loopback listener's.

#include <atomic>
#include <functional>
#include <mutex>
#include <thread>
#include <vector>

#include <juce_audio_processors/juce_audio_processors.h>

#include "PluginEditor.h"
#include "PluginProcessor.h"
#include "net/Tone3000Shared.h"
#include "state/ModelStore.h"
#include "state/RigLibrary.h"
#include "state/SessionState.h"
#include "ui/Tone3000Dialog.h"
#include "ui/Tone3000Flow.h"
#include "ui/UiModel.h"
#include "ui/UiSettings.h"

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
using Slot = UmbrielProcessor::Slot;
using Flow = umbriel::ui::Tone3000Flow;
using Stage = Flow::Stage;

#if defined(NDEBUG) && !defined(__SANITIZE_ADDRESS__) && !UMBRIEL_SANITIZED_BUILD
constexpr double promptMs = 1000.0;
#else
constexpr double promptMs = 10000.0; // a safety net only; sanitized and Debug builds are much slower
#endif

const juce::File exampleModels { UMBRIEL_EXAMPLE_MODELS };
const juce::File stateFixtures { UMBRIEL_STATE_FIXTURES };

double now() { return juce::Time::getMillisecondCounterHiRes(); }

const juce::File& scratch()
{
    static const auto dir = []
    {
        auto d = juce::File::getSpecialLocation(juce::File::tempDirectory)
                     .getChildFile("umbriel-t3k-ui-tests-" + juce::Uuid().toDashedString());
        d.createDirectory();
        return d;
    }();
    return dir;
}

juce::File freshFolder(const juce::String& prefix)
{
    auto folder = scratch().getChildFile(prefix + "-" + juce::Uuid().toDashedString());
    folder.createDirectory();
    return folder;
}

juce::MemoryBlock fileBytes(const juce::File& file)
{
    juce::MemoryBlock block;
    file.loadFileAsData(block);
    return block;
}

juce::String queryParam(const juce::String& url, const juce::String& key)
{
    const auto query = url.fromFirstOccurrenceOf("?", false, false);
    for (const auto& pair : juce::StringArray::fromTokens(query, "&", ""))
        if (pair.upToFirstOccurrenceOf("=", false, false) == key)
            return juce::URL::removeEscapeChars(pair.fromFirstOccurrenceOf("=", false, false));
    return {};
}

//==============================================================================
// The scripted TONE3000: token exchange, /tones/{id}, /models?tone_id=, model downloads; each stage can stall until
// cancelled or answer with a status. Every request is recorded.
struct FakeTone3000 : net::Transport
{
    std::mutex mutex;
    std::vector<HttpRequest> requests;
    std::atomic<bool> stallTone { false }, stallModels { false }, stallDownload { false }, offline { false };
    std::atomic<int> toneStatus { 200 };
    std::atomic<int> downloadsStarted { 0 };
    juce::String modelUrlBase { "https://www.tone3000.com/api/v1/models/" };
    juce::File served = exampleModels.getChildFile("A2.nam");
    juce::String accessToken { "ACCESS-ui-secret-0001" }, refreshToken { "REFRESH-ui-secret-0001" };

    static HttpResponse respond(int status, const juce::MemoryBlock& body)
    {
        HttpResponse r;
        r.failure = HttpResponse::Failure::none;
        r.status = status;
        // JUCE's MemoryBlock::operator= memcpy's from null for an empty block (UBSan); its copy constructor doesn't.
        if (body.getSize() > 0)
            r.body = body;
        return r;
    }
    static HttpResponse text(int status, const juce::String& body)
    {
        return respond(status, juce::MemoryBlock(body.toRawUTF8(), body.getNumBytesAsUTF8()));
    }
    std::atomic<int> stalling { 0 }; // requests held right now
    HttpResponse stall(const net::CancelToken& cancel)
    {
        ++stalling;
        while (!cancel.isCancelled())
            juce::Thread::sleep(2);
        --stalling;
        HttpResponse r;
        r.failure = HttpResponse::Failure::cancelled;
        return r;
    }
    static juce::String toneJson(juce::int64 id)
    {
        return "{\"id\":" + juce::String(id) + ",\"title\":\"Fat Bass Amp " + juce::String(id)
               + "\",\"description\":\"A warm test amp.\",\"gear\":\"amp\",\"format\":\"nam\",\"license\":\"t3k\","
                 "\"url\":\"https://www.tone3000.com/tones/fat-bass-"
               + juce::String(id) + "\",\"user\":{\"id\":7,\"username\":\"lowender\",\"display_name\":\"Low Ender\"}}";
    }
    juce::String modelsJson(juce::int64 id) const
    {
        auto entry = [this, id](int n, const char* name, const char* arch)
        {
            return "{\"id\":" + juce::String(id * 10 + n) + ",\"tone_id\":" + juce::String(id) + ",\"name\":\"" + name
                   + "\",\"size\":\"standard\",\"architecture_version\":\"" + arch + "\",\"model_url\":\""
                   + modelUrlBase + juce::String(id * 10 + n) + "/download\"}";
        };
        return "{\"data\":[" + entry(1, "Fat A1", "1") + "," + entry(2, "Fat A2", "2") + "," + entry(3, "Fat A2 lite", "2")
               + "]}";
    }

    HttpResponse perform(const HttpRequest& request, const net::CancelToken& cancel, const net::BodySink& sink,
                         const net::ProgressFn& progress) override
    {
        {
            std::lock_guard lock(mutex);
            requests.push_back(request);
        }
        if (offline)
            return {}; // Failure::connect
        const auto& url = request.url;
        if (url.endsWith("/oauth/token"))
            return text(200, "{\"access_token\":\"" + accessToken + "\",\"refresh_token\":\"" + refreshToken
                                 + "\",\"token_type\":\"bearer\",\"expires_in\":3600}");
        if (url.contains("/tones/"))
        {
            if (stallTone)
                return stall(cancel);
            if (toneStatus != 200)
                return text(toneStatus, "{}");
            return text(200, toneJson(url.fromLastOccurrenceOf("/tones/", false, false).getLargeIntValue()));
        }
        if (url.contains("/models?tone_id="))
        {
            if (stallModels)
                return stall(cancel);
            return text(200, modelsJson(queryParam(url, "tone_id").getLargeIntValue()));
        }
        if (url.startsWith(modelUrlBase))
        {
            ++downloadsStarted;
            if (stallDownload)
                return stall(cancel);
            const auto bytes = fileBytes(served);
            if (sink != nullptr && !sink(bytes.getData(), bytes.getSize()))
            {
                HttpResponse r;
                r.failure = HttpResponse::Failure::sinkFailed;
                return r;
            }
            if (progress)
                progress((juce::int64) bytes.getSize(), (juce::int64) bytes.getSize());
            return respond(200, {});
        }
        return text(404, "{}");
    }

    std::vector<HttpRequest> recorded()
    {
        std::lock_guard lock(mutex);
        return requests;
    }
    int count() { return (int) recorded().size(); }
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
    int size()
    {
        std::lock_guard lock(mutex);
        return (int) items.size();
    }
    // Waits, without running anything, until at least `count` callbacks are queued.
    bool waitForQueued(int count, double timeoutMs = 10000.0)
    {
        const auto end = now() + timeoutMs;
        while (size() < count && now() < end)
            juce::Thread::sleep(2);
        return size() >= count;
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
    void drainFor(double ms)
    {
        const auto end = now() + ms;
        while (now() < end)
        {
            drain();
            juce::Thread::sleep(2);
        }
    }
};

// Plays the browser: answers the authorize URL by calling the loopback redirect from another thread with the
// tone the test says the player picks (0: never answers, the player is still on the page).
struct FakeBrowser
{
    std::mutex mutex;
    std::vector<std::thread> threads;
    juce::StringArray opened;
    std::atomic<juce::int64> pick { 42 };
    juce::String code { "CODE-ui-secret-0001" };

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
    juce::StringArray openedUrls()
    {
        std::lock_guard lock(mutex);
        return opened;
    }

    net::Tone3000Service::BrowserLauncher launcher()
    {
        return [this](const juce::String& url)
        {
            std::lock_guard lock(mutex);
            opened.add(url);
            const auto tone = pick.load();
            if (tone < 0)
                return true;
            const auto redirect = queryParam(url, "redirect_uri");
            const auto target = "/callback?code=" + code + "&state=" + queryParam(url, "state")
                                + (tone > 0 ? "&tone_id=" + juce::String(tone) : juce::String());
            threads.emplace_back([redirect, target] { get(redirect, target); });
            return true;
        };
    }

    static void get(const juce::String& redirectUri, const juce::String& pathAndQuery)
    {
        const auto port = redirectUri.fromFirstOccurrenceOf("127.0.0.1:", false, false).getIntValue();
        juce::StreamingSocket socket;
        if (!socket.connect("127.0.0.1", port, 2000))
            return;
        const auto request = "GET " + pathAndQuery + " HTTP/1.1\r\nHost: 127.0.0.1\r\n\r\n";
        socket.write(request.toRawUTF8(), (int) request.getNumBytesAsUTF8());
        char buffer[512];
        const auto end = now() + 4000.0;
        while (now() < end)
        {
            const int ready = socket.waitUntilReady(true, 50);
            if (ready < 0 || (ready > 0 && socket.read(buffer, (int) sizeof(buffer), false) <= 0))
                break;
        }
    }
};

// The fakes behind one shared service, installed into a processor's TONE3000 session. Declare it before the
// processors that use it, so they (and the service) go first.
struct Fixture
{
    std::shared_ptr<FakeTone3000> transport = std::make_shared<FakeTone3000>();
    std::shared_ptr<net::MemoryTokenStore> tokens = std::make_shared<net::MemoryTokenStore>();
    FakeBrowser browser;
    Queue queue;
    net::Tone3000Config config;

    explicit Fixture(const juce::String& key = "pk_test_ui")
    {
        config.publishableKey = key;
        config.storeRoot = freshFolder("service-store");
        config.downloadFolder = freshFolder("downloads");
        config.callbackTimeoutMs = 20000;
    }
    void install(UmbrielProcessor& processor)
    {
        net::Tone3000Service::Dependencies deps;
        deps.transport = transport;
        deps.tokens = tokens;
        deps.launchBrowser = browser.launcher();
        deps.dispatcher = queue.dispatcher();
        processor.getTone3000().setServiceForTesting(std::make_unique<net::Tone3000Service>(config, deps));
    }
    void signIn()
    {
        net::TokenSet set;
        set.accessToken = "ACCESS-stored-secret-0002";
        set.refreshToken = "REFRESH-stored-secret-0002";
        set.expiresAtMs = juce::Time::currentTimeMillis() + 3600 * 1000;
        tokens->save(set.toJson());
    }
};

std::unique_ptr<UmbrielProcessor> preparedProcessor(const juce::File& storeRoot)
{
    auto processor = std::make_unique<UmbrielProcessor>();
    processor->getModelStore().setRoot(storeRoot);
    processor->setRateAndBufferSizeDetails(48000.0, 512);
    processor->prepareToPlay(48000.0, 512);
    return processor;
}

std::unique_ptr<UmbrielEditor> openEditor(UmbrielProcessor& processor)
{
    return std::unique_ptr<UmbrielEditor>(dynamic_cast<UmbrielEditor*>(processor.createEditorIfNeeded()));
}

void closeEditor(UmbrielProcessor& processor, std::unique_ptr<UmbrielEditor>& editor)
{
    if (editor == nullptr)
        return;
    processor.editorBeingDeleted(editor.get());
    editor.reset();
}

class Tone3000UiTests : public juce::UnitTest
{
public:
    Tone3000UiTests() : juce::UnitTest("TONE3000 in the plugin", "Tone3000Ui") {}

    void runTest() override
    {
        const auto settingsDir = freshFolder("ui-settings");
        umbriel::ui::UiSettings::setDefaultDirectoryForTesting(settingsDir);
        authorizeUrlTests();
        modelChoiceTests();
        entryFlowTests();
        cancelTests();
        teardownTests();
        sharedServiceTests();
        notConfiguredTests();
        sessionTests();
        recoveryTests();
        signOutTests();
        errorTextTests();
        clearCacheTests();
        accessibilityTests();
        umbriel::ui::UiSettings::setDefaultDirectoryForTesting({});
        scratch().deleteRecursively();
    }

private:
    // Drives a fresh flow from browse to the model choice (signed in or not).
    bool reachChoice(Fixture& fx, Flow& flow)
    {
        flow.browse();
        if (flow.getStage() == Stage::splash)
            flow.continueFromSplash();
        return fx.queue.drainUntil([&] { return flow.getStage() == Stage::choosingModel || flow.getStage() == Stage::failed; })
               && flow.getStage() == Stage::choosingModel;
    }

    state::SlotReference loadLocal(UmbrielProcessor& processor)
    {
        const auto error = processor.loadFile(Slot::model, exampleModels.getChildFile("wavenet.nam"));
        expect(error.isEmpty(), "precondition: a local capture loads: " + error);
        return processor.getSlotReference(Slot::model);
    }

    //--------------------------------------------------------------------------
    void authorizeUrlTests()
    {
        beginTest("Authorize URL: load_tone carries the tone id; a plain sign-in shows no picker");
        net::Tone3000Config config;
        config.publishableKey = "pk_test_url";
        const auto load = net::Tone3000Service::buildAuthorizeUrl(config, net::SelectOptions::loadTone(84925),
                                                                  "http://127.0.0.1:5000/callback", "CHALLENGE", "STATE");
        expectEquals(queryParam(load, "prompt"), juce::String("load_tone"));
        expectEquals(queryParam(load, "tone_id"), juce::String("84925"));
        const auto select = net::Tone3000Service::buildAuthorizeUrl(config, {}, "http://127.0.0.1:5000/callback", "C", "S");
        expectEquals(queryParam(select, "prompt"), juce::String("select_tone"));
        expect(queryParam(select, "tone_id").isEmpty(), "select_tone carries no tone id");
        const auto plain = net::Tone3000Service::buildAuthorizeUrl(config, net::SelectOptions::signInOnly(),
                                                                   "http://127.0.0.1:5000/callback", "C", "S");
        expect(!plain.contains("prompt=") && !plain.contains("gears="), plain);
        expectEquals(queryParam(plain, "code_challenge_method"), juce::String("S256"));
    }

    void modelChoiceTests()
    {
        beginTest("Model choice: the pack's first A2 model, else its first");
        auto model = [](const char* arch)
        {
            net::Model m;
            m.architectureVersion = arch;
            return m;
        };
        expectEquals(Flow::defaultModelIndex({ model("1"), model("2"), model("2") }), 1);
        expectEquals(Flow::defaultModelIndex({ model("1"), model("custom") }), 0);
        expectEquals(Flow::defaultModelIndex({ model(""), model(" 2") }), 1);
        expectEquals(Flow::defaultModelIndex({}), -1);
    }

    //--------------------------------------------------------------------------
    void entryFlowTests()
    {
        beginTest("Entry flow: splash -> Select -> tone -> models -> download -> capture slot (source tone3000, ids)");
        Fixture fx;
        auto processor = preparedProcessor(freshFolder("store"));
        fx.install(*processor);
        umbriel::ui::UiModel model(*processor);
        Flow flow(model, Slot::model);
        int changes = 0;
        flow.onChange = [&changes] { ++changes; };

        flow.browse();
        expect(flow.getStage() == Stage::splash, "not signed in: the partnership splash comes first");
        expect(flow.getStatusText().contains("TONE3000"), flow.getStatusText());
        expectEquals(fx.transport->count(), 0, "the splash touches nothing");
        flow.continueFromSplash();
        expect(flow.getStage() == Stage::waitingForBrowser);
        expect(flow.getStatusText().startsWith("Waiting for browser"), flow.getStatusText());
        expect(fx.queue.drainUntil([&] { return flow.getStage() == Stage::choosingModel || flow.getStage() == Stage::failed; }),
               "the flow didn't reach the model choice");
        expect(flow.getStage() == Stage::choosingModel, flow.getErrorText());
        expectEquals(flow.getTone().id, (juce::int64) 42);
        expectEquals(flow.getTone().creator.name(), juce::String("Low Ender"));
        expectEquals((int) flow.getModels().size(), 3);
        expectEquals(flow.getChosenModel(), 1, "the first A2 model is the default");
        const auto opened = fx.browser.openedUrls();
        expect(opened.size() == 1 && queryParam(opened[0], "prompt") == "select_tone", opened.joinIntoString(" "));

        flow.chooseModel(2);
        expectEquals(flow.getChosenModel(), 2);
        flow.chooseModel(1);
        flow.startDownload();
        expect(flow.getStage() == Stage::downloading);
        expect(fx.queue.drainUntil([&] { return flow.getStage() == Stage::done || flow.getStage() == Stage::failed; }));
        expect(flow.getStage() == Stage::done, flow.getErrorText());
        expect(changes > 4, "the dialog was told about every stage");

        const auto slot = processor->getSlotReference(Slot::model);
        expect(slot.status == state::SlotStatus::loaded, "the capture plays");
        expectEquals(slot.reference.source, juce::String(state::sources::tone3000));
        expectEquals(slot.reference.toneId, (juce::int64) 42);
        expectEquals(slot.reference.modelId, (juce::int64) 422);
        expectEquals(slot.reference.fileHint, juce::String("Fat A2"));
        expectEquals(slot.reference.sha256, state::ModelStore::hashFile(exampleModels.getChildFile("A2.nam")));
        expect(processor->getModelStore().find(slot.reference.sha256) != juce::File(), "in this instance's store too");
        expectEquals(processor->getModelStore().info(slot.reference.sha256).source, juce::String(state::sources::tone3000));
        const auto info = model.getTone3000Info(Slot::model);
        expect(info.hasDetails && info.title == "Fat Bass Amp 42" && info.creator == "Low Ender" && info.gear == "amp"
                   && info.format == "nam",
               "the loaded tone's info");
        expectEquals(info.url, juce::String("https://www.tone3000.com/tones/fat-bass-42"));
        expectEquals(fx.transport->downloadsStarted.load(), 1);
    }

    //--------------------------------------------------------------------------
    void cancelTests()
    {
        Fixture fx;
        auto processor = preparedProcessor(freshFolder("store"));
        fx.install(*processor);
        umbriel::ui::UiModel model(*processor);
        const auto before = loadLocal(*processor);

        auto expectUnchanged = [&](Flow& flow, const juce::String& where)
        {
            fx.queue.drainFor(60.0);
            expect(flow.getStage() == Stage::idle, where + ": back to idle");
            expect(flow.getErrorText().isEmpty(), where + ": a cancel is quiet");
            expect(processor->getSlotReference(Slot::model) == before, where + ": the slot is unchanged");
        };

        beginTest("Cancel at the splash leaves the slot unchanged");
        {
            Flow flow(model, Slot::model);
            flow.browse();
            expect(flow.getStage() == Stage::splash);
            flow.cancel();
            expectUnchanged(flow, "splash");
            expectEquals(fx.transport->count(), 0);
        }
        beginTest("Cancel while waiting for the browser stops the listener and leaves the slot unchanged");
        {
            fx.browser.pick = -1; // the player never finishes on the page
            Flow flow(model, Slot::model);
            flow.browse();
            flow.continueFromSplash();
            expect(flow.getStage() == Stage::waitingForBrowser);
            fx.queue.drainFor(50.0);
            flow.cancel();
            expectUnchanged(flow, "waiting for browser");
            fx.browser.pick = 42;
        }
        beginTest("Cancel while fetching the tone, at the model choice and mid-download leaves the slot unchanged");
        {
            fx.signIn();
            fx.transport->stallTone = true;
            Flow flow(model, Slot::model);
            flow.browse();
            expect(fx.queue.drainUntil([&] { return flow.getStage() == Stage::fetching; }), "precondition: fetching");
            flow.cancel();
            expectUnchanged(flow, "fetching");
            fx.transport->stallTone = false;

            Flow choosing(model, Slot::model);
            expect(reachChoice(fx, choosing), "precondition: model choice");
            choosing.cancel();
            expectUnchanged(choosing, "model choice");

            fx.transport->stallDownload = true;
            Flow downloading(model, Slot::model);
            expect(reachChoice(fx, downloading), "precondition: model choice");
            const int started = fx.transport->downloadsStarted;
            downloading.startDownload();
            expect(fx.queue.drainUntil([&] { return fx.transport->downloadsStarted > started && fx.transport->stalling > 0; }),
                   "precondition: the download is held");
            const auto start = now();
            downloading.cancel();
            expect(now() - start < promptMs, "cancel returns at once");
            expect(fx.queue.drainUntil([&] { return fx.transport->stalling == 0; }, promptMs),
                   "the cancel stopped the request itself");
            expectUnchanged(downloading, "downloading");
            fx.transport->stallDownload = false;
        }
        beginTest("A result already queued when the user cancels or starts over is dropped (the request ticket)");
        {
            // The download finishes and its progress and result wait on the message queue; the user cancels first.
            Flow flow(model, Slot::model);
            expect(reachChoice(fx, flow), "precondition: model choice");
            int changes = 0;
            flow.onChange = [&changes] { ++changes; };
            flow.startDownload();
            expect(fx.queue.waitForQueued(2), "precondition: the finished download's progress and result are queued");
            flow.cancel();
            const int afterCancel = changes;
            fx.queue.drainFor(60.0);
            expectEquals(changes, afterCancel, "a queued progress or result reached the flow after Cancel");
            expect(flow.getStage() == Stage::idle, "Cancel stays cancelled");
            expect(processor->getSlotReference(Slot::model) == before, "a result queued before Cancel installed anyway");

            // Starting over while the old download's progress and result are queued drops them too.
            Flow again(model, Slot::model);
            expect(reachChoice(fx, again), "precondition: model choice");
            again.startDownload();
            expect(fx.queue.waitForQueued(2), "precondition: the finished download's progress and result are queued");
            fx.browser.pick = -1; // the new Select page stays open
            again.browse();
            fx.queue.drainFor(60.0);
            expect(again.getStage() == Stage::waitingForBrowser, "the new request is the one that counts");
            expectEquals(again.getBytesTotal(), (juce::int64) -1, "the old download's progress reached the new request");
            expect(processor->getSlotReference(Slot::model) == before, "the old download installed after starting over");
            again.cancel();
            fx.browser.pick = 42;
        }
    }

    //--------------------------------------------------------------------------
    void teardownTests()
    {
        beginTest("A flow destroyed mid-download returns at once, and its result never calls back");
        {
            Fixture fx;
            fx.signIn();
            auto processor = preparedProcessor(freshFolder("store"));
            fx.install(*processor);
            umbriel::ui::UiModel model(*processor);
            const auto before = loadLocal(*processor);
            fx.transport->stallDownload = true;
            auto flow = std::make_unique<Flow>(model, Slot::model);
            expect(reachChoice(fx, *flow), "precondition: model choice");
            std::atomic<int> changes { 0 };
            flow->onChange = [&changes] { ++changes; };
            flow->startDownload();
            expect(fx.queue.drainUntil([&] { return fx.transport->downloadsStarted > 0 && fx.transport->stalling > 0; }),
                   "precondition: the download is held");
            const int changesBefore = changes;
            const auto start = now();
            flow.reset();
            expect(now() - start < promptMs, "destroying the flow took " + juce::String(now() - start) + " ms");
            // The shared service (and its worker) lives on with the processor: only the flow's own cancel stops it.
            expect(fx.queue.drainUntil([&] { return fx.transport->stalling == 0; }, promptMs),
                   "destroying the flow cancelled its download");
            fx.queue.drainFor(200.0);
            expectEquals(changes.load(), changesBefore, "no callback after the flow is gone");
            expect(processor->getSlotReference(Slot::model) == before, "the slot is unchanged");
        }

        beginTest("The editor closed mid-download (dialog open): no callback, no crash, prompt return");
        {
            Fixture fx;
            fx.signIn();
            auto processor = preparedProcessor(freshFolder("store"));
            fx.install(*processor);
            const auto before = loadLocal(*processor);
            fx.transport->stallDownload = true;
            auto editor = openEditor(*processor);
            expect(editor != nullptr);
            if (editor == nullptr)
                return;
            auto& card = editor->getMainPanel().getSlotView(Slot::model);
            expect(card.getTone3000Button().isVisible() && card.getTone3000Button().isEnabled(), "the entry shows");
            card.getTone3000Button().onClick(); // what a click runs (triggerClick would need the message loop)
            auto* dialog = card.getTone3000Dialog();
            expect(dialog != nullptr && dialog->isVisible(), "the TONE3000 dialog opens over the editor");
            if (dialog == nullptr)
                return;
            expect(dialog->getParentComponent() == editor.get(), "over the whole editor");
            auto& flow = dialog->getFlow();
            expect(fx.queue.drainUntil([&] { return flow.getStage() == Stage::choosingModel || flow.getStage() == Stage::failed; }));
            expect(flow.getStage() == Stage::choosingModel, flow.getErrorText());
            expect(dialog->getModelBox().isVisible() && dialog->getModelBox().getNumItems() == 3, "the model selector");
            expect(dialog->getDetailsText().contains("Low Ender"), "the creator shows: " + dialog->getDetailsText());
            expectEquals(dialog->getPrimaryButton().getButtonText(), juce::String("Download"));
            dialog->getPrimaryButton().onClick();
            expect(flow.getStage() == Stage::downloading, "Download starts the download");
            expect(fx.queue.drainUntil([&] { return fx.transport->downloadsStarted > 0 && fx.transport->stalling > 0; }),
                   "precondition: the download is held");
            const auto start = now();
            closeEditor(*processor, editor);
            expect(now() - start < promptMs, "closing the editor took " + juce::String(now() - start) + " ms");
            expect(fx.queue.drainUntil([&] { return fx.transport->stalling == 0; }, promptMs),
                   "closing the editor cancelled the dialog's download");
            fx.queue.drainFor(200.0);
            expect(processor->getSlotReference(Slot::model) == before, "the slot is unchanged");
        }
    }

    //--------------------------------------------------------------------------
    void sharedServiceTests()
    {
        beginTest("Two processors share one TONE3000 session; it shuts down with the last one, promptly");
        Fixture fx;
        fx.signIn();
        const int livesBefore = net::Tone3000Shared::liveCountForTesting();
        auto first = preparedProcessor(freshFolder("store"));
        auto second = preparedProcessor(freshFolder("store"));
        expect(&first->getTone3000() == &second->getTone3000(), "one shared session object");
        expectEquals(net::Tone3000Shared::liveCountForTesting(), livesBefore == 0 ? 1 : livesBefore);
        fx.install(*first);
        auto* service = second->getTone3000().get();
        expect(service != nullptr && service == first->getTone3000().get(), "both see the same service");

        fx.transport->stallDownload = true;
        net::Model m;
        m.id = 5;
        m.modelUrl = fx.transport->modelUrlBase + "5/download";
        bool called = false;
        const auto handle = service->download(m, {}, [&called](net::DownloadResult) { called = true; });
        expect(fx.queue.drainUntil([&] { return fx.transport->downloadsStarted > 0; }), "precondition: downloading");
        first.reset();
        fx.queue.drainFor(30.0);
        expect(!handle.isCancelled(), "the first instance going doesn't stop the shared session");
        const auto start = now();
        second.reset();
        expect(now() - start < promptMs, "the last instance's teardown took " + juce::String(now() - start) + " ms");
        expect(handle.isCancelled(), "the shared session cancelled its work");
        fx.queue.drainFor(50.0);
        expect(!called, "no callback after the session is gone");
        expectEquals(net::Tone3000Shared::liveCountForTesting(), livesBefore, "the session is gone with the last instance");
    }

    //--------------------------------------------------------------------------
    void notConfiguredTests()
    {
        beginTest("Without a publishable key: the shared session builds no service");
        if (juce::SystemStats::getEnvironmentVariable("T3K_PUBLISHABLE_KEY", {}).trim().isEmpty()
            && net::Tone3000Config::fromEnvironment().publishableKey.isEmpty())
        {
            UmbrielProcessor processor;
            expect(!processor.getTone3000().isConfigured());
            expect(processor.getTone3000().get() == nullptr, "no service (no thread) without a key");
            expect(!processor.getTone3000().isSignedIn());
        }

        beginTest("Without a publishable key: the entry is disabled, says why inline, and nothing touches the network");
        Fixture fx("");
        auto processor = preparedProcessor(freshFolder("store"));
        fx.install(*processor);
        auto editor = openEditor(*processor);
        expect(editor != nullptr);
        if (editor == nullptr)
            return;
        editor->refreshNow();
        auto& card = editor->getMainPanel().getSlotView(Slot::model);
        expect(card.getTone3000Button().isVisible(), "the entry is shown");
        expect(!card.getTone3000Button().isEnabled(), "but disabled");
        expectEquals(card.getTone3000Button().getTooltip(), juce::String("TONE3000 isn't configured in this build"));
        // A plugin editor has no TooltipWindow, so the reason must be readable without hovering.
        expect(card.getTone3000InfoLabel().isVisible()
                   && card.getTone3000InfoLabel().getText().contains("TONE3000 isn't configured in this build"),
               "the reason shows inline: \"" + card.getTone3000InfoLabel().getText() + "\"");
        umbriel::ui::UiModel model(*processor);
        Flow flow(model, Slot::model);
        flow.browse();
        expect(flow.getStage() == Stage::failed && flow.getError() == T3kError::notConfigured);
        expect(flow.getErrorText().contains("isn't configured"), flow.getErrorText());
        flow.signIn();
        flow.restore();
        fx.queue.drainFor(50.0);
        expectEquals(fx.transport->count(), 0, "no request");
        expectEquals(fx.browser.openedUrls().size(), 0, "no browser");
        // Local loading is unchanged.
        expect(model.loadFile(Slot::model, exampleModels.getChildFile("A2.nam")).isEmpty(), "local loading still works");
        closeEditor(*processor, editor);
    }

    //--------------------------------------------------------------------------
    // Loads the A2 capture through the flow; returns the session blob saved afterwards.
    juce::MemoryBlock sessionWithTone3000(Fixture& fx, UmbrielProcessor& processor, bool embed)
    {
        umbriel::ui::UiModel model(processor);
        Flow flow(model, Slot::model);
        if (reachChoice(fx, flow))
        {
            flow.startDownload();
            fx.queue.drainUntil([&] { return flow.getStage() == Stage::done || flow.getStage() == Stage::failed; });
        }
        expect(flow.getStage() == Stage::done, "precondition: the TONE3000 load: " + flow.getErrorText());
        processor.setEmbedModelsInSession(embed);
        juce::MemoryBlock blob;
        processor.getStateInformation(blob);
        return blob;
    }

    void sessionTests()
    {
        beginTest("Session state: toneId/modelId are written only when set, read back, and part of the reference");
        {
            std::array<state::SlotReference, state::numSlots> slots;
            slots[0].reference = { "C:/x/a.nam", juce::String::repeatedString("ab", 32), "a.nam" };
            slots[0].reference.source = state::sources::tone3000;
            slots[0].reference.toneId = 84925;
            slots[0].reference.modelId = 555;
            slots[0].status = state::SlotStatus::loaded;
            slots[1].reference = { "C:/x/cab.wav", juce::String::repeatedString("cd", 32), "cab.wav" };
            slots[1].status = state::SlotStatus::loaded;
            const auto tree = state::writeSession(state::defaultParamValues(), slots);
            const auto amp = tree.getChildWithProperty("name", state::slotName(state::ampSlot));
            const auto cab = tree.getChildWithProperty("name", state::slotName(state::cabSlot));
            expectEquals(amp.getProperty("toneId").toString(), juce::String("84925"));
            expectEquals(amp.getProperty("modelId").toString(), juce::String("555"));
            expect(!cab.hasProperty("toneId") && !cab.hasProperty("modelId"), "a local file writes no TONE3000 ids");
            juce::MemoryBlock blob;
            state::writeBlob(tree, blob);
            state::Session session;
            expect(state::readBlob(blob.getData(), (int) blob.getSize(), session));
            expect(session.slots[0] == slots[0].reference, "the TONE3000 reference round-trips exactly");
            expect(session.slots[1].toneId == 0 && session.slots[1].modelId == 0);
            auto other = slots[0].reference;
            other.modelId = 556;
            expect(!(other == slots[0].reference), "operator== includes the ids");
            auto bogus = amp.createCopy();
            bogus.setProperty("toneId", "12abc", nullptr);
            juce::ValueTree root(state::rootType);
            root.setProperty(state::schemaVersionId, 1, nullptr);
            root.appendChild(bogus, nullptr);
            expect(state::readSession(root).slots[0].toneId == 0, "a malformed id reads as 0");
        }

        beginTest("Old sessions (fixtures) load unchanged: no TONE3000 ids, none written back");
        for (const auto* name : { "session-schema0.bin", "session-schema1.bin" })
        {
            juce::MemoryBlock blob;
            expect(stateFixtures.getChildFile(name).loadFileAsData(blob) && blob.getSize() > 8, "precondition: fixture");
            state::Session session;
            expect(state::readBlob(blob.getData(), (int) blob.getSize(), session), name);
            for (const auto& reference : session.slots)
                expect(reference.toneId == 0 && reference.modelId == 0, juce::String(name) + ": no ids");
            std::array<state::SlotReference, state::numSlots> slots;
            for (size_t i = 0; i < slots.size(); ++i)
                slots[i] = { session.slots[i], state::SlotStatus::missing, state::ModelOrigin::none, {} };
            const auto rewritten = state::writeSession(session.params, slots);
            for (const auto& child : rewritten)
                expect(!child.hasProperty("toneId") && !child.hasProperty("modelId"), juce::String(name) + ": no ids written");
        }

        beginTest("A session keeps toneId/modelId, and the store copy loads offline with no network");
        {
            Fixture fx;
            const auto store = freshFolder("store");
            auto processor = preparedProcessor(store);
            fx.install(*processor);
            const auto blob = sessionWithTone3000(fx, *processor, false);
            const auto saved = processor->getSlotReference(Slot::model).reference;
            processor.reset();
            expect(juce::File(saved.path).deleteFile(), "precondition: the saved path no longer holds the model");

            Fixture offline;
            offline.transport->offline = true;
            auto restored = preparedProcessor(store);
            offline.install(*restored);
            restored->setStateInformation(blob.getData(), (int) blob.getSize());
            const auto slot = restored->getSlotReference(Slot::model);
            expect(slot.status == state::SlotStatus::loaded, "loads from the store");
            expect(slot.reference == saved, "the reference (source, toneId, modelId, sha256) is kept");
            expectEquals(offline.transport->count(), 0, "no network on a store hit");
            juce::MemoryBlock again;
            restored->getStateInformation(again);
            state::Session session;
            expect(state::readBlob(again.getData(), (int) again.getSize(), session));
            expect(session.slots[0].toneId == 42 && session.slots[0].modelId == 422, "saved again with the ids");
        }

        beginTest("TONE3000 bytes are never embedded, even with \"Embed my capture files\" on");
        {
            Fixture fx;
            auto processor = preparedProcessor(freshFolder("store"));
            fx.install(*processor);
            const auto blob = sessionWithTone3000(fx, *processor, true);
            const auto tree = state::parseBlob(blob.getData(), (int) blob.getSize());
            expect(tree.isValid());
            int embedded = 0;
            for (const auto& child : tree)
                embedded += child.getChildWithName("Embedded").isValid() ? 1 : 0;
            expectEquals(embedded, 0, "no embedded bytes");
            expect((juce::int64) blob.getSize() < exampleModels.getChildFile("A2.nam").getSize(),
                   "the blob is far smaller than the model");
        }
    }

    //--------------------------------------------------------------------------
    void recoveryTests()
    {
        // A session saved with a TONE3000 model, opened by a processor whose store doesn't have it.
        Fixture source;
        juce::MemoryBlock blob;
        state::ModelReference saved;
        {
            auto processor = preparedProcessor(freshFolder("store"));
            source.install(*processor);
            blob = sessionWithTone3000(source, *processor, false);
            saved = processor->getSlotReference(Slot::model).reference;
        }
        juce::File(saved.path).deleteFile(); // the service's store copy is gone too

        auto missingProcessor = [&](Fixture& fx)
        {
            auto processor = preparedProcessor(freshFolder("store"));
            fx.install(*processor);
            processor->setStateInformation(blob.getData(), (int) blob.getSize());
            expect(processor->getSlotReference(Slot::model).status == state::SlotStatus::missing, "precondition: missing");
            return processor;
        };

        beginTest("Recovery offline or signed out: the placeholder with the reference intact, and \"Sign in to restore\"");
        {
            Fixture fx;
            auto processor = missingProcessor(fx);
            umbriel::ui::UiModel model(*processor);
            const auto recovery = model.getTone3000Recovery(Slot::model);
            expect(recovery.available && recovery.toneId == 42 && recovery.modelId == 422 && recovery.sha256 == saved.sha256);
            auto editor = openEditor(*processor);
            expect(editor != nullptr);
            if (editor == nullptr)
                return;
            editor->refreshNow();
            auto& card = editor->getMainPanel().getSlotView(Slot::model);
            expectEquals(card.getTone3000Button().getActionText(), juce::String("Sign in to restore"));
            expect(card.getTone3000InfoLabel().getText().contains("42"), card.getTone3000InfoLabel().getText());
            expect(card.getLoadButton().getButtonText() == "Locate...", "the existing missing placeholder");
            Flow flow(model, Slot::model);
            flow.restore();
            expect(flow.getStage() == Stage::splash, "signed out: the splash, then load_tone");
            flow.cancel();
            expectEquals(fx.transport->count(), 0, "nothing touched the network");
            closeEditor(*processor, editor);
            juce::MemoryBlock again;
            processor->getStateInformation(again);
            state::Session session;
            expect(state::readBlob(again.getData(), (int) again.getSize(), session));
            expect(session.slots[0] == saved, "the reference is saved again unchanged");

            fx.signIn();
            fx.transport->offline = true;
            Flow offlineFlow(model, Slot::model);
            offlineFlow.restore();
            expect(fx.queue.drainUntil([&] { return offlineFlow.getStage() == Stage::failed; }));
            expect(offlineFlow.getError() == T3kError::network, offlineFlow.getErrorText());
            expect(processor->getSlotReference(Slot::model).reference == saved, "offline: the reference is intact");
        }

        beginTest("Recovery signed in: \"Download again\" fetches the saved model and plays it, with no note");
        {
            Fixture fx;
            fx.signIn();
            auto processor = missingProcessor(fx);
            umbriel::ui::UiModel model(*processor);
            auto editor = openEditor(*processor);
            if (editor != nullptr)
            {
                editor->refreshNow();
                expectEquals(editor->getMainPanel().getSlotView(Slot::model).getTone3000Button().getActionText(),
                             juce::String("Download again"));
                closeEditor(*processor, editor);
            }
            Flow flow(model, Slot::model);
            flow.restore();
            expect(fx.queue.drainUntil([&] { return flow.getStage() == Stage::done || flow.getStage() == Stage::failed; }));
            expect(flow.getStage() == Stage::done, flow.getErrorText());
            const auto slot = processor->getSlotReference(Slot::model);
            expect(slot.status == state::SlotStatus::loaded);
            expect(slot.reference.toneId == 42 && slot.reference.modelId == 422 && slot.reference.sha256 == saved.sha256);
            expect(model.getSlotInfo(Slot::model).note.isEmpty(), "the same file: no note");
            expectEquals(fx.browser.openedUrls().size(), 0, "signed in: no browser");
            bool fetchedSaved = false;
            for (const auto& r : fx.transport->recorded())
                fetchedSaved |= r.url.contains("/models/422/");
            expect(fetchedSaved, "downloaded the saved model id");
        }

        beginTest("Locate... with the same file keeps the TONE3000 reference, toneId/modelId included");
        {
            Fixture fx;
            auto processor = missingProcessor(fx);
            const auto copy = freshFolder("downloads-copy").getChildFile("my copy.nam");
            expect(exampleModels.getChildFile("A2.nam").copyFileTo(copy), "precondition: a copy of the same bytes");
            const auto relinked = processor->relink(Slot::model, copy);
            expect(relinked.error.isEmpty() && relinked.matchedReference, "the copy matches: " + relinked.error);
            const auto slot = processor->getSlotReference(Slot::model);
            expect(slot.status == state::SlotStatus::loaded, "the located copy plays");
            expectEquals(slot.reference.source, juce::String(state::sources::tone3000));
            expectEquals(slot.reference.toneId, (juce::int64) 42, "the relink dropped the tone id");
            expectEquals(slot.reference.modelId, (juce::int64) 422, "the relink dropped the model id");
            juce::MemoryBlock again;
            processor->getStateInformation(again);
            state::Session session;
            expect(state::readBlob(again.getData(), (int) again.getSize(), session));
            expect(session.slots[0].toneId == 42 && session.slots[0].modelId == 422,
                   "the saved session can still be restored from TONE3000 elsewhere");
            expectEquals(fx.transport->count(), 0, "a relink touches no network");
        }

        beginTest("Recovery: different bytes install anyway and show \"not the file the session saved\"");
        {
            Fixture fx;
            fx.signIn();
            fx.transport->served = exampleModels.getChildFile("wavenet.nam");
            auto processor = missingProcessor(fx);
            umbriel::ui::UiModel model(*processor);
            Flow flow(model, Slot::model);
            flow.restore();
            expect(fx.queue.drainUntil([&] { return flow.getStage() == Stage::done || flow.getStage() == Stage::failed; }));
            expect(flow.getStage() == Stage::done, flow.getErrorText());
            expect(processor->getSlotReference(Slot::model).status == state::SlotStatus::loaded);
            expect(model.getSlotInfo(Slot::model).note.contains("isn't the file the session was saved with"),
                   model.getSlotInfo(Slot::model).note);
        }

        beginTest("Recovery: a lost tone (404) offers \"Find a replacement\", which runs load_tone for it");
        {
            Fixture fx;
            fx.signIn();
            fx.transport->toneStatus = 404;
            auto processor = missingProcessor(fx);
            umbriel::ui::UiModel model(*processor);
            Flow flow(model, Slot::model);
            flow.restore();
            expect(fx.queue.drainUntil([&] { return flow.getStage() == Stage::failed; }));
            expect(flow.getError() == T3kError::accessLost && flow.canFindReplacement(), flow.getErrorText());
            expect(processor->getSlotReference(Slot::model).reference == saved, "the reference is intact");

            fx.transport->toneStatus = 200;
            fx.browser.pick = 77; // the player picks a replacement on TONE3000
            flow.findReplacement();
            expect(flow.getStage() == Stage::waitingForBrowser);
            expect(fx.queue.drainUntil([&] { return flow.getStage() == Stage::choosingModel || flow.getStage() == Stage::failed; }));
            const auto opened = fx.browser.openedUrls();
            expect(opened.size() == 1, "one browser page");
            if (opened.size() == 1)
            {
                expectEquals(queryParam(opened[0], "prompt"), juce::String("load_tone"));
                expectEquals(queryParam(opened[0], "tone_id"), juce::String("42"));
            }
            expect(flow.getStage() == Stage::choosingModel, flow.getErrorText());
            flow.startDownload();
            expect(fx.queue.drainUntil([&] { return flow.getStage() == Stage::done || flow.getStage() == Stage::failed; }));
            const auto slot = processor->getSlotReference(Slot::model);
            expect(slot.status == state::SlotStatus::loaded && slot.reference.toneId == 77 && slot.reference.modelId == 772,
                   "the replacement plays with its own ids");
        }
    }

    //--------------------------------------------------------------------------
    void signOutTests()
    {
        beginTest("Sign-out clears the tokens and cancels work in flight; the slot is unchanged");
        Fixture fx;
        fx.signIn();
        auto processor = preparedProcessor(freshFolder("store"));
        fx.install(*processor);
        umbriel::ui::UiModel model(*processor);
        const auto before = loadLocal(*processor);
        expect(model.isTone3000SignedIn(), "precondition: signed in");
        fx.transport->stallDownload = true;
        Flow flow(model, Slot::model);
        expect(reachChoice(fx, flow), "precondition: model choice");
        flow.startDownload();
        expect(fx.queue.drainUntil([&] { return fx.transport->downloadsStarted > 0; }), "precondition: downloading");
        const auto start = now();
        model.signOutOfTone3000();
        expect(now() - start < promptMs, "sign-out never blocks");
        expect(fx.tokens->load().isEmpty(), "the tokens are gone");
        expect(!model.isTone3000SignedIn());
        expect(fx.queue.drainUntil([&] { return flow.getStage() == Stage::idle; }), "the download stopped");
        expect(processor->getSlotReference(Slot::model) == before, "the slot is unchanged");
    }

    //--------------------------------------------------------------------------
    void errorTextTests()
    {
        beginTest("Every error reads clearly; cancelled is quiet");
        for (const auto error : { T3kError::notConfigured, T3kError::timedOut, T3kError::signInRequired, T3kError::accessLost,
                                  T3kError::deniedByUser, T3kError::rateLimited, T3kError::network, T3kError::badResponse,
                                  T3kError::hostNotAllowed, T3kError::tooLarge, T3kError::wrongType, T3kError::storeFailed })
            expect(Flow::describe({ error, {} }).length() > 20, "error " + juce::String((int) error) + " has a text");
        expect(Flow::describe({ T3kError::cancelled, "Cancelled." }).isEmpty());
        expect(Flow::describe({}).isEmpty());

        beginTest("A download sent off tone3000.com is stopped and names the refused host; no error text carries a secret");
        Fixture fx;
        fx.transport->modelUrlBase = "https://cdn.example-storage.net/models/";
        auto processor = preparedProcessor(freshFolder("store"));
        fx.install(*processor);
        umbriel::ui::UiModel model(*processor);
        Flow flow(model, Slot::model);
        juce::StringArray shown;
        flow.onChange = [&] { shown.add(flow.getStatusText()); };
        expect(reachChoice(fx, flow), "precondition: model choice");
        flow.startDownload();
        expect(fx.queue.drainUntil([&] { return flow.getStage() == Stage::failed; }));
        expect(flow.getError() == T3kError::hostNotAllowed);
        expect(flow.getErrorText().contains("cdn.example-storage.net"), flow.getErrorText());
        expectEquals(fx.transport->downloadsStarted.load(), 0, "nothing was sent to that host");
        shown.add(flow.getErrorText());

        // Secrets the flow handled: the code, the tokens, the PKCE verifier and state.
        juce::StringArray secrets { fx.browser.code, fx.transport->accessToken, fx.transport->refreshToken };
        for (const auto& r : fx.transport->recorded())
            if (r.url.endsWith("/oauth/token"))
                secrets.add(queryParam("?" + r.body.toString(), "code_verifier"));
        const auto opened = fx.browser.openedUrls();
        if (!opened.isEmpty())
            secrets.add(queryParam(opened[0], "state"));
        secrets.removeEmptyStrings();
        expect(secrets.size() >= 5, "precondition: the secrets are known");
        for (const auto& text : shown)
            for (const auto& secret : secrets)
                expect(!text.contains(secret), "a secret leaked into: " + text.replace(secret, "<SECRET>"));
    }

    //--------------------------------------------------------------------------
    void clearCacheTests()
    {
        beginTest("Clear downloaded TONE3000 models: only unused TONE3000 entries go; markers stay");
        const auto store = freshFolder("store");
        auto processor = preparedProcessor(store);
        // Saved rigs keep their models too (F3): start with none (user rigs live in this run's temporary folder, which
        // other tests may have left rigs in).
        const auto deleteUserRigs = [](state::RigLibrary& library)
        {
            for (const auto& entry : library.list())
                if (!entry.factory)
                    library.deleteRig(entry.id);
        };
        deleteUserRigs(processor->getRigLibrary());
        auto& modelStore = processor->getModelStore();
        const auto used = modelStore.importFile(exampleModels.getChildFile("A2.nam"), state::sources::tone3000);
        const auto unused = modelStore.importFile(exampleModels.getChildFile("wavenet.nam"), state::sources::tone3000);
        const auto local = modelStore.importFile(exampleModels.getChildFile("lstm.nam"), state::sources::local);
        expect(used.ok() && unused.ok() && local.ok(), "precondition: store entries");
        expect(processor->loadFile(Slot::model, used.file).isEmpty(), "precondition: the session uses one");
        umbriel::ui::UiModel model(*processor);
        expectEquals(model.countTone3000Downloads(), 1);
        expectEquals(model.clearTone3000Downloads(), 1);
        expect(modelStore.find(used.sha256) != juce::File(), "the one in use stays");
        expect(modelStore.find(unused.sha256) == juce::File(), "the unused TONE3000 model is gone");
        expect(modelStore.find(local.sha256) != juce::File(), "local files stay");
        expectEquals(modelStore.info(unused.sha256).source, juce::String(state::sources::tone3000),
                     "its source marker stays, so a re-download is still never embedded");
        expectEquals(model.countTone3000Downloads(), 0);

        beginTest("Clear downloaded TONE3000 models keeps what another live instance uses; the question says what's lost");
        {
            const auto shared = freshFolder("store");
            auto first = preparedProcessor(shared);
            auto second = preparedProcessor(shared);
            auto& storeOf = first->getModelStore();
            // Files no other live processor in this test run plays (the one above plays A2.nam).
            const auto playedElsewhere = storeOf.importFile(exampleModels.getChildFile("lstm.nam"), state::sources::tone3000);
            const auto nobody = storeOf.importFile(exampleModels.getChildFile("my_model.nam"), state::sources::tone3000);
            expect(playedElsewhere.ok() && nobody.ok(), "precondition: store entries");
            expect(second->loadFile(Slot::model, playedElsewhere.file).isEmpty(), "precondition: the other instance plays one");
            umbriel::ui::UiModel firstModel(*first);
            expectEquals(firstModel.countTone3000Downloads(), 1, "only the model nobody uses counts");
            expectEquals(firstModel.clearTone3000Downloads(), 1);
            expect(storeOf.find(playedElsewhere.sha256) != juce::File(), "the other instance's model was deleted");
            expect(storeOf.find(nobody.sha256) == juce::File(), "the unused one is gone");

            second.reset(); // its registration goes with it
            expectEquals(firstModel.countTone3000Downloads(), 1, "once no instance uses it, it can be cleared");

            const auto question = umbriel::ui::HeaderBar::clearTone3000Question(2);
            expect(question.contains("2 downloaded TONE3000 models") && question.contains("open plugin instances")
                       && question.contains("saved rigs") && question.contains("private or deleted"),
                   question);
        }

        beginTest("Clear downloaded TONE3000 models keeps what a saved rig uses, though no instance plays it");
        {
            const auto shared = freshFolder("store");
            auto other = preparedProcessor(shared);
            auto& storeOf = other->getModelStore();
            auto& library = other->getRigLibrary();
            deleteUserRigs(library);
            // Files no live processor here plays (the first one above plays A2.nam).
            const auto inRig = storeOf.importFile(exampleModels.getChildFile("lstm.nam"), state::sources::tone3000);
            const auto loose = storeOf.importFile(exampleModels.getChildFile("wavenet.nam"), state::sources::tone3000);
            expect(inRig.ok() && loose.ok(), "precondition: store entries");
            umbriel::ui::UiModel otherModel(*other);
            expectEquals(otherModel.countTone3000Downloads(), 2, "precondition: no rig yet, both can be cleared");

            state::Rig rig;
            rig.name = "F3 rig keeps its capture";
            auto& amp = rig.slots[0];
            amp.source = state::rigSources::tone3000;
            amp.sha256 = inRig.sha256;
            amp.toneId = 12;
            amp.modelId = 34;
            juce::String id;
            expect(library.saveUserRig(rig, &id).wasOk(), "precondition: the rig is saved");
            expectEquals(otherModel.countTone3000Downloads(), 1, "the rig's model doesn't count");
            expectEquals(otherModel.clearTone3000Downloads(), 1);
            expect(storeOf.find(inRig.sha256) != juce::File(), "the saved rig's model stays");
            expect(storeOf.find(loose.sha256) == juce::File(), "the unused one is gone");

            expect(library.deleteRig(id).wasOk(), "precondition: the rig is deleted");
            expectEquals(otherModel.countTone3000Downloads(), 1, "once no rig uses it, it can be cleared");
        }
    }

    //--------------------------------------------------------------------------
    void accessibilityTests()
    {
        beginTest("The new controls have accessible names (slot card entry, dialog, Settings items)");
        Fixture fx;
        fx.signIn();
        auto processor = preparedProcessor(freshFolder("store"));
        fx.install(*processor);
        auto editor = openEditor(*processor);
        expect(editor != nullptr);
        if (editor == nullptr)
            return;
        auto& card = editor->getMainPanel().getSlotView(Slot::model);
        expectEquals(card.getTone3000Button().getTitle(), juce::String("Capture: browse TONE3000"));
        expect(card.getTone3000Link().getTitle().isNotEmpty());
        expect(!editor->getMainPanel().getSlotView(Slot::ir).getTone3000Button().isVisible(), "capture card only");

        card.openTone3000();
        auto* dialog = card.getTone3000Dialog();
        expect(dialog != nullptr);
        if (dialog != nullptr)
        {
            expect(fx.queue.drainUntil([&] { return dialog->getFlow().getStage() == Stage::choosingModel; }));
            int checked = 0;
            std::function<void(juce::Component&)> visit = [&](juce::Component& c)
            {
                if (!c.isVisible())
                    return;
                // Headless, so no accessibility handler exists: the title is what a handler would announce.
                if (dynamic_cast<juce::Button*>(&c) != nullptr || dynamic_cast<juce::ComboBox*>(&c) != nullptr)
                {
                    ++checked;
                    expect(c.getTitle().trim().isNotEmpty(), "an unnamed control in the dialog");
                }
                for (auto* child : c.getChildren())
                    visit(*child);
            };
            visit(*dialog);
            expect(checked >= 3, "the dialog's controls were checked (" + juce::String(checked) + ")");
            card.closeTone3000();
            expect(card.getTone3000Dialog() == nullptr);
        }

        auto& header = editor->getHeader();
        auto menu = header.buildSettingsMenu();
        juce::StringArray texts;
        for (juce::PopupMenu::MenuItemIterator it(menu); it.next();)
            if (it.getItem().itemID >= umbriel::ui::HeaderBar::t3kSignIn && it.getItem().itemID <= umbriel::ui::HeaderBar::t3kClearCache)
                texts.add(it.getItem().text);
        expectEquals(texts.size(), 3, "Sign in, Sign out, Clear");
        expect(texts.joinIntoString("|").contains("Sign out of TONE3000"), texts.joinIntoString("|"));
        header.handleSettingsChoice(umbriel::ui::HeaderBar::t3kSignOut);
        expect(fx.tokens->load().isEmpty(), "Sign out from the Settings menu");
        header.handleSettingsChoice(umbriel::ui::HeaderBar::t3kSignIn);
        expect(header.getTone3000Dialog() != nullptr
                   && header.getTone3000Dialog()->getFlow().getStage() == Stage::splash,
               "Sign in opens the splash");
        header.closeTone3000Dialog();
        closeEditor(*processor, editor);
    }
};

Tone3000UiTests tone3000UiTests;
} // namespace
