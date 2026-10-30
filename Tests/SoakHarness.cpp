// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "SoakHarness.h"

#include <algorithm>
#include <atomic>
#include <cstdlib>
#include <cmath>
#include <limits>
#include <memory>
#include <random>
#include <thread>

#include "AllocationTracker.h"
#include "PluginProcessor.h"

namespace soak
{
namespace
{
using Slot = UmbrielProcessor::Slot;

// Every processor this binary creates keeps its model store in the run's scratch folder, never in the user's real
// app data (as in Tests/ModelStoreTests.cpp). Set at static-initialisation time, before main() creates anything.
struct RunFolder
{
    juce::File dir = juce::File::getSpecialLocation(juce::File::tempDirectory)
                         .getChildFile("umbriel-soak-" + juce::Uuid().toDashedString());

    RunFolder()
    {
        const auto store = dir.getChildFile("model-store");
#if JUCE_WINDOWS
        _wputenv_s(L"UMBRIEL_BASS_MODEL_STORE", store.getFullPathName().toWideCharPointer());
#else
        setenv("UMBRIEL_BASS_MODEL_STORE", store.getFullPathName().toRawUTF8(), 1);
#endif
    }
    ~RunFolder() { dir.deleteRecursively(); }
};
const RunFolder runFolder;

enum EventBits
{
    swapEvent = 1,
    editorEvent = 2,
    stateEvent = 4
};
} // namespace

Options& options()
{
    static Options instance;
    return instance;
}

bool timingIsMeaningful()
{
#if defined(NDEBUG) && !UMBRIEL_SANITIZED_BUILD
    return true;
#else
    return false;
#endif
}

bool memoryIsMeaningful()
{
#if defined(__SANITIZE_ADDRESS__)
    return false;
#elif defined(__has_feature)
    #if __has_feature(address_sanitizer)
    return false;
    #else
    return true;
    #endif
#else
    return true;
#endif
}

juce::String buildDescription()
{
    juce::String text;
#if defined(NDEBUG)
    text << "Release";
#else
    text << "Debug";
#endif
#if UMBRIEL_SANITIZED_BUILD
    text << ", sanitized";
#endif
#if defined(__AVX2__)
    text << ", AVX2";
#endif
    text << ", " << juce::SystemStats::getOperatingSystemName() << ", " << juce::SystemStats::getCpuModel() << " ("
         << juce::SystemStats::getNumCpus() << " threads)";
    return text;
}

const juce::File& runDirectory()
{
    if (!runFolder.dir.isDirectory())
        runFolder.dir.createDirectory();
    return runFolder.dir;
}

juce::File exampleModel(const juce::String& name) { return juce::File(UMBRIEL_EXAMPLE_MODELS).getChildFile(name); }

juce::File writeTestIr(int numSamples)
{
    constexpr int sampleRate = 48000;
    const int dataBytes = numSamples * 4;
    juce::MemoryOutputStream out;
    out.write("RIFF", 4);
    out.writeInt(36 + dataBytes);
    out.write("WAVE", 4);
    out.write("fmt ", 4);
    out.writeInt(16);
    out.writeShort(3); // IEEE float
    out.writeShort(1); // mono
    out.writeInt(sampleRate);
    out.writeInt(sampleRate * 4);
    out.writeShort(4);
    out.writeShort(32);
    out.write("data", 4);
    out.writeInt(dataBytes);
    for (int i = 0; i < numSamples; ++i)
        out.writeFloat((float) (std::exp(-i / (numSamples / 12.0)) * std::cos(i * 0.07)));
    auto file = runDirectory().getChildFile("soak_ir_" + juce::String(numSamples) + ".wav");
    file.replaceWithData(out.getData(), out.getDataSize());
    return file;
}

// Low E plus its octave, re-plucked every half second: a rough stand-in for a bass DI.
std::vector<float> bassSignal(double sampleRate, double seconds)
{
    std::vector<float> signal((size_t) (sampleRate * seconds));
    const double twoPi = juce::MathConstants<double>::twoPi;
    for (size_t i = 0; i < signal.size(); ++i)
    {
        const double t = (double) i / sampleRate;
        const double envelope = std::exp(-std::fmod(t, 0.5) * 6.0);
        signal[i] = (float) (envelope * (0.3 * std::sin(twoPi * 41.2 * t) + 0.15 * std::sin(twoPi * 82.4 * t)));
    }
    return signal;
}

void setParameter(juce::AudioProcessor& processor, const juce::String& id, float plainValue)
{
    for (auto* parameter : processor.getParameters())
        if (auto* ranged = dynamic_cast<juce::RangedAudioParameter*>(parameter); ranged != nullptr && ranged->getParameterID() == id)
            ranged->setValueNotifyingHost(ranged->convertTo0to1(plainValue));
}

bool hasDisplay() { return juce::Desktop::getInstance().getDisplays().getPrimaryDisplay() != nullptr; }

void BlockTimes::add(double micros)
{
    const int bin = juce::jlimit(0, maxMicros, (int) micros);
    ++bins[(size_t) bin];
    ++total;
    sumMicros += micros;
    maxSeen = std::max(maxSeen, micros);
}

double BlockTimes::percentile(double p) const
{
    if (total == 0)
        return 0.0;
    const auto target = (std::int64_t) std::ceil(p * (double) total);
    std::int64_t seen = 0;
    for (size_t i = 0; i < bins.size(); ++i)
        if ((seen += bins[i]) >= target)
            return (double) i + 1.0; // upper edge of the bin
    return maxSeen;
}

std::int64_t BlockTimes::countAbove(double micros) const
{
    // Bin i holds [i, i + 1) us; count bins wholly above the threshold.
    std::int64_t n = 0;
    for (size_t i = (size_t) juce::jlimit(0, maxMicros, (int) std::ceil(micros)); i < bins.size(); ++i)
        n += bins[i];
    return n;
}

void busyWaitMicros(double micros)
{
    const auto start = juce::Time::getHighResolutionTicks();
    while (juce::Time::highResolutionTicksToSeconds(juce::Time::getHighResolutionTicks() - start) * 1.0e6 < micros)
    {
    }
}

bool SoakReport::failedWith(const juce::String& key) const
{
    for (const auto& failure : failures)
        if (failure.containsIgnoreCase(key))
            return true;
    return false;
}

juce::var SoakReport::toJson() const
{
    auto* o = new juce::DynamicObject();
    o->setProperty("build", buildDescription());
    o->setProperty("passed", passed());
    o->setProperty("blocks", (juce::int64) blocks);
    o->setProperty("audioSeconds", audioSeconds);
    o->setProperty("wallSeconds", wallSeconds);
    o->setProperty("nonFiniteSamples", (juce::int64) nonFiniteSamples);
    o->setProperty("nanGuardTrips", nanTrips);
    o->setProperty("audioThreadAllocations", (juce::int64) allocations);
    o->setProperty("timingEvaluated", timingEvaluated);
    o->setProperty("budgetMicros", budgetMicros);
    o->setProperty("glitches", (juce::int64) glitches);
    o->setProperty("nearMisses", (juce::int64) nearMisses);
    o->setProperty("seconds", (juce::int64) seconds);
    o->setProperty("glitchySeconds", (juce::int64) glitchySeconds);
    o->setProperty("worstSecondGlitches", worstSecondGlitches);
    o->setProperty("swapEverySeconds", swapEvery);
    o->setProperty("editorEverySeconds", editorEvery);
    o->setProperty("stateEverySeconds", stateEvery);
    o->setProperty("meanMicros", meanMicros);
    o->setProperty("p50Micros", p50Micros);
    o->setProperty("p99Micros", p99Micros);
    o->setProperty("p999Micros", p999Micros);
    o->setProperty("maxMicros", maxMicros);
    o->setProperty("meanCpuPercent", meanCpuPercent);
    o->setProperty("modelSwaps", swaps);
    o->setProperty("editorOpens", editorOpens);
    o->setProperty("editorCloses", editorCloses);
    o->setProperty("editorOnScreen", editorOnScreen);
    o->setProperty("stateRestores", stateRestores);
    o->setProperty("parameterChanges", parameterChanges);
    o->setProperty("outputRms", outputRms);
    o->setProperty("memoryEvaluated", memoryEvaluated);
    o->setProperty("memoryDriftMb", memoryDriftMb);
    o->setProperty("memoryVerdict", memoryVerdict);
    juce::Array<juce::var> ws, priv;
    for (auto v : workingSetMb)
        ws.add(v);
    for (auto v : privateMb)
        priv.add(v);
    o->setProperty("workingSetMb", ws);
    o->setProperty("privateMb", priv);
    o->setProperty("failures", failures);
    o->setProperty("notes", notes);
    return juce::var(o);
}

juce::String SoakReport::toMarkdown() const
{
    auto num = [](double v, int places = 1) { return juce::String(v, places); };
    juce::String md;
    md << "### Soak " << (passed() ? "PASSED" : "FAILED") << "\n\n";
    md << "| Metric | Value |\n|---|---|\n";
    md << "| Audio / wall time | " << soak::whole(audioSeconds) << " s / " << soak::whole(wallSeconds) << " s |\n";
    md << "| Blocks (64 @ 48 kHz) | " << (juce::int64) blocks << " |\n";
    md << "| Audio-thread allocations | " << (juce::int64) allocations << " |\n";
    md << "| Non-finite samples / NaN guard trips | " << (juce::int64) nonFiniteSamples << " / " << nanTrips << " |\n";
    md << "| Block time mean / p99 / p99.9 / max | " << num(meanMicros) << " / " << soak::whole(p99Micros) << " / "
       << soak::whole(p999Micros) << " / " << soak::whole(maxMicros) << " us (budget " << soak::whole(budgetMicros) << " us) |\n";
    md << "| Glitches (> budget) / near misses (> half) | " << (juce::int64) glitches << " / " << (juce::int64) nearMisses
       << (timingEvaluated ? "" : " (not evaluated)") << " |\n";
    md << "| Glitchy seconds / worst glitches in 1 s | " << (juce::int64) glitchySeconds << " of " << (juce::int64) seconds
       << " / " << worstSecondGlitches << (timingEvaluated ? "" : " (not evaluated)") << " |\n";
    md << "| Mean CPU | " << num(meanCpuPercent, 2) << "% of one core |\n";
    md << "| Swaps / editor opens / state restores | " << swaps << " / " << editorOpens
       << (editorOnScreen ? " (on screen)" : " (detached)") << " / " << stateRestores << " (every "
       << num(swapEvery) << " / " << num(editorEvery) << " / " << num(stateEvery) << " s) |\n";
    md << "| Working set drift | " << num(memoryDriftMb) << " MB, " << memoryVerdict << " |\n";
    for (const auto& f : failures)
        md << "\n- FAIL: " << f;
    for (const auto& n : notes)
        md << "\n- " << n;
    md << "\n\n";
    return md;
}

void writeReport(const juce::String& baseName, const juce::var& json, const juce::String& markdown)
{
    const auto dir = options().outputDir;
    if (dir == juce::File())
        return;
    dir.createDirectory();
    dir.getChildFile(baseName + ".json").replaceWithText(juce::JSON::toString(json));
    dir.getChildFile(baseName + ".md").replaceWithText(markdown);
}

SoakReport runSoak(const SoakConfig& config, const Log& log)
{
    SoakReport report;
    report.budgetMicros = 1.0e6 * config.blockSize / config.sampleRate;
    report.timingEvaluated = config.evaluateTiming && timingIsMeaningful();
    const auto wallStart = juce::Time::getMillisecondCounterHiRes();

    auto processor = std::make_unique<UmbrielProcessor>();
    processor->setRateAndBufferSizeDetails(config.sampleRate, config.blockSize);
    processor->prepareToPlay(config.sampleRate, config.blockSize);

    const std::vector<juce::File> models { exampleModel("A2.nam"), exampleModel("wavenet_a1_standard.nam"),
                                           exampleModel("lstm.nam") };
    const std::vector<juce::File> irs { writeTestIr(512), writeTestIr(4096) }; // direct and FFT convolution

    // Precondition: a capture and a cab are playing. A soak of the DI path alone proves little.
    if (config.inject != Inject::noModel)
    {
        if (const auto error = processor->loadFile(Slot::model, models[0]); error.isNotEmpty())
            report.failures.add("precondition: capture didn't load: " + error);
        if (const auto error = processor->loadFile(Slot::ir, irs[0]); error.isNotEmpty())
            report.failures.add("precondition: cab IR didn't load: " + error);
    }
    if (processor->getDescription(Slot::model).isEmpty())
        report.failures.add("precondition: no capture loaded");
    if (processor->getDescription(Slot::ir).isEmpty())
        report.failures.add("precondition: no cab IR loaded");
    if (!report.failures.isEmpty())
    {
        report.memoryVerdict = "not judged: the soak didn't start";
        return report;
    }

    const auto blocksFor = [&](double seconds)
    { return std::max<std::int64_t>(1, std::llround(seconds * config.sampleRate / config.blockSize)); };
    const std::int64_t totalBlocks = std::max<std::int64_t>(1, (std::int64_t) (config.audioSeconds * config.sampleRate / config.blockSize));
    // Events fire at multiples of their interval strictly inside the run; a short run shortens the intervals so each
    // event still happens minEventsPerRun times (otherwise a 60 s run never restores state or samples memory).
    const double longestInterval = config.audioSeconds / (double) (minEventsPerRun + 1);
    report.swapEvery = std::min(config.swapEvery, longestInterval);
    report.editorEvery = std::min(config.editorEvery, longestInterval);
    report.stateEvery = std::min(config.stateEvery, longestInterval);
    if (report.swapEvery < config.swapEvery || report.editorEvery < config.editorEvery || report.stateEvery < config.stateEvery)
        report.notes.add("Short run: event intervals shortened to swap / editor / state every " + juce::String(report.swapEvery, 1)
                         + " / " + juce::String(report.editorEvery, 1) + " / " + juce::String(report.stateEvery, 1)
                         + " s so each happens at least " + juce::String(minEventsPerRun) + " times.");
    const std::int64_t swapBlocks = blocksFor(report.swapEvery), editorBlocks = blocksFor(report.editorEvery),
                       stateBlocks = blocksFor(report.stateEvery);
    const std::int64_t injectAt = totalBlocks / 2;
    const double glitchMicros = std::ceil(report.budgetMicros * config.glitchFactor); // as BlockTimes::countAbove counts
    const auto blocksPerSecond = (std::int64_t) std::max(1L, std::lround(config.sampleRate / config.blockSize));

    // Everything the audio thread touches is allocated here, before it starts.
    const auto signal = bassSignal(config.sampleRate, 4.0);
    const auto parameters = processor->getParameters();
    auto times = std::make_unique<BlockTimes>();
    std::atomic<int> requestedEvents { 0 };
    std::atomic<bool> eventsBusy { false }, audioDone { false };
    std::int64_t allocations = 0, nonFinite = 0;
    double energy = 0.0;
    int parameterChanges = 0;
    // Glitch pattern: a ring of the last second's over-budget flags (sliding window) and whole-second windows.
    std::vector<std::uint8_t> lastSecond((size_t) blocksPerSecond, 0);
    int glitchesInWindow = 0, worstWindow = 0, injectedGlitches = 0;
    std::int64_t seconds = 0, glitchySeconds = 0;
    bool secondHasGlitch = false;

    std::thread audioThread([&]
    {
        juce::AudioBuffer<float> buffer(2, config.blockSize);
        juce::MidiBuffer midi;
        std::mt19937 random(config.seed);
        std::uniform_real_distribution<float> unit(0.0f, 1.0f);
        size_t position = 0;

        for (std::int64_t b = 0; b < totalBlocks; ++b)
        {
            int events = 0;
            if (b > 0)
                events = (b % swapBlocks == 0 ? swapEvent : 0) | (b % editorBlocks == 0 ? editorEvent : 0)
                         | (b % stateBlocks == 0 ? stateEvent : 0);
            if (events != 0)
            {
                // Message-thread work runs alongside the audio; only a backlog makes the audio wait (untimed).
                while (eventsBusy.load())
                    std::this_thread::yield();
                eventsBusy.store(true);
                requestedEvents.store(events);
            }

            // Host automation: three random parameters per block, extremes often so every switch position is hit.
            for (int k = 0; k < 3; ++k)
            {
                auto* parameter = parameters[(int) (random() % (unsigned) parameters.size())];
                const float r = unit(random);
                parameter->setValueNotifyingHost(r < 0.15f ? 0.0f : r > 0.85f ? 1.0f : unit(random));
                ++parameterChanges;
            }

            buffer.clear();
            auto* in = buffer.getWritePointer(0);
            for (int i = 0; i < config.blockSize; ++i)
            {
                in[i] = signal[position];
                position = (position + 1) % signal.size();
            }

            const bool injectAllocation = config.inject == Inject::allocation && b == injectAt;
            const bool injectGlitch = (config.inject == Inject::glitch && b >= injectAt && b % 50 == 0)
                                      || (config.inject == Inject::periodicGlitch && b % 200 == 100)
                                      || (config.inject == Inject::clusteredGlitch && b >= injectAt && b < injectAt + 48
                                          && (b - injectAt) % 2 == 0);

            alloc_tracker::begin();
            const auto start = juce::Time::getHighResolutionTicks();
            processor->processBlock(buffer, midi);
            if (injectGlitch)
            {
                busyWaitMicros(glitchMicros + 2.0 * report.budgetMicros);
                ++injectedGlitches;
            }
            if (injectAllocation)
            {
                auto* volatile leak = new int[16];
                delete[] leak;
            }
            const auto ticks = juce::Time::getHighResolutionTicks() - start;
            allocations += alloc_tracker::end();
            const double micros = juce::Time::highResolutionTicksToSeconds(ticks) * 1.0e6;
            times->add(micros);

            const std::uint8_t over = micros >= glitchMicros ? 1 : 0;
            auto& oldest = lastSecond[(size_t) (b % blocksPerSecond)];
            glitchesInWindow += (int) over - (int) oldest;
            oldest = over;
            worstWindow = std::max(worstWindow, glitchesInWindow);
            secondHasGlitch = secondHasGlitch || over != 0;
            if ((b + 1) % blocksPerSecond == 0 || b + 1 == totalBlocks)
            {
                ++seconds;
                if (secondHasGlitch)
                    ++glitchySeconds;
                secondHasGlitch = false;
            }

            if (config.inject == Inject::nan && b == injectAt)
                buffer.setSample(0, config.blockSize / 2, std::numeric_limits<float>::quiet_NaN());
            for (int ch = 0; ch < buffer.getNumChannels(); ++ch)
            {
                const auto* out = buffer.getReadPointer(ch);
                for (int i = 0; i < config.blockSize; ++i)
                {
                    if (!std::isfinite(out[i]))
                        ++nonFinite;
                    else if (ch == 0)
                        energy += (double) out[i] * out[i];
                }
            }
        }
        while (eventsBusy.load())
            std::this_thread::yield();
        audioDone.store(true);
    });

    // Message thread: events, the processor's timer (Quality switches, reaping, NaN-guard resets), the editor.
    const bool onScreen = hasDisplay();
    report.editorOnScreen = onScreen;
    if (!onScreen)
        report.notes.add("No display: editor open/close cycles run detached (created and destroyed, never on screen).");
    std::unique_ptr<juce::AudioProcessorEditor> editor;
    std::unique_ptr<juce::Component> window;
    std::vector<std::unique_ptr<char[]>> injectedLeak;
    int swapIndex = 0;

    const auto sampleMemory = [&]
    {
        if (config.inject == Inject::leak && report.workingSetMb.size() >= 2)
        {
            constexpr size_t leakBytes = 64u * 1024u * 1024u;
            injectedLeak.push_back(std::make_unique<char[]>(leakBytes));
            std::fill_n(injectedLeak.back().get(), leakBytes, (char) 1); // touch it so it's resident
        }
        report.workingSetMb.push_back(toMb(workingSetBytes()));
        report.privateMb.push_back(toMb(privateBytes()));
    };

    const auto closeEditor = [&]
    {
        if (editor == nullptr)
            return;
        if (window != nullptr)
        {
            window->removeChildComponent(editor.get());
            window->removeFromDesktop();
            window.reset();
        }
        processor->editorBeingDeleted(editor.get());
        editor.reset();
        ++report.editorCloses;
    };

    while (!audioDone.load())
    {
        juce::MessageManager::getInstance()->runDispatchLoopUntil(2);
        const int events = requestedEvents.exchange(0);
        if (events == 0)
            continue;

        if ((events & swapEvent) != 0)
        {
            const auto& file = models[(size_t) (++swapIndex) % models.size()];
            if (const auto error = processor->loadFile(Slot::model, file); error.isNotEmpty())
                report.failures.add("model swap to " + file.getFileName() + " failed: " + error);
            else
                ++report.swaps;
            if (swapIndex % 3 == 0)
                if (const auto error = processor->loadFile(Slot::ir, irs[(size_t) (swapIndex / 3) % irs.size()]); error.isNotEmpty())
                    report.failures.add("cab swap failed: " + error);
        }
        if ((events & editorEvent) != 0)
        {
            if (editor == nullptr)
            {
                editor.reset(processor->createEditorIfNeeded());
                if (editor == nullptr)
                    report.failures.add("createEditor returned null");
                else
                {
                    ++report.editorOpens;
                    if (onScreen)
                    {
                        window = std::make_unique<juce::Component>();
                        window->setSize(editor->getWidth(), editor->getHeight());
                        window->addAndMakeVisible(*editor);
                        window->addToDesktop(0);
                        window->setVisible(true);
                    }
                }
            }
            else
                closeEditor();
        }
        if ((events & stateEvent) != 0)
        {
            juce::MemoryBlock state;
            processor->getStateInformation(state);
            processor->setStateInformation(state.getData(), (int) state.getSize());
            ++report.stateRestores;
            if (processor->getDescription(Slot::model).isEmpty())
                report.failures.add("state restore dropped the capture");
            sampleMemory();
        }
        eventsBusy.store(false);
    }
    audioThread.join();
    closeEditor();
    juce::MessageManager::getInstance()->runDispatchLoopUntil(50);
    processor->syncQualityToModel(); // reaps retired instances
    sampleMemory();

    report.blocks = times->count();
    report.audioSeconds = (double) report.blocks * config.blockSize / config.sampleRate;
    report.wallSeconds = (juce::Time::getMillisecondCounterHiRes() - wallStart) / 1000.0;
    report.allocations = allocations;
    report.nonFiniteSamples = nonFinite;
    report.nanTrips = processor->getNanTripCount();
    report.parameterChanges = parameterChanges;
    report.outputRms = std::sqrt(energy / (double) std::max<std::int64_t>(1, report.blocks * config.blockSize));
    report.meanMicros = times->meanMicros();
    report.p50Micros = times->percentile(0.5);
    report.p99Micros = times->percentile(0.99);
    report.p999Micros = times->percentile(0.999);
    report.maxMicros = times->maxObserved();
    report.meanCpuPercent = 100.0 * report.meanMicros / report.budgetMicros;
    report.glitches = times->countAbove(report.budgetMicros * config.glitchFactor);
    report.nearMisses = times->countAbove(report.budgetMicros * 0.5);
    report.seconds = seconds;
    report.glitchySeconds = glitchySeconds;
    report.worstSecondGlitches = worstWindow;
    report.injectedGlitches = injectedGlitches;

    // Verdicts.
    if (report.allocations > 0)
        report.failures.add("audio thread allocated " + juce::String((juce::int64) report.allocations) + " times");
    if (report.nonFiniteSamples > 0)
        report.failures.add("NaN/Inf: " + juce::String((juce::int64) report.nonFiniteSamples) + " non-finite output samples");
    if (report.nanTrips > 0)
        report.failures.add("NaN guard tripped " + juce::String(report.nanTrips) + " times (the chain produced NaN/Inf)");
    if (report.outputRms < 1.0e-5)
        report.failures.add("precondition: no audio came out (RMS " + juce::String(report.outputRms) + ")");
    const int expectedSwaps = (int) ((totalBlocks - 1) / swapBlocks);
    if (report.swaps != expectedSwaps)
        report.failures.add("precondition: " + juce::String(report.swaps) + " of " + juce::String(expectedSwaps)
                            + " model swaps happened");
    const int expectedRestores = (int) ((totalBlocks - 1) / stateBlocks);
    if (report.stateRestores != expectedRestores || expectedRestores < 1)
        report.failures.add("precondition: " + juce::String(report.stateRestores) + " of " + juce::String(expectedRestores)
                            + " state restores happened (at least 1 needed)");
    const int expectedOpens = (int) ((totalBlocks - 1) / editorBlocks + 1) / 2;
    if (report.editorOpens != expectedOpens || expectedOpens < 1)
        report.failures.add("precondition: " + juce::String(report.editorOpens) + " of " + juce::String(expectedOpens)
                            + " editor opens happened (at least 1 needed)");

    if (report.timingEvaluated)
    {
        const auto overBudget = " over " + soak::whole(glitchMicros) + " us";
        const auto allowed = (std::int64_t) std::floor(config.maxGlitchRate * (double) report.blocks);
        if (report.glitches > allowed)
            report.failures.add("glitch rate: " + juce::String((juce::int64) report.glitches) + " of "
                                + juce::String((juce::int64) report.blocks) + " blocks" + overBudget + " (allowed "
                                + juce::String((juce::int64) allowed) + ")");
        // A steady dropout (e.g. one block in every 200) stays under a loose rate but touches nearly every second.
        const auto allowedSeconds = std::max(minGlitchySecondsAllowed,
                                             (std::int64_t) std::floor(config.maxGlitchySeconds * (double) report.seconds));
        if (report.glitchySeconds > allowedSeconds)
            report.failures.add("glitchy seconds: " + juce::String((juce::int64) report.glitchySeconds) + " of "
                                + juce::String((juce::int64) report.seconds) + " seconds of audio had a block" + overBudget
                                + " (allowed " + juce::String((juce::int64) allowedSeconds)
                                + "): a steady or periodic dropout");
        if (report.worstSecondGlitches > config.maxGlitchesPerSecond)
            report.failures.add("glitch cluster: " + juce::String(report.worstSecondGlitches) + " blocks" + overBudget
                                + " within one second of audio (allowed " + juce::String(config.maxGlitchesPerSecond) + ")");
    }
    else
        report.notes.add("Timing not evaluated (Debug or sanitizer build); numbers are informational.");

    const auto& ws = report.workingSetMb;
    const bool counterWorks = !ws.empty() && ws.back() > 0.0;
    report.memoryEvaluated = config.evaluateMemory && memoryIsMeaningful() && counterWorks && ws.size() >= 3;
    if (!config.evaluateMemory)
        report.memoryVerdict = "not judged: disabled for this run";
    else if (!memoryIsMeaningful())
        report.memoryVerdict = "not judged: ASan build (its quarantine holds freed memory)";
    else if (!counterWorks)
        report.memoryVerdict = "not judged: no process memory counter on this platform";
    else if (!report.memoryEvaluated)
    {
        // Can't happen with minEventsPerRun state restores; fail rather than silently skip the check.
        report.memoryVerdict = "not judged: only " + juce::String((int) ws.size()) + " working-set samples";
        report.failures.add("precondition: memory " + report.memoryVerdict + " (3 needed)");
    }
    else
        report.memoryVerdict = "judged over " + juce::String((int) ws.size()) + " samples (allowed "
                               + juce::String(config.memoryDriftMb, 1) + " MB)";
    if (report.memoryEvaluated)
    {
        // Baseline: the larger of the first two samples (after the first full cycle of events). End: the smallest of
        // the last three samples after it, so a transient peak doesn't count but steady growth does.
        const double baseline = std::max(ws[0], ws[1]);
        const size_t tailStart = std::max<size_t>(2, ws.size() - std::min<size_t>(3, ws.size() - 2));
        const double end = *std::min_element(ws.begin() + (std::ptrdiff_t) tailStart, ws.end());
        report.memoryDriftMb = end - baseline;
        if (report.memoryDriftMb > config.memoryDriftMb)
            report.failures.add("memory: working set grew " + juce::String(report.memoryDriftMb, 1) + " MB (allowed "
                                + juce::String(config.memoryDriftMb, 1) + " MB)");
    }
    else
        report.notes.add("Memory drift " + report.memoryVerdict + ".");

    if (log)
        log("Soak: " + soak::whole(report.audioSeconds) + " s audio in " + juce::String(report.wallSeconds, 1)
            + " s; mean " + juce::String(report.meanMicros, 1) + " us, p99 " + soak::whole(report.p99Micros)
            + " us, max " + soak::whole(report.maxMicros) + " us; glitches " + juce::String((juce::int64) report.glitches)
            + " (glitchy seconds " + juce::String((juce::int64) report.glitchySeconds) + " of "
            + juce::String((juce::int64) report.seconds) + ", worst second " + juce::String(report.worstSecondGlitches) + ")"
            + "; allocations " + juce::String((juce::int64) report.allocations) + "; swaps " + juce::String(report.swaps)
            + ", editor " + juce::String(report.editorOpens) + ", restores " + juce::String(report.stateRestores)
            + "; drift " + juce::String(report.memoryDriftMb, 1) + " MB, " + report.memoryVerdict);
    return report;
}
} // namespace soak
