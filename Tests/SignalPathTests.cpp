// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

// Default signal path (N10): the chain wired into the engine, its defaults, safety (S1, S4, S5), chain order, tuner
// mute, Safe DI, parameter automation, chunk invariance, latency and old sessions. Drives the real processor.

#include <algorithm>
#include <atomic>
#include <cmath>
#include <limits>
#include <random>
#include <vector>

#include <juce_audio_processors/juce_audio_processors.h>

#include "AllocationTracker.h"
#include "PluginProcessor.h"
#include "TestDsp.h"
#include "TestSignals.h"

namespace
{
using Slot = UmbrielProcessor::Slot;
using SlotId = engine::Engine::SlotId;
namespace ids = umbriel::params;
using test_signals::rms;

const juce::File exampleModels { UMBRIEL_EXAMPLE_MODELS };
const juce::File stateFixtures { UMBRIEL_STATE_FIXTURES };

std::unique_ptr<UmbrielProcessor> makeProcessor(double sampleRate, int blockSize)
{
    auto processor = std::make_unique<UmbrielProcessor>();
    processor->setRateAndBufferSizeDetails(sampleRate, blockSize);
    processor->prepareToPlay(sampleRate, blockSize);
    return processor;
}

void setParameter(UmbrielProcessor& processor, const char* id, float plainValue)
{
    auto* parameter = processor.parameters.getParameter(id);
    jassert(parameter != nullptr);
    parameter->setValueNotifyingHost(parameter->convertTo0to1(plainValue));
}

float parameterValue(UmbrielProcessor& processor, const char* id)
{
    return processor.parameters.getRawParameterValue(id)->load();
}

struct Render
{
    std::vector<float> output;
    int allocations = 0;
};

// Feeds input through processBlock in blocks cycling through pattern; beforeBlock(index) runs between blocks.
template <typename BeforeBlock>
Render renderWith(juce::AudioProcessor& processor, const std::vector<float>& input, const std::vector<int>& pattern,
                  BeforeBlock&& beforeBlock)
{
    Render result;
    result.output.resize(input.size());
    juce::AudioBuffer<float> buffer(2, *std::max_element(pattern.begin(), pattern.end()));
    juce::MidiBuffer midi;
    size_t position = 0;
    for (size_t k = 0; position < input.size(); ++k)
    {
        beforeBlock((int) k);
        const int n = (int) std::min<size_t>((size_t) pattern[k % pattern.size()], input.size() - position);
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

Render render(juce::AudioProcessor& processor, const std::vector<float>& input, const std::vector<int>& pattern = { 512 })
{
    return renderWith(processor, input, pattern, [](int) {});
}

// The repo's synthetic bass signal (as in UmbrielBassTests): decaying E1 + E2 notes every 0.5 s.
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

double toDb(double linear)
{
    return 20.0 * std::log10(std::max(linear, 1.0e-12));
}

bool allFinite(const std::vector<float>& samples)
{
    return std::all_of(samples.begin(), samples.end(), [](float x) { return std::isfinite(x); });
}

float peak(const std::vector<float>& samples, size_t from = 0, size_t to = SIZE_MAX)
{
    float p = 0.0f;
    for (size_t i = from; i < std::min(to, samples.size()); ++i)
        p = std::max(p, std::abs(samples[i]));
    return p;
}

// Amplitude of the frequency-f component over samples[from, to) (Hann window, Goertzel-style DFT bin).
double toneAmplitude(const std::vector<float>& samples, double sampleRate, double f, size_t from, size_t to)
{
    const size_t n = to - from;
    double re = 0.0, im = 0.0, windowSum = 0.0;
    for (size_t i = 0; i < n; ++i)
    {
        const double w = 0.5 - 0.5 * std::cos(2.0 * test_signals::pi * (double) i / (double) (n - 1));
        const double phase = 2.0 * test_signals::pi * f * (double) i / sampleRate;
        re += w * samples[from + i] * std::cos(phase);
        im -= w * samples[from + i] * std::sin(phase);
        windowSum += w;
    }
    return 2.0 * std::sqrt(re * re + im * im) / windowSum;
}

struct S4Reading
{
    double dcDb = 0.0, subsonicDb = 0.0, rms = 0.0;
};

// Over samples[from, to): DC as the Hann-windowed mean (a plain mean of a sweep is limited by its partial cycles to
// about -65 dBFS; the window pushes that leakage far below), and the energy in the DFT bins below 20 Hz against the
// total (Hann bins overlap, so a tone counts about 1.8 dB high: conservative).
S4Reading measureS4(const std::vector<float>& samples, double sampleRate, size_t from, size_t to)
{
    const size_t n = to - from;
    double weighted = 0.0, windowSum = 0.0;
    for (size_t i = 0; i < n; ++i)
    {
        const double w = 0.5 - 0.5 * std::cos(2.0 * test_signals::pi * (double) i / (double) (n - 1));
        weighted += w * samples[from + i];
        windowSum += w;
    }
    const double binHz = sampleRate / (double) n;
    double subsonic = 0.0;
    for (double f = binHz; f < 20.0; f += binHz)
        subsonic += std::pow(toneAmplitude(samples, sampleRate, f, from, to), 2.0) / 2.0;
    const double level = rms(samples, from, to);
    return { toDb(std::abs(weighted / windowSum)), 10.0 * std::log10(std::max(subsonic, 1.0e-30) / (level * level)),
             level };
}

// Expected response of the input filters at f: Sub HPF (4th-order Butterworth at cutoffHz) and the DC block.
double inputFiltersDb(double f, double cutoffHz)
{
    const double hpf = -10.0 * std::log10(1.0 + std::pow(cutoffHz / f, 8.0));
    return hpf + toDb(f / std::hypot(f, umbriel::dsp::DcBlocker::cutoffHz));
}

// A model that runs y = gain * x until poisoned, then emits NaN until Reset() (as a NAM model whose state went
// non-finite would). Counts its resets.
class PoisonableGain : public nam::DSP
{
public:
    PoisonableGain(double rate, float gainToUse) : nam::DSP(1, 1, rate), gain(gainToUse) {}

    void process(NAM_SAMPLE** input, NAM_SAMPLE** output, const int numFrames) override
    {
        const bool bad = poisoned.load();
        for (int i = 0; i < numFrames; ++i)
            output[0][i] = bad ? std::numeric_limits<float>::quiet_NaN() : gain * input[0][i];
    }

    void Reset(const double sampleRate, const int maxBufferSize) override
    {
        nam::DSP::Reset(sampleRate, maxBufferSize);
        poisoned.store(false);
        resets.fetch_add(1);
    }

    std::atomic<bool> poisoned { false };
    std::atomic<int> resets { 0 };

private:
    float gain;
};
} // namespace

class SignalPathTests : public juce::UnitTest
{
public:
    SignalPathTests() : juce::UnitTest("Default signal path", "SignalPath") {}

    void runTest() override
    {
        defaultsTests();
        safetyTests();
        orderAndMuteTests();
        automationTests();
        sessionTests();
    }

    void defaultsTests()
    {
        beginTest("Fresh instance defaults match spec 6 (Comp off, limiter on, Sub HPF 24 Hz, flat EQ, gate off)");
        {
            auto processor = makeProcessor(48000.0, 512);
            expectEquals(parameterValue(*processor, ids::compOn), 0.0f, "Comp off in Init");
            expectEquals(parameterValue(*processor, ids::limiterOn), 1.0f, "limiter on");
            expectEquals(ids::subHpfHz[(size_t) parameterValue(*processor, ids::subHpf)], 24.0f, "Sub HPF 24 Hz");
            expectEquals(parameterValue(*processor, ids::gateOn), 0.0f, "gate off");
            expectEquals(parameterValue(*processor, ids::safeDi), 0.0f);
            expectEquals(parameterValue(*processor, ids::tunerMute), 0.0f);
            expectEquals(parameterValue(*processor, ids::outputMute), 0.0f);
            expectEquals(parameterValue(*processor, ids::tunerReference), 440.0f, "A4 = 440 Hz");
            for (const auto* id : { ids::eqBass, ids::eqLowMid, ids::eqHighMid, ids::eqTreble })
                expectWithinAbsoluteError(parameterValue(*processor, id), 0.0f, 1.0e-5f, juce::String(id) + " flat"); // skewed-range rounding differs by compiler
            // Comp's own defaults: 15 4.4 (Low Guard 80 Hz, Mix 100 %, Style Smooth) and 13's Smooth macro.
            expectEquals(parameterValue(*processor, ids::compLowGuardHz), 80.0f);
            expectEquals(parameterValue(*processor, ids::compMix), 100.0f);
            expectEquals(parameterValue(*processor, ids::compStyle), 0.0f, "Smooth");
            const auto smooth = umbriel::dsp::comp::styleDefaults(umbriel::dsp::comp::Character::smooth);
            expectWithinAbsoluteError(parameterValue(*processor, ids::compRatio), (float) smooth.ratio, 1.0e-4f);
            expectWithinAbsoluteError(parameterValue(*processor, ids::compKnee), (float) smooth.kneeDb, 1.0e-4f);
            expectWithinAbsoluteError(parameterValue(*processor, ids::compAttack), (float) smooth.attackMs, 1.0e-4f);
            expectEquals(parameterValue(*processor, ids::compAutoRelease), smooth.autoRelease ? 1.0f : 0.0f);
            expectEquals(parameterValue(*processor, ids::gateRelease), 250.0f, "gate release 250 ms");

            // The engine's own defaults agree with the registry, so a bare Engine is the fresh-instance chain.
            const engine::Engine::Parameters bare;
            expect(!bare.comp.enabled && bare.limiterEnabled && bare.subHpfHz == 24.0f && !bare.gate.enabled
                   && !bare.safeDi && !bare.tunerMute && bare.tunerReferenceHz == 440.0f);
        }
    }

    void safetyTests()
    {
        beginTest("S1: fresh instance, no model: non-silent, undistorted, within 1 dB of the input loudness");
        {
            auto processor = makeProcessor(48000.0, 512);
            expect(processor->getDescription(Slot::model).isEmpty(), "precondition: no model");
            const auto input = bassSignal(48000.0, 3.0);
            const auto result = render(*processor, input);
            const size_t from = 4800; // after the first 100 ms
            const double inDb = toDb(rms(input, from)), outDb = toDb(rms(result.output, from));
            logMessage("S1 loudness: in " + juce::String(inDb, 2) + " dBFS, out " + juce::String(outDb, 2) + " dBFS");
            expectGreaterThan(rms(result.output, from), 1.0e-2, "silent");
            expectWithinAbsoluteError(outDb, inDb, 1.0, "loudness");
            expect(allFinite(result.output));
            expectLessThan(peak(result.output), 0.891f, "never at the limiter ceiling by default");
            const auto& meters = processor->getMeters();
            expectEquals(meters.limiterReductionDb.load(), 0.0f, "limiter idle on a normal signal");

            // Undistorted: a -12 dBFS low E's harmonics stay below -80 dB (the chain is linear below the knee).
            auto tone = makeProcessor(48000.0, 512);
            const auto sine = test_signals::sine(48000.0, 41.2, 96000, 0.25f);
            const auto out = render(*tone, sine).output;
            const double fundamental = toneAmplitude(out, 48000.0, 41.2, 48000, 96000);
            const double h2 = toneAmplitude(out, 48000.0, 82.4, 48000, 96000);
            const double h3 = toneAmplitude(out, 48000.0, 123.6, 48000, 96000);
            logMessage("S1 41.2 Hz: fundamental " + juce::String(toDb(fundamental), 2) + " dBFS, H2 "
                       + juce::String(toDb(h2 / fundamental), 1) + " dB, H3 " + juce::String(toDb(h3 / fundamental), 1)
                       + " dB");
            expectWithinAbsoluteError(toDb(fundamental), toDb(0.25), 0.5, "low E level");
            expectLessThan(toDb(h2 / fundamental), -80.0, "2nd harmonic");
            expectLessThan(toDb(h3 / fundamental), -80.0, "3rd harmonic");
        }

        beginTest("S4: hot B0 sweep with sub-bass rumble and a DC offset: DC < -60 dBFS, energy below 20 Hz < -40 dB");
        {
            const double rate = 48000.0, rumbleHz = 8.0;
            const float rumblePeak = 0.25f; // -12 dBFS
            auto input = test_signals::logSweep(rate, 30.9, 120.0, (size_t) (6.0 * rate), 0.85f);
            const auto rumble = test_signals::sine(rate, rumbleHz, input.size(), rumblePeak);
            for (size_t i = 0; i < input.size(); ++i)
                input[i] += rumble[i] + 0.1f; // stage / handling rumble, and a DC offset (a bad interface or preamp)
            const size_t from = (size_t) (2.0 * rate), to = input.size();

            for (const bool withCapture : { false, true })
            {
                auto processor = makeProcessor(rate, 512);
                setParameter(*processor, ids::limiterOn, 0.0f); // measure the filters, not the limiter
                if (withCapture) // the capture sits after the DC block (15 2): check the DC it adds itself
                    expectEquals(processor->loadFile(Slot::model, exampleModels.getChildFile("A2.nam")), juce::String());
                const auto out = render(*processor, input).output;
                const auto s4 = measureS4(out, rate, from, to);
                const juce::String label = withCapture ? "A2.nam" : "no capture";
                logMessage("S4 " + label + ": DC " + juce::String(s4.dcDb, 1) + " dBFS, < 20 Hz "
                           + juce::String(s4.subsonicDb, 1) + " dB, out " + juce::String(toDb(s4.rms), 1) + " dBFS RMS");
                expectGreaterThan(s4.rms, withCapture ? 0.01 : 0.3, "precondition: the sweep passes, " + label);
                expectLessThan(s4.dcDb, -60.0, "DC after the chain, " + label);
                expectLessThan(s4.subsonicDb, -40.0, "energy below 20 Hz, " + label);
                if (!withCapture)
                {
                    // The rumble itself: the default 24 Hz Sub HPF and the DC block take it down by about 40 dB.
                    const double gainDb = toDb(toneAmplitude(out, rate, rumbleHz, from, to) / rumblePeak);
                    logMessage("S4 8 Hz rumble: " + juce::String(gainDb, 1) + " dB (expected "
                               + juce::String(inputFiltersDb(rumbleHz, 24.0), 1) + ")");
                    expectWithinAbsoluteError(gainDb, inputFiltersDb(rumbleHz, 24.0), 1.0, "the Sub HPF removes the rumble");
                }
            }
        }

        beginTest("Sub HPF: each setting (20 / 24 / 30 / 35 Hz) gives its 4th-order Butterworth response at 20 Hz");
        {
            const double rate = 48000.0, probeHz = 20.0;
            const auto tone = test_signals::sine(rate, probeHz, (size_t) (3.0 * rate), 0.25f);
            for (size_t index = 0; index < ids::subHpfHz.size(); ++index)
            {
                auto processor = makeProcessor(rate, 512);
                setParameter(*processor, ids::subHpf, (float) index);
                const auto out = render(*processor, tone).output;
                const double measured = toDb(toneAmplitude(out, rate, probeHz, (size_t) rate, out.size()) / 0.25);
                const double expected = inputFiltersDb(probeHz, ids::subHpfHz[index]);
                const auto label = "Sub HPF " + juce::String(ids::subHpfHz[index]) + " Hz";
                logMessage(label + ": " + juce::String(measured, 2) + " dB at 20 Hz (expected " + juce::String(expected, 2)
                           + ")");
                expectWithinAbsoluteError(measured, expected, 0.25, label);
            }
        }

        beginTest("S5: the limiter keeps a +12 dB burst at or below -1 dBFS, and is on by default");
        {
            auto processor = makeProcessor(48000.0, 512);
            setParameter(*processor, ids::input, 12.0f);
            expectEquals(processor->loadModel(Slot::model, test_dsp::gain(48000.0, 1.0f)), juce::String());
            auto input = std::vector<float>(4800, 0.0f);
            const auto burst = test_signals::sine(48000.0, 98.0, 48000, 1.0f); // 0 dBFS + 12 dB trim = +12 dBFS
            input.insert(input.end(), burst.begin(), burst.end());
            input.resize(input.size() + 9600, 0.0f);
            const auto out = render(*processor, input, { 37, 512, 1 }).output;
            const float ceiling = (float) std::pow(10.0, -1.0 / 20.0);
            logMessage("S5: burst peak out " + juce::String(toDb(peak(out)), 3) + " dBFS");
            expectLessOrEqual(peak(out), ceiling + 1.0e-6f, "over the -1 dBFS ceiling"); // float rounding at the ceiling differs by compiler
            expectGreaterThan(peak(out), 0.8f, "precondition: the burst reaches the limiter");
            expect(allFinite(out));
        }

        beginTest("S5: NaN from the model mutes, resets the model, raises the flag and recovers");
        {
            auto processor = makeProcessor(48000.0, 256);
            processor->setCaptureFullRangeForTesting(true); // the model's level is checked on the whole signal (N11)
            auto dsp = std::make_unique<PoisonableGain>(48000.0, 0.5f);
            auto* fake = dsp.get();
            expectEquals(processor->loadModel(Slot::model, NamModel::fromDsp(std::move(dsp), "poisonable")), juce::String());
            const auto tone = test_signals::sine(48000.0, 110.0, 9600, 0.25f);
            render(*processor, tone, { 256 }); // settle the fade-in
            const double healthy = rms(render(*processor, tone, { 256 }).output);
            expectWithinAbsoluteError(healthy, 0.5 * rms(tone), 0.1 * rms(tone), "precondition: the model plays");

            const int tripsBefore = processor->getNanTripCount();
            const int resetsBefore = fake->resets.load();
            fake->poisoned.store(true);
            const auto trippedRender = render(*processor, std::vector<float>(tone.begin(), tone.begin() + 256), { 256 });
            const auto& tripped = trippedRender.output;
            expectEquals(trippedRender.allocations, 0, "the trip and quarantine allocated");
            expect(allFinite(tripped), "NaN reached the output");
            expectEquals(peak(tripped), 0.0f, "the tripped block is muted");
            expectEquals(processor->getNanTripCount(), tripsBefore + 1, "the NaN flag is raised");
            expectEquals(processor->getEngine().getSlot(SlotId::amp).getQuarantineCount(), 1, "the model is quarantined");

            // Until the message thread resets it, the slot passes the DI through: finite and audible again.
            const auto meanwhileRender = render(*processor, tone, { 256 });
            const auto& meanwhile = meanwhileRender.output;
            expectEquals(meanwhileRender.allocations, 0, "the passthrough allocated");
            expect(allFinite(meanwhile));
            expectGreaterThan(rms(meanwhile, 4800), 0.8 * rms(tone), "plays the DI while the model is out");
            expectEquals(processor->getNanTripCount(), tripsBefore + 1, "no further trips");

            expectEquals(processor->resetPoisonedModels(), 1, "one model to reset");
            expectGreaterThan(fake->resets.load(), resetsBefore, "the model was reset");
            expectEquals(render(*processor, tone, { 256 }).allocations, 0, "the crossfade back in allocated");
            const auto recoveredRender = render(*processor, tone, { 256 });
            const auto& recovered = recoveredRender.output;
            expectEquals(recoveredRender.allocations, 0, "the recovered model allocated");
            expect(allFinite(recovered));
            expectWithinAbsoluteError(rms(recovered), healthy, 0.02 * healthy, "the model plays again");
            expect(processor->getDescription(Slot::model).isNotEmpty(), "the slot still holds the model");
        }

        beginTest("S5: a second NaN before the first reset is handled: the newer model is reset once there's room");
        {
            auto processor = makeProcessor(48000.0, 256);
            processor->setCaptureFullRangeForTesting(true); // the model's level is checked on the whole signal (N11)
            const auto tone = test_signals::sine(48000.0, 110.0, 9600, 0.25f);
            auto first = std::make_unique<PoisonableGain>(48000.0, 0.5f);
            auto* a = first.get();
            expectEquals(processor->loadModel(Slot::model, NamModel::fromDsp(std::move(first), "a")), juce::String());
            render(*processor, tone, { 256 });
            a->poisoned.store(true);
            int allocations = render(*processor, tone, { 256 }).allocations; // A trips and waits in the poisoned mailbox

            auto second = std::make_unique<PoisonableGain>(48000.0, 0.5f);
            auto* b = second.get();
            expectEquals(processor->loadModel(Slot::model, NamModel::fromDsp(std::move(second), "b")), juce::String());
            allocations += render(*processor, tone, { 256 }).allocations; // B fades in from the passthrough
            const int resetsBefore = b->resets.load();
            b->poisoned.store(true);
            allocations += render(*processor, tone, { 256 }).allocations; // B trips while A still occupies the mailbox
            expectEquals(processor->getEngine().getSlot(SlotId::amp).getQuarantineCount(), 2, "both quarantined");

            expectEquals(processor->resetPoisonedModels(), 1, "A taken (superseded by B, so deleted)");
            const std::vector<float> oneBlock(tone.begin(), tone.begin() + 256);
            allocations += render(*processor, oneBlock, { 256 }).allocations; // B moves to the mailbox
            expectEquals(processor->resetPoisonedModels(), 1, "B taken");
            expectGreaterThan(b->resets.load(), resetsBefore, "B was reset");
            allocations += render(*processor, tone, { 256 }).allocations;
            const auto recoveredRender = render(*processor, tone, { 256 });
            const auto& recovered = recoveredRender.output;
            allocations += recoveredRender.allocations;
            expectEquals(allocations, 0, "the audio thread allocated on the quarantine / silenced-retire path");
            expect(allFinite(recovered));
            expectWithinAbsoluteError(rms(recovered), 0.5 * rms(tone), 0.02 * rms(tone), "B plays again");
        }

        beginTest("Safe DI bypasses Comp and the capture, keeps the limiter");
        {
            auto processor = makeProcessor(48000.0, 512);
            processor->setCaptureFullRangeForTesting(true); // the capture's level is checked on the whole signal (N11)
            expectEquals(processor->loadModel(Slot::model, test_dsp::gain(48000.0, 0.25f)), juce::String());
            setParameter(*processor, ids::compOn, 1.0f);
            setParameter(*processor, ids::compAmount, 20.0f);
            setParameter(*processor, ids::safeDi, 1.0f);
            const auto tone = test_signals::sine(48000.0, 110.0, 24000, 0.25f);
            const auto out = render(*processor, tone).output;
            expectWithinAbsoluteError(toDb(rms(out, 9600)), toDb(rms(tone, 9600)), 0.2, "plays the clean DI");

            setParameter(*processor, ids::input, 12.0f);
            const auto loud = test_signals::sine(48000.0, 110.0, 24000, 1.0f);
            const auto limited = render(*processor, loud).output;
            expectLessOrEqual(peak(limited), (float) std::pow(10.0, -1.0 / 20.0) + 1.0e-6f, "limiter still on");

            setParameter(*processor, ids::input, 0.0f);
            setParameter(*processor, ids::compOn, 0.0f);
            setParameter(*processor, ids::safeDi, 0.0f);
            const auto back = render(*processor, tone).output;
            expectWithinAbsoluteError(toDb(rms(back, 9600)), toDb(0.25 * rms(tone, 9600)), 0.2, "capture back in");
        }

        beginTest("Safe DI keeps a capture's NaN out: no guard trip, clean DI out, no allocation");
        {
            auto processor = makeProcessor(48000.0, 256);
            auto dsp = std::make_unique<PoisonableGain>(48000.0, 0.5f);
            auto* fake = dsp.get();
            expectEquals(processor->loadModel(Slot::model, NamModel::fromDsp(std::move(dsp), "poisonable")), juce::String());
            const auto tone = test_signals::sine(48000.0, 110.0, 9600, 0.25f);
            render(*processor, tone, { 256 }); // settle the fade-in
            setParameter(*processor, ids::safeDi, 1.0f);
            render(*processor, tone, { 256 }); // crossfade to the DI
            const int tripsBefore = processor->getNanTripCount();
            fake->poisoned.store(true);
            const auto result = render(*processor, tone, { 256 });
            expect(allFinite(result.output), "NaN reached the output");
            expectEquals(processor->getNanTripCount(), tripsBefore, "the guard tripped under Safe DI");
            expectWithinAbsoluteError(toDb(rms(result.output)), toDb(rms(tone)), 0.2, "plays the clean DI");
            expectEquals(processor->getEngine().getSlot(SlotId::amp).getQuarantineCount(), 0, "nothing quarantined");
            expectEquals(result.allocations, 0);
        }

        beginTest("Comp GR meter reads 0 while Comp is off or under Safe DI, and shows reduction when it compresses");
        {
            const auto tone = test_signals::sine(48000.0, 55.0, 24000, 0.5f);
            auto processor = makeProcessor(48000.0, 512);
            setParameter(*processor, ids::compAmount, 20.0f);
            auto& gr = processor->getMeters().compGainReductionDb;
            const auto grFor = [&](bool compOn, bool safeDi)
            {
                setParameter(*processor, ids::compOn, compOn ? 1.0f : 0.0f);
                setParameter(*processor, ids::safeDi, safeDi ? 1.0f : 0.0f);
                render(*processor, tone);
                gr.store(0.0f);
                render(*processor, tone);
                return gr.load();
            };
            const float on = grFor(true, false), off = grFor(false, false), safe = grFor(true, true);
            logMessage("Comp GR: on " + juce::String(on, 1) + " dB, off " + juce::String(off, 1) + " dB, Safe DI "
                       + juce::String(safe, 1) + " dB");
            expectGreaterThan(on, 3.0f, "precondition: Comp compresses this tone");
            expectEquals(off, 0.0f, "GR shown with Comp off");
            expectEquals(safe, 0.0f, "GR shown under Safe DI");
        }
    }

    void orderAndMuteTests()
    {
        beginTest("Chain order: the tuner and the gate detector see the signal before Comp");
        {
            auto processor = makeProcessor(48000.0, 512);
            // Comp squashes the signal by > 20 dB: full Amount, no auto gain, output -12 dB.
            setParameter(*processor, ids::compOn, 1.0f);
            setParameter(*processor, ids::compAmount, 20.0f);
            setParameter(*processor, ids::compAutoGain, 0.0f);
            setParameter(*processor, ids::compOutput, -12.0f);
            // Gate threshold between the input level and the compressed level.
            setParameter(*processor, ids::gateOn, 1.0f);
            setParameter(*processor, ids::gateThreshold, -24.0f);
            const auto tone = test_signals::sine(48000.0, 55.0, 96000, 0.125f); // A1 at -18 dBFS peak
            const auto out = render(*processor, tone).output;

            const double inDb = toDb(rms(tone, 48000)), outDb = toDb(rms(out, 48000));
            logMessage("Order: in " + juce::String(inDb, 1) + " dB RMS, after Comp " + juce::String(outDb, 1) + " dB RMS");
            expectLessThan(outDb, inDb - 20.0, "precondition: Comp squashes the signal");
            expect(processor->getMeters().gateOpen.load(), "the gate detector saw the post-Comp signal");

            const auto reading = processor->analyseTuner();
            expect(reading.hasNote, "tuner found no note");
            expectWithinAbsoluteError(reading.hz, 55.0, 0.5, "tuner pitch");
            expectWithinAbsoluteError(reading.levelDb, inDb, 2.0, "the tuner saw the post-Comp level");
        }

        beginTest("Tuner mute: silent output while meters and tuner run; 20 ms unmute ramp");
        {
            auto processor = makeProcessor(48000.0, 480);
            const auto tone = test_signals::sine(48000.0, 41.2, 48000, 0.25f);
            render(*processor, tone);
            setParameter(*processor, ids::tunerMute, 1.0f);
            auto& meters = processor->getMeters();
            meters.inputPeakDb.store(engine::Engine::meterFloorDb);
            meters.outputPeakDb.store(engine::Engine::meterFloorDb);
            const auto muted = render(*processor, tone, { 480 }).output;
            expectLessThan(peak(muted, 960), 1.0e-6f, "muted after the ramp");
            expectGreaterThan(peak(muted, 0, 48), 1.0e-3f, "mute ramps rather than cuts");
            expectGreaterThan(meters.inputPeakDb.load(), -15.0f, "input meter keeps running");
            expectGreaterThan(meters.outputPeakDb.load(), -15.0f, "output meter keeps running");
            const auto reading = processor->analyseTuner();
            expect(reading.hasNote && std::abs(reading.hz - 41.2) < 0.5, "tuner keeps running while muted");

            setParameter(*processor, ids::tunerMute, 0.0f);
            const auto unmuted = render(*processor, tone, { 480 }).output;
            const float steady = peak(unmuted, 4800);
            expectLessThan(peak(unmuted, 0, 96), 0.15f * steady, "unmute starts from silence");
            expectGreaterThan(peak(unmuted, 960, 2400), 0.95f * steady, "fully back within ~20 ms");
        }
    }

    void automationTests()
    {
        beginTest("Automation fuzz: every parameter changed every block, no allocation, no NaN, no guard trip");
        {
            for (const double rate : { 48000.0, 44100.0 })
            {
                auto processor = makeProcessor(rate, 256);
                expectEquals(processor->loadFile(Slot::model, exampleModels.getChildFile("A2.nam")), juce::String());
                std::mt19937 random(1234);
                std::uniform_real_distribution<float> unit(0.0f, 1.0f);
                const auto input = bassSignal(rate, 2.0);
                const auto all = processor->getParameters();
                const auto result = renderWith(*processor, input, { 256, 17, 1, 255, 64 }, [&](int)
                {
                    for (auto* parameter : all)
                    {
                        // Extremes often, so every range end and switch position is hit.
                        const float r = unit(random);
                        parameter->setValueNotifyingHost(r < 0.15f ? 0.0f : r > 0.85f ? 1.0f : unit(random));
                    }
                });
                processor->syncQualityToModel(); // Quality switches apply here, off the audio thread
                const auto label = juce::String(rate) + " Hz";
                logMessage("Fuzz " + label + ": " + juce::String(result.allocations) + " allocations, "
                           + juce::String(processor->getNanTripCount()) + " NaN trips");
                expectEquals(result.allocations, 0, "audio thread allocated, " + label);
                expect(allFinite(result.output), "non-finite output, " + label);
                expectEquals(processor->getNanTripCount(), 0, "the chain produced NaN/Inf, " + label);
                expectGreaterThan(rms(result.output), 1.0e-4, "precondition: audio came out, " + label);
            }
        }

        beginTest("Chunk invariance end to end: Comp, gate, EQ and a model on, irregular blocks = steady blocks");
        {
            const auto signal = bassSignal(48000.0, 1.5);
            auto steady = makeProcessor(48000.0, 512);
            auto irregular = makeProcessor(48000.0, 512);
            for (auto* processor : { steady.get(), irregular.get() })
            {
                expectEquals(processor->loadFile(Slot::model, exampleModels.getChildFile("A2.nam")), juce::String());
                setParameter(*processor, ids::compOn, 1.0f);
                setParameter(*processor, ids::compAmount, 9.0f);
                setParameter(*processor, ids::compStyle, 1.0f);
                setParameter(*processor, ids::gateOn, 1.0f);
                setParameter(*processor, ids::gateThreshold, -30.0f);
                setParameter(*processor, ids::eqBass, 6.0f);
                setParameter(*processor, ids::eqHighMid, -4.0f);
                setParameter(*processor, ids::eqTreble, 3.0f);
                setParameter(*processor, ids::subHpf, 3.0f);
            }
            const auto reference = render(*steady, signal, { 512 }).output;
            const auto chunked = render(*irregular, signal, { 1, 37, 512, 300, 1024, 2000, 64 }).output;
            std::vector<float> difference(reference.size());
            for (size_t i = 0; i < reference.size(); ++i)
                difference[i] = chunked[i] - reference[i];
            logMessage("Chunking difference: " + juce::String(toDb(rms(difference) / rms(reference)), 1) + " dB");
            expectGreaterThan(rms(reference), 1.0e-3, "precondition: audio");
            expectLessThan(rms(difference), rms(reference) * 1.0e-5);
        }

        beginTest("No parameter changes the latency (reported, and the measured onset at 48 kHz)");
        {
            for (const double rate : { 48000.0, 44100.0 })
            {
                auto processor = makeProcessor(rate, 256);
                expectEquals(processor->loadModel(Slot::model, test_dsp::identity(48000.0)), juce::String());
                const int reported = processor->getLatencySamples();
                const auto impulse = test_signals::impulse(2048, 100, 0.25f);
                const auto onset = [](const std::vector<float>& out)
                {
                    for (size_t i = 0; i < out.size(); ++i)
                        if (std::abs(out[i]) > 1.0e-3f)
                            return (int) i;
                    return -1;
                };
                render(*processor, std::vector<float>(4800, 0.0f)); // settle the model's fade-in
                const int baseline = onset(render(*processor, impulse).output);
                if (rate == 48000.0)
                    expectEquals(baseline, 100, "precondition: the impulse comes through on time");

                for (const auto& spec : ids::registry)
                {
                    if (juce::String(spec.id) == ids::quality)
                        continue; // Full/Lite only applies to an A2 model, and runs through the timer
                    for (const float value : { spec.minValue, spec.maxValue })
                    {
                        setParameter(*processor, spec.id, value);
                        render(*processor, std::vector<float>(4800, 0.0f));
                        const auto label = juce::String(spec.id) + " = " + juce::String(value) + ", " + juce::String(rate);
                        expectEquals(processor->getLatencySamples(), reported, label);
                        if (rate == 48000.0)
                        {
                            const auto out = render(*processor, impulse).output;
                            // Muted settings have no onset; the gate opening after silence ramps over 1 ms (zero latency,
                            // but it shapes an impulse), so it is covered by the reported latency only. So is Amp level at -inf, which
                            // leaves only the split's low-passed clean band (its impulse rises over several samples; N11).
                            const bool ampMuted = juce::String(spec.id) == ids::ampLevel && value <= ids::bandLevelMinusInfinity;
                            if (peak(out) > 1.0e-3f && juce::String(spec.id) != ids::gateOn && !ampMuted)
                                expectEquals(onset(out), baseline, "onset moved: " + label);
                        }
                    }
                    setParameter(*processor, spec.id, spec.defaultValue);
                }
            }
        }
    }

    void sessionTests()
    {
        const auto setAllNew = [](UmbrielProcessor& processor)
        {
            for (size_t i = 5; i < ids::registry.size(); ++i)
            {
                const auto& spec = ids::registry[i];
                setParameter(processor, spec.id, spec.defaultValue == spec.maxValue ? spec.minValue : spec.maxValue);
            }
        };
        const auto expectNewAtDefaults = [this](UmbrielProcessor& processor, const juce::String& what)
        {
            for (size_t i = 5; i < ids::registry.size(); ++i)
            {
                const auto& spec = ids::registry[i];
                if (juce::String(spec.id) == ids::mode)
                    continue; // N11b: migrated from whether the session has a capture (checked below)
                expectWithinAbsoluteError(parameterValue(processor, spec.id), spec.defaultValue, 1.0e-4f,
                                          what + ": " + spec.id);
            }
        };

        beginTest("Old sessions load with the new parameters at their defaults (schema 0 fixture, v1 session)");
        {
            juce::MemoryBlock schema0;
            stateFixtures.getChildFile("session-schema0.bin").loadFileAsData(schema0);
            expectGreaterThan((int) schema0.getSize(), 8, "fixture missing");
            auto processor = makeProcessor(48000.0, 512);
            setAllNew(*processor);
            expectNotEquals(parameterValue(*processor, ids::limiterOn), 1.0f, "precondition: non-default");
            processor->setStateInformation(schema0.getData(), (int) schema0.getSize());
            expectWithinAbsoluteError(parameterValue(*processor, ids::input), 6.0f, 1.0e-4f, "old values still load");
            expectNewAtDefaults(*processor, "schema 0");
            expectEquals(parameterValue(*processor, ids::mode), (float) ids::modeSplit,
                         "schema 0 with a capture reopens in Split (as it played)");

            // A v1 session from before N10: the current schema, holding only the first five parameters.
            juce::MemoryBlock blob;
            makeProcessor(48000.0, 512)->getStateInformation(blob);
            auto xml = juce::AudioProcessor::getXmlFromBinary(blob.getData(), (int) blob.getSize());
            expect(xml != nullptr && xml->hasAttribute("schemaVersion"), "precondition: a v1 blob");
            if (xml == nullptr)
                return;
            std::vector<juce::XmlElement*> newer;
            for (auto* child : xml->getChildIterator())
                if (child->hasTagName("PARAM") && ids::find(child->getStringAttribute("id")) != nullptr
                    && ids::find(child->getStringAttribute("id"))->versionHint >= 2)
                    newer.push_back(child);
            expectEquals((int) newer.size(), (int) ids::registry.size() - 5, "precondition: new params were saved");
            for (auto* child : newer)
                xml->removeChildElement(child, true);
            xml->setAttribute("schemaVersion", 1);
            juce::MemoryBlock v1;
            juce::AudioProcessor::copyXmlToBinary(*xml, v1);

            auto restored = makeProcessor(48000.0, 512);
            setAllNew(*restored);
            restored->setStateInformation(v1.getData(), (int) v1.getSize());
            expectNewAtDefaults(*restored, "v1 session");
            expectEquals(parameterValue(*restored, ids::mode), (float) ids::modeDi, "a session with no capture: DI");

            // And a current session round-trips the new parameters.
            auto source = makeProcessor(48000.0, 512);
            setAllNew(*source);
            juce::MemoryBlock current;
            source->getStateInformation(current);
            auto target = makeProcessor(48000.0, 512);
            target->setStateInformation(current.getData(), (int) current.getSize());
            for (size_t i = 5; i < ids::registry.size(); ++i)
                expectWithinAbsoluteError(parameterValue(*target, ids::registry[i].id),
                                          parameterValue(*source, ids::registry[i].id), 1.0e-3f, ids::registry[i].id);
        }

        // Ruled 2026-10-30: Tuner Mute is saved like Mute (hosts and CLAP's state-reproducibility checks need exact
        // recall); the editor and the standalone show it.
        beginTest("Tuner Mute restores as saved, both ways, and a restored mute silences the output");
        {
            for (const float saved : { 1.0f, 0.0f })
            {
                auto source = makeProcessor(48000.0, 512);
                setParameter(*source, ids::tunerMute, saved);
                setParameter(*source, ids::input, 6.0f);
                juce::MemoryBlock state;
                source->getStateInformation(state);
                auto target = makeProcessor(48000.0, 512);
                setParameter(*target, ids::tunerMute, 1.0f - saved);
                target->setStateInformation(state.getData(), (int) state.getSize());
                expectWithinAbsoluteError(parameterValue(*target, ids::input), 6.0f, 1.0e-4f, "precondition: the session loaded");
                expectEquals(parameterValue(*target, ids::tunerMute), saved, "Tuner Mute restores as saved");
                const auto out = render(*target, bassSignal(48000.0, 0.5)).output;
                if (saved > 0.5f)
                    expectLessThan(rms(out, 4800), 1.0e-4, "a restored Tuner Mute silences the output");
                else
                    expectGreaterThan(rms(out, 4800), 1.0e-2, "unmuted session plays");
            }
        }
    }
};

static SignalPathTests signalPathTests;
