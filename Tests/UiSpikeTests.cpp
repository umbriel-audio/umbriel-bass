// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

// UI spike (N17) test host, Windows only, never part of the shipped plugin. Drives the real spike editors on screen:
// open/close cycling with leak checks, page-ready timing, the 30 fps sonar path end to end, the missing-WebView2
// fallback and host scaling. With --measure it also prints the numbers for docs/ui-spike-results.md (CPU, memory for
// 1 and 8 instances, 500 web cycles). WebView2 runs in child processes (msedgewebview2.exe), so CPU and memory are
// summed over this process and all its descendants.

#include <algorithm>
#include <atomic>
#include <cmath>
#include <iostream>
#include <thread>
#include <vector>

#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_gui_extra/juce_gui_extra.h>

#include "spike/SpikeEditor.h"
#include "spike/SpikeProcessor.h"
#include "spike/WebPanel.h"

#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <psapi.h>
#include <tlhelp32.h>

namespace
{
using namespace umbriel::spike;

bool measureMode = false;
juce::String onlyFilter; // --only <text>: run just the steps whose name contains it (for local investigation)

bool wanted(const char* step)
{
    return onlyFilter.isEmpty() || juce::String(step).containsIgnoreCase(onlyFilter);
}

double nowMs()
{
    return juce::Time::getMillisecondCounterHiRes();
}

// ---- Process-tree metrics -------------------------------------------------------------------------------------------
std::vector<DWORD> processTree()
{
    std::vector<DWORD> tree { GetCurrentProcessId() };
    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot == INVALID_HANDLE_VALUE)
        return tree;
    std::vector<PROCESSENTRY32W> all;
    PROCESSENTRY32W entry { sizeof(entry) };
    for (BOOL ok = Process32FirstW(snapshot, &entry); ok; ok = Process32NextW(snapshot, &entry))
        all.push_back(entry);
    CloseHandle(snapshot);
    for (size_t i = 0; i < tree.size(); ++i)
        for (const auto& e : all)
            if (e.th32ParentProcessID == tree[i] && e.th32ProcessID != tree[i]
                && std::find(tree.begin(), tree.end(), e.th32ProcessID) == tree.end())
                tree.push_back(e.th32ProcessID);
    return tree;
}

struct TreeSample
{
    double cpuMs = 0.0;     // user + kernel time, summed
    double privateMb = 0.0; // commit charge, summed
    int processes = 0;
    int userObjects = 0;    // this process's USER handles (windows, ...)
    int gdiObjects = 0;
};

TreeSample sampleTree()
{
    TreeSample s;
    s.userObjects = (int) GetGuiResources(GetCurrentProcess(), GR_USEROBJECTS);
    s.gdiObjects = (int) GetGuiResources(GetCurrentProcess(), GR_GDIOBJECTS);
    for (DWORD pid : processTree())
    {
        HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
        if (h == nullptr)
            continue;
        FILETIME created, exited, kernel, user;
        if (GetProcessTimes(h, &created, &exited, &kernel, &user))
        {
            auto ms = [](FILETIME t) { return (double) (((ULONGLONG) t.dwHighDateTime << 32) | t.dwLowDateTime) / 1.0e4; };
            s.cpuMs += ms(kernel) + ms(user);
        }
        PROCESS_MEMORY_COUNTERS_EX counters {};
        if (K32GetProcessMemoryInfo(h, (PROCESS_MEMORY_COUNTERS*) &counters, sizeof(counters)))
            s.privateMb += (double) counters.PrivateUsage / (1024.0 * 1024.0);
        ++s.processes;
        CloseHandle(h);
    }
    return s;
}

void pump(int ms)
{
    juce::MessageManager::getInstance()->runDispatchLoopUntil(ms);
}

template <typename Predicate>
bool pumpUntil(Predicate&& done, int timeoutMs)
{
    const double end = nowMs() + timeoutMs;
    while (!done())
    {
        if (nowMs() > end)
            return false;
        pump(2);
    }
    return true;
}

// Plays a 41 Hz (low E) pluck-ish tone with a little noise through processBlock at real-time pace, like a host.
class FakeAudioThread
{
public:
    explicit FakeAudioThread(SpikeProcessor& p) : processor(p)
    {
        processor.setPlayConfigDetails(1, 2, 48000.0, 256);
        processor.prepareToPlay(48000.0, 256);
        thread = std::thread([this] { run(); });
    }
    ~FakeAudioThread()
    {
        running = false;
        thread.join();
    }

private:
    void run()
    {
        juce::AudioBuffer<float> buffer(2, 256);
        juce::MidiBuffer midi;
        juce::Random random(7);
        double phase = 0.0, t = 0.0;
        const double start = nowMs();
        long long blocks = 0;
        while (running)
        {
            buffer.clear();
            auto* data = buffer.getWritePointer(0);
            for (int i = 0; i < 256; ++i, t += 1.0 / 48000.0)
            {
                phase += 41.2 / 48000.0;
                const double env = std::exp(-std::fmod(t, 2.0) * 1.5);
                data[i] = (float) (0.5 * env * std::sin(juce::MathConstants<double>::twoPi * phase)
                                   + 0.01 * (random.nextFloat() - 0.5f));
            }
            processor.processBlock(buffer, midi);
            ++blocks;
            const double due = start + (double) blocks * 256.0 / 48.0;
            if (const double wait = due - nowMs(); wait > 0.0)
                std::this_thread::sleep_for(std::chrono::microseconds((long long) (wait * 1000.0)));
        }
    }

    SpikeProcessor& processor;
    std::atomic<bool> running { true };
    std::thread thread;
};

// An editor inside a host window, the way JUCE's plugin wrappers embed it: the editor is a child of a top-level
// component, so a host scale factor (AudioProcessorEditor::setScaleFactor) becomes a transform the wrapper sizes to.
struct OpenEditor
{
    explicit OpenEditor(SpikeProcessor& processor, int x = 80, int y = 80)
        : owner(processor), editor(dynamic_cast<SpikeEditor*>(processor.createEditorIfNeeded()))
    {
        window.addAndMakeVisible(*editor);
        fitToEditor();
        window.setTopLeftPosition(x, y);
        window.addToDesktop(juce::ComponentPeer::windowHasTitleBar);
        window.setVisible(true);
    }
    ~OpenEditor() { close(); }

    void fitToEditor() { window.setSize(editor->getBoundsInParent().getWidth(), editor->getBoundsInParent().getHeight()); }

    // What a plugin wrapper does when the host closes the editor.
    void close()
    {
        if (editor == nullptr)
            return;
        owner.editorBeingDeleted(editor.get());
        editor = nullptr;
        window.removeFromDesktop();
    }

    SpikeProcessor& owner;
    juce::Component window;
    std::unique_ptr<SpikeEditor> editor;
};

double median(std::vector<double> v)
{
    if (v.empty())
        return -1.0;
    std::sort(v.begin(), v.end());
    return v[v.size() / 2];
}

double percentile(std::vector<double> v, double p)
{
    if (v.empty())
        return -1.0;
    std::sort(v.begin(), v.end());
    return v[(size_t) std::min(v.size() - 1, (size_t) (p * (double) v.size()))];
}

juce::String fmt(double v, int places = 1)
{
    return juce::String(v, places);
}

// The WebView2 host window inside the editor's top-level window: the largest visible direct child HWND (WebView2
// parents its own Chromium windows to that one; JUCE sizes it from the component's bounds).
RECT webViewWindowRect(HWND parent, juce::String& description)
{
    RECT best {};
    long bestArea = 0;
    for (HWND child = GetWindow(parent, GW_CHILD); child != nullptr; child = GetWindow(child, GW_HWNDNEXT))
    {
        RECT r {};
        GetWindowRect(child, &r);
        wchar_t className[128] {};
        GetClassNameW(child, className, 127);
        description << juce::String(className) << " " << juce::String(r.right - r.left) << "x"
                    << juce::String(r.bottom - r.top) << (IsWindowVisible(child) ? "" : " (hidden)") << "; ";
        const long area = (r.right - r.left) * (r.bottom - r.top);
        if (IsWindowVisible(child) && area > bestArea)
        {
            best = r;
            bestArea = area;
        }
    }
    return best;
}

class UiSpikeTests : public juce::UnitTest
{
public:
    UiSpikeTests() : juce::UnitTest("UI spike editors", "UiSpike") {}

    void runTest() override
    {
        beginTest("WebView2 runtime is available (precondition for the web editor tests)");
        const bool runtime = WebPanel::isRuntimeAvailable();
        expect(runtime, "WebView2 runtime not found: the web editor tests below would prove nothing");
        if (!runtime)
            return;

        // GitHub-hosted Windows runners have no interactive desktop, so WebView2 never renders a page there. Probe once:
        // on CI, a page that never becomes ready skips the web-panel tests (each would wait out its timeouts and blow the
        // job limit); anywhere else it is a failure. The native-panel tests always run.
        beginTest("A web editor page becomes ready (precondition for the web-panel tests)");
        const bool web = webPageBecomesReady();
        if (!web && juce::SystemStats::getEnvironmentVariable("GITHUB_ACTIONS", {}) == "true")
            logMessage("  SKIPPED on CI: no web editor page became ready (headless runner, no WebView2 rendering)");
        else
            expect(web, "no web editor page became ready within 15 s");

        if (measureMode)
        {
            if (web && wanted("web cpu")) cpu(EditorKind::web);
            if (wanted("native cpu")) cpu(EditorKind::native);
            if (web && wanted("web memory")) memory(EditorKind::web);
            if (wanted("native memory")) memory(EditorKind::native);
        }
        if (web && wanted("web cycles")) webOpenClose(measureMode ? 500 : 60);
        if (wanted("native cycles")) nativeOpenClose(500);
        if (web && wanted("web sonar")) sonarEndToEnd(EditorKind::web);
        if (wanted("native sonar")) sonarEndToEnd(EditorKind::native);
        if (wanted("fallback")) missingRuntimeFallback();
        if (web && wanted("scaling")) scaling();
        if (web && wanted("state")) stateKeepsEditorChoice();
    }

private:
    bool webPageBecomesReady()
    {
        SpikeProcessor processor;
        processor.setEditorKind(EditorKind::web);
        OpenEditor open(processor);
        auto* panel = open.editor->getWebPanel();
        const bool ready = panel != nullptr && pumpUntil([&] { return panel->isPageReady(); }, 15000);
        open.close();
        return ready;
    }

    void webOpenClose(int cycles)
    {
        beginTest("Web editor: " + juce::String(cycles) + "x open -> page ready -> close, no crash or leak");
        SpikeProcessor processor;
        processor.setEditorKind(EditorKind::web);
        std::vector<double> readyMs;
        double coldMs = -1.0;
        int notReady = 0;
        TreeSample afterWarmup;
        const int warmup = std::min(20, cycles / 3);
        for (int i = 0; i < cycles; ++i)
        {
            OpenEditor open(processor);
            auto* panel = open.editor->getWebPanel();
            if (!pumpUntil([&] { return panel->isPageReady(); }, 15000))
                ++notReady;
            else if (i == 0)
                coldMs = panel->getMsToPageReady();
            else
                readyMs.push_back(panel->getMsToPageReady());
            if (i + 1 == warmup)
            {
                open.close();
                pumpUntil([] { return sampleTree().processes <= 1; }, 60000); // let WebView2 settle first
                afterWarmup = sampleTree();
            }
        }
        // WebView2 tears its processes down asynchronously after the last view closes; give it up to 60 s.
        const double settleStart = nowMs();
        pumpUntil([&] { return sampleTree().processes <= 1; }, 60000);
        const double settleMs = nowMs() - settleStart;
        pump(1000);
        const auto end = sampleTree();
        logMessage("  web cycles: WebView2 processes back to baseline after " + fmt(settleMs / 1000.0) + " s");
        expectEquals(notReady, 0, "some web editors never reported their page ready");
        expectEquals(juce::Desktop::getInstance().getNumComponents(), 0, "an editor window outlived its editor");
        const double growthMb = end.privateMb - afterWarmup.privateMb;
        // A leaked WebView2 instance costs tens of MB; allow some allocator and cache drift.
        expectLessThan(growthMb, 64.0, "process-tree private memory grew across open/close cycles");
        expectEquals(WebPanel::getLiveBrowserCount(), 0, "a WebBrowserComponent outlived its editor");
        expectEquals(end.processes, 1, "WebView2 processes outlived their editors by more than 60 s");
        expectLessThan(end.userObjects - afterWarmup.userObjects, 50, "USER handles (windows) leaked");
        expectLessThan(end.gdiObjects - afterWarmup.gdiObjects, 50, "GDI handles leaked");
        logMessage("  web cycles: USER handles " + juce::String(afterWarmup.userObjects) + " -> "
                   + juce::String(end.userObjects) + ", GDI " + juce::String(afterWarmup.gdiObjects) + " -> "
                   + juce::String(end.gdiObjects));
        logMessage("  web open: cold " + fmt(coldMs) + " ms, warm median " + fmt(median(readyMs)) + " ms, p95 "
                   + fmt(percentile(readyMs, 0.95)) + " ms, max " + fmt(percentile(readyMs, 1.0)) + " ms");
        logMessage("  web cycles " + juce::String(cycles) + ": tree private " + fmt(afterWarmup.privateMb) + " -> "
                   + fmt(end.privateMb) + " MB (" + fmt(growthMb) + " MB), processes " + juce::String(afterWarmup.processes)
                   + " -> " + juce::String(end.processes));
        expect(coldMs >= 0.0 && coldMs < 5000.0, "cold open took " + fmt(coldMs) + " ms");
    }

    void nativeOpenClose(int cycles)
    {
        beginTest("Native editor: " + juce::String(cycles) + "x open -> first frame -> close, no crash or leak");
        SpikeProcessor processor;
        processor.setEditorKind(EditorKind::native);
        std::vector<double> openMs;
        TreeSample afterWarmup;
        for (int i = 0; i < cycles; ++i)
        {
            const double start = nowMs();
            OpenEditor open(processor);
            auto* peer = open.editor->getPeer();
            expect(peer != nullptr);
            if (peer != nullptr)
                peer->performAnyPendingRepaintsNow();
            openMs.push_back(nowMs() - start);
            pump(5);
            if (i == 19)
            {
                open.close();
                pump(100);
                afterWarmup = sampleTree();
            }
        }
        pump(300);
        const auto end = sampleTree();
        expectEquals(juce::Desktop::getInstance().getNumComponents(), 0, "an editor window outlived its editor");
        const double growthMb = end.privateMb - afterWarmup.privateMb;
        expectLessThan(growthMb, 16.0, "private memory grew across native open/close cycles");
        expectLessThan(end.userObjects - afterWarmup.userObjects, 50, "USER handles (windows) leaked");
        expectLessThan(end.gdiObjects - afterWarmup.gdiObjects, 50, "GDI handles leaked");
        logMessage("  native open (construct + first paint): cold " + fmt(openMs.front()) + " ms, warm median "
                   + fmt(median({ openMs.begin() + 1, openMs.end() })) + " ms, p95 "
                   + fmt(percentile({ openMs.begin() + 1, openMs.end() }, 0.95)) + " ms");
        logMessage("  native cycles " + juce::String(cycles) + ": private " + fmt(afterWarmup.privateMb) + " -> "
                   + fmt(end.privateMb) + " MB (" + fmt(growthMb) + " MB)");
    }

    void sonarEndToEnd(EditorKind kind)
    {
        const bool web = kind == EditorKind::web;
        beginTest(juce::String(web ? "Web" : "Native") + " sonar: audio thread -> FIFO -> editor at ~30 fps");
        SpikeProcessor processor;
        processor.setEditorKind(kind);
        FakeAudioThread audio(processor);
        OpenEditor open(processor);
        if (web)
            expect(pumpUntil([&] { return open.editor->getWebPanel()->isPageReady(); }, 15000), "page never ready");
        pump(1200); // past the page's first once-a-second stats report
        const auto before = web ? open.editor->getWebPanel()->getFramesDrawnByPage()
                                : open.editor->getNativePanel()->getFramesDrawn();
        pump(3000);
        const auto after = web ? open.editor->getWebPanel()->getFramesDrawnByPage()
                               : open.editor->getNativePanel()->getFramesDrawn();
        const double fps = (after - before) / 3.0;
        logMessage("  " + juce::String(web ? "web page drew " : "native drew ") + fmt(fps) + " sonar frames/s, feed dropped "
                   + juce::String((juce::int64) processor.getFeed().droppedSamples()) + " samples");
        expectGreaterThan(fps, 20.0, "sonar frame rate");
        expectEquals((int) processor.getFeed().droppedSamples(), 0, "the editor didn't keep up with the feed");
    }

    void missingRuntimeFallback()
    {
        beginTest("Missing WebView2 runtime: readable native fallback instead of a blank or IE page");
        // Pointing the loader at an empty runtime folder is how a machine without the runtime looks to WebView2.
        const auto empty = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("umbriel-no-webview2");
        empty.createDirectory();
        SetEnvironmentVariableW(L"WEBVIEW2_BROWSER_EXECUTABLE_FOLDER", empty.getFullPathName().toWideCharPointer());
        {
            SpikeProcessor processor;
            processor.setEditorKind(EditorKind::web);
            OpenEditor open(processor);
            pump(300);
            auto* panel = open.editor->getWebPanel();
            expect(panel->isShowingFallback(), "no fallback shown without a WebView2 runtime");
            expect(panel->getBrowser() == nullptr, "a browser was created without a WebView2 runtime");
            open.editor->setKind(EditorKind::native);
            expect(open.editor->getNativePanel() != nullptr, "the native editor must still be reachable");
        }
        SetEnvironmentVariableW(L"WEBVIEW2_BROWSER_EXECUTABLE_FOLDER", nullptr);
        empty.deleteRecursively();
        expect(WebPanel::isRuntimeAvailable(), "runtime should be available again");
    }

    void scaling()
    {
        for (float scale : { 1.25f, 1.5f })
        {
            beginTest("Host scale " + juce::String(juce::roundToInt(scale * 100)) + "%: web view and native editor follow");
            for (auto kind : { EditorKind::web, EditorKind::native })
            {
                SpikeProcessor processor;
                processor.setEditorKind(kind);
                OpenEditor open(processor);
                auto& editor = *open.editor;
                if (kind == EditorKind::web)
                    expect(pumpUntil([&] { return editor.getWebPanel()->isPageReady(); }, 15000));
                editor.setScaleFactor(scale); // what VST3/CLAP hosts call on a HiDPI or scaled display
                open.fitToEditor();
                pump(300);
                auto* peer = editor.getPeer();
                expect(peer != nullptr);
                if (peer == nullptr)
                    continue;
                const double desktopScale = peer->getPlatformScaleFactor();
                RECT window {};
                GetClientRect((HWND) peer->getNativeHandle(), &window);
                const int expectedWidth = juce::roundToInt(editor.getWidth() * scale * desktopScale);
                expectWithinAbsoluteError((int) window.right, expectedWidth, 2, "editor window width");
                if (kind == EditorKind::web)
                {
                    juce::String children;
                    const RECT web = webViewWindowRect((HWND) peer->getNativeHandle(), children);
                    logMessage("  child windows: " + children);
                    const auto panel = editor.getWebPanel()->getBounds();
                    expectWithinAbsoluteError((int) (web.right - web.left),
                                              juce::roundToInt(panel.getWidth() * scale * desktopScale), 2,
                                              "WebView2 child window width");
                    expectWithinAbsoluteError((int) (web.bottom - web.top),
                                              juce::roundToInt(panel.getHeight() * scale * desktopScale), 2,
                                              "WebView2 child window height");
                    logMessage("  web @" + fmt(scale, 2) + " x desktop " + fmt(desktopScale, 2) + ": panel "
                               + juce::String(panel.getWidth()) + "x" + juce::String(panel.getHeight()) + " -> HWND "
                               + juce::String(web.right - web.left) + "x" + juce::String(web.bottom - web.top) + " px");
                }
            }
        }
    }

    void stateKeepsEditorChoice()
    {
        beginTest("Editor choice and parameters survive a session save/reload");
        SpikeProcessor a;
        a.setEditorKind(EditorKind::native);
        a.getState().getParameter("drive")->setValueNotifyingHost(0.8f);
        juce::MemoryBlock saved;
        a.getStateInformation(saved);
        SpikeProcessor b;
        b.setStateInformation(saved.getData(), (int) saved.getSize());
        expect(b.getEditorKind() == EditorKind::native);
        expectWithinAbsoluteError(b.getState().getParameter("drive")->getValue(), 0.8f, 1.0e-3f);
    }

    void cpu(EditorKind kind)
    {
        const bool web = kind == EditorKind::web;
        beginTest(juce::String("Measure: ") + (web ? "web" : "native") + " editor CPU, idle and with the sonar running");
        SpikeProcessor processor;
        processor.setEditorKind(kind);
        auto measure = [&](int ms)
        {
            const auto a = sampleTree();
            const double t0 = nowMs();
            pump(ms);
            const auto b = sampleTree();
            return 100.0 * (b.cpuMs - a.cpuMs) / (nowMs() - t0);
        };
        double baselineAudio = 0.0, idle = 0.0, running = 0.0;
        {
            FakeAudioThread audio(processor);
            pump(500);
            baselineAudio = measure(5000); // audio thread alone, no editor
        }
        {
            OpenEditor open(processor);
            if (web)
                pumpUntil([&] { return open.editor->getWebPanel()->isPageReady(); }, 15000);
            pump(2000);
            idle = measure(5000); // editor open, no audio: the sonar timer runs on silence
            FakeAudioThread audio(processor);
            pump(1000);
            running = measure(5000) - baselineAudio;
        }
        logMessage("  " + juce::String(web ? "web" : "native") + " CPU (% of one core, process tree): idle "
                   + fmt(idle, 2) + ", sonar running " + fmt(running, 2) + " (audio-thread baseline "
                   + fmt(baselineAudio, 2) + " subtracted)");
    }

    void memory(EditorKind kind)
    {
        const bool web = kind == EditorKind::web;
        beginTest(juce::String("Measure: ") + (web ? "web" : "native") + " editor memory, 1 and 8 instances");
        pump(2000);
        const auto base = sampleTree();
        std::vector<std::unique_ptr<SpikeProcessor>> processors;
        std::vector<std::unique_ptr<OpenEditor>> editors;
        double oneMb = 0.0;
        for (int i = 0; i < 8; ++i)
        {
            processors.push_back(std::make_unique<SpikeProcessor>());
            processors.back()->setEditorKind(kind);
            editors.push_back(std::make_unique<OpenEditor>(*processors.back(), 40 + 30 * i, 40 + 30 * i));
            if (web)
                pumpUntil([&] { return editors.back()->editor->getWebPanel()->isPageReady(); }, 15000);
            pump(1500);
            if (i == 0)
                oneMb = sampleTree().privateMb - base.privateMb;
        }
        pump(2000);
        const auto eight = sampleTree();
        logMessage("  " + juce::String(web ? "web" : "native") + " memory (process-tree private bytes): 1 instance +"
                   + fmt(oneMb) + " MB, 8 instances +" + fmt(eight.privateMb - base.privateMb) + " MB, "
                   + juce::String(eight.processes) + " processes");
        editors.clear();
        processors.clear();
        pump(2000);
    }
};

UiSpikeTests uiSpikeTests;

class ConsoleTestRunner : public juce::UnitTestRunner
{
    void logMessage(const juce::String& message) override { std::cout << message << std::endl; }
};
} // namespace

// Usage: UmbrielUiSpikeTests [--measure] [--only <step>]. --measure adds 500 web cycles, CPU and memory measurements.
int main(int argc, char* argv[])
{
    juce::ScopedJuceInitialiser_GUI juce;
    for (int i = 1; i < argc; ++i)
    {
        const juce::String arg(argv[i]);
        if (arg == "--measure")
            measureMode = true;
        else if (arg == "--only" && i + 1 < argc)
            onlyFilter = argv[++i];
    }

    ConsoleTestRunner runner;
    runner.setAssertOnFailure(false);
    runner.runTestsInCategory("UiSpike");

    int failures = 0;
    for (int i = 0; i < runner.getNumResults(); ++i)
        failures += runner.getResult(i)->failures;
    if (runner.getNumResults() == 0)
    {
        std::cout << "NO TESTS RAN" << std::endl;
        return 1;
    }
    std::cout << (failures == 0 ? "ALL UI SPIKE TESTS PASSED" : "UI SPIKE TESTS FAILED") << std::endl;
    return failures == 0 ? 0 : 1;
}
