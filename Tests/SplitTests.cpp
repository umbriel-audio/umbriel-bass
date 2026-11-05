// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

// Split amp and True DI (N11): the two-band topology in the engine (crossover, Low Glue, Align, Grunt/Attack, Drive,
// cab placement, Fizz, band levels), the DI <-> split crossfade on capture load, True DI, real-time safety, chunk
// invariance and latency. Category "Split". Drives the real processor.

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <limits>
#include <random>
#include <thread>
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

struct Render
{
    std::vector<float> output;
    int allocations = 0;
};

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

double toDb(double linear)
{
    return 20.0 * std::log10(std::max(linear, 1.0e-12));
}

bool allFinite(const std::vector<float>& samples)
{
    return std::all_of(samples.begin(), samples.end(), [](float x) { return std::isfinite(x); });
}

std::vector<float> sum(std::vector<float> a, const std::vector<float>& b)
{
    for (size_t i = 0; i < a.size() && i < b.size(); ++i)
        a[i] += b[i];
    return a;
}

// Amplitude of the frequency-f component over samples[from, to) (Hann window, single DFT bin).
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

// |DFT| of samples[from, end) at f (an impulse response that has decayed by the end).
double responseAt(const std::vector<float>& samples, double sampleRate, double f, size_t from)
{
    double re = 0.0, im = 0.0;
    for (size_t i = from; i < samples.size(); ++i)
    {
        const double phase = 2.0 * test_signals::pi * f * (double) (i - from) / sampleRate;
        re += samples[i] * std::cos(phase);
        im -= samples[i] * std::sin(phase);
    }
    return std::sqrt(re * re + im * im);
}

std::vector<double> logFrequencies(double from, double to, int count)
{
    std::vector<double> f;
    for (int i = 0; i < count; ++i)
        f.push_back(from * std::pow(to / from, (double) i / (count - 1)));
    return f;
}

float maxStep(const std::vector<float>& x, size_t from, size_t to)
{
    float m = 0.0f;
    for (size_t i = std::max<size_t>(from, 1); i < std::min(to, x.size()); ++i)
        m = std::max(m, std::abs(x[i] - x[i - 1]));
    return m;
}

// Smallest RMS of the blocks of `block` samples in samples[from, end).
double minBlockRms(const std::vector<float>& samples, size_t from, size_t block)
{
    double m = 1.0e9;
    for (size_t b = from; b + block <= samples.size(); b += block)
        m = std::min(m, rms(samples, b, b + block));
    return m;
}

// Amplitude envelope of the frequency-f component: complex demodulation averaged over one period of f (centred), which
// cancels the 2f image exactly and follows a fade of a few periods. 0 within half a period of either end.
std::vector<double> envelopeAt(const std::vector<float>& samples, double sampleRate, double f)
{
    const auto period = (size_t) std::lround(sampleRate / f);
    std::vector<double> re(samples.size() + 1, 0.0), im(samples.size() + 1, 0.0); // running sums
    for (size_t i = 0; i < samples.size(); ++i)
    {
        const double phase = 2.0 * test_signals::pi * f * (double) i / sampleRate;
        re[i + 1] = re[i] + samples[i] * std::cos(phase);
        im[i + 1] = im[i] - samples[i] * std::sin(phase);
    }
    std::vector<double> envelope(samples.size(), 0.0);
    for (size_t i = period / 2; i + period - period / 2 <= samples.size(); ++i)
    {
        const size_t a = i - period / 2, b = a + period;
        const double x = re[b] - re[a], y = im[b] - im[a];
        envelope[i] = 2.0 * std::sqrt(x * x + y * y) / (double) period;
    }
    return envelope;
}

// y = tanh(2x) / 2: unity small-signal gain, saturates more the harder it is driven.
class Tanh : public nam::DSP
{
public:
    explicit Tanh(double rate) : nam::DSP(1, 1, rate) {}

    void process(NAM_SAMPLE** input, NAM_SAMPLE** output, const int numFrames) override
    {
        for (int i = 0; i < numFrames; ++i)
            output[0][i] = 0.5f * std::tanh(2.0f * input[0][i]);
    }
};

std::unique_ptr<NamModel> tanhCapture(double rate = 48000.0)
{
    return NamModel::fromDsp(std::make_unique<Tanh>(rate), "test tanh");
}

// y = gain * x until poisoned, then NaN (or a finite runaway value) until Reset() (a capture whose state broke).
class Poisonable : public nam::DSP
{
public:
    Poisonable(double rate, float gainToUse, float badValueToUse = std::numeric_limits<float>::quiet_NaN())
        : nam::DSP(1, 1, rate), gain(gainToUse), badValue(badValueToUse)
    {
    }

    void process(NAM_SAMPLE** input, NAM_SAMPLE** output, const int numFrames) override
    {
        const bool bad = poisoned.load();
        for (int i = 0; i < numFrames; ++i)
            output[0][i] = bad ? badValue : gain * input[0][i];
    }

    void Reset(const double sampleRate, const int maxBufferSize) override
    {
        nam::DSP::Reset(sampleRate, maxBufferSize);
        poisoned.store(false);
    }

    std::atomic<bool> poisoned { false };

private:
    float gain, badValue;
};

// Isolates the bands for measurement: Low Glue off, Fizz off, limiter off. Drive, Grunt, Attack and levels stay at
// their defaults (0 dB).
void setNeutral(UmbrielProcessor& processor)
{
    setParameter(processor, ids::lowGlue, 0.0f);
    setParameter(processor, ids::fizzAuto, 0.0f);
    setParameter(processor, ids::fizzFreq, ids::fizzOffHz);
    setParameter(processor, ids::limiterOn, 0.0f);
}

const char* const splitIds[] = { ids::splitFreq, ids::splitSlope, ids::splitOverlap, ids::cleanLevel, ids::ampLevel,
                                 ids::lowGlue,   ids::drive,      ids::grunt,        ids::attack,     ids::cabPlacement,
                                 ids::fizzAuto,  ids::fizzFreq,   ids::trueDi };
} // namespace

class SplitTests : public juce::UnitTest
{
public:
    SplitTests() : juce::UnitTest("Split amp and True DI", "Split") {}

    void runTest() override
    {
        parameterTests();
        flatSumTests();
        bandTests();
        routingTests();
        trueDiTests();
        transitionTests();
        swapTests();
        safetyTests();
    }

    // Tones at host rate, amplitude per tone.
    std::vector<float> tones(double rate, std::initializer_list<std::pair<double, float>> list, double seconds)
    {
        std::vector<float> out((size_t) (rate * seconds), 0.0f);
        for (const auto& [f, a] : list)
            out = sum(out, test_signals::sine(rate, f, out.size(), a));
        return out;
    }

    // Level change of each tone (dB) between processor b and processor a, over the last second.
    std::vector<double> toneLevels(UmbrielProcessor& processor, double rate, const std::vector<float>& input,
                                   std::initializer_list<double> freqs)
    {
        const auto out = render(processor, input).output;
        std::vector<double> levels;
        for (const double f : freqs)
            levels.push_back(toDb(toneAmplitude(out, rate, f, out.size() - (size_t) rate, out.size())));
        return levels;
    }

    void parameterTests()
    {
        beginTest("Split parameters: contract IDs, version hint 3, spec ranges and defaults");
        {
            for (const auto* id : splitIds)
            {
                const auto* spec = ids::find(id);
                expect(spec != nullptr, juce::String("missing ") + id);
                if (spec != nullptr)
                    expectEquals(spec->versionHint, 3, id);
            }
            const auto* split = ids::find(ids::splitFreq);
            expect(split->minValue == 50.0f && split->maxValue == 1000.0f && split->defaultValue == 150.0f);
            expectEquals(juce::String(ids::find(ids::splitSlope)->choices), juce::String("LR2|LR4"));
            expectEquals(ids::find(ids::splitSlope)->defaultValue, 1.0f, "LR4 default");
            expectEquals(ids::find(ids::lowGlue)->defaultValue, 30.0f, "Low Glue 30 %");
            expect(ids::find(ids::drive)->minValue == -24.0f && ids::find(ids::drive)->maxValue == 24.0f);
            expect(ids::find(ids::grunt)->minValue == -6.0f && ids::find(ids::grunt)->maxValue == 9.0f);
            expectEquals(ids::find(ids::cabPlacement)->defaultValue, 0.0f, "cab on the high band");
            expectEquals(ids::bandLevelGain(ids::find(ids::cleanLevel)->minValue), 0.0f, "-inf at the bottom");
            expectWithinAbsoluteError(ids::bandLevelGain(-36.0f), std::pow(10.0f, -1.8f), 1.0e-6f, "-36 dB still finite");
            expectEquals(ids::find(ids::trueDi)->defaultValue, 0.0f);

            // The bare engine's defaults agree with the registry.
            const engine::SplitParameters bare;
            expect(bare.splitHz == 150.0f && bare.lr4 && bare.lowGluePercent == 30.0f && !bare.cabWholeRig && bare.fizzAuto);
        }
    }

    void flatSumTests()
    {
        beginTest("Bands sum flat: identity capture, LR4 and LR2, Split 60-1000 Hz, hosts 44.1/48/96 kHz (20 Hz-20 kHz)");
        {
            const auto freqs = logFrequencies(20.0, 20000.0, 48);
            double worstOverall = 0.0;
            for (const double rate : { 44100.0, 48000.0, 96000.0 })
            {
                auto reference = makeProcessor(rate, 512);
                setNeutral(*reference);
                const size_t at = (size_t) (0.2 * rate), from = at - 256;
                const auto input = test_signals::impulse((size_t) (1.2 * rate), at, 0.25f);
                const auto refOut = render(*reference, input).output;

                for (const int slope : { 1, 0 })
                {
                    for (const float splitHz : { 60.0f, 150.0f, 400.0f, 1000.0f })
                    {
                        auto processor = makeProcessor(rate, 512);
                        expectEquals(processor->loadModel(Slot::model, test_dsp::identity(48000.0)), juce::String());
                        setNeutral(*processor);
                        setParameter(*processor, ids::splitSlope, (float) slope);
                        setParameter(*processor, ids::splitFreq, splitHz);
                        const auto out = render(*processor, input).output;
                        double worst = 0.0;
                        for (const double f : freqs)
                            worst = std::max(worst, std::abs(toDb(responseAt(out, rate, f, from) / responseAt(refOut, rate, f, from))));
                        worstOverall = std::max(worstOverall, worst);
                        const auto label = juce::String(slope == 1 ? "LR4" : "LR2") + " @ " + juce::String(splitHz) + " Hz, host "
                                           + juce::String(rate);
                        expectLessThan(worst, 0.1, label);
                        // Precondition: the split is really in the path (the clean band alone is far from flat).
                        expect(processor->getEngine().getSlot(SlotId::amp).getActiveModel() != nullptr, "capture loaded, " + label);
                    }
                }
            }
            // The crossovers alone sum flat to ~0.005 dB; the amp band's 5 Hz DC block adds up to ~0.05 dB at 20 Hz (Split 60 Hz).
            logMessage("Flat sum: worst deviation " + juce::String(worstOverall, 4) + " dB (bound 0.1 dB)");
        }

        beginTest("A capture with an inner resampler (trained at 44.1 kHz) still sums flat: the clean band is delayed to match");
        {
            const double rate = 48000.0;
            const auto freqs = logFrequencies(20.0, 10000.0, 40);
            auto reference = makeProcessor(rate, 512);
            setNeutral(*reference);
            const size_t at = (size_t) (0.2 * rate), from = at - 256;
            const auto input = test_signals::impulse((size_t) (1.2 * rate), at, 0.25f);
            const auto refOut = render(*reference, input).output;
            for (const float splitHz : { 150.0f, 1000.0f })
            {
                auto processor = makeProcessor(rate, 512);
                expectEquals(processor->loadModel(Slot::model, test_dsp::identity(44100.0)), juce::String());
                setNeutral(*processor);
                setParameter(*processor, ids::splitFreq, splitHz);
                const auto out = render(*processor, input).output;
                const auto* model = processor->getEngine().getSlot(SlotId::amp).getActiveModel(); // installed by now
                expect(model != nullptr && model->getResampler() != nullptr, "precondition: the capture resamples itself");
                const double delay = model != nullptr && model->getResampler() != nullptr ? model->getResampler()->getMeasuredDelay() : 0.0;
                double worst = 0.0, worstAt = 0.0;
                for (const double f : freqs)
                {
                    const double dev = std::abs(toDb(responseAt(out, rate, f, from) / responseAt(refOut, rate, f, from)));
                    if (dev > worst)
                        worst = dev, worstAt = f;
                }
                logMessage("Inner-resampler capture (delay " + juce::String(delay, 3) + " samples), Split " + juce::String(splitHz)
                           + " Hz: worst " + juce::String(worst, 4) + " dB at " + juce::String(worstAt, 0) + " Hz");
                expectGreaterThan(delay, 1.0, "precondition: a real delay to match");
                expectLessThan(worst, 0.1, "comb at the crossover, Split " + juce::String(splitHz));
            }
        }
    }

    void bandTests()
    {
        const double rate = 48000.0;

        beginTest("Low Glue acts on the clean band only");
        {
            const auto input = tones(rate, { { 60.0, 0.5f }, { 2000.0, 0.1f } }, 3.0);
            std::vector<double> levels[2];
            for (const int percent : { 0, 100 })
            {
                auto processor = makeProcessor(rate, 512);
                expectEquals(processor->loadModel(Slot::model, test_dsp::identity(48000.0)), juce::String());
                setNeutral(*processor);
                setParameter(*processor, ids::lowGlue, (float) percent);
                levels[percent == 100] = toneLevels(*processor, rate, input, { 60.0, 2000.0 });
            }
            const double low = levels[1][0] - levels[0][0], high = levels[1][1] - levels[0][1];
            logMessage("Low Glue 100 % vs 0 %: 60 Hz " + juce::String(low, 2) + " dB, 2 kHz " + juce::String(high, 3) + " dB");
            expectGreaterThan(std::abs(low), 1.0, "Low Glue acts on the low band");
            expectLessThan(std::abs(high), 0.05, "Low Glue leaves the amp band alone");
        }

        beginTest("Grunt (250 Hz low shelf) and Attack (2.5 kHz high shelf) shape the amp band, not the clean band");
        {
            struct Case
            {
                const char* id;
                float db, splitHz;
                double toneHz, expectedDb, tolerance;
            };
            // At its corner a shelf gives half its gain. Split 50 Hz puts 250 Hz and 2.5 kHz in the amp band; Split
            // 1000 Hz puts 80 Hz in the clean band.
            const Case cases[] = { { ids::grunt, 9.0f, 50.0f, 250.0, 4.5, 0.3 },   { ids::grunt, -6.0f, 50.0f, 250.0, -3.0, 0.3 },
                                   { ids::attack, 9.0f, 50.0f, 2500.0, 4.5, 0.3 }, { ids::attack, -6.0f, 50.0f, 2500.0, -3.0, 0.3 },
                                   { ids::grunt, 9.0f, 1000.0f, 80.0, 0.0, 0.05 }, { ids::attack, 9.0f, 1000.0f, 80.0, 0.0, 0.05 } };
            for (const auto& c : cases)
            {
                const auto input = test_signals::sine(rate, c.toneHz, (size_t) (2.0 * rate), 0.1f);
                double levels[2] {};
                for (const bool on : { false, true })
                {
                    auto processor = makeProcessor(rate, 512);
                    expectEquals(processor->loadModel(Slot::model, test_dsp::identity(48000.0)), juce::String());
                    setNeutral(*processor);
                    setParameter(*processor, ids::splitFreq, c.splitHz);
                    setParameter(*processor, c.id, on ? c.db : 0.0f);
                    levels[on] = toneLevels(*processor, rate, input, { c.toneHz })[0];
                }
                const auto label = juce::String(c.id) + " " + juce::String(c.db) + " dB, " + juce::String(c.toneHz) + " Hz, Split "
                                   + juce::String(c.splitHz);
                logMessage(label + ": " + juce::String(levels[1] - levels[0], 3) + " dB");
                expectWithinAbsoluteError(levels[1] - levels[0], c.expectedDb, c.tolerance, label);
            }
        }

        beginTest("Drive: output-compensated (identity capture within 1 dB from -24 to +24 dB) and it changes the grit");
        {
            const auto input = tones(rate, { { 60.0, 0.2f }, { 400.0, 0.2f } }, 1.5);
            double reference = 0.0;
            for (const float drive : { 0.0f, -24.0f, -12.0f, 12.0f, 24.0f })
            {
                auto processor = makeProcessor(rate, 512);
                expectEquals(processor->loadModel(Slot::model, test_dsp::identity(48000.0)), juce::String());
                setNeutral(*processor);
                setParameter(*processor, ids::drive, drive);
                const auto out = render(*processor, input).output;
                const double level = toDb(rms(out, (size_t) (0.5 * rate)));
                if (drive == 0.0f)
                    reference = level;
                logMessage("Drive " + juce::String(drive) + " dB, identity capture: " + juce::String(level - reference, 3) + " dB");
                expectWithinAbsoluteError(level, reference, 1.0, "Drive " + juce::String(drive));
            }

            const auto tone = test_signals::sine(rate, 400.0, (size_t) (1.5 * rate), 0.1f);
            double previous = -1000.0;
            for (const float drive : { -12.0f, 0.0f, 12.0f })
            {
                auto processor = makeProcessor(rate, 512);
                expectEquals(processor->loadModel(Slot::model, tanhCapture()), juce::String());
                setNeutral(*processor);
                setParameter(*processor, ids::drive, drive);
                const auto out = render(*processor, tone).output;
                const size_t from = (size_t) (0.5 * rate);
                const double h3 = toDb(toneAmplitude(out, rate, 1200.0, from, out.size()) / toneAmplitude(out, rate, 400.0, from, out.size()));
                logMessage("Drive " + juce::String(drive) + " dB, tanh capture: H3 " + juce::String(h3, 1) + " dB");
                expectGreaterThan(h3, previous + 10.0, "more Drive, more grit");
                previous = h3;
            }
        }

        beginTest("Clean and Amp level: gains, and -inf silences a band");
        {
            const auto input = tones(rate, { { 40.0, 0.2f }, { 3000.0, 0.2f } }, 2.0);
            auto levelsFor = [&](float clean, float ampDb)
            {
                auto processor = makeProcessor(rate, 512);
                expectEquals(processor->loadModel(Slot::model, test_dsp::identity(48000.0)), juce::String());
                setNeutral(*processor);
                setParameter(*processor, ids::cleanLevel, clean);
                setParameter(*processor, ids::ampLevel, ampDb);
                return toneLevels(*processor, rate, input, { 40.0, 3000.0 });
            };
            const auto unity = levelsFor(0.0f, 0.0f);
            const float minusInf = ids::find(ids::cleanLevel)->minValue;
            const auto noClean = levelsFor(minusInf, 0.0f);
            const auto noAmp = levelsFor(0.0f, minusInf);
            const auto cleanTrim = levelsFor(-6.0f, 0.0f);
            const auto ampTrim = levelsFor(0.0f, 12.0f);
            logMessage("Band levels: clean -inf: 40 Hz " + juce::String(noClean[0] - unity[0], 1) + " dB; amp -inf: 3 kHz "
                       + juce::String(noAmp[1] - unity[1], 1) + " dB; clean -6 / amp +12: " + juce::String(cleanTrim[0] - unity[0], 2)
                       + " / " + juce::String(ampTrim[1] - unity[1], 2) + " dB");
            expectLessThan(noClean[0] - unity[0], -40.0, "clean -inf silences the low band (what's left is the amp band's skirt)");
            expectWithinAbsoluteError(noClean[1], unity[1], 0.05, "clean -inf leaves the amp band");
            expectLessThan(noAmp[1] - unity[1], -80.0, "amp -inf silences the high band");
            expectWithinAbsoluteError(noAmp[0], unity[0], 0.1, "amp -inf leaves the clean band");
            expectWithinAbsoluteError(cleanTrim[0] - unity[0], -6.0, 0.1, "clean -6 dB");
            expectWithinAbsoluteError(ampTrim[1] - unity[1], 12.0, 0.1, "amp +12 dB");
        }
    }

    void routingTests()
    {
        const double rate = 48000.0;

        beginTest("Cab placement: High band leaves the clean band untouched; Whole rig filters both");
        {
            const auto input = tones(rate, { { 40.0, 0.2f }, { 3000.0, 0.2f } }, 2.0);
            auto levelsFor = [&](bool withCab, int placement)
            {
                auto processor = makeProcessor(rate, 512);
                expectEquals(processor->loadModel(Slot::model, test_dsp::identity(48000.0)), juce::String());
                if (withCab) // a "cab" that is a plain -12 dB gain: linear, so it shows exactly where it sits
                    expectEquals(processor->loadModel(Slot::ir, test_dsp::gain(48000.0, 0.25f)), juce::String());
                setNeutral(*processor);
                setParameter(*processor, ids::cabPlacement, (float) placement);
                return toneLevels(*processor, rate, input, { 40.0, 3000.0 });
            };
            const auto none = levelsFor(false, 0), high = levelsFor(true, 0), whole = levelsFor(true, 1);
            const double cabDb = toDb(0.25);
            logMessage("Cab High band: 40 Hz " + juce::String(high[0] - none[0], 3) + " dB, 3 kHz " + juce::String(high[1] - none[1], 2)
                       + " dB; Whole rig: " + juce::String(whole[0] - none[0], 2) + " / " + juce::String(whole[1] - none[1], 2) + " dB");
            expectWithinAbsoluteError(high[0] - none[0], 0.0, 0.1, "High band: the clean lows bypass the cab");
            expectWithinAbsoluteError(high[1] - none[1], cabDb, 0.1, "High band: the amp band goes through the cab");
            expectWithinAbsoluteError(whole[0] - none[0], cabDb, 0.1, "Whole rig: the lows go through the cab");
            expectWithinAbsoluteError(whole[1] - none[1], cabDb, 0.1, "Whole rig: the highs go through the cab");
        }

        beginTest("Cab on the High band that resamples itself (a 44.1 kHz cab model): the clean band follows its delay, the bands sum flat");
        {
            // Reference: the DI path through the same cab (no capture). With the split the cab delays the amp band, so
            // the clean band's cab bypass must be delayed by the cab's own delay too, or the bands comb at the split.
            const auto freqs = logFrequencies(20.0, 10000.0, 40);
            const size_t at = (size_t) (0.2 * rate), from = at - 256;
            const auto input = test_signals::impulse((size_t) (1.2 * rate), at, 0.25f);
            auto reference = makeProcessor(rate, 512);
            expectEquals(reference->loadModel(Slot::ir, test_dsp::identity(44100.0)), juce::String());
            setNeutral(*reference);
            const auto refOut = render(*reference, input).output;
            for (const float splitHz : { 150.0f, 1000.0f })
            {
                auto processor = makeProcessor(rate, 512);
                expectEquals(processor->loadModel(Slot::model, test_dsp::identity(48000.0)), juce::String());
                expectEquals(processor->loadModel(Slot::ir, test_dsp::identity(44100.0)), juce::String());
                setNeutral(*processor);
                setParameter(*processor, ids::splitFreq, splitHz);
                const auto out = render(*processor, input).output;
                const auto* cabModel = processor->getEngine().getSlot(SlotId::cab).getActiveModel();
                const double delay = cabModel != nullptr && cabModel->getResampler() != nullptr ? cabModel->getResampler()->getMeasuredDelay() : 0.0;
                double worst = 0.0, worstAt = 0.0;
                for (const double f : freqs)
                {
                    const double dev = std::abs(toDb(responseAt(out, rate, f, from) / responseAt(refOut, rate, f, from)));
                    if (dev > worst)
                        worst = dev, worstAt = f;
                }
                logMessage("High-band cab with an inner resampler (delay " + juce::String(delay, 3) + " samples), Split "
                           + juce::String(splitHz) + " Hz: worst " + juce::String(worst, 4) + " dB at " + juce::String(worstAt, 0) + " Hz");
                expectGreaterThan(delay, 1.0, "precondition: the cab resamples itself");
                expect(processor->getEngine().getSlot(SlotId::amp).getActiveModel() != nullptr, "precondition: capture loaded");
                expectLessThan(worst, 0.1, "comb at the crossover with a delaying cab, Split " + juce::String(splitHz));
            }
        }

        beginTest("Fizz: Auto = 5.5 kHz LPF with no cab in the path, off with one; manual cutoff; 20 kHz = off");
        {
            const auto measure = [&](double toneHz, bool withCab, bool cabEnabled, bool fizzAuto, float fizzHz)
            {
                auto processor = makeProcessor(rate, 512);
                expectEquals(processor->loadModel(Slot::model, test_dsp::identity(48000.0)), juce::String());
                if (withCab)
                    expectEquals(processor->loadModel(Slot::ir, test_dsp::identity(48000.0)), juce::String());
                setNeutral(*processor);
                setParameter(*processor, ids::irEnabled, cabEnabled ? 1.0f : 0.0f);
                setParameter(*processor, ids::fizzAuto, fizzAuto ? 1.0f : 0.0f);
                setParameter(*processor, ids::fizzFreq, fizzHz);
                const auto input = test_signals::sine(rate, toneHz, (size_t) (1.5 * rate), 0.1f);
                return toneLevels(*processor, rate, input, { toneHz })[0];
            };
            const double off = measure(5500.0, false, true, false, ids::fizzOffHz);
            const double autoNoCab = measure(5500.0, false, true, true, ids::fizzOffHz) - off;
            const double autoCab = measure(5500.0, true, true, true, ids::fizzOffHz) - off;
            const double autoCabDisabled = measure(5500.0, true, false, true, ids::fizzOffHz) - off;
            const double manual = measure(2000.0, false, true, false, 2000.0) - measure(2000.0, false, true, false, ids::fizzOffHz);
            logMessage("Fizz at its corner: Auto, no cab " + juce::String(autoNoCab, 2) + " dB; Auto, cab " + juce::String(autoCab, 3)
                       + " dB; Auto, cab bypassed " + juce::String(autoCabDisabled, 2) + " dB; manual 2 kHz " + juce::String(manual, 2) + " dB");
            expectWithinAbsoluteError(autoNoCab, -3.01, 0.2, "Fizz Auto engages at 5.5 kHz with no cab");
            expectWithinAbsoluteError(autoCab, 0.0, 0.05, "Fizz Auto is off with a cab in the path");
            expectWithinAbsoluteError(autoCabDisabled, -3.01, 0.2, "a bypassed cab isn't in the path");
            expectWithinAbsoluteError(manual, -3.01, 0.2, "manual Fizz at 2 kHz");
        }
    }

    void trueDiTests()
    {
        const double rate = 48000.0;
        const auto colour = [this](UmbrielProcessor& processor)
        {
            expectEquals(processor.loadModel(Slot::model, tanhCapture()), juce::String());
            expectEquals(processor.loadModel(Slot::ir, test_dsp::gain(48000.0, 0.25f)), juce::String());
            setParameter(processor, ids::drive, 24.0f);
            setParameter(processor, ids::grunt, 9.0f);
            setParameter(processor, ids::compOn, 1.0f);
            setParameter(processor, ids::compAmount, 20.0f);
            setParameter(processor, ids::compStyle, 1.0f);
            setParameter(processor, ids::eqBass, 15.0f);
            setParameter(processor, ids::eqHighMid, 10.0f);
            setParameter(processor, ids::eqTreble, -15.0f);
            setParameter(processor, ids::gateOn, 1.0f);
            setParameter(processor, ids::gateThreshold, -30.0f);
            setParameter(processor, ids::cabPlacement, 1.0f);
        };

        beginTest("True DI = trim, Sub HPF, DC block and limiter only, with Comp, split, capture, cab, gate and EQ strongly colouring");
        {
            std::vector<float> input = test_signals::logSweep(rate, 30.0, 8000.0, (size_t) (2.0 * rate), 0.4f);
            for (size_t i = 0; i < input.size(); ++i) // a quiet stretch, so the gate (if it were in) would act
                if (i > (size_t) (1.5 * rate))
                    input[i] *= 0.01f;
            auto reference = makeProcessor(rate, 512);
            setParameter(*reference, ids::input, 6.0f);
            setParameter(*reference, ids::eqOn, 0.0f);
            // N11b: the DI path now carries the crossover allpass (phase only), so the reference bypasses the split path
            // altogether: the full-range seam with an empty slot is trim, Sub HPF, DC block and limiter alone (the raw
            // dry path, independent of True DI). True DI picking up the allpass (or any other stage) fails this.
            reference->setCaptureFullRangeForTesting(true);
            const auto expected = render(*reference, input).output;

            for (const bool safeDiToo : { false, true })
            {
                auto coloured = makeProcessor(rate, 512);
                colour(*coloured);
                setParameter(*coloured, ids::input, 6.0f);
                const auto processed = render(*coloured, input).output;

                auto trueDi = makeProcessor(rate, 512);
                colour(*trueDi);
                setParameter(*trueDi, ids::input, 6.0f);
                setParameter(*trueDi, ids::trueDi, 1.0f);
                setParameter(*trueDi, ids::safeDi, safeDiToo ? 1.0f : 0.0f);
                const auto out = render(*trueDi, input).output;

                const size_t from = (size_t) (0.05 * rate); // after the 20 ms fade in from the prepared state
                float worst = 0.0f, colouring = 0.0f;
                for (size_t i = from; i < out.size(); ++i)
                {
                    worst = std::max(worst, std::abs(out[i] - expected[i]));
                    colouring = std::max(colouring, std::abs(processed[i] - expected[i]));
                }
                const auto label = juce::String(safeDiToo ? "True DI + Safe DI" : "True DI");
                logMessage(label + ": max difference from the input path " + juce::String(worst, 9) + " (colouring without it: "
                           + juce::String(colouring, 3) + ")");
                expectGreaterThan(colouring, 0.1f, "precondition: the chain colours strongly, " + label);
                expectLessThan(worst, 1.0e-6f, label);
            }
        }

        beginTest("True DI toggles crossfade without a click or a silent block");
        {
            auto processor = makeProcessor(rate, 256);
            colour(*processor);
            setParameter(*processor, ids::gateOn, 0.0f);
            const auto input = test_signals::sine(rate, 100.0, (size_t) (1.5 * rate), 0.25f);
            const size_t on = 94 * 256, off = 188 * 256; // block starts
            const auto out = renderWith(*processor, input, { 256 }, [&](int k) {
                const size_t at = (size_t) k * 256;
                if (at == on || at == off)
                    setParameter(*processor, ids::trueDi, at == on ? 1.0f : 0.0f);
            }).output;
            const float steady = std::max(maxStep(out, on - 9600, on), maxStep(out, off - 9600, off));
            const float during = std::max(maxStep(out, on, on + 2400), maxStep(out, off, off + 2400));
            float quietest = 1.0f;
            for (size_t b = (size_t) (0.1 * rate); b + 256 <= out.size(); b += 256)
                quietest = std::min(quietest, (float) rms(out, b, b + 256));
            const double coloured = toneAmplitude(out, rate, 100.0, on - 9600, on);
            const double dry = toneAmplitude(out, rate, 100.0, off - 9600, off);
            logMessage("True DI toggle: max step " + juce::String(during, 5) + " (steady " + juce::String(steady, 5)
                       + "), quietest block RMS " + juce::String(quietest, 4));
            expectGreaterThan(std::abs(toDb(dry / coloured)), 3.0, "precondition: True DI changed the sound");
            expectLessThan(during, 1.25f * steady, "click on the True DI toggle");
            expectGreaterThan(quietest, 0.01f, "silent block");
        }

        beginTest("True DI lines up with the reported latency when the capture or the cab resamples itself (44.1 kHz models)");
        {
            struct Case
            {
                double captureRate, cabRate; // cabRate 0: no cab
            };
            for (const double hostRate : { 48000.0, 44100.0 })
            {
                const int empty = makeProcessor(hostRate, 256)->getLatencySamples();
                for (const auto& c : { Case { 44100.0, 0.0 }, Case { 44100.0, 44100.0 }, Case { 48000.0, 44100.0 } })
                {
                    auto processor = makeProcessor(hostRate, 256);
                    expectEquals(processor->loadModel(Slot::model, test_dsp::identity(c.captureRate)), juce::String());
                    if (c.cabRate > 0.0)
                        expectEquals(processor->loadModel(Slot::ir, test_dsp::identity(c.cabRate)), juce::String());
                    setNeutral(*processor);
                    const int reported = processor->getLatencySamples();
                    const auto label = juce::String(hostRate) + " Hz host, capture " + juce::String(c.captureRate) + ", cab "
                                       + (c.cabRate > 0.0 ? juce::String(c.cabRate) : juce::String("none"));
                    expectGreaterThan(reported, empty + 1, "precondition: a slot delay to match, " + label);
                    for (const bool on : { true, false })
                    {
                        setParameter(*processor, ids::trueDi, on ? 1.0f : 0.0f);
                        render(*processor, std::vector<float>((size_t) (0.1 * hostRate), 0.0f), { 256 }); // past the fades
                        const auto probe = test_signals::bandLimitedNoise(hostRate, 16000.0, (size_t) (0.5 * hostRate));
                        const auto out = render(*processor, probe, { 256 }).output;
                        const auto estimate = test_signals::estimateDelay(probe, out, 2048);
                        const auto which = (on ? "True DI on, " : "True DI off, ") + label;
                        logMessage(which + ": reported " + juce::String(reported) + ", measured " + juce::String(estimate.delay, 2));
                        expectGreaterThan(estimate.correlation, 0.8, "precondition: correlation, " + which);
                        expectWithinAbsoluteError(estimate.delay, (double) reported, 1.0, which);
                    }
                }
            }
        }

        beginTest("True DI fully on: loading, clearing and toggling a 44.1 kHz cab or capture never steps the dry path");
        {
            // The dry path follows the slots' installed delay (about 33 samples for a 44.1 kHz model at 48 kHz): a jump in
            // it is a click on a low tone. Events at block starts, 40 blocks (213 ms) apart, past each 30 ms fade.
            enum class Event { loadCab, clearCab, cabOff, cabOn, loadCapture, clearCapture, loadBoth, clearBoth };
            struct Scenario
            {
                const char* name;
                std::vector<Event> events;
            };
            const std::vector<Scenario> scenarios {
                { "cab: load, off, on, clear, off, load while off, on, clear",
                  { Event::loadCab, Event::cabOff, Event::cabOn, Event::clearCab, Event::cabOff, Event::loadCab, Event::cabOn,
                    Event::clearCab } },
                { "capture: load, clear", { Event::loadCapture, Event::clearCapture } },
                { "capture and cab in the same block: load, clear", { Event::loadBoth, Event::clearBoth } },
            };
            const int firstEvent = 60, spacing = 40;
            const float expectedRms = 0.25f / std::sqrt(2.0f);
            for (const auto& scenario : scenarios)
            {
                auto processor = makeProcessor(rate, 256);
                setParameter(*processor, ids::trueDi, 1.0f);
                const int empty = processor->getLatencySamples();
                const int blocks = firstEvent + spacing * (int) scenario.events.size();
                const auto input = test_signals::sine(rate, 100.0, (size_t) blocks * 256, 0.25f);
                int latencyChanges = 0;
                const auto out = renderWith(*processor, input, { 256 }, [&](int k) {
                    if (k < firstEvent || (k - firstEvent) % spacing != 0)
                        return;
                    const int before = processor->getLatencySamples();
                    switch (scenario.events[(size_t) ((k - firstEvent) / spacing)])
                    {
                        case Event::loadCab: processor->loadModel(Slot::ir, test_dsp::identity(44100.0)); break;
                        case Event::clearCab: processor->clear(Slot::ir); break;
                        case Event::cabOff: setParameter(*processor, ids::irEnabled, 0.0f); break;
                        case Event::cabOn: setParameter(*processor, ids::irEnabled, 1.0f); break;
                        case Event::loadCapture: processor->loadModel(Slot::model, test_dsp::identity(44100.0)); break;
                        case Event::clearCapture: processor->clear(Slot::model); break;
                        case Event::loadBoth:
                            processor->loadModel(Slot::model, test_dsp::identity(44100.0));
                            processor->loadModel(Slot::ir, test_dsp::identity(44100.0));
                            break;
                        case Event::clearBoth:
                            processor->clear(Slot::model);
                            processor->clear(Slot::ir);
                            break;
                    }
                    if (processor->getLatencySamples() != before)
                        ++latencyChanges;
                });
                const size_t from = (size_t) firstEvent * 256;
                const float steady = maxStep(out.output, from - 30 * 256, from);
                const float during = maxStep(out.output, from, out.output.size());
                const double quietest = minBlockRms(out.output, (size_t) (0.1 * rate), 256);
                const auto label = juce::String(scenario.name);
                logMessage("True DI, 44.1 kHz " + label + ": max step " + juce::String(during, 6) + " (steady " + juce::String(steady, 6)
                           + ", ratio " + juce::String(during / steady, 4) + "), quietest block RMS " + juce::String(quietest, 4));
                expectEquals(out.allocations, 0, label);
                expectGreaterThan(latencyChanges, 1, "precondition: the loads and clears moved the reported latency, " + label);
                expectEquals(processor->getLatencySamples(), empty, "precondition: back to the empty latency, " + label);
                expectLessThan(during, 1.05f * steady, "the dry path stepped (a click), " + label);
                expectGreaterThan(quietest, 0.8 * expectedRms, "silent block, " + label);
            }
        }

        beginTest("True DI lines up with the reported latency with a 44.1 kHz cab loaded but bypassed");
        {
            for (const double hostRate : { 48000.0, 44100.0 })
            {
                const int empty = makeProcessor(hostRate, 256)->getLatencySamples();
                auto processor = makeProcessor(hostRate, 256);
                expectEquals(processor->loadModel(Slot::ir, test_dsp::identity(44100.0)), juce::String());
                setNeutral(*processor);
                setParameter(*processor, ids::irEnabled, 0.0f);
                const int reported = processor->getLatencySamples();
                const auto label = juce::String(hostRate) + " Hz host";
                expectGreaterThan(reported, empty + 1, "precondition: the bypassed cab still counts in the reported latency, " + label);
                for (const bool on : { true, false })
                {
                    setParameter(*processor, ids::trueDi, on ? 1.0f : 0.0f);
                    render(*processor, std::vector<float>((size_t) (0.1 * hostRate), 0.0f), { 256 }); // past the fades
                    const auto probe = test_signals::bandLimitedNoise(hostRate, 16000.0, (size_t) (0.5 * hostRate));
                    const auto out = render(*processor, probe, { 256 }).output;
                    const auto estimate = test_signals::estimateDelay(probe, out, 2048);
                    const auto which = (on ? "True DI on, " : "True DI off (processed path), ") + label;
                    logMessage(which + ", cab bypassed: reported " + juce::String(reported) + ", measured "
                               + juce::String(estimate.delay, 2) + (on ? "" : " (not asserted: predates N11)"));
                    expectGreaterThan(estimate.correlation, 0.8, "precondition: correlation, " + which);
                    if (on)
                        expectWithinAbsoluteError(estimate.delay, (double) reported, 1.0, which);
                }
            }
        }
    }

    void transitionTests()
    {
        const double rate = 48000.0;

        beginTest("Loading and clearing a capture crossfades DI <-> split: no click, never a silent block");
        {
            auto processor = makeProcessor(rate, 256);
            const auto input = tones(rate, { { 60.0, 0.2f }, { 500.0, 0.1f } }, 1.0);
            const size_t load = 56 * 256, clear = 112 * 256; // block starts
            const auto out = renderWith(*processor, input, { 256 }, [&](int k) {
                const size_t at = (size_t) k * 256;
                if (at == load)
                    expectEquals(processor->loadModel(Slot::model, test_dsp::gain(48000.0, 0.5f)), juce::String());
                if (at == clear)
                    processor->clear(Slot::model);
            }).output;
            const float steady = std::max(maxStep(out, load - 4800, load), maxStep(out, clear - 4800, clear));
            const float during = std::max(maxStep(out, load, load + 2400), maxStep(out, clear, clear + 2400));
            float quietest = 1.0f;
            for (size_t b = (size_t) (0.1 * rate); b + 256 <= out.size(); b += 256)
                quietest = std::min(quietest, (float) rms(out, b, b + 256));
            const double before = toneAmplitude(out, rate, 500.0, load - 4800, load);
            const double split = toneAmplitude(out, rate, 500.0, clear - 4800, clear);
            logMessage("Capture load/clear: max step " + juce::String(during, 5) + " (steady " + juce::String(steady, 5)
                       + "), quietest block RMS " + juce::String(quietest, 4) + ", 500 Hz with the capture "
                       + juce::String(toDb(split / before), 2) + " dB");
            expectWithinAbsoluteError(toDb(split / before), toDb(0.5), 0.3, "precondition: the capture (-6 dB) is heard on the amp band");
            expectLessThan(during, 1.25f * steady, "click on load/clear");
            expectGreaterThan(quietest, 0.02f, "silent block");
        }

        beginTest("DI <-> split crossfade at the Split frequency: no dip beyond 3 dB (the DI is phase-matched to the LR sum)");
        {
            // The LR4 sum is an allpass equal to -1 at Split. Before N11b the raw DI was faded against it, so a tone at
            // Split cancelled halfway through the 20 ms fade (-35 dB). The DI now runs through the same allpass, so the
            // fade is between two equal signals: the bound is 3 dB, anywhere, and nothing below -1 dB outside the fade.
            const double splitHz = 150.0;
            auto processor = makeProcessor(rate, 256);
            setNeutral(*processor);
            const auto input = test_signals::sine(rate, splitHz, (size_t) (1.0 * rate), 0.25f);
            const size_t load = 60 * 256, clear = 130 * 256; // block starts
            const auto out = renderWith(*processor, input, { 256 }, [&](int k) {
                const size_t at = (size_t) k * 256;
                if (at == load)
                    expectEquals(processor->loadModel(Slot::model, test_dsp::identity(48000.0)), juce::String());
                if (at == clear)
                    processor->clear(Slot::model);
            }).output;
            const auto envelope = envelopeAt(out, rate, splitHz);
            double steady = 0.0;
            for (size_t i = load - 4800; i < load; ++i)
                steady += envelope[i] / 4800.0;
            const auto fadeSamples = (size_t) std::lround(engine::Engine::safeDiFadeSeconds * rate);
            for (const size_t start : { load, clear })
            {
                const auto label = juce::String(start == load ? "capture load" : "capture clear");
                double deepest = 1.0e9;
                size_t below6 = 0, below3 = 0, outside = 0;
                for (size_t i = start - 2400; i < start + 4800; ++i)
                {
                    const double level = envelope[i] / steady;
                    deepest = std::min(deepest, level);
                    below6 += level < 0.5 ? 1 : 0;
                    below3 += level < std::sqrt(0.5) ? 1 : 0;
                    // A dip below -1 dB outside the fade (plus the half-period analysis window) would be a longer one.
                    const bool inFade = i + 160 >= start && i < start + fadeSamples + 160;
                    outside += !inFade && level < std::pow(10.0, -1.0 / 20.0) ? 1 : 0;
                }
                const double settled = toDb(envelope[start + 4800] / steady);
                logMessage("DI <-> split at Split (" + juce::String(splitHz, 0) + " Hz), " + label + ": deepest " + juce::String(toDb(deepest), 1)
                           + " dB, below -6 dB for " + juce::String(1000.0 * (double) below6 / rate, 2) + " ms, below -3 dB for "
                           + juce::String(1000.0 * (double) below3 / rate, 2) + " ms; settled " + juce::String(settled, 3) + " dB");
                expectGreaterThan(toDb(deepest), -3.0, "dip at Split, " + label);
                expectEquals((int) below3, 0, "below -3 dB, " + label);
                expectEquals((int) outside, 0, "dip outside the 20 ms fade, " + label);
                expectWithinAbsoluteError(settled, 0.0, 0.1, "level after the fade, " + label);
            }
        }

        beginTest("Split, Overlap, slope, levels and Drive move smoothly: no zipper or click on a sweep");
        {
            auto processor = makeProcessor(rate, 128);
            expectEquals(processor->loadModel(Slot::model, test_dsp::identity(48000.0)), juce::String());
            setNeutral(*processor);
            const auto input = test_signals::sine(rate, 200.0, (size_t) (2.5 * rate), 0.25f);
            const int blocks = (int) (input.size() / 128);
            const int sweepFrom = blocks / 5;
            const auto out = renderWith(*processor, input, { 128 }, [&](int k) {
                if (k < sweepFrom)
                    return;
                const double t = (double) (k - sweepFrom) / (blocks - sweepFrom); // 0..1 over 2 s
                setParameter(*processor, ids::splitFreq, (float) (50.0 * std::pow(20.0, t)));
                setParameter(*processor, ids::splitOverlap, (float) (2.0 * t - 1.0));
                setParameter(*processor, ids::drive, (float) (48.0 * t - 24.0));
                setParameter(*processor, ids::cleanLevel, (float) (-12.0 * std::sin(test_signals::pi * t)));
                setParameter(*processor, ids::ampLevel, (float) (6.0 * std::sin(2.0 * test_signals::pi * t)));
                setParameter(*processor, ids::splitSlope, ((k - sweepFrom) / 100) % 2 == 0 ? 1.0f : 0.0f);
            }).output;
            const size_t start = (size_t) sweepFrom * 128;
            const float steady = maxStep(out, start - 4800, start);
            const float sweeping = maxStep(out, start, out.size());
            logMessage("Sweep: max step " + juce::String(sweeping, 5) + " (steady " + juce::String(steady, 5) + ")");
            expect(allFinite(out));
            // The +6 dB amp level bump raises the slope of the band it carries; 2x the steady step bounds that and
            // still catches any discontinuity (a click is a step of the order of the signal amplitude).
            expectLessThan(sweeping, 2.0f * steady, "zipper or click while sweeping");
        }

        // N11b: the DI path is phase-matched to the crossover (its allpass at Split, so mode changes and capture loads
        // don't cancel at Split). Split and Slope therefore set the DI's phase, never its magnitude; every other split
        // setting must leave it bit-identical.
        beginTest("No capture: the split is inaudible, whatever its settings (the DI path is unchanged)");
        {
            std::vector<float> input = test_signals::logSweep(rate, 30.0, 12000.0, (size_t) (1.5 * rate), 0.4f);
            auto defaults = makeProcessor(rate, 512);
            const auto expected = render(*defaults, input).output;
            auto moved = makeProcessor(rate, 512);
            for (const auto* id : splitIds)
            {
                const auto name = juce::String(id);
                if (name == ids::trueDi || name == ids::splitFreq || name == ids::splitSlope)
                    continue;
                const auto* spec = ids::find(id);
                setParameter(*moved, id, spec->defaultValue == spec->maxValue ? spec->minValue : spec->maxValue);
            }
            const auto out = render(*moved, input).output;
            float worst = 0.0f;
            for (size_t i = 0; i < out.size(); ++i)
                worst = std::max(worst, std::abs(out[i] - expected[i]));
            expectEquals(worst, 0.0f, "the split leaked into the DI path");
            expectGreaterThan(rms(out), 0.05, "precondition: signal");
        }

        beginTest("No capture: Split and Slope set only the DI's phase (the crossover allpass); its magnitude stays flat");
        {
            double worst = 0.0;
            for (const float split : { 50.0f, 150.0f, 1000.0f })
                for (const float slope : { 0.0f, 1.0f })
                {
                    auto processor = makeProcessor(rate, 512);
                    setParameter(*processor, ids::limiterOn, 0.0f);
                    setParameter(*processor, ids::splitFreq, split);
                    setParameter(*processor, ids::splitSlope, slope);
                    for (const double f : { 40.0, 100.0, 150.0, 400.0, 1000.0, 4000.0, 12000.0 })
                    {
                        const auto tone = test_signals::sine(rate, f, (size_t) (0.5 * rate), 0.25f);
                        auto reference = makeProcessor(rate, 512); // the chain's own response (Sub HPF, DC block)
                        setParameter(*reference, ids::limiterOn, 0.0f);
                        setParameter(*reference, ids::splitFreq, 150.0f);
                        const auto from = (size_t) (0.25 * rate);
                        const auto a = toneAmplitude(render(*processor, tone).output, rate, f, from, tone.size());
                        const auto b = toneAmplitude(render(*reference, tone).output, rate, f, from, tone.size());
                        worst = std::max(worst, std::abs(toDb(a / b)));
                    }
                }
            logMessage("DI magnitude across Split 50/150/1000 Hz, LR2/LR4: worst " + juce::String(worst, 4) + " dB");
            expectLessThan(worst, 0.1, "the DI's magnitude doesn't depend on Split or Slope");
        }
    }

    // The shipped split path's versions of the slot-swap invariants (EngineTests runs them on the full-range seam).
    void swapTests()
    {
        beginTest("Split path: capture swaps crossfade with no click and no silent block, no allocation (48 and 96 kHz)");
        {
            for (const double hostRate : { 48000.0, 96000.0 })
            {
                const auto label = juce::String(hostRate) + " Hz";
                auto processor = makeProcessor(hostRate, 512);
                expectEquals(processor->loadModel(Slot::model, test_dsp::gain(48000.0, 1.0f)), juce::String());
                render(*processor, std::vector<float>((size_t) (0.1 * hostRate), 0.0f));
                const int swapsBefore = processor->getEngine().getSlot(SlotId::amp).getSwapCount();

                // A 1 kHz tone sits in the amp band only (default split, Low Glue, Fizz Auto and limiter), so a dropped
                // or silenced capture block shows; the capture's gain jumps 1.0 <-> 0.25 every ~100 ms.
                constexpr float amplitude = 0.25f;
                constexpr int block = 512;
                const int blocksPerSwap = (int) std::ceil(0.1 * hostRate / block);
                const auto input = test_signals::sine(hostRate, 1000.0, (size_t) (1.2 * hostRate), amplitude);
                std::vector<size_t> swapStarts;
                int loads = 0;
                const auto result = renderWith(*processor, input, { block }, [&](int k) {
                    if (k % blocksPerSwap == blocksPerSwap / 2)
                    {
                        processor->loadModel(Slot::model, test_dsp::gain(48000.0, ++loads % 2 == 1 ? 0.25f : 1.0f));
                        swapStarts.push_back((size_t) k * block);
                    }
                });
                const auto& out = result.output;
                expectEquals(processor->getEngine().getSlot(SlotId::amp).getSwapCount() - swapsBefore, loads, "every swap taken, " + label);
                expectGreaterThan(loads, 9, "precondition: swaps happened, " + label);

                // At gain 1 the tone's largest step is A x 2 pi f / rate; a 30 ms raised-cosine gain fade adds less
                // than 1 % to it. An instant switch adds up to 0.75 A.
                const float steady = maxStep(out, swapStarts.front() - (size_t) (0.04 * hostRate), swapStarts.front());
                float during = 0.0f;
                for (const size_t start : swapStarts)
                    during = std::max(during, maxStep(out, start, start + (size_t) (0.05 * hostRate)));
                const double quietest = minBlockRms(out, (size_t) (0.05 * hostRate), 256);
                logMessage("Split swaps " + label + ": max step " + juce::String(during, 5) + " (steady at gain 1: " + juce::String(steady, 5)
                           + "), quietest 256-sample block RMS " + juce::String(quietest, 4) + " (gain 0.25 tone: "
                           + juce::String(0.25 * amplitude / std::sqrt(2.0), 4) + ")");
                expectGreaterThan(steady, 0.5f * amplitude * (float) (2.0 * test_signals::pi * 1000.0 / hostRate), "precondition: the tone plays, " + label);
                expectLessThan(during, 1.05f * steady, "click on a capture swap in the split, " + label);
                expectGreaterThan(quietest, 0.8 * 0.25 * amplitude / std::sqrt(2.0), "silent block during a swap in the split, " + label);
                expectEquals(result.allocations, 0, "audio-thread allocations during swaps, " + label);
                expect(allFinite(out), label);
            }
        }

        beginTest("Split path: swaps from another thread never silence the output");
        {
            auto processor = makeProcessor(48000.0, 64);
            expectEquals(processor->loadModel(Slot::model, test_dsp::gain(48000.0, 1.0f)), juce::String());
            render(*processor, std::vector<float>(4800, 0.0f), { 64 });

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
            // A 1 kHz tone: the amp band only, so a silenced capture block can't hide behind the clean band.
            const auto input = test_signals::sine(48000.0, 1000.0, 4800, 0.5f);
            double quietest = 1.0e9;
            int allocations = 0;
            bool finite = true;
            const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(20);
            // Until enough swaps raced AND were taken (a sanitized build renders slower, so it needs longer for the latter).
            while ((loads.load() < 300 || processor->getEngine().getSlot(SlotId::amp).getSwapCount() <= 100)
                   && std::chrono::steady_clock::now() < deadline)
            {
                const auto part = render(*processor, input, { 64 });
                quietest = std::min(quietest, minBlockRms(part.output, 0, 64));
                allocations += part.allocations;
                finite = finite && allFinite(part.output);
            }
            stop = true;
            loader.join();

            logMessage("Split path, racing swaps: " + juce::String(loads.load()) + " loads, quietest 64-sample block RMS " + juce::String(quietest, 4));
            expectGreaterOrEqual(loads.load(), 300, "precondition: swaps raced the audio thread");
            expectGreaterThan(processor->getEngine().getSlot(SlotId::amp).getSwapCount(), 100, "precondition: swaps taken");
            // 64 samples of a 1 kHz tone at gain >= 0.5 (amplitude 0.25, RMS 0.18) can't be this quiet unless silenced.
            expectGreaterThan(quietest, 0.05, "a block was silenced");
            expectEquals(allocations, 0, "audio-thread allocations");
            expect(finite);
        }

        beginTest("Capture swap 48 -> 44.1 -> 48 kHz capture in the split: the clean band's delay follows the 30 ms fade (no comb)");
        {
            // The two captures have different inner delays (0 and ~33 samples). Through the fade the output must be the
            // slot's raised-cosine mix of the two settled rigs, (1 - w) A + w B, which needs the clean band to fade
            // between the two delays with the same weights. A clean band at either delay alone combs at the crossover.
            const double rate = 48000.0;
            constexpr int block = 256;
            const auto input = test_signals::bandLimitedNoise(rate, 10000.0, (size_t) (1.0 * rate));
            const auto rigWith = [&](double captureRate)
            {
                auto processor = makeProcessor(rate, block);
                expectEquals(processor->loadModel(Slot::model, test_dsp::identity(captureRate)), juce::String());
                setNeutral(*processor);
                setParameter(*processor, ids::splitFreq, 400.0f);
                return processor;
            };
            auto settledA = rigWith(48000.0);
            auto settledB = rigWith(44100.0);
            const auto a = render(*settledA, input, { block }).output;
            const auto b = render(*settledB, input, { block }).output;

            // Multiples of 5 blocks (1280 samples) start the 44.1 kHz capture's resampler on the same phase as B's.
            const int toB = 80, toA = 140;
            auto swapping = rigWith(48000.0);
            double delayB = 0.0;
            const auto out = renderWith(*swapping, input, { block }, [&](int k) {
                if (k == toB)
                    swapping->loadModel(Slot::model, test_dsp::identity(44100.0));
                if (k == toB + 20)
                {
                    const auto* model = swapping->getEngine().getSlot(SlotId::amp).getActiveModel();
                    delayB = model != nullptr && model->getResampler() != nullptr ? model->getResampler()->getMeasuredDelay() : 0.0;
                }
                if (k == toA)
                    swapping->loadModel(Slot::model, test_dsp::identity(48000.0));
            }).output;

            const int fadeLength = (int) std::lround(engine::ModelSlot::fadeSeconds * rate);
            const double level = rms(a, (size_t) (0.2 * rate));
            for (const int swapBlock : { toB, toA })
            {
                const auto start = (size_t) swapBlock * block;
                const auto& from = swapBlock == toB ? a : b;
                const auto& to = swapBlock == toB ? b : a;
                double worst = 0.0, errorEnergy = 0.0, rigDifference = 0.0;
                for (size_t i = start - 512; i < start + (size_t) fadeLength + 512; ++i)
                {
                    const double w = i < start ? 0.0 : umbriel::dsp::MatchedDelay::weight((int) (i - start), fadeLength);
                    const double expected = (1.0 - w) * from[i] + w * to[i];
                    const double error = out[i] - expected;
                    worst = std::max(worst, std::abs(error));
                    errorEnergy += error * error;
                    rigDifference += (double) (a[i] - b[i]) * (a[i] - b[i]);
                }
                const auto n = (double) (fadeLength + 1024);
                const auto label = juce::String(swapBlock == toB ? "48 -> 44.1 kHz" : "44.1 -> 48 kHz");
                const double errorDb = toDb(std::sqrt(errorEnergy / n) / level), worstDb = toDb(worst / level);
                logMessage("Capture swap " + label + " (delays 0 / " + juce::String(delayB, 3) + " samples): error vs the ideal fade "
                           + juce::String(errorDb, 1) + " dB RMS, worst sample " + juce::String(worstDb, 1) + " dB (re the output RMS); the two rigs differ by "
                           + juce::String(toDb(std::sqrt(rigDifference / n) / level), 1) + " dB");
                expectGreaterThan(delayB, 1.0, "precondition: the 44.1 kHz capture delays the amp band");
                expectGreaterThan(toDb(std::sqrt(rigDifference / n) / level), -10.0, "precondition: the two rigs differ, " + label);
                expectLessThan(errorDb, -50.0, "comb during the swap: the clean band doesn't follow the fade, " + label);
                expectLessThan(worstDb, -30.0, "the clean band jumped during the swap, " + label);
            }
        }
    }

    void safetyTests()
    {
        beginTest("NaN from a capture in the split: muted block, the split's filters reset, DI meanwhile, capture back after reset");
        {
            const double rate = 48000.0;
            auto processor = makeProcessor(rate, 256);
            auto dsp = std::make_unique<Poisonable>(48000.0, 0.5f);
            auto* fake = dsp.get();
            expectEquals(processor->loadModel(Slot::model, NamModel::fromDsp(std::move(dsp), "poisonable")), juce::String());
            const auto tone = test_signals::sine(rate, 1000.0, 9600, 0.25f); // amp band
            render(*processor, tone, { 256 });
            const double healthy = rms(render(*processor, tone, { 256 }).output);
            expectWithinAbsoluteError(healthy, 0.5 * rms(tone), 0.05 * rms(tone), "precondition: the capture plays the amp band");

            fake->poisoned.store(true);
            const auto tripped = render(*processor, std::vector<float>(tone.begin(), tone.begin() + 256), { 256 });
            expectEquals(tripped.allocations, 0, "the trip allocated");
            expect(allFinite(tripped.output), "NaN reached the output");
            expectEquals(processor->getNanTripCount(), 1, "one trip");

            const auto meanwhile = render(*processor, tone, { 256 });
            expect(allFinite(meanwhile.output), "NaN stayed in the split's filters");
            expectEquals(meanwhile.allocations, 0);
            expectGreaterThan(rms(meanwhile.output, 4800), 0.8 * rms(tone), "plays the DI while the capture is out");
            expectEquals(processor->getNanTripCount(), 1, "no further trips");

            expectEquals(processor->resetPoisonedModels(), 1, "one capture to reset");
            render(*processor, tone, { 256 });
            const auto recovered = render(*processor, tone, { 256 });
            expect(allFinite(recovered.output));
            expectWithinAbsoluteError(rms(recovered.output), healthy, 0.02 * healthy, "the capture plays again in the split");
            expectEquals(processor->getNanTripCount(), 1, "no trip after recovery");
        }

        beginTest("NaN while Safe DI hides the split: no NaN left in its filters; a healthy capture plays on release, a broken one is quarantined");
        {
            const double rate = 48000.0;
            const auto tone = test_signals::sine(rate, 1000.0, (size_t) (0.3 * rate), 0.25f); // amp band
            const size_t tail = (size_t) (0.1 * rate);
            for (const bool replaced : { true, false })
            {
                const auto label = juce::String(replaced ? "replaced by a healthy capture" : "still broken");
                auto processor = makeProcessor(rate, 256);
                auto dsp = std::make_unique<Poisonable>(48000.0, 0.5f);
                auto* fake = dsp.get();
                expectEquals(processor->loadModel(Slot::model, NamModel::fromDsp(std::move(dsp), "poisonable")), juce::String());
                render(*processor, tone, { 256 });
                setParameter(*processor, ids::safeDi, 1.0f);
                render(*processor, tone, { 256 });

                fake->poisoned.store(true);
                const auto hidden = render(*processor, tone, { 256 });
                expect(allFinite(hidden.output), "NaN reached the output under Safe DI, " + label);
                expectEquals(processor->getNanTripCount(), 0, "Safe DI keeps a broken capture from the guard (as designed), " + label);
                if (replaced)
                {
                    expectEquals(processor->loadModel(Slot::model, test_dsp::gain(48000.0, 0.5f)), juce::String());
                    render(*processor, tone, { 256 }); // past the slot's 30 ms fade
                }

                setParameter(*processor, ids::safeDi, 0.0f);
                const auto released = render(*processor, tone, { 256 });
                expect(allFinite(released.output), "NaN after release, " + label);
                if (replaced)
                {
                    const double level = toneAmplitude(released.output, rate, 1000.0, released.output.size() - tail, released.output.size());
                    logMessage("Safe DI released onto a healthy capture: trips " + juce::String(processor->getNanTripCount()) + ", quietest block RMS "
                               + juce::String(minBlockRms(released.output, 0, 256), 4) + ", capture level " + juce::String(toDb(level / 0.25), 2) + " dB");
                    expectEquals(processor->getNanTripCount(), 0, "a NaN left in the split's filters tripped the guard on release");
                    expectEquals(processor->getEngine().getSlot(SlotId::amp).getQuarantineCount(), 0, "the healthy capture was quarantined");
                    expectGreaterThan(minBlockRms(released.output, 0, 256), 0.5 * 0.25 / std::sqrt(2.0) * 0.8, "silent block on release");
                    expectWithinAbsoluteError(toDb(level / 0.25), toDb(0.5), 0.2, "the new capture plays in the split");
                }
                else
                {
                    // The guard still catches the broken capture when the split returns, and it comes back after its reset.
                    expectEquals(processor->getNanTripCount(), 1, "the guard trips on the broken capture");
                    expectEquals(processor->resetPoisonedModels(), 1, "the broken capture is quarantined");
                    render(*processor, tone, { 256 });
                    const auto recovered = render(*processor, tone, { 256 });
                    const double level = toneAmplitude(recovered.output, rate, 1000.0, recovered.output.size() - tail, recovered.output.size());
                    expect(allFinite(recovered.output));
                    expectWithinAbsoluteError(toDb(level / 0.25), toDb(0.5), 0.2, "the reset capture plays again");
                    expectEquals(processor->getNanTripCount(), 1, "no further trip");
                }
            }
        }

        beginTest("NaN while True DI hides the processed path: quarantined without a mute, nothing left to come back on release");
        {
            const double rate = 48000.0;
            const auto tone = test_signals::sine(rate, 1000.0, (size_t) (0.3 * rate), 0.25f); // amp band
            const size_t tail = (size_t) (0.1 * rate);
            auto processor = makeProcessor(rate, 256);
            auto dsp = std::make_unique<Poisonable>(48000.0, 0.5f);
            auto* fake = dsp.get();
            expectEquals(processor->loadModel(Slot::model, NamModel::fromDsp(std::move(dsp), "poisonable")), juce::String());
            expectEquals(processor->loadModel(Slot::ir, test_dsp::gain(48000.0, 0.5f)), juce::String()); // the cab and EQ see the NaN too
            render(*processor, tone, { 256 });
            setParameter(*processor, ids::trueDi, 1.0f);
            render(*processor, tone, { 256 });

            fake->poisoned.store(true);
            const auto hidden = render(*processor, tone, { 256 });
            expect(allFinite(hidden.output), "NaN reached the output under True DI");
            expectEquals(hidden.allocations, 0);
            expectGreaterThan(minBlockRms(hidden.output, 0, 256), 0.8 * 0.25 / std::sqrt(2.0), "True DI's dry output was muted");
            expectEquals(processor->getNanTripCount(), 1, "the broken capture is flagged once");
            // The guard's rule: the capture and the cab (which the NaN went through) are both quarantined and reset.
            expectEquals(processor->resetPoisonedModels(), 2, "the broken capture and the cab were quarantined while True DI was on");
            render(*processor, tone, { 256 }); // the reset capture comes back (30 ms fade)

            setParameter(*processor, ids::trueDi, 0.0f);
            const auto released = render(*processor, tone, { 256 });
            const double level = toneAmplitude(released.output, rate, 1000.0, released.output.size() - tail, released.output.size());
            const double quietest = minBlockRms(released.output, 0, 256);
            logMessage("True DI released after a hidden NaN: trips " + juce::String(processor->getNanTripCount()) + ", quietest block RMS "
                       + juce::String(quietest, 4) + ", capture + cab level " + juce::String(toDb(level / 0.25), 2) + " dB");
            expect(allFinite(released.output), "NaN after release");
            expectEquals(processor->getNanTripCount(), 1, "a NaN left in the processed path tripped the guard on release");
            expectGreaterThan(quietest, 0.8 * 0.25 * 0.25 / std::sqrt(2.0), "silent block on release");
            expectWithinAbsoluteError(toDb(level / 0.25), toDb(0.25), 0.2, "the capture and cab play again (-6 dB each)");
        }

        beginTest("True DI over a hidden quarantine (44.1 kHz capture and cab): the dry path doesn't move, nor when the reset models return");
        {
            const double rate = 48000.0;
            auto processor = makeProcessor(rate, 256);
            auto dsp = std::make_unique<Poisonable>(44100.0, 0.5f);
            auto* fake = dsp.get();
            expectEquals(processor->loadModel(Slot::model, NamModel::fromDsp(std::move(dsp), "poisonable 44.1 kHz")), juce::String());
            expectEquals(processor->loadModel(Slot::ir, test_dsp::identity(44100.0)), juce::String());
            setParameter(*processor, ids::trueDi, 1.0f);
            const auto input = test_signals::sine(rate, 100.0, 200 * 256, 0.25f);
            // Two rounds: NaN from the capture at block 60 / 120; 10 blocks later the processor's timer would reset and
            // re-post both models (the NaN went through the cab too).
            int handled = 0;
            const auto out = renderWith(*processor, input, { 256 }, [&](int k) {
                if (k == 60 || k == 120)
                    fake->poisoned.store(true);
                if (k == 70 || k == 130)
                    handled += processor->resetPoisonedModels();
            });
            const size_t from = 60 * 256;
            const float steady = maxStep(out.output, from - 30 * 256, from);
            const float during = maxStep(out.output, from, out.output.size());
            const double quietest = minBlockRms(out.output, (size_t) (0.1 * rate), 256);
            logMessage("True DI over a hidden quarantine: max step " + juce::String(during, 6) + " (steady " + juce::String(steady, 6)
                       + ", ratio " + juce::String(during / steady, 4) + "), quietest block RMS " + juce::String(quietest, 4)
                       + ", trips " + juce::String(processor->getNanTripCount()));
            expect(allFinite(out.output), "NaN reached the output");
            expectEquals(out.allocations, 0);
            expectEquals(handled, 4, "precondition: the capture and the cab were quarantined and re-posted, twice");
            expectEquals(processor->getNanTripCount(), 2, "flagged once per break");
            expectLessThan(during, 1.05f * steady, "the dry path stepped across the quarantine or the models' return");
            expectGreaterThan(quietest, 0.8 * 0.25 / std::sqrt(2.0), "silent block");
        }

        beginTest("A sustained runaway outside the slots under True DI: reset every block, flagged only when a model is quarantined");
        {
            const double rate = 48000.0;
            const auto loud = test_signals::sine(rate, 100.0, (size_t) (0.5 * rate), 5.0e4f); // finite, past the guard's limit
            {
                auto processor = makeProcessor(rate, 256);
                setParameter(*processor, ids::limiterOn, 0.0f);
                render(*processor, loud, { 256 });
                expectGreaterThan(processor->getNanTripCount(), 0, "precondition: without True DI the processed path trips the guard");
            }
            for (const bool withCab : { false, true })
            {
                const auto label = juce::String(withCab ? "with a cab (quarantined once)" : "no model");
                auto processor = makeProcessor(rate, 256);
                if (withCab)
                    expectEquals(processor->loadModel(Slot::ir, test_dsp::gain(48000.0, 0.5f)), juce::String());
                setParameter(*processor, ids::trueDi, 1.0f);
                render(*processor, std::vector<float>((size_t) (0.1 * rate), 0.0f), { 256 }); // past the True DI fade
                const auto out = render(*processor, loud, { 256 });
                float peak = 0.0f;
                for (const float x : out.output)
                    peak = std::max(peak, std::abs(x));
                logMessage("Runaway outside the slots for " + juce::String((int) (loud.size() / 256)) + " blocks, " + label + ": trips "
                           + juce::String(processor->getNanTripCount()) + ", output peak " + juce::String(peak, 3));
                expect(allFinite(out.output), label);
                expectEquals(out.allocations, 0, label);
                expectLessThan(peak, 1.0f, "precondition: True DI's dry path plays through the limiter, " + label);
                expectEquals(processor->getNanTripCount(), withCab ? 1 : 0, "trip count, " + label);
                expectEquals(processor->getEngine().getSlot(SlotId::cab).getQuarantineCount(), withCab ? 1 : 0, label);
            }
        }

        beginTest("A finite runaway from a capture while Safe DI hides the split is cleared from its filters too");
        {
            const double rate = 48000.0;
            const auto tone = test_signals::sine(rate, 1000.0, (size_t) (0.3 * rate), 0.25f); // amp band
            auto processor = makeProcessor(rate, 256);
            auto dsp = std::make_unique<Poisonable>(48000.0, 0.5f, 1.0e12f); // finite, far past the guard's limit
            auto* fake = dsp.get();
            expectEquals(processor->loadModel(Slot::model, NamModel::fromDsp(std::move(dsp), "runaway")), juce::String());
            render(*processor, tone, { 256 });
            setParameter(*processor, ids::safeDi, 1.0f);
            render(*processor, tone, { 256 });

            fake->poisoned.store(true);
            const auto hidden = render(*processor, tone, { 256 });
            expect(allFinite(hidden.output), "the runaway reached the output under Safe DI");
            expectEquals(processor->getNanTripCount(), 0, "precondition: Safe DI keeps the runaway from the guard");
            expectEquals(processor->loadModel(Slot::model, test_dsp::gain(48000.0, 0.5f)), juce::String());
            render(*processor, tone, { 256 }); // past the slot's 30 ms fade

            setParameter(*processor, ids::safeDi, 0.0f);
            const auto released = render(*processor, tone, { 256 });
            const double quietest = minBlockRms(released.output, 0, 256);
            logMessage("Safe DI released after a hidden finite runaway: trips " + juce::String(processor->getNanTripCount())
                       + ", quietest block RMS " + juce::String(quietest, 4));
            expectEquals(processor->getNanTripCount(), 0, "a runaway left in the split's filters tripped the guard on release");
            expectEquals(processor->getEngine().getSlot(SlotId::amp).getQuarantineCount(), 0, "the healthy capture was quarantined");
            expectGreaterThan(quietest, 0.5 * 0.25 / std::sqrt(2.0) * 0.8, "silent block on release");
        }

        beginTest("Automation fuzz: every split parameter changed every block, with capture loads: no allocation, no NaN");
        {
            for (const double rate : { 44100.0, 48000.0, 96000.0 })
            {
                auto processor = makeProcessor(rate, 256);
                expectEquals(processor->loadModel(Slot::model, test_dsp::identity(44100.0)), juce::String());
                expectEquals(processor->loadModel(Slot::ir, test_dsp::gain(48000.0, 0.5f)), juce::String());
                std::mt19937 random(77);
                std::uniform_real_distribution<float> unit(0.0f, 1.0f);
                std::vector<float> input = test_signals::logSweep(rate, 30.0, 8000.0, (size_t) (2.0 * rate), 0.5f);
                const auto result = renderWith(*processor, input, { 256, 17, 1, 255, 64 }, [&](int k) {
                    for (const auto* id : splitIds)
                    {
                        const float r = unit(random);
                        processor->parameters.getParameter(id)->setValueNotifyingHost(r < 0.15f ? 0.0f : r > 0.85f ? 1.0f : unit(random));
                    }
                    if (k % 97 == 50) // swap captures (with and without an inner resampler) under the automation
                        processor->loadModel(Slot::model, k % 2 == 0 ? test_dsp::identity(48000.0) : tanhCapture(44100.0));
                    if (k % 211 == 100)
                        processor->clear(Slot::model);
                });
                const auto label = juce::String(rate) + " Hz";
                logMessage("Split fuzz " + label + ": " + juce::String(result.allocations) + " allocations, "
                           + juce::String(processor->getNanTripCount()) + " NaN trips");
                expectEquals(result.allocations, 0, "audio thread allocated, " + label);
                expect(allFinite(result.output), "non-finite output, " + label);
                expectEquals(processor->getNanTripCount(), 0, "the chain produced NaN/Inf, " + label);
                expectGreaterThan(rms(result.output), 1.0e-4, "precondition: audio came out, " + label);
            }
        }

        beginTest("Chunk invariance end to end with a capture and every split stage engaged");
        {
            const double rate = 48000.0;
            std::vector<float> signal = test_signals::logSweep(rate, 30.0, 6000.0, (size_t) (1.5 * rate), 0.3f);
            auto steady = makeProcessor(rate, 512);
            auto irregular = makeProcessor(rate, 512);
            for (auto* processor : { steady.get(), irregular.get() })
            {
                expectEquals(processor->loadFile(Slot::model, exampleModels.getChildFile("A2.nam")), juce::String());
                expectEquals(processor->loadModel(Slot::ir, test_dsp::gain(48000.0, 0.7f)), juce::String());
                setParameter(*processor, ids::splitSlope, 0.0f);
                setParameter(*processor, ids::splitFreq, 220.0f);
                setParameter(*processor, ids::splitOverlap, 0.4f);
                setParameter(*processor, ids::lowGlue, 80.0f);
                setParameter(*processor, ids::drive, 6.0f);
                setParameter(*processor, ids::grunt, 3.0f);
                setParameter(*processor, ids::attack, -2.0f);
                setParameter(*processor, ids::cabPlacement, 1.0f);
                setParameter(*processor, ids::fizzAuto, 0.0f);
                setParameter(*processor, ids::fizzFreq, 4000.0f);
                setParameter(*processor, ids::cleanLevel, -3.0f);
                setParameter(*processor, ids::ampLevel, 2.0f);
            }
            const auto reference = render(*steady, signal, { 512 }).output;
            const auto chunked = render(*irregular, signal, { 1, 37, 512, 300, 1024, 2000, 64 }).output;
            std::vector<float> difference(reference.size());
            for (size_t i = 0; i < reference.size(); ++i)
                difference[i] = chunked[i] - reference[i];
            logMessage("Split chunking difference: " + juce::String(toDb(rms(difference) / rms(reference)), 1) + " dB");
            expectGreaterThan(rms(reference), 1.0e-3, "precondition: audio");
            expectLessThan(rms(difference), rms(reference) * 1.0e-5);
        }

        beginTest("Latency: unchanged by every split parameter and by capture loads at 44.1/48/96 kHz; measured = reported at every block pattern");
        {
            for (const double rate : { 44100.0, 48000.0, 96000.0 })
            {
                auto processor = makeProcessor(rate, 256);
                const int empty = processor->getLatencySamples();
                expectEquals(processor->loadModel(Slot::model, test_dsp::identity(48000.0)), juce::String());
                expectEquals(processor->getLatencySamples(), empty, "a 48 kHz capture adds no latency");
                for (const auto* id : splitIds)
                {
                    const auto* spec = ids::find(id);
                    for (const float v : { spec->minValue, spec->maxValue, spec->defaultValue })
                    {
                        setParameter(*processor, id, v);
                        render(*processor, std::vector<float>(512, 0.0f), { 256 });
                        expectEquals(processor->getLatencySamples(), empty, juce::String(id) + " = " + juce::String(v));
                    }
                }

                // Measured (the shipped-path latency truth): a broadband probe with energy in both bands through the
                // split (LR4), with a 48 kHz capture and one that resamples, at fixed, small, large and irregular blocks.
                const std::vector<std::vector<int>> patterns { { 256 }, { 17 }, { 1024 }, { 1, 17, 64, 511, 300, 2 } };
                for (const double modelRate : { 48000.0, 44100.0 })
                {
                    for (const auto& pattern : patterns)
                    {
                        auto measured = makeProcessor(rate, *std::max_element(pattern.begin(), pattern.end()));
                        expectEquals(measured->loadModel(Slot::model, test_dsp::identity(modelRate)), juce::String());
                        setNeutral(*measured);
                        render(*measured, std::vector<float>((size_t) (0.1 * rate), 0.0f), pattern);
                        const auto probe = test_signals::bandLimitedNoise(rate, 18000.0, (size_t) (0.5 * rate));
                        const auto result = render(*measured, probe, pattern);
                        const auto estimate = test_signals::estimateDelay(probe, result.output, 2048);
                        const int reported = measured->getLatencySamples();
                        const auto label = juce::String(rate) + " Hz host, capture at " + juce::String(modelRate) + ", blocks "
                                           + juce::String(pattern.front()) + (pattern.size() > 1 ? " (varying)" : "");
                        logMessage("Split latency " + label + ": reported " + juce::String(reported) + ", measured "
                                   + juce::String(estimate.delay, 2) + " (correlation " + juce::String(estimate.correlation, 3) + ")");
                        expectGreaterThan(estimate.correlation, 0.8, "precondition: correlation, " + label);
                        expectWithinAbsoluteError(estimate.delay, (double) reported, 1.0, label);
                        expectEquals(result.allocations, 0, "audio-thread allocations, " + label);
                    }
                }
            }
        }
    }
};

static SplitTests splitTests;
