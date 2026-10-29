// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

// Headless regression tests: drive UmbrielProcessor the way a host would, with NAM Core's
// bundled example models, and check output validity, resampling, Full/Lite, state and
// real-time safety. Run: UmbrielBassTests [category]  (exit code 0 = pass; no category runs everything).
// Categories: Model, Audio, Realtime, State, Shipped. Add a test to the class for its area.

#include <algorithm>
#include <cmath>
#include <iostream>
#include <vector>

#include <juce_audio_processors/juce_audio_processors.h>

#include "AllocationTracker.h"
#include "NamModel.h"
#include "PluginProcessor.h"

namespace
{
using Slot = UmbrielProcessor::Slot;

const juce::File exampleModels { UMBRIEL_EXAMPLE_MODELS };
juce::File a2Model() { return exampleModels.getChildFile("A2.nam"); }
juce::File a1Model() { return exampleModels.getChildFile("wavenet_a1_standard.nam"); }
juce::File slimmableWavenetModel() { return exampleModels.getChildFile("slimmable_wavenet.nam"); }

// One folder per test run, so concurrent runs (e.g. gates in parallel worktrees) can't delete each other's files.
const juce::File& testRunDirectory()
{
    static const auto dir = []
    {
        auto d = juce::File::getSpecialLocation(juce::File::tempDirectory)
                     .getChildFile("umbriel-tests-" + juce::Uuid().toDashedString());
        d.createDirectory();
        return d;
    }();
    return dir;
}

juce::File tempFile(const juce::String& name)
{
    return testRunDirectory().getChildFile(name);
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

// Writes a mono float32 WAV impulse response for the cab IR slot. NAM convolves IRs longer than
// 1024 taps with a partitioned FFT instead of directly, so tests use both lengths.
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
        out.writeFloat((float) (std::exp(-i / 40.0) * std::cos(i * 0.07)));

    auto file = tempFile("umbriel_test_ir_" + juce::String(numSamples) + ".wav");
    file.replaceWithData(out.getData(), out.getDataSize());
    return file;
}

std::unique_ptr<UmbrielProcessor> makeProcessor(double sampleRate, int blockSize)
{
    auto processor = std::make_unique<UmbrielProcessor>();
    processor->setRateAndBufferSizeDetails(sampleRate, blockSize);
    processor->prepareToPlay(sampleRate, blockSize);
    return processor;
}

void setParameter(UmbrielProcessor& processor, const juce::String& id, float plainValue)
{
    auto* parameter = processor.parameters.getParameter(id);
    parameter->setValueNotifyingHost(parameter->convertTo0to1(plainValue));
}

struct RenderResult
{
    std::vector<float> output;
    bool channelsMatch = true;
    int allocations = 0;
};

// Feeds the input through processBlock in host-sized chunks, cycling through blockPattern.
RenderResult render(juce::AudioProcessor& processor, const std::vector<float>& input,
                    const std::vector<int>& blockPattern, bool trackAllocations = false)
{
    RenderResult result;
    result.output.resize(input.size());

    const int largestBlock = *std::max_element(blockPattern.begin(), blockPattern.end());
    juce::AudioBuffer<float> buffer(2, largestBlock);
    juce::MidiBuffer midi;

    size_t position = 0;
    for (size_t k = 0; position < input.size(); ++k)
    {
        const int n = (int) std::min<size_t>((size_t) blockPattern[k % blockPattern.size()], input.size() - position);
        buffer.setSize(2, n, false, false, true);
        buffer.clear();
        buffer.copyFrom(0, 0, input.data() + position, n);

        if (trackAllocations)
            alloc_tracker::begin();
        processor.processBlock(buffer, midi);
        if (trackAllocations)
            result.allocations += alloc_tracker::end();

        std::copy_n(buffer.getReadPointer(0), n, result.output.begin() + (std::ptrdiff_t) position);
        for (int i = 0; i < n; ++i)
            result.channelsMatch = result.channelsMatch && buffer.getSample(1, i) == buffer.getSample(0, i);
        position += (size_t) n;
    }
    return result;
}

bool allFinite(const std::vector<float>& samples)
{
    return std::all_of(samples.begin(), samples.end(), [](float s) { return std::isfinite(s); });
}

double rms(const std::vector<float>& samples, size_t from = 0)
{
    double sum = 0.0;
    for (size_t i = from; i < samples.size(); ++i)
        sum += (double) samples[i] * samples[i];
    return std::sqrt(sum / (double) juce::jmax<size_t>(1, samples.size() - from));
}

double rmsDb(const std::vector<float>& samples) { return juce::Decibels::gainToDecibels(rms(samples), -200.0); }
} // namespace

// Each test area is its own JUCE UnitTest category, so the runner can run one area on its own.
class UmbrielBassTest : public juce::UnitTest
{
public:
    explicit UmbrielBassTest(const juce::String& area) : juce::UnitTest("Umbriel Bass: " + area, area) {}

    // Reports the loader's error as a test failure instead of an anonymous "unhandled exception".
    std::unique_ptr<NamModel> loadModel(const juce::File& file)
    {
        try
        {
            return NamModel::load(file);
        }
        catch (const std::exception& e)
        {
            expect(false, "Failed to load " + file.getFileName() + ": " + e.what());
            return nullptr;
        }
    }
};

// Loading models and files, and rejecting bad ones.
class ModelTests : public UmbrielBassTest
{
public:
    ModelTests() : UmbrielBassTest("Model") {}

    void runTest() override
    {
        beginTest("A2 example model loads as slimmable at 48 kHz");
        {
            if (const auto model = loadModel(a2Model()))
            {
                expect(model->getSlimmable() != nullptr, "A2 model should expose Full/Lite sizes");
                if (model->getSlimmable() != nullptr)
                    expect(!model->getSlimmable()->GetSlimmableSizeBreakpoints().empty(), "expected a Full/Lite breakpoint");
                expectEquals(model->getModelSampleRate(), 48000.0);
            }
        }

        beginTest("A1 model loads and is not slimmable");
        {
            if (const auto model = loadModel(a1Model()))
                expect(model->getSlimmable() == nullptr);
        }

        beginTest("Rejects a bad file and keeps the current model");
        {
            auto processor = makeProcessor(48000.0, 512);
            expectEquals(processor->loadFile(Slot::model, a2Model()), juce::String());
            const auto before = processor->getDescription(Slot::model);
            expect(before.isNotEmpty(), "precondition: a model is loaded");

            const auto broken = tempFile("umbriel_broken.nam");
            broken.replaceWithText("{ this is not a model");
            expect(processor->loadFile(Slot::model, broken).isNotEmpty(), "loading a broken file should fail");
            expectEquals(processor->getDescription(Slot::model), before);
            broken.deleteFile();
        }
    }
};

static ModelTests modelTests;

// What comes out: levels, resampling, host block handling, Full/Lite and normalisation.
class AudioTests : public UmbrielBassTest
{
public:
    AudioTests() : UmbrielBassTest("Audio") {}

    void runTest() override
    {
        const auto ir = writeTestIr(512);
        const auto longIr = writeTestIr(4096);

        beginTest("Processes a bass signal at 48 kHz without resampling");
        {
            auto processor = makeProcessor(48000.0, 512);
            expectEquals(processor->loadFile(Slot::model, a2Model()), juce::String());
            expectEquals(processor->loadFile(Slot::ir, ir), juce::String());
            expectEquals(processor->getLatencySamples(), 0);

            const auto result = render(*processor, bassSignal(48000.0, 1.0), { 512 });
            expect(allFinite(result.output), "output contains NaN/Inf");
            expect(result.channelsMatch, "mono output should be copied to both channels");
            expectGreaterThan(rms(result.output), 1.0e-3);
        }

        beginTest("Resamples at 44.1 kHz, reports latency and keeps level");
        {
            auto native = makeProcessor(48000.0, 512);
            expectEquals(native->loadFile(Slot::model, a2Model()), juce::String());
            const auto nativeDb = rmsDb(render(*native, bassSignal(48000.0, 1.0), { 512 }).output);

            auto resampled = makeProcessor(44100.0, 512);
            expectEquals(resampled->loadFile(Slot::model, a2Model()), juce::String());
            expectGreaterThan(resampled->getLatencySamples(), 0);
            // The engine resamples once at the boundary; the 48 kHz model itself runs natively.
            expect(resampled->getEngine().isResampling());
            expect(!resampled->getDescription(Slot::model).contains("resampling"));

            const auto result = render(*resampled, bassSignal(44100.0, 1.0), { 512 });
            expect(allFinite(result.output), "output contains NaN/Inf");
            expectWithinAbsoluteError(rmsDb(result.output), nativeDb, 3.0);
        }

        beginTest("Handles irregular and oversized host blocks");
        {
            auto processor = makeProcessor(44100.0, 512);
            expectEquals(processor->loadFile(Slot::model, a2Model()), juce::String());
            expectEquals(processor->loadFile(Slot::ir, ir), juce::String());

            const auto result = render(*processor, bassSignal(44100.0, 1.5), { 1, 37, 512, 300, 1024, 2000, 64 });
            expect(allFinite(result.output), "output contains NaN/Inf");
            expectGreaterThan(rms(result.output), 1.0e-3);
        }

        beginTest("Chunked host blocks match a steady 512-sample render (48 kHz)");
        {
            // Without resampling, block boundaries must not change the audio.
            const auto signal = bassSignal(48000.0, 1.0);
            auto steady = makeProcessor(48000.0, 512);
            auto irregular = makeProcessor(48000.0, 512);
            for (auto* processor : { steady.get(), irregular.get() })
            {
                expectEquals(processor->loadFile(Slot::model, a2Model()), juce::String());
                expectEquals(processor->loadFile(Slot::ir, longIr), juce::String());
            }

            const auto reference = render(*steady, signal, { 512 }).output;
            const auto chunked = render(*irregular, signal, { 1, 37, 512, 300, 1024, 2000, 64 }).output;

            std::vector<float> difference(reference.size());
            for (size_t i = 0; i < reference.size(); ++i)
                difference[i] = chunked[i] - reference[i];
            expectLessThan(rms(difference), rms(reference) * 1.0e-5);
        }

        beginTest("Full and Lite produce different, valid output");
        {
            const auto signal = bassSignal(48000.0, 1.0);

            auto full = makeProcessor(48000.0, 512);
            expectEquals(full->loadFile(Slot::model, a2Model()), juce::String());
            expect(full->isModelSlimmable());

            auto lite = makeProcessor(48000.0, 512);
            setParameter(*lite, "quality", 1.0f);
            expectEquals(lite->loadFile(Slot::model, a2Model()), juce::String());

            const auto fullOut = render(*full, signal, { 512 }).output;
            const auto liteOut = render(*lite, signal, { 512 }).output;
            expect(allFinite(fullOut) && allFinite(liteOut), "output contains NaN/Inf");
            expectGreaterThan(rms(liteOut), 1.0e-3);

            float maxDifference = 0.0f;
            for (size_t i = 0; i < fullOut.size(); ++i)
                maxDifference = std::max(maxDifference, std::abs(fullOut[i] - liteOut[i]));
            expectGreaterThan(maxDifference, 1.0e-4f, "Lite should be a different network than Full");
        }

        beginTest("Normalize applies the model's loudness");
        {
            const auto model = loadModel(a2Model());
            const double expectedDb = model != nullptr && model->hasLoudness() ? -18.0 - model->getLoudness() : 0.0;
            logMessage("Expected normalisation gain: " + juce::String(expectedDb, 2) + " dB");

            const auto signal = bassSignal(48000.0, 1.0);
            auto normalized = makeProcessor(48000.0, 512);
            normalized->setCaptureFullRangeForTesting(true); // normalisation is the capture's gain alone (N11)
            expectEquals(normalized->loadFile(Slot::model, a2Model()), juce::String());
            auto raw = makeProcessor(48000.0, 512);
            raw->setCaptureFullRangeForTesting(true);
            setParameter(*raw, "normalize", 0.0f);
            // The limiter is non-linear, so with it on the outputs wouldn't differ by just the gain.
            setParameter(*normalized, "limiterOn", 0.0f);
            setParameter(*raw, "limiterOn", 0.0f);
            expectEquals(raw->loadFile(Slot::model, a2Model()), juce::String());

            const auto on = render(*normalized, signal, { 512 }).output;
            const auto off = render(*raw, signal, { 512 }).output;

            // Skip the 20 ms gain ramp at the start, then the outputs should differ by exactly the gain.
            const auto gain = (float) juce::Decibels::decibelsToGain(expectedDb);
            std::vector<float> error;
            for (size_t i = 4800; i < on.size(); ++i)
                error.push_back(on[i] - gain * off[i]);
            expectLessThan(rms(error), rms(on, 4800) * 1.0e-3);
        }

        ir.deleteFile();
        longIr.deleteFile();
    }
};

static AudioTests audioTests;

// Real-time safety of the audio thread (Debug builds also catch malloc).
class RealtimeTests : public UmbrielBassTest
{
public:
    RealtimeTests() : UmbrielBassTest("Realtime") {}

    void runTest() override
    {
        const auto ir = writeTestIr(512);
        const auto longIr = writeTestIr(4096);

        beginTest("Allocation tracker detects allocations (guards against a vacuous pass)");
        {
            alloc_tracker::begin(false); // allocates on purpose: not an RTSan real-time context
            auto* volatile cppAllocation = new std::vector<float>(1024);
            delete cppAllocation;
            expectGreaterOrEqual(alloc_tracker::end(), 2, "new/delete");

            if (alloc_tracker::coversMalloc())
            {
                alloc_tracker::begin(false);
                void* volatile cAllocation = std::malloc(256);
                std::free(cAllocation);
                expectGreaterOrEqual(alloc_tracker::end(), 2, "malloc/free");
            }
        }

        beginTest("Audio thread does not allocate (incl. Full -> Lite switch)");
        {
            logMessage(alloc_tracker::coversMalloc()
                           ? "Allocation tracking covers malloc/free and new/delete (Debug CRT hook)"
                           : "Allocation tracking covers new/delete only; run the Debug build for malloc coverage");

            for (const double sampleRate : { 48000.0, 44100.0 })
            {
                for (const auto& cabIr : { ir, longIr }) // direct and FFT convolution paths
                {
                    const auto label = juce::String(sampleRate) + " Hz, " + cabIr.getFileName();
                    auto processor = makeProcessor(sampleRate, 512);
                    expectEquals(processor->loadFile(Slot::model, a2Model()), juce::String());
                    expectEquals(processor->loadFile(Slot::ir, cabIr), juce::String());
                    const auto signal = bassSignal(sampleRate, 0.5);

                    render(*processor, signal, { 512 }); // warm-up, untracked
                    const auto full = render(*processor, signal, { 512, 100, 1, 333 }, true);
                    expectEquals(full.allocations, 0, "Full, " + label);

                    const int swaps = processor->getEngine().getSlot(engine::Engine::SlotId::amp).getSwapCount();
                    setParameter(*processor, "quality", 1.0f);
                    processor->syncQualityToModel();
                    const auto lite = render(*processor, signal, { 512, 100, 1, 333 }, true);
                    expectEquals(processor->getEngine().getSlot(engine::Engine::SlotId::amp).getSwapCount(), swaps + 1,
                                 "precondition: Lite was crossfaded in during the tracked render, " + label);
                    expectEquals(lite.allocations, 0, "Lite, " + label);
                }
            }
        }

        beginTest("Non-A2 slimmable models don't offer Full/Lite (their switch frees on the audio thread)");
        {
            auto processor = makeProcessor(48000.0, 512);
            expectEquals(processor->loadFile(Slot::model, slimmableWavenetModel()), juce::String());
            expect(!processor->isModelSlimmable(), "SlimmableWavenet must not be treated as switchable");

            const auto signal = bassSignal(48000.0, 0.5);
            render(*processor, signal, { 512 }); // warm-up at Full, untracked

            // Request Lite, then track: if the switch were forwarded, the staged swap would run inside
            // the next process() call and free the previous network there.
            setParameter(*processor, "quality", 1.0f);
            processor->syncQualityToModel();
            const auto result = render(*processor, signal, { 512 }, true);
            expect(allFinite(result.output), "output contains NaN/Inf");
            expectEquals(result.allocations, 0);
        }

        ir.deleteFile();
        longIr.deleteFile();
    }
};

static RealtimeTests realtimeTests;

// The built Umbriel Bass.vst3, hosted the way a DAW hosts it.
class ShippedTests : public UmbrielBassTest
{
public:
    ShippedTests() : UmbrielBassTest("Shipped") {}

    void runTest() override
    {
        beginTest("Shipped VST3 restores a session with an A2 model and matches in-process output");
        {
            // Hosts the real Umbriel Bass.vst3 the way a DAW does. This is the only test that exercises how the
            // plugin binary is linked (a static-library link once dropped NAM's model registrations there).
            juce::VST3PluginFormat format;
            juce::OwnedArray<juce::PluginDescription> types;
            format.findAllTypesForFile(types, UMBRIEL_VST3_PATH);
            expectEquals(types.size(), 1, "VST3 not found at " + juce::String(UMBRIEL_VST3_PATH));

            juce::String error;
            auto plugin = types.size() == 1 ? format.createInstanceFromDescription(*types[0], 48000.0, 512, error)
                                            : nullptr;
            expect(plugin != nullptr, "Couldn't instantiate VST3: " + error);

            if (plugin != nullptr)
            {
                // Session restore: our own state, wrapped the way JUCE's VST3 host stores component state.
                auto reference = makeProcessor(48000.0, 512);
                expectEquals(reference->loadFile(Slot::model, a2Model()), juce::String());
                juce::MemoryBlock pluginState;
                reference->getStateInformation(pluginState);

                juce::XmlElement hostState("VST3PluginState");
                hostState.createNewChildElement("IComponent")->addTextElement(pluginState.toBase64Encoding());
                juce::MemoryBlock hostBlob;
                juce::AudioProcessor::copyXmlToBinary(hostState, hostBlob);
                plugin->setStateInformation(hostBlob.getData(), (int) hostBlob.getSize());

                // The plugin only writes a model path back if the model actually loaded.
                juce::MemoryBlock savedBlob;
                plugin->getStateInformation(savedBlob);
                juce::String savedModelPath;
                if (const auto saved = juce::AudioProcessor::getXmlFromBinary(savedBlob.getData(), (int) savedBlob.getSize()))
                {
                    juce::MemoryBlock component;
                    if (auto* element = saved->getChildByName("IComponent"))
                        component.fromBase64Encoding(element->getAllSubText());
                    if (const auto inner = juce::AudioProcessor::getXmlFromBinary(component.getData(), (int) component.getSize()))
                        savedModelPath = inner->getStringAttribute("modelPath");
                }
                expect(savedModelPath.endsWith("A2.nam"), "hosted plugin didn't load the model; saved path: '" + savedModelPath + "'");

                plugin->setRateAndBufferSizeDetails(48000.0, 512);
                plugin->prepareToPlay(48000.0, 512);
                const auto signal = bassSignal(48000.0, 1.0);
                const auto hosted = render(*plugin, signal, { 512 }).output;
                const auto inProcess = render(*reference, signal, { 512 }).output;
                plugin->releaseResources();

                // Skip the first 100 ms: the reference loaded its model after prepareToPlay, so its
                // normalisation gain ramps in, while the hosted plugin restored state before preparing.
                constexpr size_t settled = 4800;
                std::vector<float> difference;
                for (size_t i = settled; i < hosted.size(); ++i)
                    difference.push_back(hosted[i] - inProcess[i]);
                expectGreaterThan(rms(inProcess, settled), 1.0e-3);
                expectLessThan(rms(difference), rms(inProcess, settled) * 1.0e-4);
            }
        }
    }
};

static ShippedTests shippedTests;

// Saving and restoring sessions.
class StateTests : public UmbrielBassTest
{
public:
    StateTests() : UmbrielBassTest("State") {}

    void runTest() override
    {
        const auto ir = writeTestIr(512);

        beginTest("State round-trip restores model, IR and parameters");
        {
            auto original = makeProcessor(48000.0, 512);
            setParameter(*original, "input", 6.0f);
            setParameter(*original, "quality", 1.0f);
            expectEquals(original->loadFile(Slot::model, a2Model()), juce::String());
            expectEquals(original->loadFile(Slot::ir, ir), juce::String());

            juce::MemoryBlock state;
            original->getStateInformation(state);

            auto restored = makeProcessor(48000.0, 512);
            restored->setStateInformation(state.getData(), (int) state.getSize());
            expect(restored->getDescription(Slot::model).contains("A2.nam"), "model should be restored");
            expect(restored->getDescription(Slot::ir).contains("umbriel_test_ir_512.wav"), "IR should be restored");
            expectEquals(restored->getDescription(Slot::model), original->getDescription(Slot::model));
            expectEquals(restored->getDescription(Slot::ir), original->getDescription(Slot::ir));
            expectWithinAbsoluteError(restored->parameters.getRawParameterValue("input")->load(), 6.0f, 0.01f);
            expectEquals((int) restored->parameters.getRawParameterValue("quality")->load(), 1);
        }

        ir.deleteFile();
    }
};

static StateTests stateTests;

// JUCE's default runner logs to the debugger; print to the console so gate runs show failures.
class ConsoleTestRunner : public juce::UnitTestRunner
{
    void logMessage(const juce::String& message) override { std::cout << message << std::endl; }
};

// Usage: UmbrielBassTests [category]. With no argument every category runs (this is what the gates do).
int main(int argc, char* argv[])
{
    juce::ScopedJuceInitialiser_GUI juce;

    // RTSan self-test (Linux CI): allocates inside a tracked section, which an RTSan build must abort with a report.
    // Exiting 0 here means the tests' real-time contexts are vacuous.
    if (argc > 1 && juce::String(argv[1]) == "--realtime-violation")
    {
        alloc_tracker::begin();
        void* volatile allocation = std::malloc(256);
        std::free(allocation);
        const int allocations = alloc_tracker::end();
        std::cout << "REALTIME VIOLATION NOT CAUGHT (" << allocations << " tracked allocations)" << std::endl;
        return 0;
    }

    const auto categories = juce::UnitTest::getAllCategories();
    juce::String category = argc > 1 ? juce::String(argv[1]) : juce::String();
    if (category.isNotEmpty())
    {
        const int index = categories.indexOf(category, true);
        if (index < 0)
        {
            std::cout << "Unknown test category '" << category << "'. Categories: "
                      << categories.joinIntoString(", ") << std::endl;
            return 2;
        }
        category = categories[index];
    }

    ConsoleTestRunner runner;
    runner.setAssertOnFailure(false);
    if (category.isEmpty())
        runner.runAllTests();
    else
        runner.runTestsInCategory(category);

    testRunDirectory().deleteRecursively();

    int failures = 0;
    for (int i = 0; i < runner.getNumResults(); ++i)
        failures += runner.getResult(i)->failures;

    // A run that executed nothing proves nothing.
    if (runner.getNumResults() == 0)
    {
        std::cout << "NO TESTS RAN" << std::endl;
        return 1;
    }

    std::cout << (failures == 0 ? "ALL TESTS PASSED" : juce::String(failures) + " FAILURE(S)")
              << (category.isEmpty() ? juce::String() : " (category " + category + ")") << std::endl;
    return failures == 0 ? 0 : 1;
}
