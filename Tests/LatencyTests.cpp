// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

// Latency truth: the latency the plugin reports must be the delay it actually has, at every host rate and
// block size, and the resampler must never underrun, throw or print on the audio thread. Uses synthetic
// models (TestDsp.h) so delays are known exactly.

#include <algorithm>
#include <cmath>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <vector>

#include <juce_audio_processors/juce_audio_processors.h>

#include "AllocationTracker.h"
#include "PluginProcessor.h"
#include "RealtimeResampler.h"
#include "TestDsp.h"
#include "TestSignals.h"

namespace
{
using Slot = UmbrielProcessor::Slot;

constexpr double hostRates[] = { 44100.0, 48000.0, 88200.0, 96000.0, 192000.0 };
constexpr int blockSizes[] = { 1, 17, 64, 511, 4096 };
constexpr int maxLag = 1024;
constexpr double engineRate = 48000.0;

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

// Noise that fits below both the host and the model Nyquist, plus room for the delayed tail. With the host and the
// model both off the engine rate there are two resampler pairs in series, whose four Lanczos stages roll off the top
// of the band; the probe stays lower there so the correlation precondition checks for signal, not for passband.
std::vector<float> probeSignal(double hostRate, double modelRate)
{
    const bool twoPairs = hostRate != engineRate && modelRate != engineRate;
    auto signal = test_signals::bandLimitedNoise(hostRate, (twoPairs ? 0.25 : 0.3) * std::min(hostRate, modelRate), 16384);
    signal.resize(signal.size() + maxLag, 0.0f);
    return signal;
}

struct Render
{
    std::vector<float> output;
    int allocations = 0;
};

// Feeds input through processBlock with host block sizes cycling through blockPattern, tracking heap use.
Render render(juce::AudioProcessor& processor, const std::vector<float>& input, const std::vector<int>& blockPattern)
{
    Render result;
    result.output.resize(input.size());
    juce::AudioBuffer<float> buffer(2, *std::max_element(blockPattern.begin(), blockPattern.end()));
    juce::MidiBuffer midi;

    size_t position = 0;
    for (size_t k = 0; position < input.size(); ++k)
    {
        const int n = (int) std::min<size_t>((size_t) blockPattern[k % blockPattern.size()], input.size() - position);
        buffer.setSize(2, n, false, false, true);
        buffer.clear();
        buffer.copyFrom(0, 0, input.data() + position, n);

        alloc_tracker::begin();
        processor.processBlock(buffer, midi);
        result.allocations += alloc_tracker::end();

        std::copy_n(buffer.getReadPointer(0), n, result.output.begin() + (std::ptrdiff_t) position);
        position += (size_t) n;
    }
    return result;
}

// Lets a just-loaded model finish its crossfade in (ModelSlot::fadeSeconds), so a measurement sees only the model.
void settle(juce::AudioProcessor& processor, double hostRate)
{
    render(processor, std::vector<float>((size_t) (0.1 * hostRate), 0.0f), { 512 });
}

// Captures everything written to std::cout and std::cerr while alive.
struct ConsoleCapture
{
    ConsoleCapture() : oldOut(std::cout.rdbuf(out.rdbuf())), oldErr(std::cerr.rdbuf(err.rdbuf())) {}
    ~ConsoleCapture() { release(); }
    std::string release()
    {
        if (oldOut != nullptr)
        {
            std::cout.rdbuf(oldOut);
            std::cerr.rdbuf(oldErr);
            oldOut = oldErr = nullptr;
        }
        return out.str() + err.str();
    }

    std::ostringstream out, err;
    std::streambuf* oldOut;
    std::streambuf* oldErr;
};
} // namespace

class LatencyTests : public juce::UnitTest
{
public:
    LatencyTests() : juce::UnitTest("Latency truth", "Audio") {}

    // Renders the probe through a processor holding `model` and checks reported == measured (within 1 sample).
    void checkLatency(double hostRate, int preparedBlock, const std::vector<int>& pattern, std::unique_ptr<NamModel> model,
                      double modelRate)
    {
        const auto label = juce::String(hostRate) + " Hz host, " + juce::String(modelRate) + " Hz model, blocks "
                           + juce::String(pattern.front()) + (pattern.size() > 1 ? " (varying)" : "");
        auto processor = makeProcessor(hostRate, preparedBlock);
        const auto* loaded = model.get(); // owned by the processor from here on; never swapped in this test
        expectEquals(processor->loadModel(Slot::model, std::move(model)), juce::String(), label);
        // One boundary pair (host <-> 48 kHz engine); only a model trained at another rate resamples itself too.
        const bool innerResampling = processor->getDescription(Slot::model).contains("resampling");
        expect(innerResampling == (modelRate != engineRate), "inner resampling state, " + label);
        expect(processor->getEngine().isResampling() == (hostRate != engineRate), "boundary resampling state, " + label);
        settle(*processor, hostRate);

        const auto input = probeSignal(hostRate, modelRate);
        const auto result = render(*processor, input, pattern);
        const auto measured = test_signals::estimateDelay(input, result.output, maxLag);
        const int reported = processor->getLatencySamples();

        // Precondition: the signal really went through (a silent or garbled output proves nothing).
        expectGreaterThan(measured.correlation, 0.95, "correlation, " + label);
        expectWithinAbsoluteError(measured.delay, (double) reported, 1.0, "reported vs measured delay, " + label);
        expectEquals(result.allocations, 0, "audio-thread allocations, " + label);
        // An underrun holds samples, which can still pass the correlation and delay checks above.
        if (const auto* resampler = loaded->getResampler())
            expectEquals(resampler->getUnderrunCount(), 0, "resampler underruns, " + label);
        if (const auto* boundary = processor->getEngine().getBoundaryResampler())
            expectEquals(boundary->getUnderrunCount(), 0, "boundary resampler underruns, " + label);
        if (pattern.size() == 1 && pattern.front() == 64)
            logMessage(label + ": reported " + juce::String(reported) + ", measured " + juce::String(measured.delay, 2));
    }

    void runTest() override
    {
        beginTest("Synthetic models and delay metric are exact without resampling");
        {
            // "Exact" means the slot alone: the Sub HPF / DC block (phase near DC) and the limiter (the probe's peaks)
            // are taken out of the chain.
            const auto makeProcessor = [](double rate, int block)
            {
                auto processor = ::makeProcessor(rate, block);
                processor->setInputFiltersBypassedForTesting(true);
                processor->parameters.getParameter(umbriel::params::limiterOn)->setValueNotifyingHost(0.0f);
                return processor;
            };
            for (const int delay : { 0, 10 })
            {
                auto processor = makeProcessor(48000.0, 64);
                expectEquals(processor->loadModel(Slot::model, test_dsp::delay(48000.0, delay)), juce::String());
                expectEquals(processor->getLatencySamples(), 0);
                settle(*processor, 48000.0);
                const auto input = probeSignal(48000.0, 48000.0);
                const auto measured = test_signals::estimateDelay(input, render(*processor, input, { 64 }).output, maxLag);
                expectGreaterThan(measured.correlation, 0.999);
                expectWithinAbsoluteError(measured.delay, (double) delay, 0.05);
            }

            auto processor = makeProcessor(48000.0, 64);
            expectEquals(processor->loadModel(Slot::model, test_dsp::gain(48000.0, 0.25f)), juce::String());
            settle(*processor, 48000.0);
            const auto input = probeSignal(48000.0, 48000.0);
            const auto output = render(*processor, input, { 64 }).output;
            expectWithinAbsoluteError(test_signals::rms(output) / test_signals::rms(input), 0.25, 1.0e-4);

            const auto impulse = test_signals::impulse(256, 0);
            const auto shifted = test_signals::impulse(256, 37);
            expectWithinAbsoluteError(test_signals::estimateDelay(impulse, shifted, 100).delay, 37.0, 1.0e-9);
            const auto sweep = test_signals::logSweep(48000.0, 20.0, 20000.0, 4800);
            expectGreaterThan(test_signals::rms(sweep), 0.3);
            expectGreaterThan(test_signals::rms(test_signals::sine(48000.0, 1000.0, 4800)), 0.35);
        }

        beginTest("Reported latency equals measured delay at every host rate and block size");
        {
            for (const double hostRate : hostRates)
                for (const int block : blockSizes)
                    checkLatency(hostRate, block, { block }, test_dsp::identity(48000.0), 48000.0);

            // A model trained at 44.1 kHz, including the host == model rate case.
            for (const double hostRate : { 44100.0, 48000.0, 96000.0 })
                for (const int block : { 17, 511 })
                    checkLatency(hostRate, block, { block }, test_dsp::identity(44100.0), 44100.0);
        }

        beginTest("Reported latency holds with irregular host blocks");
        {
            for (const double hostRate : hostRates)
                checkLatency(hostRate, 4096, { 1, 17, 64, 511, 4096, 300, 2 }, test_dsp::gain(48000.0, 0.5f), 48000.0);
        }

        beginTest("Delay metric sees a model's own delay (guards against a vacuous latency pass)");
        {
            // A model with 7 samples of delay at 48 kHz, hosted at 96 kHz: the measured delay must exceed the
            // reported boundary latency by 14 host samples, which the latency check above would reject.
            auto processor = makeProcessor(96000.0, 64);
            expectEquals(processor->loadModel(Slot::model, test_dsp::delay(48000.0, 7)), juce::String());
            settle(*processor, 96000.0);
            const auto input = probeSignal(96000.0, 48000.0);
            const auto measured = test_signals::estimateDelay(input, render(*processor, input, { 64 }).output, maxLag);
            expectGreaterThan(measured.correlation, 0.95);
            expectWithinAbsoluteError(measured.delay - processor->getLatencySamples(), 14.0, 1.0);
        }

        beginTest("Resampler never underruns or prints for block sizes 1-4096");
        {
            // Every block size 1..512 in turn, then 512..4096 in steps, so the Lanczos phases visit many states.
            std::vector<int> sizes;
            for (int n = 1; n <= 512; ++n)
                sizes.push_back(n);
            for (int n = 512; n < 4096; n += 61)
                sizes.push_back(n);
            sizes.push_back(4096);

            const std::pair<double, double> rates[] = { { 44100.0, 48000.0 },  { 88200.0, 48000.0 }, { 96000.0, 48000.0 },
                                                        { 192000.0, 48000.0 }, { 48000.0, 44100.0 }, { 22050.0, 48000.0 } };
            for (const auto& [hostRate, modelRate] : rates)
            {
                const auto label = juce::String(hostRate) + " Hz host, " + juce::String(modelRate) + " Hz model";
                auto model = test_dsp::identity(modelRate);
                model->prepare(hostRate, 4096);
                expect(model->getResampler() != nullptr, "precondition: resampling, " + label);
                if (model->getResampler() == nullptr)
                    continue;

                const auto input = test_signals::bandLimitedNoise(hostRate, 0.3 * std::min(hostRate, modelRate), 4096);
                std::vector<float> output(4096);
                ConsoleCapture capture;
                for (const int n : sizes)
                    model->process(input.data(), output.data(), n);
                const auto printed = capture.release();

                expectEquals(model->getResampler()->getUnderrunCount(), 0, label);
                logMessage(label + ": warm-up count " + juce::String(model->getResampler()->getWarmUpSamples())
                           + ", measured delay " + juce::String(model->getResampler()->getMeasuredDelay(), 2));
                expectEquals(juce::String(printed), juce::String(), "console output, " + label);
            }
        }

        beginTest("Underrun branch is safe: counted, silent on the console, finite output, no allocation");
        {
            // Without warm-up priming the downsampler can't deliver the first blocks: that forces the branch
            // that upstream's ResamplingContainer handled by printing to std::cerr.
            for (const int priming : { 0, RealtimeResampler::defaultPriming })
            {
                RealtimeResampler resampler;
                resampler.prepare(44100.0, 48000.0, 64, priming);
                const auto input = test_signals::sine(44100.0, 110.0, 64 * 50);
                std::vector<float> output(input.size(), 1.0e9f);

                ConsoleCapture capture;
                alloc_tracker::begin();
                for (size_t start = 0; start < input.size(); start += 64)
                    resampler.process(input.data() + start, output.data() + start, 64,
                                      [](float* in, float* out, int n) { std::copy(in, in + n, out); });
                const int allocations = alloc_tracker::end();
                const auto printed = capture.release();

                const auto label = juce::String(priming == 0 ? "unprimed" : "primed");
                if (priming == 0)
                    expectGreaterThan(resampler.getUnderrunCount(), 0, "precondition: the underrun branch ran");
                else
                    expectEquals(resampler.getUnderrunCount(), 0, label);
                expectEquals(juce::String(printed), juce::String(), "console output, " + label);
                expectEquals(allocations, 0, label);
                expect(std::all_of(output.begin(), output.end(), [](float s) { return std::isfinite(s) && std::abs(s) < 2.0f; }),
                       "output must be finite and bounded, " + label);
            }
        }

        beginTest("Settings the resampler can't run safely are rejected off the audio thread");
        {
            const auto rejects = [](double hostRate, double modelRate, int block)
            {
                RealtimeResampler resampler;
                try
                {
                    resampler.prepare(hostRate, modelRate, block);
                }
                catch (const std::invalid_argument&)
                {
                    return true;
                }
                return false;
            };
            expect(rejects(192000.0, 8000.0, 512), "ratio 24 must be rejected");
            expect(rejects(8000.0, 96000.0, 512), "ratio 1/12 must be rejected");
            expect(rejects(std::nan(""), 48000.0, 512), "NaN rate must be rejected");
            expect(rejects(44100.0, 48000.0, 0), "empty block size must be rejected");
            expect(!rejects(44100.0, 48000.0, 512), "a normal setting must be accepted");

            // Through the processor: models are prepared at the 48 kHz engine rate, so a 5 kHz model (ratio 9.6) can't
            // run at any host rate. An error comes back, nothing gets installed and the latency stays put.
            auto processor = makeProcessor(192000.0, 512);
            const int latencyBefore = processor->getLatencySamples();
            expectGreaterThan(latencyBefore, 0, "precondition: the boundary resampler is in use");
            expect(processor->loadModel(Slot::model, test_dsp::identity(5000.0)).isNotEmpty(), "load should fail");
            expectEquals(processor->getDescription(Slot::model), juce::String());
            expectEquals(processor->getLatencySamples(), latencyBefore);
        }
    }
};

static LatencyTests latencyTests;
