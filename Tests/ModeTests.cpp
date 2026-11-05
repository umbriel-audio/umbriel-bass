// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

// Modes and Level lock (N11b): Split / Blend / Amp / DI routing on the always-running split path, the Blend law, the
// Blend-mode Clean LPF and Amp HPF, Level lock, DI -> Split on the first capture, sessions, crossfades (no click, no
// silent block, no dip at Split), real-time safety, chunk invariance and latency. Category "Modes". Drives the real
// processor.

#include <algorithm>
#include <chrono>
#include <cmath>
#include <random>
#include <thread>
#include <vector>

#include <juce_audio_processors/juce_audio_processors.h>

#include "AllocationTracker.h"
#include "PluginProcessor.h"
#include "TestDsp.h"
#include "TestSignals.h"
#include "engine/LevelLock.h"

namespace
{
using Slot = UmbrielProcessor::Slot;
namespace ids = umbriel::params;
using test_signals::rms;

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

float getParameter(UmbrielProcessor& processor, const char* id)
{
    return processor.parameters.getRawParameterValue(id)->load();
}

void setMode(UmbrielProcessor& processor, int mode)
{
    setParameter(processor, ids::mode, (float) mode);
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
        beforeBlock((int) k, position);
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
    return renderWith(processor, input, pattern, [](int, size_t) {});
}

double toDb(double linear)
{
    return 20.0 * std::log10(std::max(linear, 1.0e-12));
}

bool allFinite(const std::vector<float>& samples)
{
    return std::all_of(samples.begin(), samples.end(), [](float x) { return std::isfinite(x); });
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

// Gain in dB of the processor at f now: a 0.25-amplitude tone for 0.6 s, measured over its last 0.3 s.
double gainAt(UmbrielProcessor& processor, double sampleRate, double f)
{
    const auto input = test_signals::sine(sampleRate, f, (size_t) (0.6 * sampleRate), 0.25f);
    const auto out = render(processor, input).output;
    return toDb(toneAmplitude(out, sampleRate, f, (size_t) (0.3 * sampleRate), out.size()) / 0.25);
}

// Amplitude envelope of the frequency-f component (complex demodulation averaged over one period, centred).
std::vector<double> envelopeAt(const std::vector<float>& samples, double sampleRate, double f)
{
    const auto period = (size_t) std::lround(sampleRate / f);
    std::vector<double> re(samples.size() + 1, 0.0), im(samples.size() + 1, 0.0);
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

float maxStep(const std::vector<float>& x, size_t from, size_t to)
{
    float m = 0.0f;
    for (size_t i = std::max<size_t>(from, 1); i < std::min(to, x.size()); ++i)
        m = std::max(m, std::abs(x[i] - x[i - 1]));
    return m;
}

double minBlockRms(const std::vector<float>& samples, size_t from, size_t to, size_t block)
{
    double m = 1.0e9;
    for (size_t b = from; b + block <= std::min(to, samples.size()); b += block)
        m = std::min(m, rms(samples, b, b + block));
    return m;
}

// y = drive * tanh(k x): a hot, saturating test capture (unity small-signal gain at drive * k = 1).
class HotTanh : public nam::DSP
{
public:
    HotTanh(double rate, float outGain, float inGain) : nam::DSP(1, 1, rate), out(outGain), in(inGain) {}

    void process(NAM_SAMPLE** input, NAM_SAMPLE** output, const int numFrames) override
    {
        for (int i = 0; i < numFrames; ++i)
            output[0][i] = out * std::tanh(in * input[0][i]);
    }

private:
    float out, in;
};

std::unique_ptr<NamModel> hotTanh()
{
    return NamModel::fromDsp(std::make_unique<HotTanh>(48000.0, 2.0f, 3.0f), "test hot tanh");
}

// A linear, strongly voiced test cab: a one-pole high-pass at 300 Hz (-6 dB/oct below it) at -3 dB.
class BassCutCab : public nam::DSP
{
public:
    explicit BassCutCab(double rate)
        : nam::DSP(1, 1, rate), a(1.0 / (1.0 + 2.0 * test_signals::pi * 300.0 / rate))
    {
    }

    void process(NAM_SAMPLE** input, NAM_SAMPLE** output, const int numFrames) override
    {
        for (int i = 0; i < numFrames; ++i)
        {
            const double x = input[0][i];
            y = a * (y + x - x1);
            x1 = x;
            output[0][i] = (NAM_SAMPLE) (0.7 * y);
        }
    }

private:
    double a, x1 = 0.0, y = 0.0;
};

std::unique_ptr<NamModel> bassCutCab()
{
    return NamModel::fromDsp(std::make_unique<BassCutCab>(48000.0), "test bass-cut cab");
}

// Isolates the paths: Low Glue off, Fizz off, limiter off, Level lock off.
void setNeutral(UmbrielProcessor& processor)
{
    setParameter(processor, ids::lowGlue, 0.0f);
    setParameter(processor, ids::fizzAuto, 0.0f);
    setParameter(processor, ids::fizzFreq, ids::fizzOffHz);
    setParameter(processor, ids::limiterOn, 0.0f);
    setParameter(processor, ids::levelLock, 0.0f);
}

// A bass line unlike Level lock's phrase: B0, F#1, C2, F2, 0.5 s each, square-ish (odd harmonics to 4 kHz) with a
// slower decay, peaking at -12 dBFS.
std::vector<float> bassLine(double rate)
{
    const double notes[] = { 30.87, 46.25, 65.41, 87.31 };
    const auto noteLength = (size_t) (0.5 * rate);
    std::vector<float> y;
    for (int repeat = 0; repeat < 2; ++repeat)
        for (const double f0 : notes)
            for (size_t i = 0; i < noteLength; ++i)
            {
                const double t = (double) i / rate;
                double v = 0.0;
                for (int h = 1; h * f0 < 4000.0; h += 2)
                    v += std::sin(2.0 * test_signals::pi * f0 * h * t) / h;
                y.push_back((float) (v * std::min(1.0, t / 0.01) * std::exp(-t / 0.9)));
            }
    float peak = 0.0f;
    for (const float s : y)
        peak = std::max(peak, std::abs(s));
    for (auto& s : y)
        s *= 0.25f / peak;
    return y;
}

const char* const modeNames[] = { "Split", "Blend", "Amp", "DI" };
} // namespace

class ModeTests : public juce::UnitTest
{
public:
    ModeTests() : juce::UnitTest("Modes and Level lock", "Modes") {}

    void runTest() override
    {
        registryTests();
        routingTests();
        blendLawTests();
        levelLockTests();
        firstCaptureTests();
        crossfadeTests();
        safetyTests();
    }

private:
    static constexpr double rate = 48000.0;

    void registryTests()
    {
        beginTest("Parameters: mode, blend, levelLock, cleanLpf, ampHpf (version hint 4); Init is DI, Off representable");
        {
            for (const auto* id : { ids::mode, ids::blend, ids::levelLock, ids::cleanLpf, ids::ampHpf })
            {
                const auto* spec = ids::find(id);
                expect(spec != nullptr, juce::String("missing ") + id);
                if (spec != nullptr)
                    expectEquals(spec->versionHint, 4, id);
            }
            expectEquals(juce::String(ids::find(ids::mode)->choices), juce::String("Split|Blend|Amp|DI"));
            expectEquals(ids::find(ids::mode)->defaultValue, (float) ids::modeDi, "Init is DI (15 §6)");
            expectEquals(ids::find(ids::blend)->defaultValue, 50.0f);
            expectEquals(ids::find(ids::levelLock)->defaultValue, 1.0f, "Level lock on by default");
            expect(ids::find(ids::cleanLpf)->defaultValue > ids::cleanLpfOffHz, "Clean LPF Off by default");
            expect(ids::find(ids::ampHpf)->defaultValue < ids::ampHpfOffHz, "Amp HPF Off by default");
            expect(ids::find(ids::cleanLpf)->minValue == 60.0f && ids::find(ids::ampHpf)->maxValue == 500.0f);

            auto processor = makeProcessor(rate, 512);
            expectEquals(getParameter(*processor, ids::mode), (float) ids::modeDi, "a fresh instance starts in DI");
        }
    }

    void routingTests()
    {
        beginTest("Routing: Split bands, clean muted in Amp, amp muted in DI, full range in Blend");
        {
            // A silent capture shows the clean path alone; a +6 dB capture the amp path.
            auto silent = makeProcessor(rate, 512);
            expectEquals(silent->loadModel(Slot::model, test_dsp::gain(48000.0, 0.0f)), juce::String());
            setNeutral(*silent);
            setMode(*silent, ids::modeSplit);
            expectWithinAbsoluteError(gainAt(*silent, rate, 60.0), 0.0, 0.5, "Split: the clean band carries 60 Hz");
            expectLessThan(gainAt(*silent, rate, 2000.0), -60.0, "Split: 2 kHz is the amp band's");
            setMode(*silent, ids::modeAmp);
            expectLessThan(gainAt(*silent, rate, 60.0), -80.0, "Amp: clean muted (60 Hz)");
            expectLessThan(gainAt(*silent, rate, 2000.0), -80.0, "Amp: clean muted (2 kHz)");
            setMode(*silent, ids::modeBlend);
            for (const double f : { 60.0, 2000.0 })
                expectWithinAbsoluteError(gainAt(*silent, rate, f), toDb(0.5), 0.1, "Blend 50 %: full-range clean at " + juce::String(f));
            setMode(*silent, ids::modeDi);
            for (const double f : { 60.0, 2000.0 })
                expectWithinAbsoluteError(gainAt(*silent, rate, f), 0.0, 0.1, "DI: the DI at " + juce::String(f));

            auto hot = makeProcessor(rate, 512);
            expectEquals(hot->loadModel(Slot::model, test_dsp::gain(48000.0, 2.0f)), juce::String());
            setNeutral(*hot);
            setMode(*hot, ids::modeDi);
            for (const double f : { 60.0, 2000.0 })
                expectWithinAbsoluteError(gainAt(*hot, rate, f), 0.0, 0.1, "DI: amp muted at " + juce::String(f));
            setMode(*hot, ids::modeAmp);
            for (const double f : { 60.0, 2000.0 })
                expectWithinAbsoluteError(gainAt(*hot, rate, f), toDb(2.0), 0.1, "Amp: full-range amp at " + juce::String(f));
            setMode(*hot, ids::modeBlend);
            setParameter(*hot, ids::blend, 100.0f);
            for (const double f : { 60.0, 2000.0 })
                expectWithinAbsoluteError(gainAt(*hot, rate, f), toDb(2.0), 0.1, "Blend 100 %: full-range amp at " + juce::String(f));
        }

        beginTest("Clean LPF and Amp HPF act only in Blend mode");
        {
            auto silent = makeProcessor(rate, 512);
            expectEquals(silent->loadModel(Slot::model, test_dsp::gain(48000.0, 0.0f)), juce::String());
            setNeutral(*silent);
            setParameter(*silent, ids::cleanLpf, 150.0f);
            setMode(*silent, ids::modeBlend);
            setParameter(*silent, ids::blend, 0.0f);
            expectWithinAbsoluteError(gainAt(*silent, rate, 40.0), 0.0, 0.3, "Clean LPF passes the lows");
            const double lpfCut = gainAt(*silent, rate, 2000.0);
            logMessage("Clean LPF 150 Hz in Blend: 2 kHz at " + juce::String(lpfCut, 1) + " dB");
            expectLessThan(lpfCut, -30.0, "Clean LPF cuts 2 kHz in Blend");
            setMode(*silent, ids::modeDi);
            expectWithinAbsoluteError(gainAt(*silent, rate, 2000.0), 0.0, 0.1, "Clean LPF doesn't touch the DI");

            auto identity = makeProcessor(rate, 512);
            expectEquals(identity->loadModel(Slot::model, test_dsp::identity(48000.0)), juce::String());
            setNeutral(*identity);
            setParameter(*identity, ids::cleanLpf, 150.0f);
            setParameter(*identity, ids::ampHpf, 300.0f);
            setMode(*identity, ids::modeSplit);
            for (const double f : { 60.0, 2000.0 })
                expectWithinAbsoluteError(gainAt(*identity, rate, f), 0.0, 0.3, "Split ignores both at " + juce::String(f));
            setMode(*identity, ids::modeAmp);
            expectWithinAbsoluteError(gainAt(*identity, rate, 60.0), 0.0, 0.1, "Amp mode ignores the Amp HPF");
            setMode(*identity, ids::modeBlend);
            setParameter(*identity, ids::blend, 100.0f);
            const double hpfCut = gainAt(*identity, rate, 60.0);
            logMessage("Amp HPF 300 Hz in Blend: 60 Hz at " + juce::String(hpfCut, 1) + " dB");
            expectLessThan(hpfCut, -20.0, "Amp HPF cuts 60 Hz on the amp path in Blend");
            expectWithinAbsoluteError(gainAt(*identity, rate, 3000.0), 0.0, 0.3, "Amp HPF passes the highs");
        }

        beginTest("No capture: every mode plays as DI, and the stored mode is kept");
        {
            const auto input = test_signals::logSweep(rate, 30.0, 12000.0, (size_t) (0.8 * rate), 0.3f);
            auto di = makeProcessor(rate, 512);
            const auto expected = render(*di, input).output;
            for (const int mode : { ids::modeSplit, ids::modeBlend, ids::modeAmp })
            {
                auto processor = makeProcessor(rate, 512);
                setMode(*processor, mode);
                const auto out = render(*processor, input).output;
                float worst = 0.0f;
                for (size_t i = 0; i < out.size(); ++i)
                    worst = std::max(worst, std::abs(out[i] - expected[i]));
                expectLessThan(worst, 1.0e-6f, juce::String(modeNames[mode]) + " without a capture");
                expectEquals(getParameter(*processor, ids::mode), (float) mode, "the stored mode is kept");
            }
        }
    }

    void blendLawTests()
    {
        beginTest("Blend law: cut-only band balance (12 dB) in Split, linear mix in Blend; endpoints");
        {
            auto processor = makeProcessor(rate, 512);
            expectEquals(processor->loadModel(Slot::model, test_dsp::identity(48000.0)), juce::String());
            setNeutral(*processor);
            setMode(*processor, ids::modeSplit);
            struct Case
            {
                float blend;
                double lowDb, highDb; // 40 Hz (clean band; the amp band leaks -46 dB there), 2 kHz (amp band)
            };
            for (const Case c : { Case { 0.0f, 0.0, -12.0 }, Case { 25.0f, 0.0, -6.0 }, Case { 50.0f, 0.0, 0.0 },
                                  Case { 75.0f, -6.0, 0.0 }, Case { 100.0f, -12.0, 0.0 } })
            {
                setParameter(*processor, ids::blend, c.blend);
                const double low = gainAt(*processor, rate, 40.0), high = gainAt(*processor, rate, 2000.0);
                logMessage("Split, Blend " + juce::String(c.blend) + " %: 40 Hz " + juce::String(low, 2) + " dB, 2 kHz "
                           + juce::String(high, 2) + " dB");
                expectWithinAbsoluteError(low, c.lowDb, 0.3, "clean band at Blend " + juce::String(c.blend));
                expectWithinAbsoluteError(high, c.highDb, 0.3, "amp band at Blend " + juce::String(c.blend));
                expectLessThan(std::max(low, high), 0.1, "the Split law never boosts");
            }

            // Blend mode: (1 - b) clean + b amp. A silent capture leaves (1 - b); an identity capture sums coherently
            // to 0 dB at every b (an equal-power law would be +3 dB at 50 %).
            auto silent = makeProcessor(rate, 512);
            expectEquals(silent->loadModel(Slot::model, test_dsp::gain(48000.0, 0.0f)), juce::String());
            setNeutral(*silent);
            setMode(*silent, ids::modeBlend);
            setMode(*processor, ids::modeBlend);
            for (const float b : { 0.0f, 30.0f, 50.0f, 100.0f })
            {
                setParameter(*silent, ids::blend, b);
                setParameter(*processor, ids::blend, b);
                const double expected = b >= 100.0f ? -240.0 : toDb(1.0 - b / 100.0);
                const double cleanOnly = gainAt(*silent, rate, 1000.0);
                if (b >= 100.0f)
                    expectLessThan(cleanOnly, -80.0, "Blend 100 %: capture only");
                else
                    expectWithinAbsoluteError(cleanOnly, expected, 0.1, "Blend " + juce::String(b) + " %: clean share");
                expectWithinAbsoluteError(gainAt(*processor, rate, 1000.0), 0.0, 0.1, "linear: coherent sum at " + juce::String(b));
            }
        }
    }

    // Loudness of the bass line through the processor in each mode and at several Blend settings.
    struct Spread
    {
        double minDb = 1.0e9, maxDb = -1.0e9, referenceDb = 0.0;
        double worstDeviation = 0.0;
    };

    Spread measureSpread(UmbrielProcessor& processor, const juce::String& label, bool referencePhrase)
    {
        const auto line = referencePhrase ? engine::levellock::phrase(rate) : bassLine(rate);
        const auto from = referencePhrase ? (size_t) (engine::levellock::noteSeconds * rate) : (size_t) (0.5 * rate);
        const auto loudness = [&](int mode, float blend)
        {
            setMode(processor, mode);
            setParameter(processor, ids::blend, blend);
            render(processor, std::vector<float>((size_t) (0.1 * rate), 0.0f)); // ramps done
            return engine::levellock::loudnessDb(render(processor, line).output, rate, from);
        };
        Spread s;
        s.referenceDb = loudness(ids::modeSplit, 50.0f);
        struct Setting
        {
            int mode;
            float blend;
        };
        for (const Setting c : { Setting { ids::modeSplit, 0.0f }, Setting { ids::modeSplit, 100.0f },
                                 Setting { ids::modeBlend, 0.0f }, Setting { ids::modeBlend, 60.0f },
                                 Setting { ids::modeBlend, 100.0f }, Setting { ids::modeAmp, 50.0f },
                                 Setting { ids::modeDi, 50.0f } })
        {
            const double db = loudness(c.mode, c.blend);
            logMessage(label + ": " + modeNames[c.mode] + " (Blend " + juce::String(c.blend) + " %) "
                       + juce::String(db - s.referenceDb, 2) + " dB against Split 50 %");
            s.minDb = std::min(s.minDb, db);
            s.maxDb = std::max(s.maxDb, db);
            s.worstDeviation = std::max(s.worstDeviation, std::abs(db - s.referenceDb));
        }
        setMode(processor, ids::modeSplit);
        setParameter(processor, ids::blend, 50.0f);
        return s;
    }

    void levelLockTests()
    {
        // The bound is on the reference phrase (14: "within +/-1 dB on the reference phrase"), played live through the
        // engine; a different bass line (lower notes, other harmonics) is reported against a looser 2 dB, since the
        // modes' tonal balance differs and so their loudness depends on the material.
        beginTest("Level lock: every mode and Blend setting within 1 dB of Split 50 % (identity and a hot saturating capture)");
        {
            {
                auto processor = makeProcessor(rate, 512);
                setParameter(*processor, ids::limiterOn, 0.0f);
                expectEquals(processor->loadModel(Slot::model, test_dsp::identity(48000.0), test_dsp::identity(48000.0)),
                             juce::String());
                expect(processor->waitForLevelLock(), "Level lock render finished");
                expectLessThan(measureSpread(*processor, "identity, phrase", true).worstDeviation, 1.0, "identity capture");
                expectLessThan(measureSpread(*processor, "identity, other bass line", false).worstDeviation, 2.0,
                               "identity capture, other bass line");
            }
            {
                auto processor = makeProcessor(rate, 512);
                setParameter(*processor, ids::limiterOn, 0.0f);
                expectEquals(processor->loadModel(Slot::model, hotTanh(), hotTanh()), juce::String());
                expect(processor->waitForLevelLock(), "Level lock render finished");
                const auto gains = processor->getLevelLockGains();
                logMessage("Hot capture gains: Amp " + juce::String(toDb(gains.amp), 2) + " dB, DI "
                           + juce::String(toDb(gains.di), 2) + " dB, Blend 0 % " + juce::String(toDb(gains.blend[0]), 2)
                           + " dB, Split 0 % " + juce::String(toDb(gains.split[0]), 2) + " dB");
                expectGreaterThan(std::abs(toDb(gains.di)), 3.0, "precondition: the hot capture needs makeup");
                expectLessThan(measureSpread(*processor, "hot tanh, phrase", true).worstDeviation, 1.0, "hot saturating capture");
                expectLessThan(measureSpread(*processor, "hot tanh, other bass line", false).worstDeviation, 2.0,
                               "hot saturating capture, other bass line");

                setParameter(*processor, ids::levelLock, 0.0f);
                const auto open = measureSpread(*processor, "hot tanh, Level lock off, phrase", true);
                expectGreaterThan(open.maxDb - open.minDb, 3.0, "precondition: without Level lock the modes differ");
            }
        }
        beginTest("Level lock off is unity: the output equals a capture with no Level lock gains");
        {
            const auto line = bassLine(rate);
            auto locked = makeProcessor(rate, 512);
            auto plain = makeProcessor(rate, 512);
            expectEquals(locked->loadModel(Slot::model, hotTanh(), hotTanh()), juce::String());
            expectEquals(plain->loadModel(Slot::model, hotTanh()), juce::String()); // no shadow: unity gains
            expect(locked->waitForLevelLock());
            for (auto* p : { locked.get(), plain.get() })
            {
                setParameter(*p, ids::levelLock, 0.0f);
                setMode(*p, ids::modeAmp);
                render(*p, std::vector<float>((size_t) (0.1 * rate), 0.0f));
            }
            expectGreaterThan(std::abs(toDb(locked->getLevelLockGains().amp)), 1.0, "precondition: gains computed");
            const auto a = render(*locked, line).output, b = render(*plain, line).output;
            float worst = 0.0f;
            for (size_t i = 0; i < a.size(); ++i)
                worst = std::max(worst, std::abs(a[i] - b[i]));
            expectLessThan(worst, 1.0e-6f, "Level lock off");
        }

        beginTest("Level lock recomputes on a Drive change: debounced, off the audio thread, crossfaded");
        {
            auto processor = makeProcessor(rate, 64);
            setParameter(*processor, ids::limiterOn, 0.0f);
            expectEquals(processor->loadModel(Slot::model, hotTanh(), hotTanh()), juce::String());
            expect(processor->waitForLevelLock());
            setMode(*processor, ids::modeAmp);
            const auto before = processor->getLevelLockGains();

            // Debounce: the first call after a change only notes it.
            setParameter(*processor, ids::drive, 12.0f);
            processor->updateLevelLock();
            expect(!processor->isLevelLockBusy(), "debounced: no render on the first tick");

            // A steady 1 kHz tone; the render starts and the audio thread keeps going while it runs.
            const auto tone = test_signals::sine(rate, 1000.0, (size_t) (2.0 * rate), 0.25f);
            int blocksWhileBusy = 0;
            bool submitted = false;
            const auto result = renderWith(*processor, tone, { 64 },
                                           [&](int, size_t position)
                                           {
                                               if (!submitted && position >= (size_t) (0.5 * rate))
                                               {
                                                   std::this_thread::sleep_for(std::chrono::milliseconds(
                                                       UmbrielProcessor::levelLockDebounceMs + 20));
                                                   processor->updateLevelLock();
                                                   submitted = true;
                                               }
                                               if (submitted && processor->isLevelLockBusy())
                                               {
                                                   ++blocksWhileBusy;
                                                   std::this_thread::sleep_for(std::chrono::microseconds(200));
                                                   // Once the audio has shown it keeps going (200 blocks, 0.27 s), wait
                                                   // for the render, so the change lands well before the end-level
                                                   // window however slow the build (sanitizers render several x slower).
                                                   while (blocksWhileBusy >= 200 && processor->isLevelLockBusy())
                                                       std::this_thread::sleep_for(std::chrono::milliseconds(1));
                                               }
                                           });
            expect(processor->waitForLevelLock());
            const auto after = processor->getLevelLockGains();
            logMessage("Amp gain " + juce::String(toDb(before.amp), 2) + " dB -> " + juce::String(toDb(after.amp), 2)
                       + " dB at Drive +12; " + juce::String(blocksWhileBusy) + " blocks processed while it rendered");
            expectGreaterThan(blocksWhileBusy, 0, "the audio thread ran while Level lock rendered");
            expectEquals(result.allocations, 0, "audio-thread allocations");
            expectGreaterThan(std::abs(toDb(after.amp) - toDb(before.amp)), 1.0, "precondition: the gain changed");

            // The gain change is a ramp, not a step: the 1 kHz envelope moves at most a 400th of the change per sample
            // (a step would move it by a 48th, the envelope's averaging length).
            const auto envelope = envelopeAt(result.output, rate, 1000.0);
            const auto settled = [&](size_t from, size_t to)
            {
                double s = 0.0;
                for (size_t i = from; i < to; ++i)
                    s += envelope[i];
                return s / (double) (to - from);
            };
            const double startLevel = settled((size_t) (0.44 * rate), (size_t) (0.48 * rate));
            const double endLevel = settled((size_t) (1.9 * rate), (size_t) (1.95 * rate));
            double worst = 0.0;
            for (size_t i = (size_t) (0.44 * rate); i + 1 < (size_t) (1.95 * rate); ++i)
                worst = std::max(worst, std::abs(envelope[i + 1] - envelope[i]));
            logMessage("Envelope " + juce::String(startLevel, 4) + " -> " + juce::String(endLevel, 4) + ", largest step "
                       + juce::String(worst, 6));
            expectGreaterThan(std::abs(toDb(endLevel / startLevel)), 1.0, "precondition: the level moved");
            expectLessThan(worst, std::abs(endLevel - startLevel) / 400.0, "the Level lock change is crossfaded");
            expect(allFinite(result.output));
        }

        beginTest("Level lock keeps the gains in play while a capture load or a Quality switch renders (no unity step)");
        {
            // DI mode with a capture whose DI makeup is far from unity: a new capture's (or the other size's) gains take
            // a render to arrive, and meanwhile the output must not drop to unity gain. A 1 kHz tone, the change at 0.3 s.
            const auto tone = test_signals::sine(rate, 1000.0, (size_t) (0.8 * rate), 0.25f);
            const auto check = [&](UmbrielProcessor& processor, const juce::String& what, auto&& change)
            {
                setMode(processor, ids::modeDi);
                render(processor, std::vector<float>((size_t) (0.1 * rate), 0.0f), { 64 });
                const auto before = processor.getLevelLockGains();
                expectGreaterThan(std::abs(toDb(before.di)), 3.0, "precondition: DI needs makeup, " + what);
                double rightAfter = 0.0;
                bool changed = false;
                const auto out = renderWith(processor, tone, { 64 },
                                            [&](int, size_t position)
                                            {
                                                if (!changed && position >= (size_t) (0.3 * rate))
                                                {
                                                    change();
                                                    rightAfter = toDb(processor.getLevelLockGains().di);
                                                    changed = true;
                                                }
                                            })
                                     .output;
                expect(processor.waitForLevelLock(), "the render finished, " + what);
                const auto envelope = envelopeAt(out, rate, 1000.0);
                double reference = 0.0;
                for (size_t i = (size_t) (0.25 * rate); i < (size_t) (0.29 * rate); ++i)
                    reference += envelope[i] / (0.04 * rate);
                double worst = 0.0;
                for (size_t i = (size_t) (0.3 * rate); i < (size_t) (0.78 * rate); ++i)
                    worst = std::max(worst, std::abs(toDb(envelope[i] / reference)));
                const double finalDb = toDb(processor.getLevelLockGains().di);
                logMessage(what + ": DI gain " + juce::String(toDb(before.di), 2) + " dB, right after the change "
                           + juce::String(rightAfter, 2) + " dB, once rendered " + juce::String(finalDb, 2)
                           + " dB; output within " + juce::String(worst, 3) + " dB throughout");
                expectWithinAbsoluteError(rightAfter, toDb(before.di), 0.01, "the gains in play are kept, " + what);
                expectLessThan(worst, 1.0, "the level stays within 1 dB, " + what);
                return finalDb - toDb(before.di);
            };

            {
                auto processor = makeProcessor(rate, 64);
                setParameter(*processor, ids::limiterOn, 0.0f);
                expectEquals(processor->loadModel(Slot::model, hotTanh(), hotTanh()), juce::String());
                expect(processor->waitForLevelLock());
                check(*processor, "capture load",
                      [&] { expectEquals(processor->loadModel(Slot::model, hotTanh(), hotTanh()), juce::String()); });
            }
            {
                // A file-backed A2 capture, Full -> Lite: the shadow is resized, not reloaded, and renders again.
                const auto a2 = juce::File(UMBRIEL_EXAMPLE_MODELS).getChildFile("A2.nam");
                auto processor = makeProcessor(rate, 64);
                setParameter(*processor, ids::limiterOn, 0.0f);
                expectEquals(processor->loadFile(Slot::model, a2), juce::String());
                expect(processor->waitForLevelLock());
                const auto full = processor->getLevelLockGains();
                bool rendering = false;
                const double moved = check(*processor, "Quality Full -> Lite",
                                           [&]
                                           {
                                               setParameter(*processor, ids::quality, 1.0f);
                                               processor->syncQualityToModel();
                                               rendering = processor->isLevelLockBusy();
                                           });
                expectEquals(processor->getAppliedQuality(), 1, "precondition: Lite plays");
                expect(rendering, "the shadow renders again at the new size");
                expectLessThan(std::abs(moved), 3.0, "the other size's gains are close");

                // The shadow really rendered at Lite (re-rendering at Full would pass everything above): the gains now
                // match a second processor that loads the same file at Lite from the start, and differ from Full's.
                auto reference = makeProcessor(rate, 64);
                setParameter(*reference, ids::limiterOn, 0.0f);
                setParameter(*reference, ids::quality, 1.0f);
                expectEquals(reference->loadFile(Slot::model, a2), juce::String());
                expectEquals(reference->getAppliedQuality(), 1, "precondition: the reference loads at Lite");
                expect(reference->waitForLevelLock(), "the Lite reference rendered");
                const auto lite = reference->getLevelLockGains(), switched = processor->getLevelLockGains();
                const auto worstDb = [](const engine::LevelLockGains& a, const engine::LevelLockGains& b)
                {
                    double d = std::max(std::abs(toDb(a.amp) - toDb(b.amp)), std::abs(toDb(a.di) - toDb(b.di)));
                    for (size_t i = 0; i < (size_t) engine::LevelLockGains::points; ++i)
                        d = std::max({ d, std::abs(toDb(a.split[i]) - toDb(b.split[i])),
                                       std::abs(toDb(a.blend[i]) - toDb(b.blend[i])) });
                    return d;
                };
                logMessage("Quality Full -> Lite: DI gain Full " + juce::String(toDb(full.di), 2) + " dB, after the switch "
                           + juce::String(toDb(switched.di), 2) + " dB, Lite reference " + juce::String(toDb(lite.di), 2)
                           + " dB; switched vs reference " + juce::String(worstDb(switched, lite), 4)
                           + " dB, Full vs reference " + juce::String(worstDb(full, lite), 4) + " dB (worst gain)");
                // A2.nam's sizes differ by about 0.2 dB (worst gain); half of it keeps the margin portable.
                expectGreaterThan(worstDb(full, lite), 0.1, "precondition: Full's and Lite's gains differ");
                expectLessThan(worstDb(switched, lite), 0.01, "after Full -> Lite the gains are Lite's");
                expectGreaterThan(worstDb(switched, full), 0.1, "after Full -> Lite the gains are no longer Full's");
            }
        }

        beginTest("Level lock renders the cab at its placement: modes within 1 dB with a bass-cut cab (High band, Whole rig)");
        {
            for (const bool wholeRig : { false, true })
            {
                const auto label = juce::String(wholeRig ? "Whole rig" : "High band");
                auto processor = makeProcessor(rate, 512);
                setParameter(*processor, ids::limiterOn, 0.0f);
                setParameter(*processor, ids::cabPlacement, wholeRig ? 1.0f : 0.0f);
                expectEquals(processor->loadModel(Slot::ir, bassCutCab(), bassCutCab()), juce::String());
                expectEquals(processor->loadModel(Slot::model, hotTanh(), hotTanh()), juce::String());
                expect(processor->waitForLevelLock(), "Level lock render finished");
                const auto locked = measureSpread(*processor, "bass-cut cab, " + label + ", phrase", true);
                expectLessThan(locked.worstDeviation, 1.0, label);

                // The same rig with the cab left out of Level lock (no cab shadow): what the cab shifts.
                auto blind = makeProcessor(rate, 512);
                setParameter(*blind, ids::limiterOn, 0.0f);
                setParameter(*blind, ids::cabPlacement, wholeRig ? 1.0f : 0.0f);
                expectEquals(blind->loadModel(Slot::ir, bassCutCab()), juce::String());
                expectEquals(blind->loadModel(Slot::model, hotTanh(), hotTanh()), juce::String());
                expect(blind->waitForLevelLock());
                const auto open = measureSpread(*blind, "bass-cut cab left out, " + label + ", phrase", true);
                if (!wholeRig)
                    expectGreaterThan(open.worstDeviation, 2.0, "precondition: the cab shifts the modes, " + label);
            }

            // Loading the cab after the capture: the timer's recompute picks it up (the cab is one of the inputs).
            auto processor = makeProcessor(rate, 512);
            setParameter(*processor, ids::limiterOn, 0.0f);
            expectEquals(processor->loadModel(Slot::model, hotTanh(), hotTanh()), juce::String());
            expect(processor->waitForLevelLock());
            const auto before = processor->getLevelLockGains();
            expectEquals(processor->loadModel(Slot::ir, bassCutCab(), bassCutCab()), juce::String());
            processor->updateLevelLock(true);
            expect(processor->waitForLevelLock());
            logMessage("DI gain " + juce::String(toDb(before.di), 2) + " dB without the cab, "
                       + juce::String(toDb(processor->getLevelLockGains().di), 2) + " dB with it (High band)");
            expectGreaterThan(toDb(processor->getLevelLockGains().di) - toDb(before.di), 2.0,
                              "a High-band cab that cuts the bass raises DI's makeup");
            expectLessThan(measureSpread(*processor, "cab loaded after the capture, phrase", true).worstDeviation, 1.0,
                           "cab loaded after the capture");
        }
    }

    void firstCaptureTests()
    {
        beginTest("DI -> Split on the first capture only; afterwards the mode sticks");
        {
            auto processor = makeProcessor(rate, 512);
            expect(!processor->hasHadCapture());
            expectEquals(processor->loadModel(Slot::model, test_dsp::identity(48000.0)), juce::String());
            expectEquals(getParameter(*processor, ids::mode), (float) ids::modeSplit, "first capture: DI -> Split");
            setMode(*processor, ids::modeDi);
            expectEquals(processor->loadModel(Slot::model, test_dsp::identity(48000.0)), juce::String());
            expectEquals(getParameter(*processor, ids::mode), (float) ids::modeDi, "a second load keeps DI");
            processor->clear(Slot::model);
            setMode(*processor, ids::modeBlend);
            expectEquals(processor->loadModel(Slot::model, test_dsp::identity(48000.0)), juce::String());
            expectEquals(getParameter(*processor, ids::mode), (float) ids::modeBlend, "a load after a clear keeps Blend");

            auto picked = makeProcessor(rate, 512);
            setMode(*picked, ids::modeAmp);
            expectEquals(picked->loadModel(Slot::model, test_dsp::identity(48000.0)), juce::String());
            expectEquals(getParameter(*picked, ids::mode), (float) ids::modeAmp, "only DI switches");
        }

        beginTest("Sessions: the mode restores verbatim; a session saved with no capture switches at its first load");
        {
            const auto modelFile = juce::File(UMBRIEL_EXAMPLE_MODELS).getChildFile("lstm.nam");
            expect(modelFile.existsAsFile(), "precondition: example model");

            // Saved in DI with a capture: reopens in DI, and stays DI when another capture loads.
            juce::MemoryBlock withCapture;
            {
                auto source = makeProcessor(rate, 512);
                expectEquals(source->loadFile(Slot::model, modelFile), juce::String());
                setMode(*source, ids::modeDi);
                source->getStateInformation(withCapture);
            }
            auto restored = makeProcessor(rate, 512);
            restored->setStateInformation(withCapture.getData(), (int) withCapture.getSize());
            expectEquals(getParameter(*restored, ids::mode), (float) ids::modeDi, "restored verbatim");
            expect(restored->getSlotStatus(Slot::model).status == umbriel::state::SlotStatus::loaded, "precondition: restored capture");
            expectEquals(restored->loadModel(Slot::model, test_dsp::identity(48000.0)), juce::String());
            expectEquals(getParameter(*restored, ids::mode), (float) ids::modeDi, "another capture keeps it");

            // Saved in DI with no capture: the first load switches.
            juce::MemoryBlock noCapture;
            makeProcessor(rate, 512)->getStateInformation(noCapture);
            auto fresh = makeProcessor(rate, 512);
            fresh->setStateInformation(noCapture.getData(), (int) noCapture.getSize());
            expectEquals(getParameter(*fresh, ids::mode), (float) ids::modeDi);
            expectEquals(fresh->loadModel(Slot::model, test_dsp::identity(48000.0)), juce::String());
            expectEquals(getParameter(*fresh, ids::mode), (float) ids::modeSplit, "a session without a capture switches");
        }

        beginTest("Sessions from before Mode: a capture played as Split -> Split, no capture -> DI");
        {
            namespace state = umbriel::state;
            const auto withoutMode = [](juce::ValueTree tree)
            {
                for (int i = tree.getNumChildren(); --i >= 0;)
                    if (tree.getChild(i).hasType(state::paramType) && tree.getChild(i).getProperty("id").toString() == ids::mode)
                        tree.removeChild(i, nullptr);
                return tree;
            };
            const auto modeIndex = (size_t) ids::indexOf(ids::mode);
            auto values = state::defaultParamValues();
            values[modeIndex] = (float) ids::modeAmp; // dropped below
            std::array<state::SlotReference, state::numSlots> slots {};
            const auto empty = state::readSession(withoutMode(state::writeSession(values, slots)));
            expectEquals(empty.params[modeIndex], (float) ids::modeDi, "no capture -> DI");
            slots[state::ampSlot] = { { "C:/models/amp.nam", juce::String::repeatedString("a", 64), "amp.nam" },
                                      state::SlotStatus::loaded, state::ModelOrigin::path, {} };
            const auto loaded = state::readSession(withoutMode(state::writeSession(values, slots)));
            expectEquals(loaded.params[modeIndex], (float) ids::modeSplit, "a capture -> Split");
            const auto saved = state::readSession(state::writeSession(values, slots));
            expectEquals(saved.params[modeIndex], (float) ids::modeAmp, "a saved mode is kept");

            // The checked-in schema-1 fixture (A2 + cab, saved before Mode).
            juce::MemoryBlock blob;
            const auto fixture = juce::File(UMBRIEL_STATE_FIXTURES).getChildFile("session-schema1.bin");
            expect(fixture.loadFileAsData(blob), "precondition: fixture");
            state::Session session;
            expect(state::readBlob(blob.getData(), (int) blob.getSize(), session));
            expectEquals(session.params[modeIndex], (float) ids::modeSplit, "schema-1 fixture with a capture -> Split");
        }
    }

    // Plays a tone at f, changes something at `at` seconds, and returns the output.
    template <typename Change>
    std::vector<float> transition(UmbrielProcessor& processor, double f, Change&& change, double at = 0.3,
                                  double total = 0.6)
    {
        const auto tone = test_signals::sine(rate, f, (size_t) (total * rate), 0.25f);
        bool changed = false;
        return renderWith(processor, tone, { 64 },
                          [&](int, size_t position)
                          {
                              if (!changed && position >= (size_t) (at * rate))
                              {
                                  change();
                                  changed = true;
                              }
                          })
            .output;
    }

    struct Dip
    {
        double deepestDb = 0.0, peakDb = 0.0;
    };

    // Deepest and highest point of the tone's envelope over [at, at + 0.08 s), against the level before `at`.
    static Dip dipOf(const std::vector<float>& out, double f, double at = 0.3)
    {
        const auto envelope = envelopeAt(out, rate, f);
        double before = 0.0;
        const auto a = (size_t) ((at - 0.05) * rate), b = (size_t) ((at - 0.01) * rate);
        for (size_t i = a; i < b; ++i)
            before += envelope[i];
        before /= (double) (b - a);
        Dip d;
        double lo = 1.0e9, hi = 0.0;
        for (size_t i = (size_t) (at * rate); i < (size_t) ((at + 0.08) * rate); ++i)
        {
            lo = std::min(lo, envelope[i]);
            hi = std::max(hi, envelope[i]);
        }
        d.deepestDb = toDb(lo / before);
        d.peakDb = toDb(hi / before);
        return d;
    }

    void crossfadeTests()
    {
        beginTest("Mode crossfades (40 ms): no dip at Split beyond 3 dB, no click, no silent block (identity capture, LR4)");
        {
            constexpr double splitHz = 150.0;
            double worst = 0.0, highest = 0.0;
            for (int from = 0; from < 4; ++from)
                for (int to = 0; to < 4; ++to)
                {
                    if (from == to)
                        continue;
                    auto processor = makeProcessor(rate, 64);
                    expectEquals(processor->loadModel(Slot::model, test_dsp::identity(48000.0)), juce::String());
                    setNeutral(*processor);
                    setMode(*processor, from);
                    render(*processor, std::vector<float>((size_t) (0.1 * rate), 0.0f), { 64 });
                    const auto out = transition(*processor, splitHz, [&] { setMode(*processor, to); });
                    const auto dip = dipOf(out, splitHz);
                    const auto label = juce::String(modeNames[from]) + " -> " + modeNames[to];
                    worst = std::min(worst, dip.deepestDb);
                    highest = std::max(highest, dip.peakDb);
                    expectGreaterThan(dip.deepestDb, -3.0, "dip at Split, " + label);
                    expectLessThan(dip.peakDb, 1.5, "bump, " + label);

                    // A 1 kHz tone: no step larger than the tone's own (allowing the bump), no quiet block.
                    auto clicks = makeProcessor(rate, 64);
                    expectEquals(clicks->loadModel(Slot::model, test_dsp::identity(48000.0)), juce::String());
                    setNeutral(*clicks);
                    setMode(*clicks, from);
                    render(*clicks, std::vector<float>((size_t) (0.1 * rate), 0.0f), { 64 });
                    const auto tone = transition(*clicks, 1000.0, [&] { setMode(*clicks, to); });
                    const auto at = (size_t) (0.3 * rate);
                    const float steady = maxStep(tone, at - (size_t) (0.1 * rate), at);
                    expectLessThan(maxStep(tone, at, at + (size_t) (0.1 * rate)), 1.2f * steady, "click, " + label);
                    expectGreaterThan(minBlockRms(tone, at, at + (size_t) (0.1 * rate), 64), 0.5 * 0.25 / std::sqrt(2.0),
                                      "silent block, " + label);
                }
            logMessage("Mode changes at Split (LR4): deepest " + juce::String(worst, 2) + " dB, highest "
                       + juce::String(highest, 2) + " dB mid-fade");

        }

        beginTest("Mode crossfades inside the amp band (2 kHz) and at LR2 (150 Hz and 2 kHz): no dip beyond 3 dB");
        {
            // At LR2 the capture takes the crossover's inverted high band, the same polarity as LR2's full-range allpass
            // above Split, so no mode change sweeps the amp band through zero. (With the inversion after the capture,
            // Split -> Amp at LR2 cancelled a 2 kHz tone completely mid-fade.) DI -> Amp starts from the band shapes DI
            // kept from Split.
            struct Case
            {
                bool lr4;
                double hz;
            };
            for (const Case c : { Case { false, 150.0 }, Case { false, 2000.0 }, Case { true, 2000.0 } })
            {
                double worst = 0.0, highest = 0.0;
                juce::String worstLabel;
                for (int from = 0; from < 4; ++from)
                    for (int to = 0; to < 4; ++to)
                    {
                        if (from == to)
                            continue;
                        auto processor = makeProcessor(rate, 64);
                        expectEquals(processor->loadModel(Slot::model, test_dsp::identity(48000.0)), juce::String());
                        setNeutral(*processor);
                        setParameter(*processor, ids::splitSlope, c.lr4 ? 1.0f : 0.0f);
                        setMode(*processor, from);
                        render(*processor, std::vector<float>((size_t) (0.1 * rate), 0.0f), { 64 });
                        const auto dip = dipOf(transition(*processor, c.hz, [&] { setMode(*processor, to); }), c.hz);
                        const auto label = juce::String(c.lr4 ? "LR4 " : "LR2 ") + juce::String(c.hz, 0) + " Hz, "
                                           + modeNames[from] + " -> " + modeNames[to];
                        if (dip.deepestDb < worst)
                        {
                            worst = dip.deepestDb;
                            worstLabel = label;
                        }
                        highest = std::max(highest, dip.peakDb);
                        expectGreaterThan(dip.deepestDb, -3.0, "dip, " + label);
                        expectLessThan(dip.peakDb, 1.5, "bump, " + label);
                    }
                logMessage(juce::String(c.lr4 ? "LR4 " : "LR2 ") + juce::String(c.hz, 0) + " Hz, all 12 mode changes: deepest "
                           + juce::String(worst, 2) + " dB (" + worstLabel + "), highest " + juce::String(highest, 2) + " dB");
            }
        }

        beginTest("Known limit, bound: a Slope change flips the polarity above Split, so it dips there for at most 10 ms");
        {
            // LR2's allpass (and band) is -1 well above Split, LR4's +1: the 20 ms slope crossfade passes through a null
            // there. Bound: below -6 dB for at most 11 ms (theory 10 ms for |1 - 2k|), never below -4 dB at Split
            // (-3.01 dB in theory at the midpoint, -3.5 dB measured), within 0.5 dB at 50 Hz, and back to the same level
            // after. Checked on the DI path (no capture; it didn't depend on Slope before N11b) and in Split with a
            // capture, both directions.
            for (const bool withCapture : { false, true })
                for (const bool toLr2 : { true, false })
                {
                    struct Probe
                    {
                        double hz, floorDb, maxMsBelow6;
                    };
                    for (const Probe probe : { Probe { 2000.0, -200.0, 11.0 }, Probe { 150.0, -4.0, 0.0 },
                                               Probe { 50.0, -0.5, 0.0 } })
                    {
                        auto processor = makeProcessor(rate, 64);
                        setNeutral(*processor);
                        if (withCapture)
                            expectEquals(processor->loadModel(Slot::model, test_dsp::identity(48000.0)), juce::String());
                        setParameter(*processor, ids::splitSlope, toLr2 ? 1.0f : 0.0f);
                        render(*processor, std::vector<float>((size_t) (0.1 * rate), 0.0f), { 64 });
                        const auto out = transition(*processor, probe.hz,
                                                    [&] { setParameter(*processor, ids::splitSlope, toLr2 ? 0.0f : 1.0f); });
                        const auto envelope = envelopeAt(out, rate, probe.hz);
                        double before = 0.0, after = 0.0;
                        for (size_t i = (size_t) (0.25 * rate); i < (size_t) (0.29 * rate); ++i)
                            before += envelope[i] / (0.04 * rate);
                        for (size_t i = (size_t) (0.5 * rate); i < (size_t) (0.54 * rate); ++i)
                            after += envelope[i] / (0.04 * rate);
                        double deepest = 1.0e9;
                        size_t below6 = 0;
                        for (size_t i = (size_t) (0.3 * rate); i < (size_t) (0.4 * rate); ++i)
                        {
                            deepest = std::min(deepest, envelope[i]);
                            below6 += toDb(envelope[i] / before) < -6.0 ? 1 : 0;
                        }
                        const double ms = 1000.0 * (double) below6 / rate;
                        const auto label = juce::String(withCapture ? "Split, " : "DI path, ")
                                           + (toLr2 ? "LR4 -> LR2, " : "LR2 -> LR4, ") + juce::String(probe.hz, 0) + " Hz";
                        logMessage("Slope change, " + label + ": deepest " + juce::String(toDb(deepest / before), 2)
                                   + " dB, below -6 dB for " + juce::String(ms, 2) + " ms");
                        expectGreaterThan(toDb(deepest / before), probe.floorDb, "dip depth, " + label);
                        expectLessOrEqual(ms, probe.maxMsBelow6 + 1.0e-9, "dip length, " + label);
                        expectWithinAbsoluteError(toDb(after / before), 0.0, 0.1, "level after, " + label);
                    }
                }
        }

        beginTest("Capture load and clear: DI <-> Split without a dip at Split (identity capture)");
        {
            for (const bool load : { true, false })
            {
                auto processor = makeProcessor(rate, 64);
                setNeutral(*processor);
                if (!load)
                    expectEquals(processor->loadModel(Slot::model, test_dsp::identity(48000.0)), juce::String());
                render(*processor, std::vector<float>((size_t) (0.1 * rate), 0.0f), { 64 });
                const auto out = transition(*processor, 150.0,
                                            [&]
                                            {
                                                if (load)
                                                    processor->loadModel(Slot::model, test_dsp::identity(48000.0));
                                                else
                                                    processor->clear(Slot::model);
                                            });
                const auto dip = dipOf(out, 150.0);
                logMessage(juce::String(load ? "Capture load" : "Capture clear") + " at Split 150 Hz: deepest "
                           + juce::String(dip.deepestDb, 2) + " dB, highest " + juce::String(dip.peakDb, 2) + " dB");
                expectGreaterThan(dip.deepestDb, -3.0, load ? "load" : "clear");
            }
        }

        beginTest("A mode change takes 40 ms (10-90 % in 32 ms on a linear ramp)");
        {
            auto processor = makeProcessor(rate, 64);
            expectEquals(processor->loadModel(Slot::model, test_dsp::gain(48000.0, 2.0f)), juce::String());
            setNeutral(*processor);
            setMode(*processor, ids::modeDi);
            render(*processor, std::vector<float>((size_t) (0.1 * rate), 0.0f), { 64 });
            const auto out = transition(*processor, 1000.0, [&] { setMode(*processor, ids::modeAmp); });
            const auto envelope = envelopeAt(out, rate, 1000.0);
            const double lo = 0.25, hi = 0.5;
            size_t t10 = 0, t90 = 0;
            for (size_t i = (size_t) (0.29 * rate); i < (size_t) (0.45 * rate); ++i)
            {
                if (t10 == 0 && envelope[i] >= lo + 0.1 * (hi - lo))
                    t10 = i;
                if (t90 == 0 && envelope[i] >= lo + 0.9 * (hi - lo))
                    t90 = i;
            }
            const double ms = 1000.0 * (double) (t90 - t10) / rate;
            logMessage("DI -> Amp (+6 dB capture): 10-90 % in " + juce::String(ms, 2) + " ms");
            expectWithinAbsoluteError(ms, 32.0, 2.5, "40 ms linear crossfade");
        }
    }

    void safetyTests()
    {
        beginTest("Automation fuzz: mode, Blend, Level lock, Clean LPF, Amp HPF every block: no allocation, no NaN");
        {
            for (const double hostRate : { 44100.0, 48000.0, 96000.0 })
            {
                auto processor = makeProcessor(hostRate, 256);
                expectEquals(processor->loadModel(Slot::model, test_dsp::identity(44100.0), test_dsp::identity(44100.0)),
                             juce::String());
                std::mt19937 rng(7);
                std::uniform_real_distribution<float> unit(0.0f, 1.0f);
                const auto input = test_signals::bandLimitedNoise(hostRate, 12000.0, (size_t) (1.5 * hostRate));
                const auto result = renderWith(*processor, input, { 256, 17, 64 },
                                               [&](int block, size_t)
                                               {
                                                   setMode(*processor, (int) (unit(rng) * 3.999f));
                                                   setParameter(*processor, ids::blend, 100.0f * unit(rng));
                                                   setParameter(*processor, ids::levelLock, unit(rng) > 0.5f ? 1.0f : 0.0f);
                                                   setParameter(*processor, ids::cleanLpf, 60.0f + 990.0f * unit(rng));
                                                   setParameter(*processor, ids::ampHpf, 25.0f + 475.0f * unit(rng));
                                                   if (block % 7 == 0)
                                                   {
                                                       setParameter(*processor, ids::drive, -24.0f + 48.0f * unit(rng));
                                                       processor->updateLevelLock(true); // renders on the worker meanwhile
                                                   }
                                               });
                expectEquals(result.allocations, 0, "allocations at " + juce::String(hostRate));
                expect(allFinite(result.output), "finite at " + juce::String(hostRate));
                expect(processor->waitForLevelLock());
            }
        }

        beginTest("Chunk invariance in Blend mode with Clean LPF, Amp HPF and Level lock gains");
        {
            const auto input = test_signals::bandLimitedNoise(rate, 12000.0, (size_t) (0.8 * rate), 3);
            std::vector<std::vector<float>> outputs;
            for (const auto& pattern : std::vector<std::vector<int>> { { 512 }, { 17 }, { 1024 }, { 1, 17, 64, 511, 300, 2 } })
            {
                auto processor = makeProcessor(rate, *std::max_element(pattern.begin(), pattern.end()));
                expectEquals(processor->loadModel(Slot::model, hotTanh(), hotTanh()), juce::String());
                expect(processor->waitForLevelLock());
                setMode(*processor, ids::modeBlend);
                setParameter(*processor, ids::blend, 30.0f);
                setParameter(*processor, ids::cleanLpf, 400.0f);
                setParameter(*processor, ids::ampHpf, 80.0f);
                outputs.push_back(render(*processor, input, pattern).output);
            }
            for (size_t k = 1; k < outputs.size(); ++k)
            {
                double worst = 0.0;
                for (size_t i = 0; i < outputs[0].size(); ++i)
                    worst = std::max(worst, (double) std::abs(outputs[k][i] - outputs[0][i]));
                expectLessThan(toDb(worst), -120.0, "pattern " + juce::String((int) k));
            }
            expectGreaterThan(rms(outputs[0]), 0.01, "precondition: signal");
        }

        beginTest("Latency: unchanged by mode, Blend and Level lock at 44.1/48/96 kHz; measured = reported in each mode");
        {
            for (const double hostRate : { 44100.0, 48000.0, 96000.0 })
            {
                auto processor = makeProcessor(hostRate, 256);
                expectEquals(processor->loadModel(Slot::model, test_dsp::identity(44100.0), test_dsp::identity(44100.0)),
                             juce::String());
                const int reported = processor->getLatencySamples();
                setNeutral(*processor);
                for (int mode = 0; mode < 4; ++mode)
                {
                    setMode(*processor, mode);
                    for (const float blend : { 0.0f, 50.0f, 100.0f })
                        for (const float lock : { 0.0f, 1.0f })
                        {
                            setParameter(*processor, ids::blend, blend);
                            setParameter(*processor, ids::levelLock, lock);
                            render(*processor, std::vector<float>(256, 0.0f), { 256 });
                            expectEquals(processor->getLatencySamples(), reported, "latency unchanged");
                        }
                    setParameter(*processor, ids::blend, mode == ids::modeBlend ? 100.0f : 50.0f);
                    render(*processor, std::vector<float>((size_t) (0.1 * hostRate), 0.0f), { 256 });
                    const auto probe = test_signals::bandLimitedNoise(hostRate, 18000.0, (size_t) (0.5 * hostRate));
                    const auto estimate = test_signals::estimateDelay(probe, render(*processor, probe, { 256 }).output, 2048);
                    const auto label = juce::String(hostRate) + " Hz, " + modeNames[mode];
                    logMessage("Latency " + label + ": reported " + juce::String(reported) + ", measured "
                               + juce::String(estimate.delay, 2));
                    expectGreaterThan(estimate.correlation, 0.8, "precondition: correlation, " + label);
                    expectWithinAbsoluteError(estimate.delay, (double) reported, 1.0, label);
                }
            }
        }
    }
};

static ModeTests modeTests;
