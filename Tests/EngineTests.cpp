// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

// The engine (Source/engine): constant latency behind one boundary resampler pair, anti-aliasing at the boundary,
// and lock-free crossfaded slot swaps (mailbox + retire queue) that never click, never silence the output and
// never allocate or free on the audio thread.

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <thread>
#include <vector>

#include <juce_audio_processors/juce_audio_processors.h>

#include "AllocationTracker.h"
#include "PluginProcessor.h"
#include "TestDsp.h"
#include "TestSignals.h"
#include "engine/Engine.h"

namespace
{
using Slot = UmbrielProcessor::Slot;
using SlotId = engine::Engine::SlotId;

constexpr double hostRates[] = { 44100.0, 48000.0, 88200.0, 96000.0, 192000.0 };

std::unique_ptr<UmbrielProcessor> makeProcessor(double sampleRate, int blockSize)
{
    auto processor = std::make_unique<UmbrielProcessor>();
    // These tests probe the capture alone (slot swaps, latency), so it runs full range, as before the split (N11);
    // SplitTests has the shipped split-path versions of the swap and latency-truth tests.
    processor->setCaptureFullRangeForTesting(true);
    processor->setRateAndBufferSizeDetails(sampleRate, blockSize);
    processor->prepareToPlay(sampleRate, blockSize);
    return processor;
}

struct Render
{
    std::vector<float> output;
    double minBlockRms = 1.0e9; // over blocks of non-silent input
    int allocations = 0;
};

// Renders input through processBlock in fixed host blocks; between blocks, betweenBlocks(blockIndex) may post swaps.
template <typename BetweenBlocks>
Render renderWith(juce::AudioProcessor& processor, const std::vector<float>& input, int block, BetweenBlocks&& betweenBlocks)
{
    Render result;
    result.output.resize(input.size());
    juce::AudioBuffer<float> buffer(2, block);
    juce::MidiBuffer midi;

    int index = 0;
    for (size_t position = 0; position < input.size(); position += (size_t) block, ++index)
    {
        betweenBlocks(index);
        const int n = (int) std::min<size_t>((size_t) block, input.size() - position);
        buffer.setSize(2, n, false, false, true);
        buffer.clear();
        buffer.copyFrom(0, 0, input.data() + position, n);

        alloc_tracker::begin();
        processor.processBlock(buffer, midi);
        result.allocations += alloc_tracker::end();

        std::copy_n(buffer.getReadPointer(0), n, result.output.begin() + (std::ptrdiff_t) position);
        std::vector<float> in(input.begin() + (std::ptrdiff_t) position, input.begin() + (std::ptrdiff_t) position + n);
        if (test_signals::rms(in) > 1.0e-3)
        {
            std::vector<float> out(buffer.getReadPointer(0), buffer.getReadPointer(0) + n);
            result.minBlockRms = std::min(result.minBlockRms, test_signals::rms(out));
        }
    }
    return result;
}

Render render(juce::AudioProcessor& processor, const std::vector<float>& input, int block = 512)
{
    return renderWith(processor, input, block, [](int) {});
}

void settle(juce::AudioProcessor& processor, double hostRate)
{
    render(processor, std::vector<float>((size_t) (0.1 * hostRate), 0.0f));
}

bool allFinite(const std::vector<float>& samples)
{
    return std::all_of(samples.begin(), samples.end(), [](float s) { return std::isfinite(s); });
}

// Output/input level of a steady sine, after the resampler and filter delays have passed.
double sineGainDb(juce::AudioProcessor& processor, double hostRate, double frequency)
{
    const auto input = test_signals::sine(hostRate, frequency, (size_t) (0.25 * hostRate));
    const auto output = render(processor, input).output;
    const size_t from = input.size() / 2;
    return juce::Decibels::gainToDecibels(test_signals::rms(output, from) / test_signals::rms(input, from), -300.0);
}

// A mono float32 WAV IR at the given rate (a decaying cosine).
juce::File writeIr(double sampleRate, int numSamples)
{
    const int dataBytes = numSamples * 4;
    juce::MemoryOutputStream out;
    out.write("RIFF", 4);
    out.writeInt(36 + dataBytes);
    out.write("WAVE", 4);
    out.write("fmt ", 4);
    out.writeInt(16);
    out.writeShort(3);
    out.writeShort(1);
    out.writeInt((int) sampleRate);
    out.writeInt((int) sampleRate * 4);
    out.writeShort(4);
    out.writeShort(32);
    out.write("data", 4);
    out.writeInt(dataBytes);
    for (int i = 0; i < numSamples; ++i)
        out.writeFloat((float) (std::exp(-i / 40.0) * std::cos(i * 0.07)));

    auto file = juce::File::getSpecialLocation(juce::File::tempDirectory)
                    .getChildFile("umbriel-engine-ir-" + juce::Uuid().toDashedString() + ".wav");
    file.replaceWithData(out.getData(), out.getDataSize());
    return file;
}

std::unique_ptr<engine::SlotInstance> gainInstance(float gain)
{
    auto instance = std::make_unique<engine::SlotInstance>();
    instance->model = test_dsp::gain(engine::Engine::engineRate, gain);
    instance->model->prepare(engine::Engine::engineRate, 4096);
    return instance;
}

// One ModelSlot on its own (the cab slot's bypass and swap mechanics), driven block by block with DC in, so the
// output is the slot's gain at every sample: bypassed or empty it is dc, an instance of gain g plays g x dc.
struct SlotHarness
{
    static constexpr int block = 64;
    static constexpr float dc = 0.5f;

    engine::RetireQueueType queue;
    engine::ModelSlot slot { queue };
    std::vector<float> output;
    int allocations = 0;
    int blocks = 0;                                 // rendered so far
    std::vector<const engine::SlotInstance*> posted; // handed to the slot and not replaced, in order
    std::vector<const engine::SlotInstance*> reaped; // what the slot retired, in order
    // Reaped instances are deleted only with the harness, so no new instance can reuse an address in `posted`.
    std::vector<std::unique_ptr<engine::SlotInstance>> graveyard;

    SlotHarness() { slot.prepare({ engine::Engine::engineRate, block }); }

    int fadeLength() const { return slot.getFadeLength(); }
    int fadeBlocks() const { return fadeLength() / block + 2; } // enough blocks for one fade to finish
    size_t at(int blockIndex) const { return (size_t) blockIndex * (size_t) block; }

    // Message thread. A pending instance the slot hasn't taken is replaced (post() deletes it).
    void post(std::unique_ptr<engine::SlotInstance> next)
    {
        if (slot.hasPending())
            posted.pop_back();
        posted.push_back(next.get());
        slot.post(std::move(next));
    }

    void postEmpty() { post(std::make_unique<engine::SlotInstance>()); }

    // Renders `count` blocks; beforeBlock(k) runs first for each (k counts blocks since construction): what the
    // message thread posts and the audio thread's setEnabled() before process().
    template <typename BeforeBlock>
    void run(int count, BeforeBlock&& beforeBlock)
    {
        std::vector<float> io((size_t) block);
        for (int b = 0; b < count; ++b, ++blocks)
        {
            beforeBlock(blocks);
            std::fill(io.begin(), io.end(), dc);
            alloc_tracker::begin();
            slot.process(io.data(), block);
            allocations += alloc_tracker::end();
            output.insert(output.end(), io.begin(), io.end());
        }
    }

    void run(int count)
    {
        run(count, [](int) {});
    }

    // Message thread: takes what the slot retired.
    int reap()
    {
        int count = 0;
        while (auto* instance = queue.pop())
        {
            reaped.push_back(instance);
            graveyard.emplace_back(instance);
            ++count;
        }
        return count;
    }
};
} // namespace

class EngineTests : public juce::UnitTest
{
public:
    EngineTests() : juce::UnitTest("Engine", "Engine") {}

    void runTest() override
    {
        beginTest("Latency is known at prepareToPlay and doesn't change when a 48 kHz model or any IR loads");
        {
            const auto ir44 = writeIr(44100.0, 512);
            for (const double hostRate : hostRates)
            {
                for (const int block : { 17, 511 })
                {
                    const auto label = juce::String(hostRate) + " Hz, block " + juce::String(block);
                    auto processor = makeProcessor(hostRate, block);
                    const int atPrepare = processor->getLatencySamples();
                    const auto& eng = processor->getEngine();
                    expectEquals(atPrepare, (int) std::lround(eng.getBoundaryDelay()), label);
                    expect((atPrepare == 0) == (hostRate == 48000.0), "only a 48 kHz host has no boundary delay, " + label);

                    expectEquals(processor->loadModel(Slot::model, test_dsp::identity(48000.0)), juce::String(), label);
                    expectEquals(processor->getLatencySamples(), atPrepare, "after model load, " + label);
                    expectEquals(processor->loadFile(Slot::ir, ir44), juce::String(), label);
                    expect(!processor->getDescription(Slot::ir).contains("resampling"), "IRs run at the engine rate, " + label);
                    expectEquals(processor->getLatencySamples(), atPrepare, "after 44.1 kHz IR load, " + label);
                    expectEquals(processor->loadModel(Slot::model, test_dsp::gain(48000.0, 0.5f)), juce::String(), label);
                    expectEquals(processor->getLatencySamples(), atPrepare, "after model swap, " + label);
                    processor->clear(Slot::ir);
                    expectEquals(processor->getLatencySamples(), atPrepare, "after IR clear, " + label);

                    // The documented exception: a model trained at another rate adds its own resampler's delay,
                    // which is reported (the latency truth tests check it against the measured delay) and goes
                    // away again with the model.
                    expectEquals(processor->loadModel(Slot::model, test_dsp::identity(44100.0)), juce::String(), label);
                    expectGreaterThan(processor->getLatencySamples(), atPrepare, "44.1 kHz model, " + label);
                    processor->clear(Slot::model);
                    expectEquals(processor->getLatencySamples(), atPrepare, "after model clear, " + label);
                }
            }

            // And the delay is real: with a 48 kHz model in, measured == reported (one host rate per kind).
            for (const double hostRate : { 44100.0, 96000.0 })
            {
                auto processor = makeProcessor(hostRate, 64);
                expectEquals(processor->loadModel(Slot::model, test_dsp::gain(48000.0, 0.5f)), juce::String());
                settle(*processor, hostRate);
                auto input = test_signals::bandLimitedNoise(hostRate, 0.3 * 44100.0, 16384);
                input.resize(input.size() + 1024, 0.0f);
                const auto measured = test_signals::estimateDelay(input, render(*processor, input, 64).output, 1024);
                expectGreaterThan(measured.correlation, 0.95);
                expectWithinAbsoluteError(measured.delay, (double) processor->getLatencySamples(), 1.0);
            }
            ir44.deleteFile();
        }

        beginTest("Boundary downsampling doesn't alias: 30 kHz >= 40 dB down, 0-18 kHz flat within 0.5 dB");
        {
            for (const double hostRate : { 88200.0, 96000.0, 192000.0 })
            {
                auto processor = makeProcessor(hostRate, 512); // empty slots: just the boundary pair
                expect(processor->getEngine().isResampling(), "precondition: resampling");
                const double alias = sineGainDb(*processor, hostRate, 30000.0);
                logMessage(juce::String(hostRate) + " Hz host: 30 kHz tone at " + juce::String(alias, 1) + " dB");
                expectLessThan(alias, -40.0, "30 kHz at " + juce::String(hostRate) + " Hz");
                for (const double f : { 40.0, 100.0, 1000.0, 5000.0, 10000.0, 15000.0, 18000.0 })
                    expectWithinAbsoluteError(sineGainDb(*processor, hostRate, f), 0.0, 0.5,
                                              juce::String(f) + " Hz at " + juce::String(hostRate) + " Hz");
            }

            // At 44.1 kHz the engine -> host stage decimates instead; its passband ends at 0.4 x 44.1 kHz.
            auto processor = makeProcessor(44100.0, 512);
            for (const double f : { 40.0, 1000.0, 10000.0, 17000.0 })
                expectWithinAbsoluteError(sineGainDb(*processor, 44100.0, f), 0.0, 0.5, juce::String(f) + " Hz at 44.1 kHz");
        }

        beginTest("Swaps crossfade: monotonic 20-50 ms raised cosine, no silent block, no allocation (48 and 96 kHz)");
        {
            for (const double hostRate : { 48000.0, 96000.0 })
            {
                const auto label = juce::String(hostRate) + " Hz";
                auto processor = makeProcessor(hostRate, 512);
                // DC probe: the input filters would block it (0.5 is below the limiter's knee).
                processor->setInputFiltersBypassedForTesting(true);
                expectEquals(processor->loadModel(Slot::model, test_dsp::gain(48000.0, 1.0f)), juce::String());
                settle(*processor, hostRate);
                const int swapsBefore = processor->getEngine().getSlot(SlotId::amp).getSwapCount();

                // DC in, so the output *is* the slot's gain: every sample of the fade shows, with no signal slope to
                // hide it. The gain jumps 1.0 <-> 0.25 every ~100 ms, so each fade ends long before the next swap.
                constexpr float dc = 0.5f;
                constexpr int block = 512;
                const int blocksPerSwap = (int) std::ceil(0.1 * hostRate / block);
                const std::vector<float> input((size_t) (1.2 * hostRate), dc);
                std::vector<size_t> swapStarts;
                int loads = 0;
                const auto result = renderWith(*processor, input, block, [&](int index) {
                    if (index % blocksPerSwap == blocksPerSwap / 2)
                    {
                        processor->loadModel(Slot::model, test_dsp::gain(48000.0, ++loads % 2 == 1 ? 0.25f : 1.0f));
                        swapStarts.push_back((size_t) index * block);
                    }
                });
                const int swaps = processor->getEngine().getSlot(SlotId::amp).getSwapCount() - swapsBefore;
                expectEquals(swaps, loads, "every posted swap was taken, " + label);
                expectGreaterThan(loads, 9, "precondition: swaps happened, " + label);

                // A raised-cosine fade over L samples moves by delta with a largest step of pi/2 x delta / L, and its
                // 1%..99% part spans (1 - 2 acos(0.98)/pi) x L. Bounds for a fade of 20..50 ms:
                constexpr double minFade = 0.020, maxFade = 0.050;
                const double spanFraction = 1.0 - 2.0 * std::acos(0.98) / juce::MathConstants<double>::pi;
                double worstStepRatio = 0.0, worstBackStep = 0.0, shortestFade = 1.0, longestFade = 0.0;
                int transitions = 0;
                for (size_t t = 0; t + 1 < swapStarts.size(); ++t)
                {
                    const size_t start = swapStarts[t], end = swapStarts[t + 1];
                    const double before = result.output[start - 1], after = result.output[end - 1];
                    const double from = dc * (t % 2 == 0 ? 1.0 : 0.25), to = dc * (t % 2 == 0 ? 0.25 : 1.0);
                    expectWithinAbsoluteError(before, from, 1.0e-3, "settled before swap " + juce::String((int) t) + ", " + label);
                    expectWithinAbsoluteError(after, to, 1.0e-3, "settled after swap " + juce::String((int) t) + ", " + label);
                    const double delta = after - before;
                    const double direction = delta > 0.0 ? 1.0 : -1.0;
                    const double maxAllowedStep = juce::MathConstants<double>::halfPi * std::abs(delta) / (minFade * hostRate);

                    size_t first = end, last = start;
                    for (size_t n = start; n < end; ++n)
                    {
                        const double step = (double) result.output[n] - (double) result.output[n - 1];
                        worstStepRatio = std::max(worstStepRatio, std::abs(step) / maxAllowedStep);
                        worstBackStep = std::max(worstBackStep, -step * direction / std::abs(delta));
                        if (first == end && std::abs(result.output[n] - before) > 0.01 * std::abs(delta))
                            first = n;
                        if (std::abs(result.output[n] - after) > 0.01 * std::abs(delta))
                            last = n;
                    }
                    const double fade = first < end && last >= first ? (double) (last - first + 1) / hostRate / spanFraction : 0.0;
                    shortestFade = std::min(shortestFade, fade);
                    longestFade = std::max(longestFade, fade);
                    ++transitions;
                }
                expectGreaterThan(transitions, 8, "precondition: transitions measured, " + label);
                logMessage(label + ": largest step " + juce::String(worstStepRatio, 3) + " x the 20 ms raised-cosine bound, "
                           + "largest backward step " + juce::String(worstBackStep, 6) + " x the gain change, fades "
                           + juce::String(shortestFade * 1000.0, 2) + ".." + juce::String(longestFade * 1000.0, 2) + " ms");
                expectLessThan(worstStepRatio, 1.0, "click: a step steeper than a 20 ms raised-cosine fade allows, " + label);
                // Allows the boundary resampler's own ripple on DC at 96 kHz (~1e-4 of the change); an instant
                // switch's ringing or a reversal is far larger.
                expectLessThan(worstBackStep, 1.0e-3, "the fade isn't monotonic, " + label);
                expectGreaterOrEqual(shortestFade, minFade, "fade shorter than 20 ms, " + label);
                expectLessOrEqual(longestFade, maxFade, "fade longer than 50 ms, " + label);

                expectGreaterThan(result.minBlockRms, 0.9 * 0.25 * dc, "silent block during swap, " + label);
                expectEquals(result.allocations, 0, "audio-thread allocations during swaps, " + label);
                expect(allFinite(result.output), label);
            }
        }

        beginTest("Swaps from another thread never silence the output");
        {
            // The old try-lock dropped a block whenever the audio thread met a swap in progress.
            auto processor = makeProcessor(48000.0, 64);
            expectEquals(processor->loadModel(Slot::model, test_dsp::gain(48000.0, 1.0f)), juce::String());
            settle(*processor, 48000.0);

            std::atomic<bool> stop { false };
            std::atomic<int> loads { 0 };
            std::thread loader([&] {
                while (!stop.load())
                {
                    processor->loadModel(Slot::model, test_dsp::gain(48000.0, loads.fetch_add(1) % 2 == 0 ? 0.5f : 1.0f));
                    processor->loadModel(Slot::ir, test_dsp::gain(48000.0, 1.0f));
                    std::this_thread::sleep_for(std::chrono::microseconds(200));
                }
            });
            // Render until plenty of swaps have raced the audio thread (rendering a gain model is far faster than real time).
            const auto input = test_signals::sine(48000.0, 220.0, 4800);
            Render result;
            const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(20);
            // Until enough swaps raced AND were taken (a sanitized build renders slower, so it needs longer for the latter).
            while ((loads.load() < 300 || processor->getEngine().getSlot(SlotId::amp).getSwapCount() <= 100)
                   && std::chrono::steady_clock::now() < deadline)
            {
                const auto part = renderWith(*processor, input, 64, [](int) {});
                result.minBlockRms = std::min(result.minBlockRms, part.minBlockRms);
                result.allocations += part.allocations;
                result.output.insert(result.output.end(), part.output.begin(), part.output.end());
            }
            stop = true;
            loader.join();

            expectGreaterOrEqual(loads.load(), 300, "precondition: swaps raced the audio thread");
            expectGreaterThan(processor->getEngine().getSlot(SlotId::amp).getSwapCount(), 100, "precondition: swaps taken");
            // A 64-sample block of a 220 Hz sine at gain >= 0.5 can't be quieter than this unless it was dropped.
            expectGreaterThan(result.minBlockRms, 0.02, "a block was silenced");
            expectEquals(result.allocations, 0, "audio-thread allocations");
            expect(allFinite(result.output));
        }

        beginTest("Retire queue full: the slot keeps the pointer, never frees on the audio thread, and drains after reaping");
        {
            // DC probe up to 2.0: the input filters and the limiter would change the levels being checked.
            engine::Engine::Parameters transparent;
            transparent.bypassInputFilters = true;
            transparent.limiterEnabled = false;
            transparent.captureFullRange = true; // the slot alone on the whole signal (N11)
            engine::Engine eng;
            expect(eng.prepare(48000.0, 64, transparent));
            auto& slot = eng.getSlot(SlotId::amp);
            std::vector<float> io(64);

            // Runs enough blocks to finish a fade; returns the steady output level (DC 0.5 in -> 0.5 x gain out).
            int allocations = 0;
            const auto run = [&](int blocks) {
                for (int b = 0; b < blocks; ++b)
                {
                    std::fill(io.begin(), io.end(), 0.5f);
                    alloc_tracker::begin();
                    eng.process(io.data(), 64, transparent);
                    allocations += alloc_tracker::end();
                }
                return io.back();
            };
            const int fadeBlocks = slot.getFadeLength() / 64 + 2;

            // The first swap replaces passthrough (nothing to retire); each later one retires its predecessor.
            const int fillingSwaps = (int) engine::retireCapacity;
            for (int i = 0; i < fillingSwaps; ++i)
            {
                eng.post(SlotId::amp, gainInstance(0.1f * (float) (i + 1)));
                expectWithinAbsoluteError(run(fadeBlocks), 0.5f * 0.1f * (float) (i + 1), 1.0e-5f, "swap " + juce::String(i));
            }
            expectEquals((int) eng.getRetiredCount(), (int) engine::retireCapacity - 1, "precondition: one short of full");
            expect(!slot.isHoldingRetiree());

            eng.post(SlotId::amp, gainInstance(2.0f)); // retires into the last free place
            expectWithinAbsoluteError(run(fadeBlocks), 1.0f, 1.0e-5f);
            eng.post(SlotId::amp, gainInstance(3.0f)); // queue full: its predecessor is held
            expectWithinAbsoluteError(run(fadeBlocks), 1.5f, 1.0e-5f);
            expectEquals((int) eng.getRetiredCount(), (int) engine::retireCapacity, "queue full");
            expect(slot.isHoldingRetiree(), "the slot holds the instance it couldn't retire");

            // While holding, a new swap waits in the mailbox and the current instance keeps playing.
            const int swapsBefore = slot.getSwapCount();
            eng.post(SlotId::amp, gainInstance(4.0f));
            expectWithinAbsoluteError(run(fadeBlocks), 1.5f, 1.0e-5f, "audio continues on the current instance");
            expect(slot.hasPending(), "the swap waits");
            expectEquals(slot.getSwapCount(), swapsBefore);
            expectEquals(allocations, 0, "no allocation or free on the audio thread, queue full");

            // Reaping makes room: the held instance goes into the queue and the waiting swap proceeds.
            expectEquals(eng.reapRetired(), (int) engine::retireCapacity);
            expectWithinAbsoluteError(run(fadeBlocks), 2.0f, 1.0e-5f, "waiting swap taken after reaping");
            expect(!slot.isHoldingRetiree() && !slot.hasPending());
            expectEquals(slot.getSwapCount(), swapsBefore + 1);
            expectEquals(eng.reapRetired(), 2, "the held instance and the one just replaced");
            expectEquals(allocations, 0, "no allocation or free on the audio thread");
        }

        beginTest("Full/Lite switch crossfades to a second prepared A2 instance without allocating");
        {
            const juce::File a2 = juce::File(UMBRIEL_EXAMPLE_MODELS).getChildFile("A2.nam");
            auto switched = makeProcessor(48000.0, 512);
            auto steady = makeProcessor(48000.0, 512);
            for (auto* p : { switched.get(), steady.get() })
            {
                expectEquals(p->loadFile(Slot::model, a2), juce::String());
                expect(p->isModelSlimmable(), "precondition: A2 is switchable");
            }

            const auto signal = test_signals::sine(48000.0, 82.4, 48000);
            render(*switched, signal);
            render(*steady, signal);
            const int swapsBefore = switched->getEngine().getSlot(SlotId::amp).getSwapCount();

            auto* quality = switched->parameters.getParameter("quality");
            quality->setValueNotifyingHost(quality->convertTo0to1(1.0f));
            switched->syncQualityToModel();
            const auto a = render(*switched, signal);
            const auto b = render(*steady, signal);

            expectEquals(switched->getEngine().getSlot(SlotId::amp).getSwapCount(), swapsBefore + 1, "Lite swapped in");
            expectEquals(a.allocations, 0, "audio-thread allocations during the Full -> Lite crossfade");
            expect(allFinite(a.output));
            expectGreaterThan(a.minBlockRms, 1.0e-3, "silent block during the switch");
            float difference = 0.0f;
            for (size_t i = 24000; i < a.output.size(); ++i)
                difference = std::max(difference, std::abs(a.output[i] - b.output[i]));
            expectGreaterThan(difference, 1.0e-4f, "after the fade, Lite plays");
            expectEquals(switched->getAppliedQuality(), 1, "Lite is reported");
            expectEquals(switched->getQualityError(), juce::String());
        }

        beginTest("Full/Lite switch with the model file gone: Full keeps playing and is what's reported, then retries");
        {
            const juce::File source = juce::File(UMBRIEL_EXAMPLE_MODELS).getChildFile("A2.nam");
            const auto copy = juce::File::getSpecialLocation(juce::File::tempDirectory)
                                  .getChildFile("umbriel-a2-" + juce::Uuid().toDashedString() + ".nam");
            expect(source.copyFileTo(copy), "precondition: A2 copied to a temp file");

            auto switched = makeProcessor(48000.0, 512);
            auto steady = makeProcessor(48000.0, 512);
            expectEquals(switched->loadFile(Slot::model, copy), juce::String());
            expectEquals(steady->loadFile(Slot::model, source), juce::String());
            expect(switched->isModelSlimmable(), "precondition: A2 is switchable");
            expectEquals(switched->getAppliedQuality(), 0, "precondition: Full");
            expect(copy.deleteFile() && !copy.existsAsFile(), "precondition: the model file is gone");

            const auto signal = test_signals::sine(48000.0, 82.4, 48000);
            render(*switched, signal);
            render(*steady, signal);
            const int swapsBefore = switched->getEngine().getSlot(SlotId::amp).getSwapCount();

            auto* quality = switched->parameters.getParameter("quality");
            quality->setValueNotifyingHost(quality->convertTo0to1(1.0f));
            for (int tick = 0; tick < 3; ++tick)
                switched->syncQualityToModel(); // repeated timer ticks don't change the outcome
            const auto a = render(*switched, signal);
            const auto b = render(*steady, signal);

            expectEquals(switched->getEngine().getSlot(SlotId::amp).getSwapCount(), swapsBefore, "nothing was swapped in");
            expectEquals(switched->getAppliedQuality(), 0, "the reported quality is what plays (Full)");
            const auto error = switched->getQualityError();
            logMessage("Reported: " + error);
            expect(error.contains(copy.getFileName()), "the failed switch is reported");
            expectEquals(a.allocations, 0, "audio-thread allocations after the failed switch");
            expect(allFinite(a.output));
            float difference = 0.0f;
            for (size_t i = 0; i < a.output.size(); ++i)
                difference = std::max(difference, std::abs(a.output[i] - b.output[i]));
            expectLessThan(difference, 1.0e-6f, "Full still plays");
            expectGreaterThan(a.minBlockRms, 1.0e-3, "precondition: the model plays");

            // The file coming back lets the switch through on the next tick.
            expect(source.copyFileTo(copy), "precondition: A2 copied back");
            switched->syncQualityToModel();
            const auto c = render(*switched, signal);
            expectEquals(switched->getEngine().getSlot(SlotId::amp).getSwapCount(), swapsBefore + 1, "Lite swapped in");
            expectEquals(switched->getAppliedQuality(), 1, "Lite is reported");
            expectEquals(switched->getQualityError(), juce::String(), "the error clears");
            expectEquals(c.allocations, 0, "audio-thread allocations during the Full -> Lite crossfade");
            copy.deleteFile();
        }

        bypassFadeTests();
    }

private:
    // A slot playing an instance of `gain`, settled; the precondition is that it plays.
    void startSlot(SlotHarness& h, float gain)
    {
        h.post(gainInstance(gain));
        h.run(h.fadeBlocks());
        expectWithinAbsoluteError(h.output.back(), gain * SlotHarness::dc, 1.0e-6f, "precondition: the instance plays");
        expectGreaterThan(h.fadeLength(), 10 * SlotHarness::block, "precondition: a fade spans many blocks");
    }

    void bypassSlot(SlotHarness& h)
    {
        h.run(h.fadeBlocks(), [&](int) { h.slot.setEnabled(false); });
        expectWithinAbsoluteError(h.output.back(), SlotHarness::dc, 1.0e-6f, "precondition: bypassed");
    }

    // What every ordering of bypass fades and swaps must give: each transition a whole raised-cosine fade of its own,
    // so no sample steps further than one fade of the largest level change allows (no click; two at once, or one cut
    // short, steps further), every sample between the levels taken part (no silent block, no overshoot), no
    // audio-thread allocation, settled at `finalGain` with nothing left waiting, and every instance but the one
    // playing retired exactly once (no leak, no double retire).
    void checkSlotRun(SlotHarness& h, float finalGain, float lowGain, float highGain, const juce::String& label)
    {
        constexpr float dc = SlotHarness::dc;
        const double stepBound = 1.001 * juce::MathConstants<double>::halfPi * (highGain - lowGain) * dc / h.fadeLength();
        double largestStep = 0.0;
        for (size_t i = 1; i < h.output.size(); ++i)
            largestStep = std::max(largestStep, (double) std::abs(h.output[i] - h.output[i - 1]));
        const auto [lowest, highest] = std::minmax_element(h.output.begin(), h.output.end());
        logMessage(label + ": largest step " + juce::String(largestStep / stepBound, 3) + " x the one-fade bound, levels "
                   + juce::String(*lowest / dc, 4) + ".." + juce::String(*highest / dc, 4) + " x dc");
        expectLessThan(largestStep, stepBound, label + ": a step steeper than one 30 ms raised-cosine fade allows (click)");
        expectGreaterOrEqual(*lowest, lowGain * dc - 1.0e-6f, label + ": a dip below the levels faded between (silent block)");
        expectLessOrEqual(*highest, highGain * dc + 1.0e-6f, label + ": overshoot");
        expectWithinAbsoluteError(h.output.back(), finalGain * dc, 1.0e-6f, label + ": settled at the last request");
        expect(!h.slot.hasPending() && !h.slot.isFading() && !h.slot.isHoldingRetiree(), label + ": something left waiting");
        expectEquals(h.allocations, 0, label + ": audio-thread allocations");

        h.reap();
        expectEquals((int) h.reaped.size(), (int) h.posted.size() - 1,
                     label + ": every instance but the one playing retired (the first replaced passthrough)");
        bool once = true;
        for (const auto* r : h.reaped)
            once = once && std::count(h.reaped.begin(), h.reaped.end(), r) == 1
                   && std::count(h.posted.begin(), h.posted.end() - 1, r) == 1;
        expect(once, label + ": each retired once, and only instances that were replaced");
    }

    void bypassFadeTests()
    {
        constexpr float dc = SlotHarness::dc;

        beginTest("Cab slot: a swap posted during an un-bypass fade waits for it, then crossfades");
        {
            SlotHarness h;
            startSlot(h, 2.0f);
            bypassSlot(h);
            const int k0 = h.blocks, swapsBefore = h.slot.getSwapCount();
            h.run(2 * h.fadeBlocks(), [&](int k) {
                if (k == k0)
                    h.slot.setEnabled(true);
                if (k == k0 + 5)
                    h.post(gainInstance(4.0f));
            });
            expectWithinAbsoluteError(h.output[h.at(k0) + (size_t) h.fadeLength()], 2.0f * dc, 1.0e-6f,
                                      "the un-bypass fade reached the old instance before the swap began");
            expectEquals(h.slot.getSwapCount(), swapsBefore + 1, "the deferred swap was taken");
            checkSlotRun(h, 4.0f, 1.0f, 4.0f, "swap during un-bypass");
        }

        beginTest("Cab slot: a swap posted during a bypass fade waits for it, is taken bypassed, and plays on un-bypass");
        {
            SlotHarness h;
            startSlot(h, 2.0f);
            const int k0 = h.blocks, swapsBefore = h.slot.getSwapCount();
            h.run(h.fadeBlocks() + 4, [&](int k) {
                if (k == k0)
                    h.slot.setEnabled(false);
                if (k == k0 + 5)
                    h.post(gainInstance(4.0f));
            });
            const auto loudest = *std::max_element(h.output.begin() + (std::ptrdiff_t) h.at(k0), h.output.end());
            expectLessOrEqual(loudest, 2.0f * dc + 1.0e-6f, "the new instance isn't heard while bypassing");
            expectWithinAbsoluteError(h.output.back(), dc, 1.0e-6f, "bypassed");
            expectEquals(h.slot.getSwapCount(), swapsBefore + 1, "the deferred swap landed while bypassed");
            expectEquals(h.reap(), 1, "the instance it replaced was retired at once");
            const int k1 = h.blocks;
            h.run(h.fadeBlocks(), [&](int k) {
                if (k == k1)
                    h.slot.setEnabled(true);
            });
            checkSlotRun(h, 4.0f, 1.0f, 4.0f, "swap during bypass");
        }

        beginTest("Cab slot: a bypass during a swap's crossfade waits for it to finish, then fades out");
        {
            SlotHarness h;
            startSlot(h, 2.0f);
            const int k0 = h.blocks;
            h.run(2 * h.fadeBlocks(), [&](int k) {
                if (k == k0)
                    h.post(gainInstance(4.0f));
                if (k == k0 + 5)
                    h.slot.setEnabled(false);
            });
            expectWithinAbsoluteError(h.output[h.at(k0) + (size_t) h.fadeLength()], 4.0f * dc, 1.0e-6f,
                                      "the swap's crossfade finished before the bypass fade began");
            checkSlotRun(h, 1.0f, 1.0f, 4.0f, "bypass during swap");
        }

        beginTest("Cab slot: a bypass isn't held off by a swap arriving every block");
        {
            SlotHarness h;
            startSlot(h, 2.0f);
            const int k0 = h.blocks, swapsBefore = h.slot.getSwapCount();
            const int streamBlocks = 4 * h.fadeBlocks();
            float lastGain = 0.0f;
            h.run(streamBlocks, [&](int k) {
                h.reap(); // the message thread's timer keeps the retire queue drained
                lastGain = (k - k0) % 2 == 0 ? 4.0f : 3.0f;
                h.post(gainInstance(lastGain));
                if (k == k0 + 5)
                    h.slot.setEnabled(false);
            });
            // The swap taken at k0 ends in block k0 + fadeBlocks - 2; the bypass fade starts in the next block.
            const size_t bypassed = h.at(k0 + h.fadeBlocks() - 1) + (size_t) h.fadeLength();
            float farthest = 0.0f;
            for (size_t i = bypassed; i < h.output.size(); ++i)
                farthest = std::max(farthest, std::abs(h.output[i] - dc));
            expectLessThan(farthest, 1.0e-6f, "bypassed one swap fade and one bypass fade after the request");
            expectGreaterThan(h.slot.getSwapCount(), swapsBefore + 10, "precondition: swaps kept being taken (bypassed)");
            const int k1 = h.blocks;
            h.run(h.fadeBlocks(), [&](int k) {
                if (k == k1)
                    h.slot.setEnabled(true);
            });
            checkSlotRun(h, lastGain, 1.0f, 4.0f, "bypass during a stream of swaps");
        }

        beginTest("Cab slot: rapid bypass toggles run one whole fade at a time and end at the last request");
        {
            SlotHarness h;
            startSlot(h, 2.0f);
            const int k0 = h.blocks;
            // Off, on, off, ... for 10 blocks (the last one on) during the first fade.
            h.run(2 * h.fadeBlocks() + 2, [&](int k) {
                if (k >= k0 && k < k0 + 10)
                    h.slot.setEnabled((k - k0) % 2 == 1);
            });
            expectWithinAbsoluteError(h.output[h.at(k0) + (size_t) h.fadeLength()], dc, 1.0e-6f,
                                      "the first fade (bypass) ran whole before the next began");
            // Toggles during a swap, the last one off.
            const int k1 = h.blocks;
            h.run(2 * h.fadeBlocks() + 2, [&](int k) {
                if (k == k1)
                    h.post(gainInstance(4.0f));
                if (k > k1 && k <= k1 + 7)
                    h.slot.setEnabled((k - k1) % 2 == 0);
            });
            expectWithinAbsoluteError(h.output[h.at(k1) + (size_t) h.fadeLength()], 4.0f * dc, 1.0e-6f,
                                      "the swap ran whole before the bypass began");
            checkSlotRun(h, 1.0f, 1.0f, 4.0f, "rapid toggles");
        }

        beginTest("Cab slot: un-bypassing with a swap posted for the same block fades the new instance in from that block");
        {
            SlotHarness h;
            startSlot(h, 2.0f);
            bypassSlot(h);
            const int k0 = h.blocks;
            h.run(h.fadeBlocks(), [&](int k) {
                if (k == k0)
                {
                    h.post(gainInstance(4.0f));
                    h.slot.setEnabled(true);
                }
            });
            expectGreaterThan(h.output[h.at(k0 + 1) - 1], dc + 1.0e-3f, "the fade begins in the block it was asked for");
            expectWithinAbsoluteError(h.output[h.at(k0) + (size_t) h.fadeLength()], 4.0f * dc, 1.0e-6f,
                                      "one fade, to the new instance");
            checkSlotRun(h, 4.0f, 1.0f, 4.0f, "un-bypass with a swap");
        }

        beginTest("Cab slot: clearing during an un-bypass or a bypass fade waits for it; the cleared slot passes through");
        {
            SlotHarness h;
            startSlot(h, 2.0f);
            bypassSlot(h);
            const int k0 = h.blocks;
            h.run(2 * h.fadeBlocks(), [&](int k) {
                if (k == k0)
                    h.slot.setEnabled(true);
                if (k == k0 + 5)
                    h.postEmpty();
            });
            expectWithinAbsoluteError(h.output[h.at(k0) + (size_t) h.fadeLength()], 2.0f * dc, 1.0e-6f,
                                      "clear during un-bypass: the fade finished first");
            expect(h.slot.getActiveModel() == nullptr, "cleared");

            h.post(gainInstance(4.0f));
            h.run(h.fadeBlocks());
            const int k1 = h.blocks;
            h.run(h.fadeBlocks() + 4, [&](int k) {
                if (k == k1)
                    h.slot.setEnabled(false);
                if (k == k1 + 5)
                    h.postEmpty();
            });
            expectWithinAbsoluteError(h.output[h.at(k1) + (size_t) h.fadeLength() / 2], 0.5f * (4.0f * dc + dc), 1.0e-5f,
                                      "clear during bypass: the bypass fade ran on (half way at half its length)");
            expect(h.slot.getActiveModel() == nullptr, "cleared while bypassed");
            const int k2 = h.blocks;
            h.run(h.fadeBlocks(), [&](int k) {
                if (k == k2)
                    h.slot.setEnabled(true);
            });
            checkSlotRun(h, 1.0f, 1.0f, 4.0f, "clear during fades");
        }
    }
};

static EngineTests engineTests;
