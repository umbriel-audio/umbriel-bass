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
            while (loads.load() < 300 && std::chrono::steady_clock::now() < deadline)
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
    }
};

static EngineTests engineTests;
