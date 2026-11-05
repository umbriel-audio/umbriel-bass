// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

// Soak, lifecycle and perf runner (N30). Not part of the per-push gates: ./build.ps1 -Soak runs it locally and
// .github/workflows/nightly.yml runs it every night.
//
// Usage: UmbrielBassSoak [SelfTest] [Lifecycle] [Perf] [Soak]   (none: all four, in that order)
//        [--seconds N] [--out DIR] [--cpu-budget PCT] [--l5-tolerance F] [--max-glitch-rate R] [--glitch-factor F]
//        [--max-glitchy-seconds SHARE] [--max-glitches-per-second N]
//        [--memory-drift-mb MB] [--lifecycle-drift-mb MB] [--lifecycle-instances N] [--lifecycle-editors N]
//        [--perf-seconds S] [--perf-repeats N] [--perf-decay S]
// Exit code 0 = every selected category passed.

#include <algorithm>
#include <iostream>
#include <memory>
#include <vector>

#include "AllocationTracker.h"
#include "PluginEditor.h"
#include "PluginProcessor.h"
#include "SoakHarness.h"

namespace
{
using Slot = UmbrielProcessor::Slot;
using soak::Inject;

soak::SoakConfig soakConfigFromOptions()
{
    const auto& o = soak::options();
    soak::SoakConfig c;
    c.audioSeconds = o.soakSeconds;
    c.glitchFactor = o.glitchFactor;
    c.maxGlitchRate = o.maxGlitchRate;
    c.maxGlitchySeconds = o.maxGlitchySeconds;
    c.maxGlitchesPerSecond = o.maxGlitchesPerSecond;
    c.memoryDriftMb = o.memoryDriftMb;
    return c;
}

// The self-tests' short soak: every event type several times in 16 s of audio, six memory samples. It judges with the
// runner's tolerances (the nightly's wider CI limits included), so each injected fault is shown to fail under the
// limits that actually gate the run.
soak::SoakConfig quickSoak(Inject inject)
{
    auto c = soakConfigFromOptions();
    c.audioSeconds = 16.0;
    c.swapEvery = 2.0;
    c.editorEvery = 2.5;
    c.stateEvery = 3.0;
    c.inject = inject;
    return c;
}

// ---- Lifecycle (R4) -----------------------------------------------------------------------------------------------

struct LifecycleReport
{
    int instances = 0, editorCycles = 0, modelLoads = 0;
    double msPerInstance = 0.0, msPerEditor = 0.0;
    double instanceDriftMb = 0.0, editorDriftMb = 0.0;
    bool memoryEvaluated = false, editorOnScreen = false;
    juce::StringArray failures, notes;

    bool passed() const { return failures.isEmpty(); }
    bool failedWith(const juce::String& key) const
    {
        for (const auto& f : failures)
            if (f.containsIgnoreCase(key))
                return true;
        return false;
    }
};

void pumpMessages() { juce::MessageManager::getInstance()->runDispatchLoopUntil(1); }

LifecycleReport runLifecycle(int instances, int editors, double driftLimitMb, Inject inject)
{
    LifecycleReport report;
    report.memoryEvaluated = soak::memoryIsMeaningful() && soak::workingSetBytes() > 0;
    const auto a2 = soak::exampleModel("A2.nam");
    std::vector<std::unique_ptr<char[]>> injectedLeak;
    const auto leakIfInjected = [&]
    {
        if (inject != Inject::leak)
            return;
        constexpr size_t leakBytes = 64u * 1024u * 1024u;
        injectedLeak.push_back(std::make_unique<char[]>(leakBytes));
        std::fill_n(injectedLeak.back().get(), leakBytes, (char) 1);
    };

    // 1. Instantiate, prepare, process, destroy; every 100th also loads a capture (precondition: it plays).
    {
        juce::AudioBuffer<float> buffer(2, 64);
        juce::MidiBuffer midi;
        const int baselineAt = juce::jmax(1, instances / 10);
        double baseline = 0.0;
        const auto start = juce::Time::getMillisecondCounterHiRes();
        for (int i = 0; i < instances; ++i)
        {
            auto processor = std::make_unique<UmbrielProcessor>();
            processor->setRateAndBufferSizeDetails(48000.0, 64);
            processor->prepareToPlay(48000.0, 64);
            if (i % 100 == 0)
            {
                if (inject != Inject::noModel)
                    processor->loadFile(Slot::model, a2);
                if (processor->getDescription(Slot::model).isEmpty())
                    report.failures.addIfNotAlreadyThere("precondition: instance " + juce::String(i) + " has no capture loaded");
                else
                    ++report.modelLoads;
            }
            for (int b = 0; b < 4; ++b)
            {
                buffer.clear();
                buffer.setSample(0, 0, 0.5f);
                processor->processBlock(buffer, midi);
            }
            processor.reset();
            ++report.instances;
            if (i % 50 == 0)
                pumpMessages();
            if (i + 1 == baselineAt)
                baseline = soak::toMb(soak::workingSetBytes());
        }
        report.msPerInstance = (juce::Time::getMillisecondCounterHiRes() - start) / juce::jmax(1, instances);
        pumpMessages();
        leakIfInjected();
        report.instanceDriftMb = soak::toMb(soak::workingSetBytes()) - baseline;
    }

    // 2. Editor open/close on one processor (detached when there's no display; on screen every 10th cycle otherwise).
    {
        report.editorOnScreen = soak::hasDisplay();
        if (!report.editorOnScreen)
            report.notes.add("No display: editor cycles run detached (created and destroyed, never on screen).");
        UmbrielProcessor processor;
        processor.setRateAndBufferSizeDetails(48000.0, 64);
        processor.prepareToPlay(48000.0, 64);
        if (inject != Inject::noModel)
            processor.loadFile(Slot::model, a2);
        if (processor.getDescription(Slot::model).isEmpty())
            report.failures.addIfNotAlreadyThere("precondition: the editor's processor has no capture loaded");

        const int desktopComponents = juce::Desktop::getInstance().getNumComponents();
        const int baselineAt = juce::jmax(1, editors / 10);
        double baseline = 0.0;
        const auto start = juce::Time::getMillisecondCounterHiRes();
        for (int i = 0; i < editors; ++i)
        {
            std::unique_ptr<juce::AudioProcessorEditor> editor(processor.createEditorIfNeeded());
            if (editor == nullptr)
            {
                report.failures.add("createEditor returned null at cycle " + juce::String(i));
                break;
            }
            // N24: a harness processor has no plugin wrapper, so the first-run setup never touches the machine's
            // real UI settings or bass profiles from here.
            if (auto* umbriel = dynamic_cast<UmbrielEditor*>(editor.get());
                umbriel != nullptr && umbriel->getFirstRun() != nullptr)
                report.failures.addIfNotAlreadyThere("the first-run setup showed in a soak editor");
            if (report.editorOnScreen && i % 10 == 0)
            {
                juce::Component window;
                window.setSize(editor->getWidth(), editor->getHeight());
                window.addAndMakeVisible(*editor);
                window.addToDesktop(0);
                window.setVisible(true);
                pumpMessages();
                window.removeChildComponent(editor.get());
                window.removeFromDesktop();
            }
            processor.editorBeingDeleted(editor.get());
            editor.reset();
            ++report.editorCycles;
            if (i % 25 == 0)
                pumpMessages();
            if (i + 1 == baselineAt)
                baseline = soak::toMb(soak::workingSetBytes());
        }
        report.msPerEditor = (juce::Time::getMillisecondCounterHiRes() - start) / juce::jmax(1, editors);
        pumpMessages();
        leakIfInjected();
        report.editorDriftMb = soak::toMb(soak::workingSetBytes()) - baseline;
        if (juce::Desktop::getInstance().getNumComponents() != desktopComponents)
            report.failures.add("editor cycles left windows on the desktop");
    }

    if (report.instances != instances)
        report.failures.add("only " + juce::String(report.instances) + " of " + juce::String(instances) + " instances ran");
    if (report.editorCycles != editors)
        report.failures.add("only " + juce::String(report.editorCycles) + " of " + juce::String(editors) + " editor cycles ran");
    if (report.memoryEvaluated)
    {
        if (report.instanceDriftMb > driftLimitMb)
            report.failures.add("memory: instance cycles grew the working set " + juce::String(report.instanceDriftMb, 1)
                                + " MB (allowed " + juce::String(driftLimitMb, 1) + ")");
        if (report.editorDriftMb > driftLimitMb)
            report.failures.add("memory: editor cycles grew the working set " + juce::String(report.editorDriftMb, 1)
                                + " MB (allowed " + juce::String(driftLimitMb, 1) + ")");
    }
    else
        report.notes.add("Memory drift not evaluated (ASan build or no process memory counter).");
    return report;
}

juce::var toJson(const LifecycleReport& r)
{
    auto* o = new juce::DynamicObject();
    o->setProperty("build", soak::buildDescription());
    o->setProperty("passed", r.passed());
    o->setProperty("instances", r.instances);
    o->setProperty("editorCycles", r.editorCycles);
    o->setProperty("editorOnScreen", r.editorOnScreen);
    o->setProperty("msPerInstance", r.msPerInstance);
    o->setProperty("msPerEditor", r.msPerEditor);
    o->setProperty("instanceDriftMb", r.instanceDriftMb);
    o->setProperty("editorDriftMb", r.editorDriftMb);
    o->setProperty("memoryEvaluated", r.memoryEvaluated);
    o->setProperty("failures", r.failures);
    o->setProperty("notes", r.notes);
    return juce::var(o);
}

juce::String toMarkdown(const LifecycleReport& r)
{
    juce::String md;
    md << "### Lifecycle " << (r.passed() ? "PASSED" : "FAILED") << "\n\n| Metric | Value |\n|---|---|\n";
    md << "| Instantiate / prepare / process / destroy | " << r.instances << " x, " << juce::String(r.msPerInstance, 2)
       << " ms each, drift " << juce::String(r.instanceDriftMb, 1) << " MB |\n";
    md << "| Editor open / close | " << r.editorCycles << " x" << (r.editorOnScreen ? " (every 10th on screen)" : " (detached)")
       << ", " << juce::String(r.msPerEditor, 2) << " ms each, drift " << juce::String(r.editorDriftMb, 1) << " MB |\n";
    for (const auto& f : r.failures)
        md << "\n- FAIL: " << f;
    for (const auto& n : r.notes)
        md << "\n- " << n;
    md << "\n\n";
    return md;
}
} // namespace

class SoakTests : public juce::UnitTest
{
public:
    SoakTests() : juce::UnitTest("Umbriel Bass: Soak", "Soak") {}

    void runTest() override
    {
        const auto config = soakConfigFromOptions();
        beginTest("Soak: " + soak::whole(config.audioSeconds)
                  + " s of audio at 48 kHz / 64 with automation, swaps, editor and state cycles");
        logMessage(soak::buildDescription());
        logMessage(alloc_tracker::coversMalloc() ? "Allocation tracking covers malloc/free and new/delete"
                                                 : "Allocation tracking covers new/delete (Debug adds malloc)");
        const auto report = soak::runSoak(config, [this](const juce::String& m) { logMessage(m); });
        for (const auto& n : report.notes)
            logMessage(n);
        soak::writeReport("soak", report.toJson(), report.toMarkdown());
        expect(report.passed(), report.failures.joinIntoString("; "));
    }
};

static SoakTests soakTests;

class LifecycleTests : public juce::UnitTest
{
public:
    LifecycleTests() : juce::UnitTest("Umbriel Bass: Lifecycle", "Lifecycle") {}

    void runTest() override
    {
        const auto& o = soak::options();
        beginTest(juce::String(o.lifecycleInstances) + "x instantiate/destroy and " + juce::String(o.lifecycleEditors)
                  + "x editor open/close, memory flat");
        const auto report = runLifecycle(o.lifecycleInstances, o.lifecycleEditors, o.lifecycleDriftMb, Inject::none);
        logMessage("Lifecycle: " + juce::String(report.instances) + " instances (" + juce::String(report.msPerInstance, 2)
                   + " ms each, drift " + juce::String(report.instanceDriftMb, 1) + " MB), " + juce::String(report.editorCycles)
                   + " editor cycles (" + juce::String(report.msPerEditor, 2) + " ms each, drift "
                   + juce::String(report.editorDriftMb, 1) + " MB)");
        for (const auto& n : report.notes)
            logMessage(n);
        soak::writeReport("lifecycle", toJson(report), toMarkdown(report));
        expect(report.passed(), report.failures.joinIntoString("; "));
    }
};

static LifecycleTests lifecycleTests;

// Each soak and lifecycle check must be able to fail: a deliberate fault has to be caught.
class SoakSelfTests : public juce::UnitTest
{
public:
    SoakSelfTests() : juce::UnitTest("Umbriel Bass: Soak self-test", "SelfTest") {}

    void runTest() override
    {
        const auto log = [this](const juce::String& m) { logMessage(m); };

        beginTest("Control: a short clean soak passes");
        {
            const auto r = soak::runSoak(quickSoak(Inject::none), log);
            expect(r.passed(), r.failures.joinIntoString("; "));
            expectGreaterThan(r.swaps, 0, "precondition: swaps happened");
            expectGreaterThan(r.editorOpens, 0, "precondition: the editor opened");
            expectGreaterThan(r.stateRestores, 0, "precondition: state was restored");
        }

        beginTest("Soak fails without a capture (precondition)");
        {
            const auto r = soak::runSoak(quickSoak(Inject::noModel), log);
            expect(r.failedWith("precondition"), "got: " + r.failures.joinIntoString("; "));
            expectEquals((int) r.blocks, 0, "nothing should run without a capture");
        }

        beginTest("Soak catches an allocation on the audio thread");
        {
#if UMBRIEL_RTSAN
            logMessage("Skipped under RTSan: an allocation in a real-time context aborts the run (CI's "
                       "--realtime-violation step proves that).");
#else
            const auto r = soak::runSoak(quickSoak(Inject::allocation), log);
            expect(r.failedWith("allocated"), "got: " + r.failures.joinIntoString("; "));
            expectGreaterOrEqual((int) r.allocations, 2, "new + delete");
#endif
        }

        beginTest("Soak catches a NaN in the output");
        {
            const auto r = soak::runSoak(quickSoak(Inject::nan), log);
            expect(r.failedWith("NaN/Inf"), "got: " + r.failures.joinIntoString("; "));
            expectEquals((int) r.nonFiniteSamples, 1);
        }

        // Each glitch fault must be caught by its own verdict under the runner's tolerances; a fault the configured
        // limits can't see fails here, so the self-test can't pass against settings the soak doesn't use.
        const auto& o = soak::options();
        const auto tolerances = "--max-glitch-rate " + juce::String(o.maxGlitchRate) + ", --max-glitchy-seconds "
                                + juce::String(o.maxGlitchySeconds) + ", --max-glitches-per-second "
                                + juce::String(o.maxGlitchesPerSecond) + ", --glitch-factor " + juce::String(o.glitchFactor);
        const auto expectGlitchFault = [&](Inject inject, const juce::String& key, const juce::String& what)
        {
            if (!soak::timingIsMeaningful())
            {
                logMessage("Skipped: timing is not judged in Debug or sanitizer builds.");
                return;
            }
            const auto r = soak::runSoak(quickSoak(inject), log);
            expectGreaterThan(r.injectedGlitches, 0, "precondition: glitches were injected");
            expectGreaterOrEqual((int) r.glitches, r.injectedGlitches, "every injected glitch is counted");
            expect(r.failedWith(key), what + " (" + juce::String(r.injectedGlitches) + " injected) must fail '" + key
                                          + "' under " + tolerances + "; got: " + r.failures.joinIntoString("; "));
        };

        beginTest("Soak catches a glitch rate over the limit (blocks over the real-time budget)");
        expectGlitchFault(Inject::glitch, "glitch rate", "an over-budget block every 50th block");

        beginTest("Soak catches a steady dropout (one over-budget block in every 200: within the CI glitch rate)");
        expectGlitchFault(Inject::periodicGlitch, "glitchy seconds", "a periodic over-budget block");

        beginTest("Soak catches a burst of over-budget blocks (24 within 63 ms)");
        expectGlitchFault(Inject::clusteredGlitch, "glitch cluster", "a glitch burst");

        beginTest("Soak catches memory growth");
        {
            if (!soak::memoryIsMeaningful() || soak::workingSetBytes() == 0)
                logMessage("Skipped: memory is not judged under ASan or without a process memory counter.");
            else
            {
                const auto r = soak::runSoak(quickSoak(Inject::leak), log);
                expect(r.memoryEvaluated, "precondition: memory judged; " + r.memoryVerdict);
                expect(r.failedWith("memory"), "64 MB per sample must fail under --memory-drift-mb "
                                                   + juce::String(o.memoryDriftMb) + "; got: " + r.failures.joinIntoString("; "));
            }
        }

        beginTest("Lifecycle fails without a capture (precondition) and catches memory growth");
        {
            const auto noModel = runLifecycle(120, 20, o.lifecycleDriftMb, Inject::noModel);
            expect(noModel.failedWith("precondition"), "got: " + noModel.failures.joinIntoString("; "));
            if (soak::memoryIsMeaningful() && soak::workingSetBytes() > 0)
            {
                const auto leak = runLifecycle(120, 20, o.lifecycleDriftMb, Inject::leak);
                expect(leak.failedWith("memory"), "64 MB must fail under --lifecycle-drift-mb "
                                                      + juce::String(o.lifecycleDriftMb) + "; got: " + leak.failures.joinIntoString("; "));
            }
            const auto clean = runLifecycle(120, 20, o.lifecycleDriftMb, Inject::none);
            expect(clean.passed(), "control: " + clean.failures.joinIntoString("; "));
        }
    }
};

static SoakSelfTests soakSelfTests;

namespace
{
class ConsoleTestRunner : public juce::UnitTestRunner
{
    void logMessage(const juce::String& message) override { std::cout << message << std::endl; }
};

bool parseOptions(const juce::StringArray& args, juce::StringArray& categories)
{
    auto& o = soak::options();
    for (int i = 0; i < args.size(); ++i)
    {
        const auto& a = args[i];
        if (!a.startsWith("--"))
        {
            categories.add(a);
            continue;
        }
        if (i + 1 >= args.size())
        {
            std::cout << "Missing value for " << a << std::endl;
            return false;
        }
        const auto v = args[++i];
        if (a == "--seconds") o.soakSeconds = v.getDoubleValue();
        else if (a == "--out") o.outputDir = juce::File::getCurrentWorkingDirectory().getChildFile(v);
        else if (a == "--cpu-budget") o.cpuBudgetPercent = v.getDoubleValue();
        else if (a == "--l5-tolerance") o.l5Tolerance = v.getDoubleValue();
        else if (a == "--max-glitch-rate") o.maxGlitchRate = v.getDoubleValue();
        else if (a == "--glitch-factor") o.glitchFactor = v.getDoubleValue();
        else if (a == "--max-glitchy-seconds") o.maxGlitchySeconds = v.getDoubleValue();
        else if (a == "--max-glitches-per-second") o.maxGlitchesPerSecond = v.getIntValue();
        else if (a == "--memory-drift-mb") o.memoryDriftMb = v.getDoubleValue();
        else if (a == "--lifecycle-drift-mb") o.lifecycleDriftMb = v.getDoubleValue();
        else if (a == "--lifecycle-instances") o.lifecycleInstances = v.getIntValue();
        else if (a == "--lifecycle-editors") o.lifecycleEditors = v.getIntValue();
        else if (a == "--perf-seconds") o.perfSeconds = v.getDoubleValue();
        else if (a == "--perf-repeats") o.perfRepeats = juce::jmax(1, v.getIntValue());
        else if (a == "--perf-decay") o.perfDecaySeconds = v.getDoubleValue();
        else
        {
            std::cout << "Unknown option " << a << std::endl;
            return false;
        }
    }
    return true;
}
} // namespace

int main(int argc, char* argv[])
{
    juce::ScopedJuceInitialiser_GUI juce;

    juce::StringArray args;
    for (int i = 1; i < argc; ++i)
        args.add(argv[i]);
    juce::StringArray requested;
    if (!parseOptions(args, requested))
        return 2;

    const juce::StringArray order { "SelfTest", "Lifecycle", "Perf", "Soak" };
    juce::StringArray categories;
    if (requested.isEmpty() || requested.contains("all", true))
        categories = order;
    for (const auto& r : requested)
    {
        if (r.equalsIgnoreCase("all"))
            continue;
        const int index = order.indexOf(r, true);
        if (index < 0)
        {
            std::cout << "Unknown category '" << r << "'. Categories: " << order.joinIntoString(", ") << std::endl;
            return 2;
        }
        categories.addIfNotAlreadyThere(order[index]);
    }

    std::cout << "UmbrielBassSoak: " << categories.joinIntoString(", ") << "; " << soak::buildDescription() << std::endl;

    ConsoleTestRunner runner;
    runner.setAssertOnFailure(false);
    int failures = 0, results = 0;
    for (const auto& category : categories)
    {
        runner.runTestsInCategory(category);
        for (int i = 0; i < runner.getNumResults(); ++i)
            failures += runner.getResult(i)->failures;
        results += runner.getNumResults();
    }
    soak::runDirectory().deleteRecursively();

    if (results == 0)
    {
        std::cout << "NO TESTS RAN" << std::endl;
        return 1;
    }
    std::cout << (failures == 0 ? "ALL SOAK CHECKS PASSED" : juce::String(failures) + " FAILURE(S)") << " ("
              << categories.joinIntoString(", ") << ")" << std::endl;
    return failures == 0 ? 0 : 1;
}
