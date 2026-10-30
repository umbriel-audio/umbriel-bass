// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

// Auto-align (N13): the processor fits the phase correction off the audio thread when a capture loads and the split
// path applies it. Proven on the real processor: a capture with a known phase problem notches deeply uncorrected and
// not after the fit (grid Splits, between them, both slopes); dragging Split and flipping structures doesn't click; the
// capture is heard from its first block and the fit crossfades in; failures fall back and say Check; manual controls
// seed from the auto values and stick; Re-align returns to Auto; a session restores its fit bit-identically without
// probing; re-fit triggers and the debounce; automation fuzz without allocation or NaN; chunk invariance; latency;
// and the real captures (A2, wavenet) at Split 150 Hz.

#include <algorithm>
#include <atomic>
#include <cmath>
#include <complex>
#include <utility>
#include <limits>
#include <memory>
#include <random>
#include <thread>
#include <vector>

#include <juce_audio_processors/juce_audio_processors.h>

#include "AllocationTracker.h"
#include "NamModel.h"
#include "PluginProcessor.h"
#include "analysis/Alignment.h"
#include "dsp/Alignment.h"
#include "engine/AutoAlign.h"
#include "state/ParamIds.h"
#include "state/SessionState.h"
#include "ui/MainPanel.h"
#include "ui/UiModel.h"

#if defined(__has_feature)
    #if __has_feature(address_sanitizer) || __has_feature(realtime_sanitizer)
        #define UMBRIEL_SANITIZED_BUILD 1
    #endif
#endif
#ifndef UMBRIEL_SANITIZED_BUILD
    #define UMBRIEL_SANITIZED_BUILD 0
#endif

namespace
{
namespace ids = umbriel::params;
namespace aa = engine::autoalign;
using Slot = UmbrielProcessor::Slot;
using Chip = UmbrielProcessor::AlignChip;
constexpr double fs = 48000.0;
constexpr int block = 512;
// The deepest cancellation the summed bands may show within Split +-1 octave once aligned (the Locked limit).
constexpr double alignedBoundDb = 1.5;
// What the uncorrected test capture must notch at least (the precondition: there is a phase problem to fix).
constexpr double uncorrectedMinDb = 6.0;

// A capture whose amp path has a known phase problem: amp polarity inverted, delayed by whole samples and through a
// 2nd-order (or 1st-order) allpass. Linear, so the bands' responses add exactly. Optionally produces NaN (a shadow that
// breaks).
class KnownPhase : public nam::DSP
{
public:
    KnownPhase(bool invertToUse, int delayToUse, double allpassHz, double allpassQ, bool nanToUse = false,
               bool firstOrderToUse = false)
        : nam::DSP(1, 1, fs), history((size_t) std::max(1, delayToUse), 0.0f), delay(delayToUse),
          invert(invertToUse), allpassOn(allpassHz > 0.0), nan(nanToUse), firstOrder(firstOrderToUse)
    {
        allpass1.prepare(fs, 1 << 16);
        allpass1.setCornerHz(allpassOn ? allpassHz : 100.0);
        allpass1.snapToTarget();
        allpass.prepare(fs, 1 << 16);
        allpass.setCornerHz(allpassOn ? allpassHz : 100.0);
        allpass.setQ(allpassQ);
        allpass.snapToTarget();
    }

    void Reset(const double sampleRate, const int maxBufferSize) override
    {
        nam::DSP::Reset(sampleRate, maxBufferSize);
        std::fill(history.begin(), history.end(), 0.0f);
        position = 0;
        allpass.reset();
        allpass1.reset();
    }

    void process(NAM_SAMPLE** input, NAM_SAMPLE** output, const int numFrames) override
    {
        for (int i = 0; i < numFrames; ++i)
        {
            const float x = input[0][i];
            float y = x;
            if (delay > 0)
            {
                y = history[position];
                history[position] = x;
                position = (position + 1) % history.size();
            }
            output[0][i] = y;
        }
        if (allpassOn && firstOrder)
            allpass1.process(output[0], numFrames);
        else if (allpassOn)
            allpass.process(output[0], numFrames);
        for (int i = 0; i < numFrames; ++i)
            output[0][i] = nan ? std::numeric_limits<float>::quiet_NaN() : (invert ? -output[0][i] : output[0][i]);
    }

private:
    std::vector<float> history;
    size_t position = 0;
    int delay;
    bool invert, allpassOn, nan, firstOrder;
    umbriel::dsp::Allpass2 allpass;
    umbriel::dsp::Allpass1 allpass1;
};

// The test capture: inverted, 6 samples (0.125 ms) late and through an allpass at 3 kHz, Q 0.8, so it is misaligned
// by 140-180 degrees around every Split from 50 to 1000 Hz (14 dB or more of cancellation uncorrected).
std::unique_ptr<NamModel> problemCapture(bool nan = false)
{
    return NamModel::fromDsp(std::make_unique<KnownPhase>(true, 6, 3000.0, 0.8, nan), "test known phase");
}

// A capture whose fit needs a 2nd-order allpass at every Split: inverted, 0.5 ms late (24 samples), through an allpass
// at 200 Hz, Q 0.9. Neighbouring grid fits differ in allpass corner and Q, so dragging Split and changing slope glide
// them.
std::unique_ptr<NamModel> allpassCapture()
{
    return NamModel::fromDsp(std::make_unique<KnownPhase>(true, 24, 200.0, 0.9), "test allpass phase");
}

// A capture whose exact correction is a 1st-order allpass on the clean band: 0.25 ms late (12 samples), through a 1st-order
// allpass at 150 Hz (140-175 degrees off from Split 250 Hz up).
std::unique_ptr<NamModel> allpass1Capture()
{
    return NamModel::fromDsp(std::make_unique<KnownPhase>(false, 12, 150.0, 0.0, false, true), "test 1st-order allpass phase");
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

// A processor for measuring the band sum: linear settings (no Low Glue, Comp, EQ or limiter), patient fits.
std::unique_ptr<UmbrielProcessor> makeProcessor(double rate = fs, int blockSize = block)
{
    auto processor = std::make_unique<UmbrielProcessor>();
    processor->setAutoAlignTimeoutForTesting(600.0); // Debug fits ~10x slower; only the timeout test times out
    processor->setRateAndBufferSizeDetails(rate, blockSize);
    processor->prepareToPlay(rate, blockSize);
    setParameter(*processor, ids::lowGlue, 0.0f);
    setParameter(*processor, ids::limiterOn, 0.0f);
    setParameter(*processor, ids::eqOn, 0.0f);
    return processor;
}

void process(UmbrielProcessor& processor, std::vector<float>& io)
{
    juce::AudioBuffer<float> buffer(2, block);
    juce::MidiBuffer midi;
    for (size_t start = 0; start < io.size(); start += (size_t) block)
    {
        const int n = (int) std::min<size_t>((size_t) block, io.size() - start);
        buffer.setSize(2, n, false, false, true);
        buffer.clear();
        buffer.copyFrom(0, 0, io.data() + start, n);
        processor.processBlock(buffer, midi);
        std::copy_n(buffer.getReadPointer(0), n, io.begin() + (std::ptrdiff_t) start);
    }
}

void settle(UmbrielProcessor& processor, double seconds = 0.3)
{
    std::vector<float> silence((size_t) (seconds * fs), 0.0f);
    process(processor, silence);
}

// A multi-sine "bass" that is never silent in any block: 55, 110, 330 and 990 Hz.
std::vector<float> multiSine(size_t length, double offsetSamples = 0.0)
{
    std::vector<float> x(length);
    for (size_t i = 0; i < length; ++i)
    {
        const double t = ((double) i + offsetSamples) / fs;
        x[i] = (float) (0.06 * (std::sin(2.0 * umbriel::dsp::pi * 55.0 * t) + std::sin(2.0 * umbriel::dsp::pi * 110.0 * t)
                                + std::sin(2.0 * umbriel::dsp::pi * 330.0 * t)
                                + std::sin(2.0 * umbriel::dsp::pi * 990.0 * t)));
    }
    return x;
}

double rmsDb(const float* x, int n)
{
    double sum = 0.0;
    for (int i = 0; i < n; ++i)
        sum += (double) x[i] * x[i];
    return n > 0 && sum > 0.0 ? 10.0 * std::log10(sum / n) : -300.0;
}

// The processor's response, one sweep at the calibrated level (-12 dBFS) through the whole plugin.
umbriel::analysis::Measurement measureProcessor(UmbrielProcessor& processor)
{
    umbriel::analysis::ProbeSettings single;
    single.ladderStepDb = 0.0;
    single.quietOffsetDb = 0.0;
    single.timeoutSeconds = 600.0;
    single.blockSize = block;
    juce::AudioBuffer<float> buffer(2, block);
    juce::MidiBuffer midi;
    return umbriel::analysis::measure(
        [&](const float* in, float* out, int n)
        {
            buffer.setSize(2, n, false, false, true);
            buffer.clear();
            buffer.copyFrom(0, 0, in, n);
            processor.processBlock(buffer, midi);
            std::copy_n(buffer.getReadPointer(0), n, out);
        },
        single);
}

struct Notch
{
    double db = std::numeric_limits<double>::quiet_NaN();
    double hz = 0.0;
};

struct Bands
{
    umbriel::analysis::Measurement clean, amp;
    bool valid() const { return clean.valid && amp.valid; }
};

// The clean band (C) and the amp band (A) measured on their own through the plugin (the other band's level at -inf).
// The bands are linear here, so their sum is what the plugin plays.
Bands measureBands(UmbrielProcessor& processor)
{
    Bands bands;
    setParameter(processor, ids::ampLevel, -37.0f);
    settle(processor);
    bands.clean = measureProcessor(processor);
    setParameter(processor, ids::ampLevel, 0.0f);
    setParameter(processor, ids::cleanLevel, -37.0f);
    settle(processor);
    bands.amp = measureProcessor(processor);
    setParameter(processor, ids::cleanLevel, 0.0f);
    settle(processor);
    return bands;
}

// The cancellation loss 20 log10((|C| + |A|) / |C + A|) within Split +-1 octave.
Notch bandNotch(UmbrielProcessor& processor, double splitHz)
{
    const auto bands = measureBands(processor);
    const auto& clean = bands.clean;
    const auto& amp = bands.amp;
    Notch notch;
    if (!bands.valid())
        return notch;
    double maxSum = 0.0;
    for (size_t i = 0; i < clean.hz.size(); ++i)
        maxSum = std::max(maxSum, std::abs(clean.response[i]) + std::abs(amp.response[i]));
    notch.db = 0.0;
    for (size_t i = 0; i < clean.hz.size(); ++i)
    {
        const double f = clean.hz[i];
        const double sum = std::abs(clean.response[i]) + std::abs(amp.response[i]);
        if (f < 0.5 * splitHz || f > 2.0 * splitHz || sum <= 1.0e-6 * maxSum)
            continue;
        const double loss = 20.0 * std::log10(sum / std::max(std::abs(clean.response[i] + amp.response[i]), 1.0e-15));
        if (loss > notch.db)
        {
            notch.db = loss;
            notch.hz = f;
        }
    }
    return notch;
}

// Manual neutral (no correction) or all Auto. The Auto flags first: turning Manual seeds the value from the auto one,
// and the values written after it play.
void setManualNeutral(UmbrielProcessor& processor, bool manual)
{
    setParameter(processor, ids::alignPolarity, (float) (manual ? ids::alignPolarityNormal : ids::alignPolarityAuto));
    setParameter(processor, ids::alignRotateAuto, manual ? 0.0f : 1.0f);
    setParameter(processor, ids::alignDelayAuto, manual ? 0.0f : 1.0f);
    setParameter(processor, ids::alignRotate, 0.0f);
    setParameter(processor, ids::alignDelay, 0.0f);
}

juce::String describe(const aa::Correction& c)
{
    juce::String s;
    s << (c.invertAmp ? "inv" : "norm") << ", delay " << juce::String(c.cleanDelayMs, 4) << " ms";
    if (c.allpass != aa::AllpassType::none)
        s << ", AP" << (c.allpass == aa::AllpassType::firstOrder ? "1" : "2") << (c.allpassOnAmp ? " amp " : " clean ")
          << juce::String(c.allpassHz, 1) << " Hz Q " << juce::String(c.allpassQ, 3);
    return s;
}

// Largest |second difference| of a signal: a click shows as a spike far above a smooth signal's.
double maxSecondDifference(const std::vector<float>& x, size_t from, size_t* where = nullptr)
{
    double worst = 0.0;
    for (size_t i = std::max<size_t>(from, 2); i < x.size(); ++i)
    {
        const double d = std::abs((double) x[i] - 2.0 * x[i - 1] + x[i - 2]);
        if (d > worst && where != nullptr)
            *where = i;
        worst = std::max(worst, d);
    }
    return worst;
}

std::vector<float> render(UmbrielProcessor& processor, const std::vector<float>& input, const std::vector<int>& pattern,
                          int* allocations = nullptr)
{
    std::vector<float> out(input.size());
    juce::AudioBuffer<float> buffer(2, *std::max_element(pattern.begin(), pattern.end()));
    juce::MidiBuffer midi;
    size_t position = 0;
    for (size_t k = 0; position < input.size(); ++k)
    {
        const int n = (int) std::min<size_t>((size_t) pattern[k % pattern.size()], input.size() - position);
        buffer.setSize(2, n, false, false, true);
        buffer.clear();
        buffer.copyFrom(0, 0, input.data() + position, n);
        alloc_tracker::begin();
        processor.processBlock(buffer, midi);
        const int count = alloc_tracker::end();
        if (allocations != nullptr)
            *allocations += count;
        std::copy_n(buffer.getReadPointer(0), n, out.begin() + (std::ptrdiff_t) position);
        position += (size_t) n;
    }
    return out;
}

// arg(A / C) in degrees at the analysis bin nearest hz: how far the clean band lags the amp band (negative: the amp
// band lags).
double relativePhaseDeg(const Bands& bands, double hz)
{
    size_t best = 0;
    for (size_t i = 0; i < bands.clean.hz.size(); ++i)
        if (std::abs(std::log(bands.clean.hz[i] / hz)) < std::abs(std::log(bands.clean.hz[best] / hz)))
            best = i;
    return std::arg(bands.amp.response[best] / bands.clean.response[best]) * 180.0 / umbriel::dsp::pi;
}

double wrapDegrees(double d)
{
    d = std::fmod(d + 180.0, 360.0);
    return (d < 0.0 ? d + 360.0 : d) - 180.0;
}

// Tones at 93.75, 187.5 and 375 Hz: whole periods in every 512-sample block, so a block's RMS doesn't depend on the
// tones' phases (an allpass leaves it unchanged); only a real dip moves it.
constexpr int toneBlock = 512;
std::vector<float> periodicTones(size_t length)
{
    std::vector<float> x(length);
    for (size_t i = 0; i < length; ++i)
    {
        const double n = (double) (i % (size_t) toneBlock) / toneBlock;
        x[i] = (float) (0.08 * (std::sin(2.0 * umbriel::dsp::pi * n) + std::sin(2.0 * umbriel::dsp::pi * 2.0 * n)
                                + std::sin(2.0 * umbriel::dsp::pi * 4.0 * n)));
    }
    return x;
}

// The lowest per-block RMS (dB) of each band while a Stage sweeps Phase rotate over `from` -> `to` degrees at hz,
// relative to the input's, with that band alone fed the tones. Catches a structure crossfade between two chains that
// cancel each other mid-fade.
std::pair<double, double> stageSweepDips(const aa::Correction& base, double from, double to, double hz)
{
    const auto input = periodicTones((size_t) fs);
    const double inputDb = rmsDb(input.data(), toneBlock);
    double dips[2] { 0.0, 0.0 };
    for (const int band : { 0, 1 })
    {
        aa::Stage stage;
        stage.prepare(fs, toneBlock, aa::withRotation(base, from, hz, fs));
        std::vector<float> clean(toneBlock), amp(toneBlock);
        const auto blocks = (int) (input.size() / toneBlock);
        for (int k = 0; k < blocks; ++k)
        {
            const double t = std::clamp(((double) k / blocks - 0.25) / 0.5, 0.0, 1.0); // sweep over the middle half
            stage.setTarget(aa::withRotation(base, from + t * (to - from), hz, fs));
            const float* x = input.data() + (size_t) k * toneBlock;
            std::copy_n(x, toneBlock, band == 0 ? clean.begin() : amp.begin());
            std::fill(band == 0 ? amp.begin() : clean.begin(), band == 0 ? amp.end() : clean.end(), 0.0f);
            stage.process(clean.data(), amp.data(), toneBlock);
            if (k > 2) // past the allpass's start from rest
                dips[band] = std::min(dips[band], rmsDb(band == 0 ? clean.data() : amp.data(), toneBlock) - inputDb);
        }
    }
    return { dips[0], dips[1] };
}

// A mono float32 WAV IR (a decaying cosine), for a cab loaded from a file.
juce::File writeIr(const juce::File& file, int numSamples)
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
    out.writeInt((int) fs);
    out.writeInt((int) fs * 4);
    out.writeShort(4);
    out.writeShort(32);
    out.write("data", 4);
    out.writeInt(dataBytes);
    for (int i = 0; i < numSamples; ++i)
        out.writeFloat((float) (std::exp(-i / 40.0) * std::cos(i * 0.07)));
    file.replaceWithData(out.getData(), out.getDataSize());
    return file;
}

// This run's scratch folder (never the user's app data); removed when the tests end.
struct Scratch
{
    juce::File dir = juce::File::getSpecialLocation(juce::File::tempDirectory)
                         .getChildFile("umbriel-autoalign-" + juce::Uuid().toDashedString());
    Scratch() { dir.createDirectory(); }
    ~Scratch() { dir.deleteRecursively(); }
};

const juce::File exampleModels { UMBRIEL_EXAMPLE_MODELS };
const juce::File modelFixtures { UMBRIEL_MODEL_FIXTURES };

class AutoAlignTests : public juce::UnitTest
{
public:
    AutoAlignTests() : juce::UnitTest("Auto-align", "AutoAlign") {}

    void runTest() override
    {
        notchTests();
        allpassNotchTests();
        rotationTests();
        clickTests();
        loadTests();
        failureTests();
        manualTests();
        seedTests();
        latchTests();
        uiSeedTests();
        sessionTests();
        restoreTieTests();
        triggerTests();
        realtimeTests();
        latencyTests();
        realCaptureTests();
    }

private:
    // Loads the problem capture with a shadow for the fit and waits for it; true when a measured fit is in place.
    bool loadProblem(UmbrielProcessor& processor, std::unique_ptr<NamModel> (*make)() = [] { return problemCapture(); })
    {
        expectEquals(processor.loadModel(Slot::model, make(), nullptr, make()), juce::String());
        expect(processor.waitForAutoAlign(), "the fit finishes");
        const auto table = processor.getAlignTable();
        expect(table.valid && table.measured, "precondition: a measured fit is in place");
        return table.valid && table.measured;
    }

    void notchTests()
    {
        beginTest("A known phase problem notches deeply uncorrected and stays within 1.5 dB after the fit (grid, "
                  "between grid points, both slopes)");
        auto processor = makeProcessor();
        if (!loadProblem(*processor))
            return;
        expectEquals((int) getParameter(*processor, ids::mode), ids::modeSplit, "precondition: Split mode");
        const auto grid = umbriel::analysis::splitGrid();
        const std::vector<double> splits { 90.0, grid[3], 250.0, 400.0, std::sqrt(grid[3] * grid[4]),
                                           std::sqrt(grid[5] * grid[6]) };
        double worstAligned = 0.0, mildestUncorrected = 1.0e9;
        for (const double split : splits)
            for (const int slope : { 0, 1 })
            {
                setParameter(*processor, ids::splitFreq, (float) split);
                setParameter(*processor, ids::splitSlope, (float) slope);
                const auto label = juce::String(slope == 1 ? "LR4 " : "LR2 ") + juce::String(split, 1) + " Hz";
                const auto aligned = bandNotch(*processor, split);
                setManualNeutral(*processor, true);
                const auto raw = bandNotch(*processor, split);
                setManualNeutral(*processor, false);
                logMessage("  " + label + ": aligned " + juce::String(aligned.db, 2) + " dB at "
                           + juce::String(aligned.hz, 0) + " Hz, uncorrected " + juce::String(raw.db, 1) + " dB ("
                           + describe(processor->getAutoAlignment()) + ")");
                expect(raw.db > uncorrectedMinDb, label + ": precondition: uncorrected notch " + juce::String(raw.db, 2));
                expect(aligned.db < alignedBoundDb, label + ": aligned notch " + juce::String(aligned.db, 2) + " dB");
                worstAligned = std::max(worstAligned, aligned.db);
                mildestUncorrected = std::min(mildestUncorrected, raw.db);
            }
        logMessage("  worst aligned notch " + juce::String(worstAligned, 2) + " dB; mildest uncorrected "
                   + juce::String(mildestUncorrected, 1) + " dB");
        expect(processor->getAlignChip().chip == Chip::locked, "chip Locked: " + processor->getAlignChip().text);
    }

    void allpassNotchTests()
    {
        beginTest("The allpass part of the correction: captures that need a 2nd-order or a 1st-order allpass notch deeply "
                  "uncorrected and stay within 1.5 dB after the fit (both slopes)");
        struct Case
        {
            const char* name;
            std::unique_ptr<NamModel> (*make)();
            std::vector<double> splits;
        };
        const std::vector<Case> cases { { "AP2 capture", allpassCapture, { 300.0, 400.0, 600.0 } },
                                        { "AP1 capture", allpass1Capture, { 250.0, 400.0, 600.0 } } };
        for (const auto& c : cases)
        {
            auto processor = makeProcessor();
            if (!loadProblem(*processor, c.make))
                return;
            for (const double split : c.splits)
                for (const int slope : { 0, 1 })
                {
                    setParameter(*processor, ids::splitFreq, (float) split);
                    setParameter(*processor, ids::splitSlope, (float) slope);
                    const auto label = juce::String(c.name) + (slope == 1 ? " LR4 " : " LR2 ") + juce::String(split, 0) + " Hz";
                    const auto fitted = processor->getAutoAlignment();
                    expect(fitted.allpass != aa::AllpassType::none,
                           label + ": precondition: the fit uses an allpass (" + describe(fitted) + ")");
                    const auto aligned = bandNotch(*processor, split);
                    setManualNeutral(*processor, true);
                    const auto raw = bandNotch(*processor, split);
                    setManualNeutral(*processor, false);
                    logMessage("  " + label + ": aligned " + juce::String(aligned.db, 2) + " dB, uncorrected "
                               + juce::String(raw.db, 1) + " dB (" + describe(fitted) + ")");
                    expect(raw.db > uncorrectedMinDb, label + ": precondition: uncorrected notch " + juce::String(raw.db, 2));
                    expect(aligned.db < alignedBoundDb, label + ": aligned notch " + juce::String(aligned.db, 2) + " dB");
                }
        }
    }

    void rotationTests()
    {
        beginTest("Phase rotate: seeding round-trips every fitted allpass exactly; each manual family is continuous over "
                  "the whole turn (no dropout crossing 180 or 0 degrees); the amp band lags by the set angle");
        // Round trip: rotationDegrees() of a fitted correction, back through withRotation(), is that correction.
        int roundTrips = 0;
        for (const double hz : { 60.0, 150.0, 400.0 })
            for (const auto type : { aa::AllpassType::firstOrder, aa::AllpassType::secondOrder })
                for (const bool onAmp : { true, false })
                    for (const double corner : { 40.0, 150.0, 900.0 })
                        for (const double q : { 0.5, 0.9, 2.0 })
                        {
                            if (type == aa::AllpassType::firstOrder && q != 0.9)
                                continue;
                            aa::Correction c;
                            c.invertAmp = onAmp;
                            c.cleanDelayMs = 0.3;
                            c.allpass = type;
                            c.allpassOnAmp = onAmp;
                            c.allpassHz = corner;
                            c.allpassQ = type == aa::AllpassType::secondOrder ? q : 0.0;
                            const double degrees = aa::rotationDegrees(c, hz, fs);
                            const auto back = aa::withRotation(c, (double) (float) degrees, hz, fs);
                            const bool same = back.sameStructure(c) && back.allpassQ == c.allpassQ
                                              && std::abs(std::log2(back.allpassHz / c.allpassHz)) < 1.0e-4
                                              && back.cleanDelayMs == c.cleanDelayMs;
                            roundTrips += same ? 1 : 0;
                            expect(same, "round trip at " + juce::String(hz, 0) + " Hz: " + describe(c) + " -> "
                                             + juce::String(degrees, 3) + " deg -> " + describe(back));
                        }
        logMessage("  " + juce::String(roundTrips) + " fitted allpasses round-trip exactly");

        // Every family covers the turn: the rotation it builds reads back as the angle set.
        aa::Correction none, ap1Clean, ap2Amp, ap2Clean;
        ap1Clean.allpass = aa::AllpassType::firstOrder;
        ap1Clean.allpassHz = 150.0;
        ap2Amp.allpass = ap2Clean.allpass = aa::AllpassType::secondOrder;
        ap2Amp.allpassOnAmp = true;
        ap2Amp.allpassHz = ap2Clean.allpassHz = 200.0;
        ap2Amp.allpassQ = ap2Clean.allpassQ = 0.9;
        const std::vector<std::pair<const char*, aa::Correction>> families {
            { "none (AP1 on the amp band)", none }, { "AP1 clean", ap1Clean }, { "AP2 amp", ap2Amp }, { "AP2 clean", ap2Clean }
        };
        for (const auto& [name, base] : families)
        {
            double worst = 0.0;
            for (double r = 1.0; r < 359.5; r += 3.5)
                worst = std::max(worst, std::abs(wrapDegrees(aa::rotationDegrees(aa::withRotation(base, r, 150.0, fs), 150.0, fs) - r)));
            expectLessThan(worst, 0.6, juce::String(name) + ": the angle set reads back");
            // A sweep across 180 and across 0/360 never dips either band (each structure crossfade sums alike chains).
            const auto [clean180, amp180] = stageSweepDips(base, 170.0, 190.0, 150.0);
            const auto [clean0, amp0] = stageSweepDips(base, 350.0, 370.0, 150.0);
            logMessage(juce::String("  ") + name + ": read-back error " + juce::String(worst, 3) + " deg; lowest block "
                       "across 180: clean " + juce::String(clean180, 2) + " dB, amp " + juce::String(amp180, 2)
                       + " dB; across 0: clean " + juce::String(clean0, 2) + " dB, amp " + juce::String(amp0, 2) + " dB");
            for (const double dip : { clean180, amp180, clean0, amp0 })
                expectGreaterThan(dip, -1.0, juce::String(name) + ": a band dips during a Phase rotate sweep");
        }

        // Through the processor: the amp band alone while Rotate sweeps 170 -> 190 deg (Manual) never drops out.
        auto processor = makeProcessor();
        if (!loadProblem(*processor))
            return;
        setParameter(*processor, ids::alignRotateAuto, 0.0f); // Manual first (it seeds), then the value
        setParameter(*processor, ids::alignRotate, 170.0f);
        setParameter(*processor, ids::cleanLevel, -37.0f);
        settle(*processor);
        {
            const auto input = periodicTones((size_t) (2.0 * fs));
            const auto blocks = (int) (input.size() / toneBlock);
            juce::AudioBuffer<float> buffer(2, toneBlock);
            juce::MidiBuffer midi;
            std::vector<double> before;
            double lowest = 0.0;
            for (int k = 0; k < blocks; ++k)
            {
                const double t = std::clamp(((double) k / blocks - 0.25) / 0.5, 0.0, 1.0);
                setParameter(*processor, ids::alignRotate, (float) (170.0 + 20.0 * t));
                buffer.clear();
                buffer.copyFrom(0, 0, input.data() + (size_t) k * toneBlock, toneBlock);
                processor->processBlock(buffer, midi);
                const double db = rmsDb(buffer.getReadPointer(0), toneBlock);
                if (k < blocks / 4)
                    before.push_back(db);
                else
                    lowest = k == blocks / 4 ? db : std::min(lowest, db);
            }
            std::sort(before.begin(), before.end());
            const double reference = before[before.size() / 2];
            logMessage("  processor, amp band, Rotate 170 -> 190 deg: lowest block " + juce::String(lowest - reference, 2)
                       + " dB re the median before the sweep");
            expectGreaterThan(lowest - reference, -1.5, "the amp band drops out while Rotate crosses 180 deg");
        }
        setParameter(*processor, ids::cleanLevel, 0.0f);

        // The amp band lags the clean band by the angle set, at Split (the allpass is on the band it should be).
        setParameter(*processor, ids::splitFreq, 150.0f);
        setManualNeutral(*processor, false);
        const double autoPhase = relativePhaseDeg(measureBands(*processor), 150.0);
        for (const float angle : { 90.0f, 270.0f })
        {
            setParameter(*processor, ids::alignRotateAuto, 0.0f);
            setParameter(*processor, ids::alignRotate, angle);
            const double shift = wrapDegrees(relativePhaseDeg(measureBands(*processor), 150.0) - autoPhase);
            logMessage("  Rotate " + juce::String(angle, 0) + " deg: amp band phase " + juce::String(shift, 2)
                       + " deg re Auto at 150 Hz (" + describe(processor->getAppliedAlignment()) + ")");
            expectWithinAbsoluteError(shift, wrapDegrees(-(double) angle), 3.0,
                                      "the amp band lags by " + juce::String(angle, 0) + " deg");
        }
        setManualNeutral(*processor, false);
    }

    void clickTests()
    {
        beginTest("Dragging Split 50 -> 1000 Hz, a slope change and polarity flips don't click");
        auto processor = makeProcessor();
        if (!loadProblem(*processor, allpassCapture))
            return;
        {
            const auto table = processor->getAlignTable();
            for (const int slope : { 1, 0 })
            {
                juce::String fits;
                for (size_t i = 0; i < (size_t) aa::gridSize; ++i)
                    fits << (i > 0 ? " | " : "") << juce::String(table.gridHz[i], 0) << ": "
                         << describe(table.split[2 * i + (size_t) slope]);
                logMessage(juce::String(slope == 1 ? "  LR4 grid: " : "  LR2 grid: ") + fits);
            }
        }
        settle(*processor);
        const auto input = multiSine((size_t) (3.0 * fs));
        const double inputCurvature = maxSecondDifference(input, 0);
        const auto blocks = (int) (input.size() / 64);
        std::vector<float> out(input.size());
        juce::AudioBuffer<float> buffer(2, 64);
        juce::MidiBuffer midi;
        for (int k = 0; k < blocks; ++k)
        {
            const double t = (double) k / blocks;
            // 0..1 s: Split 50 -> 1000 Hz (log); 1 s: LR2; 1.5 s: polarity forced Normal; 2 s: back to Auto; 2..3 s:
            // Split 1000 -> 50 Hz.
            const double split = t < 1.0 / 3.0 ? 50.0 * std::pow(20.0, 3.0 * t)
                                 : t < 2.0 / 3.0 ? 1000.0
                                                 : 1000.0 * std::pow(0.05, 3.0 * (t - 2.0 / 3.0));
            setParameter(*processor, ids::splitFreq, (float) split);
            if (k == blocks / 3)
                setParameter(*processor, ids::splitSlope, 0.0f);
            if (k == blocks / 2)
                setParameter(*processor, ids::alignPolarity, (float) ids::alignPolarityNormal);
            if (k == 2 * blocks / 3)
                setParameter(*processor, ids::alignPolarity, (float) ids::alignPolarityAuto);
            buffer.clear();
            buffer.copyFrom(0, 0, input.data() + (size_t) k * 64, 64);
            processor->processBlock(buffer, midi);
            std::copy_n(buffer.getReadPointer(0), 64, out.begin() + (std::ptrdiff_t) k * 64);
        }
        size_t where = 0;
        const double curvature = maxSecondDifference(out, 64, &where);
        bool finite = true;
        for (const float y : out)
            finite = finite && std::isfinite(y);
        logMessage("  max |2nd difference|: output " + juce::String(curvature, 6) + ", input "
                   + juce::String(inputCurvature, 6) + " (at " + juce::String((double) where / fs, 3) + " s)");
        expect(finite, "no NaN");
        expect(curvature < 6.0 * inputCurvature,
               "a click: |2nd difference| " + juce::String(curvature, 6) + " vs the input's " + juce::String(inputCurvature, 6));
    }

    void loadTests()
    {
        beginTest("The capture plays from its load block on (never a silent block); the fit crossfades in; the chip "
                  "says Measuring, then Locked");
        auto processor = makeProcessor();
        auto input = multiSine((size_t) (0.5 * fs));
        process(*processor, input); // DI, no capture
        expect(processor->getAlignChip().chip == Chip::off, "no capture: chip off");
        expectEquals(processor->loadModel(Slot::model, problemCapture(), nullptr, problemCapture()), juce::String());
        const bool measuringSeen = processor->getAlignChip().chip == Chip::measuring;
        int blocksWhileMeasuring = 0, quietest = 0;
        double quietestDb = 0.0;
        bool fadeSeen = false, finite = true;
        size_t offset = input.size();
        const auto runBlock = [&]
        {
            auto x = multiSine((size_t) block, (double) offset);
            offset += (size_t) block;
            process(*processor, x);
            const double db = rmsDb(x.data(), block);
            if (db < quietestDb || quietest == 0)
            {
                quietestDb = db;
                quietest = 1;
            }
            for (const float y : x)
                finite = finite && std::isfinite(y);
            fadeSeen = fadeSeen || processor->getEngine().isAlignmentFading();
        };
        for (int guard = 0; processor->isAutoAlignBusy() && guard < 200000; ++guard)
        {
            runBlock();
            ++blocksWhileMeasuring;
            juce::Thread::sleep(1);
        }
        expect(processor->waitForAutoAlign(), "the fit finishes");
        for (int k = 0; k < 40; ++k)
            runBlock();
        logMessage("  blocks played while measuring: " + juce::String(blocksWhileMeasuring) + ", quietest block "
                   + juce::String(quietestDb, 1) + " dBFS");
        expect(measuringSeen, "chip Measuring right after the load");
        expectGreaterThan(blocksWhileMeasuring, 0, "precondition: blocks ran while the fit was measuring");
        expect(quietestDb > -34.0, "never a silent or dipping block: quietest " + juce::String(quietestDb, 1) + " dBFS");
        expect(finite, "no NaN");
        expect(fadeSeen, "the fitted correction crossfades in (a structure change: inverted, allpass)");
        const auto applied = processor->getAppliedAlignment();
        const auto fitted = processor->getAutoAlignment();
        expect(applied.invertAmp && fitted.invertAmp && applied.sameStructure(fitted),
               "applied " + describe(applied) + " vs fitted " + describe(fitted));
        expect(!processor->getEngine().isAlignmentFading(), "the crossfade ends");
        expect(processor->getAlignChip().chip == Chip::locked, "chip Locked: " + processor->getAlignChip().text);
    }

    void failureTests()
    {
        beginTest("A fit that fails (a broken shadow, a timeout) plays the fallback, says Check, and never mutes");
        {
            auto processor = makeProcessor();
            expectEquals(processor->loadModel(Slot::model, problemCapture(), nullptr, problemCapture(true)), juce::String());
            expect(processor->waitForAutoAlign());
            const auto table = processor->getAlignTable();
            expect(table.valid && !table.measured, "precondition: the probe failed");
            const auto chip = processor->getAlignChip();
            expect(chip.chip == Chip::check, "chip Check: " + chip.text);
            logMessage("  broken shadow: " + chip.detail);
            expect(chip.detail.contains("without phase correction") && !chip.detail.contains("polarity + delay"),
                   "a failed probe says it plays without correction: " + chip.detail);
            for (const auto& c : table.split)
                expect(c.allpass == aa::AllpassType::none && std::isfinite(c.cleanDelayMs),
                       "fallback is polarity + delay only: " + describe(c));
            auto x = multiSine((size_t) fs);
            process(*processor, x);
            expect(rmsDb(x.data() + (int) fs / 2, (int) fs / 2) > -40.0, "still playing");
        }
        {
            auto processor = makeProcessor();
            processor->setAutoAlignTimeoutForTesting(0.0);
            expectEquals(processor->loadModel(Slot::model, problemCapture(), nullptr, problemCapture()), juce::String());
            expect(processor->waitForAutoAlign());
            const auto table = processor->getAlignTable();
            expect(table.valid && !table.measured, "precondition: timed out");
            const auto chip = processor->getAlignChip();
            expect(chip.chip == Chip::check && chip.detail.contains("timed out"), chip.text + ": " + chip.detail);
        }
        {
            // The probe measures but the grid runs out of time: the fallback is the measurement's broadband polarity +
            // delay (the capture is inverted and about 0.13 ms late at low frequencies), said as such.
            auto processor = makeProcessor();
            processor->setAutoAlignFitTimeoutForTesting(0.0);
            expectEquals(processor->loadModel(Slot::model, problemCapture(), nullptr, problemCapture()), juce::String());
            expect(processor->waitForAutoAlign());
            const auto table = processor->getAlignTable();
            expect(table.valid && !table.measured, "precondition: the grid fell back");
            settle(*processor, 0.1);
            const auto fallback = processor->getAutoAlignment();
            const auto applied = processor->getAppliedAlignment();
            const auto chip = processor->getAlignChip();
            logMessage("  grid timed out: " + describe(fallback) + "; " + chip.text + ": " + chip.detail);
            expect(fallback.invertAmp, "the fallback keeps the measured polarity: " + describe(fallback));
            expect(fallback.cleanDelayMs > 0.05 && fallback.cleanDelayMs < 0.5,
                   "the fallback keeps the measured delay: " + describe(fallback));
            expect(fallback.allpass == aa::AllpassType::none, "no allpass in the fallback");
            expect(applied == fallback, "the fallback plays: " + describe(applied));
            expect(chip.chip == Chip::check && chip.detail.contains("timed out") && chip.detail.contains("polarity + delay"),
                   "the chip says why and what plays: " + chip.detail);
        }
        {
            // A capture with neither a file nor a shadow can't be measured: no probe, plays uncorrected, Check.
            auto processor = makeProcessor();
            const int before = processor->getAlignProbeCount();
            expectEquals(processor->loadModel(Slot::model, problemCapture()), juce::String());
            expect(processor->waitForAutoAlign());
            expectEquals(processor->getAlignProbeCount(), before, "nothing to probe");
            expect(processor->getAlignChip().chip == Chip::check);
            expect(processor->getAppliedAlignment() == aa::Correction {}, "uncorrected");
        }
    }

    void manualTests()
    {
        beginTest("Manual: touching a Phase control seeds it from the auto value (no jump) and it sticks; Re-align "
                  "returns all three to Auto and measures again");
        auto processor = makeProcessor();
        if (!loadProblem(*processor))
            return;
        settle(*processor);
        const auto before = processor->getAppliedAlignment();
        processor->touchAlignControl(UmbrielProcessor::AlignControl::rotate);
        processor->touchAlignControl(UmbrielProcessor::AlignControl::delay);
        processor->touchAlignControl(UmbrielProcessor::AlignControl::polarity);
        expect(getParameter(*processor, ids::alignRotateAuto) < 0.5f && getParameter(*processor, ids::alignDelayAuto) < 0.5f,
               "rotate and delay are Manual");
        expectEquals((int) getParameter(*processor, ids::alignPolarity),
                     before.invertAmp ? ids::alignPolarityInverted : ids::alignPolarityNormal, "polarity seeded");
        expectWithinAbsoluteError((double) getParameter(*processor, ids::alignDelay), before.cleanDelayMs, 0.0006,
                                  "delay seeded");
        settle(*processor, 0.1);
        const auto after = processor->getAppliedAlignment();
        logMessage("  auto " + describe(before) + "; manual " + describe(after) + "; rotate "
                   + juce::String(getParameter(*processor, ids::alignRotate), 2) + " deg");
        expect(after.sameStructure(before), "same structure: " + describe(after));
        expectWithinAbsoluteError(after.cleanDelayMs, before.cleanDelayMs, 0.0006, "no delay jump");
        if (before.allpass != aa::AllpassType::none)
            expectWithinAbsoluteError(std::log2(after.allpassHz / before.allpassHz), 0.0, 0.005, "no allpass jump");
        expect(processor->getAlignChip().chip == Chip::manual, "chip Manual");

        // Sticks: another Split and a re-fit leave the manual values alone.
        const float rotate = getParameter(*processor, ids::alignRotate), delay = getParameter(*processor, ids::alignDelay);
        setParameter(*processor, ids::splitFreq, 250.0f);
        setParameter(*processor, ids::drive, 6.0f);
        processor->updateAutoAlign(true);
        expect(processor->waitForAutoAlign());
        settle(*processor, 0.1);
        expect(getParameter(*processor, ids::alignRotateAuto) < 0.5f && getParameter(*processor, ids::alignDelayAuto) < 0.5f
                   && (int) getParameter(*processor, ids::alignPolarity) != ids::alignPolarityAuto,
               "still Manual after a re-fit");
        expectWithinAbsoluteError(getParameter(*processor, ids::alignRotate), rotate, 1.0e-4f);
        expectWithinAbsoluteError(getParameter(*processor, ids::alignDelay), delay, 1.0e-6f);
        const auto manual = processor->getAppliedAlignment();
        expectWithinAbsoluteError(aa::rotationDegrees(manual, 250.0, fs), (double) rotate, 0.05,
                                  "the manual rotation holds at the new Split");
        expectWithinAbsoluteError(manual.cleanDelayMs, (double) delay, 1.0e-6);

        const int probes = processor->getAlignProbeCount();
        processor->realign();
        expect(getParameter(*processor, ids::alignRotateAuto) > 0.5f && getParameter(*processor, ids::alignDelayAuto) > 0.5f
                   && (int) getParameter(*processor, ids::alignPolarity) == ids::alignPolarityAuto,
               "Re-align: all Auto");
        expect(processor->waitForAutoAlign());
        expectEquals(processor->getAlignProbeCount(), probes + 1, "Re-align measures again");
        settle(*processor, 0.1);
        const auto fitted = processor->getAutoAlignment();
        const auto applied = processor->getAppliedAlignment();
        expect(applied.sameStructure(fitted) && std::abs(applied.cleanDelayMs - fitted.cleanDelayMs) < 1.0e-9,
               "auto again: " + describe(applied));
        expect(processor->getAlignChip().chip != Chip::manual);
    }

    // Touching Rotate and Fine delay on a capture whose fit uses an allpass keeps that allpass exactly (order, side,
    // corner, Q) and the delay, at several Splits.
    void touchKeepsAllpass(std::unique_ptr<NamModel> (*make)(), const juce::String& name)
    {
        auto processor = makeProcessor();
        if (!loadProblem(*processor, make))
            return;
        for (const float split : { 100.0f, 150.0f, 300.0f })
        {
            setManualNeutral(*processor, false);
            setParameter(*processor, ids::splitFreq, split);
            settle(*processor, 0.1);
            const auto before = processor->getAppliedAlignment();
            const auto label = name + " at " + juce::String(split, 0) + " Hz";
            expect(before.allpass != aa::AllpassType::none, label + ": precondition: the fit uses an allpass");
            processor->touchAlignControl(UmbrielProcessor::AlignControl::rotate);
            processor->touchAlignControl(UmbrielProcessor::AlignControl::delay);
            settle(*processor, 0.1);
            const auto after = processor->getAppliedAlignment();
            logMessage("  " + label + ": auto " + describe(before) + "; manual " + describe(after));
            expect(after.sameStructure(before), label + ": same structure: " + describe(after));
            if (before.allpass != aa::AllpassType::none && after.allpass != aa::AllpassType::none)
            {
                expectWithinAbsoluteError(std::log2(after.allpassHz / before.allpassHz), 0.0, 0.005, label + ": corner");
                expectWithinAbsoluteError(after.allpassQ, before.allpassQ, 1.0e-9, label + ": Q");
            }
            expectWithinAbsoluteError(after.cleanDelayMs, before.cleanDelayMs, 0.0006, label + ": delay");
        }
    }

    void seedTests()
    {
        beginTest("Turning Rotate or Delay Manual by its Auto toggle (message thread) or by automation (another thread) "
                  "seeds it from the auto value: no jump, and the value set afterwards plays");
        touchKeepsAllpass(allpassCapture, "AP2 capture");
        touchKeepsAllpass(allpass1Capture, "AP1 capture");

        auto processor = makeProcessor();
        if (!loadProblem(*processor, allpassCapture))
            return;
        setParameter(*processor, ids::splitFreq, 150.0f);
        settle(*processor, 0.1);
        const auto before = processor->getAppliedAlignment();
        expect(before.allpass != aa::AllpassType::none && before.cleanDelayMs > 0.01,
               "precondition: the auto correction has an allpass and a delay: " + describe(before));
        const double autoDegrees = aa::rotationDegrees(before, 150.0, fs);
        const auto expectNoJump = [&](const juce::String& label)
        {
            const auto now = processor->getAppliedAlignment();
            expect(now.sameStructure(before), label + ": same structure: " + describe(now));
            if (now.allpass != aa::AllpassType::none)
                expectWithinAbsoluteError(std::log2(now.allpassHz / before.allpassHz), 0.0, 0.005, label + ": corner");
            expectWithinAbsoluteError(now.cleanDelayMs, before.cleanDelayMs, 0.0006, label + ": delay");
        };

        // The toggles, on the message thread: the parameters take the auto values at once.
        setParameter(*processor, ids::alignRotateAuto, 0.0f);
        setParameter(*processor, ids::alignDelayAuto, 0.0f);
        expectWithinAbsoluteError((double) getParameter(*processor, ids::alignRotate), autoDegrees, 0.01, "Rotate seeded");
        expectWithinAbsoluteError((double) getParameter(*processor, ids::alignDelay), before.cleanDelayMs, 1.0e-5,
                                  "Delay seeded");
        settle(*processor, 0.1);
        expectNoJump("toggled Manual");

        // Automation from another thread: the engine plays the auto value until the parameter moves, and the timer's
        // syncAlignSeeds() writes it into the parameter.
        setManualNeutral(*processor, false);
        settle(*processor, 0.1);
        std::thread([&]
                    {
                        setParameter(*processor, ids::alignRotateAuto, 0.0f);
                        setParameter(*processor, ids::alignDelayAuto, 0.0f);
                    })
            .join();
        expectWithinAbsoluteError((double) getParameter(*processor, ids::alignRotate), 0.0, 1.0e-6,
                                  "precondition: automation doesn't write the value on its own thread");
        settle(*processor, 0.1);
        expectNoJump("automated Manual");
        processor->syncAlignSeeds();
        expectWithinAbsoluteError((double) getParameter(*processor, ids::alignRotate), autoDegrees, 0.01,
                                  "the seed reaches the Rotate parameter");
        expectWithinAbsoluteError((double) getParameter(*processor, ids::alignDelay), before.cleanDelayMs, 1.0e-5,
                                  "the seed reaches the Delay parameter");
        settle(*processor, 0.1);
        expectNoJump("after the seed is written");
        setParameter(*processor, ids::alignRotate, (float) (autoDegrees + 40.0));
        settle(*processor, 0.1);
        expectWithinAbsoluteError(aa::rotationDegrees(processor->getAppliedAlignment(), 150.0, fs), autoDegrees + 40.0, 0.05,
                                  "a value set afterwards plays");

        // A session saved with Manual values reopens with them (no seeding), whatever the processor played before.
        setParameter(*processor, ids::alignRotate, 123.0f);
        setParameter(*processor, ids::alignDelay, 0.7f);
        settle(*processor, 0.1);
        juce::MemoryBlock state;
        processor->getStateInformation(state);
        auto restored = makeProcessor();
        expectEquals(restored->loadModel(Slot::model, allpassCapture(), nullptr, allpassCapture()), juce::String());
        expect(restored->waitForAutoAlign());
        settle(*restored, 0.1);
        restored->setStateInformation(state.getData(), (int) state.getSize());
        settle(*restored, 0.1);
        restored->syncAlignSeeds();
        expectWithinAbsoluteError(getParameter(*restored, ids::alignRotate), 123.0f, 1.0e-3f, "restored Rotate kept");
        expectWithinAbsoluteError(getParameter(*restored, ids::alignDelay), 0.7f, 1.0e-5f, "restored Delay kept");
        const auto played = restored->getAppliedAlignment();
        expectWithinAbsoluteError(aa::rotationDegrees(played, 150.0, fs), 123.0, 0.05, "the restored Rotate plays");
        expectWithinAbsoluteError(played.cleanDelayMs, 0.7, 1.0e-5, "the restored Delay plays");
    }

    // Counts host notifications (setValueNotifyingHost) of the parameters it listens to.
    struct EditCounter : juce::AudioProcessorParameter::Listener
    {
        std::atomic<int> edits { 0 };
        void parameterValueChanged(int, float) override { ++edits; }
        void parameterGestureChanged(int, bool) override {}
    };

    void latchTests()
    {
        {
            beginTest("Seeds snap like the parameters: once Rotate and Fine delay hold the seed, they are never written "
                      "again (no stream of gesture-less host edits)");
            auto processor = makeProcessor();
            if (!loadProblem(*processor, allpassCapture))
                return;
            setParameter(*processor, ids::splitFreq, 150.0f);
            settle(*processor, 0.1);
            auto* rotate = processor->parameters.getParameter(ids::alignRotate);
            auto* delay = processor->parameters.getParameter(ids::alignDelay);
            const auto snapped = [](juce::RangedAudioParameter* p, float v) -> float
            { return p->convertFrom0to1(p->convertTo0to1(v)); };
            const auto autoValues = processor->getAutoAlignValues();
            const float rotateSeed = snapped(rotate, autoValues.rotateDeg), delaySeed = snapped(delay, autoValues.delayMs);
            // The old comparison (1e-3 deg, 1e-5 ms against the unsnapped seed) failed whenever a seed was off its step.
            expect(std::abs(rotateSeed - autoValues.rotateDeg) > 1.0e-3f || std::abs(delaySeed - autoValues.delayMs) > 1.0e-5f,
                   "precondition: a seed lies off its parameter's step: " + juce::String(autoValues.rotateDeg, 5) + " deg, "
                       + juce::String(autoValues.delayMs, 6) + " ms");

            // Touched (seeded, Manual), Auto back on (the parameters keep the snapped seeds), automation turns Auto off.
            processor->touchAlignControl(UmbrielProcessor::AlignControl::rotate);
            processor->touchAlignControl(UmbrielProcessor::AlignControl::delay);
            settle(*processor, 0.1);
            setParameter(*processor, ids::alignRotateAuto, 1.0f);
            setParameter(*processor, ids::alignDelayAuto, 1.0f);
            settle(*processor, 0.1);
            expectWithinAbsoluteError(getParameter(*processor, ids::alignRotate), rotateSeed, 1.0e-4f,
                                      "precondition: Rotate holds the snapped seed");
            expectWithinAbsoluteError(getParameter(*processor, ids::alignDelay), delaySeed, 1.0e-6f,
                                      "precondition: Fine delay holds the snapped seed");
            EditCounter counter;
            rotate->addListener(&counter);
            delay->addListener(&counter);
            std::thread([&]
                        {
                            setParameter(*processor, ids::alignRotateAuto, 0.0f);
                            setParameter(*processor, ids::alignDelayAuto, 0.0f);
                        })
                .join();
            const auto ticks = [&](int count)
            {
                for (int tick = 0; tick < count; ++tick) // the 30 Hz timer
                {
                    settle(*processor, 1.0 / 30.0);
                    processor->syncAlignSeeds();
                }
            };
            ticks(60);
            expectEquals(counter.edits.load(), 0, "automated Manual: no writes of Rotate or Fine delay over 2 s of timer");
            expect(!processor->getEngine().getAlignSeed(true).pending, "the Rotate latch released (it holds the seed)");
            expect(!processor->getEngine().getAlignSeed(false).pending, "the Delay latch released (it holds the seed)");
            const auto played = processor->getAppliedAlignment();
            expectWithinAbsoluteError(aa::rotationDegrees(played, 150.0, fs), (double) rotateSeed, 0.05, "Rotate plays the seed");
            expectWithinAbsoluteError(played.cleanDelayMs, (double) delaySeed, 1.0e-5, "Fine delay plays the seed");

            // The Auto toggles on the message thread: the seed equals what the parameters hold, so nothing is sent.
            setParameter(*processor, ids::alignRotateAuto, 1.0f);
            setParameter(*processor, ids::alignDelayAuto, 1.0f);
            settle(*processor, 0.1);
            setParameter(*processor, ids::alignRotateAuto, 0.0f);
            setParameter(*processor, ids::alignDelayAuto, 0.0f);
            ticks(10);
            expectEquals(counter.edits.load(), 0, "toggled Manual: the seed already held is not written again");
            rotate->removeListener(&counter);
            delay->removeListener(&counter);
        }

        beginTest("A Rotate or Fine delay value set together with its Auto flag turning off (automation in one block; the "
                  "value, then Auto, on the message thread) plays as set and stays");
        auto processor = makeProcessor();
        if (!loadProblem(*processor, allpassCapture))
            return;
        setParameter(*processor, ids::splitFreq, 150.0f);
        settle(*processor, 0.1);
        const auto autoValues = processor->getAutoAlignValues();
        expect(std::abs(autoValues.rotateDeg - 90.0f) > 5.0f && std::abs(autoValues.rotateDeg - 120.0f) > 5.0f
                   && std::abs(autoValues.delayMs - 0.25f) > 0.02f && std::abs(autoValues.delayMs - 0.7f) > 0.02f,
               "precondition: the auto values differ from the ones set: " + juce::String(autoValues.rotateDeg, 3) + " deg, "
                   + juce::String(autoValues.delayMs, 4) + " ms");
        const auto expectPlays = [&](float degrees, float ms, const juce::String& label)
        {
            for (int tick = 0; tick < 10; ++tick)
            {
                settle(*processor, 1.0 / 30.0);
                processor->syncAlignSeeds();
            }
            expectWithinAbsoluteError(getParameter(*processor, ids::alignRotate), degrees, 1.0e-3f,
                                      label + ": the Rotate parameter keeps its value");
            expectWithinAbsoluteError(getParameter(*processor, ids::alignDelay), ms, 1.0e-5f,
                                      label + ": the Fine delay parameter keeps its value");
            const auto played = processor->getAppliedAlignment();
            expectWithinAbsoluteError(aa::rotationDegrees(played, 150.0, fs), (double) degrees, 0.05,
                                      label + ": the engine plays the Rotate value");
            expectWithinAbsoluteError(played.cleanDelayMs, (double) ms, 1.0e-5, label + ": the engine plays the delay");
        };
        // Automation: both reach the same block (Rotate: Auto first; Delay: the value first).
        std::thread([&]
                    {
                        setParameter(*processor, ids::alignRotateAuto, 0.0f);
                        setParameter(*processor, ids::alignRotate, 90.0f);
                        setParameter(*processor, ids::alignDelay, 0.25f);
                        setParameter(*processor, ids::alignDelayAuto, 0.0f);
                    })
            .join();
        expectPlays(90.0f, 0.25f, "automation");
        // A host or control surface on the message thread: the value, then Auto.
        setParameter(*processor, ids::alignRotateAuto, 1.0f);
        setParameter(*processor, ids::alignDelayAuto, 1.0f);
        settle(*processor, 0.1);
        setParameter(*processor, ids::alignRotate, 120.0f);
        setParameter(*processor, ids::alignDelay, 0.7f);
        setParameter(*processor, ids::alignRotateAuto, 0.0f);
        setParameter(*processor, ids::alignDelayAuto, 0.0f);
        expectPlays(120.0f, 0.7f, "message thread");
    }

    void uiSeedTests()
    {
        beginTest("UI: clicking the Rotate or Fine delay knob without moving (a real juce::Slider gesture) keeps the auto "
                  "correction; while Auto the knobs show the auto values");
        auto processor = makeProcessor();
        if (!loadProblem(*processor, allpassCapture))
            return;
        setParameter(*processor, ids::splitFreq, 150.0f);
        settle(*processor, 0.1);
        const auto before = processor->getAppliedAlignment();
        expect(before.allpass != aa::AllpassType::none && before.cleanDelayMs > 0.01,
               "precondition: the auto correction has an allpass and a delay: " + describe(before));
        const double autoDegrees = aa::rotationDegrees(before, 150.0, fs);

        umbriel::ui::UiModel model(*processor);
        umbriel::ui::MainPanel panel(model);
        panel.setSize(umbriel::ui::MainPanel::preferredWidth, umbriel::ui::MainPanel::preferredHeight);
        panel.refresh(true);
        for (const auto* id : { ids::alignRotate, ids::alignDelay })
        {
            auto* control = panel.findControl(id);
            expect(control != nullptr && control->isBound(), juce::String("precondition: a bound control for ") + id);
            if (control == nullptr || !control->isBound())
                return;
            auto& slider = control->getSlider();
            const bool rotate = juce::String(id) == ids::alignRotate;
            const double shown = rotate ? autoDegrees : before.cleanDelayMs;
            expectWithinAbsoluteError(slider.getValue(), shown, rotate ? 0.01 : 1.0e-5,
                                      juce::String(id) + ": the knob shows the auto value while Auto");
            expectWithinAbsoluteError((double) getParameter(*processor, id), 0.0, 1.0e-6,
                                      juce::String(id) + ": precondition: the parameter itself still holds 0");
            if (slider.getWidth() <= 0 || slider.getHeight() <= 0)
                slider.setBounds(0, 0, 60, 60);
            // A click without movement, through juce::Slider's own mouse handling (as the host's mouse would).
            auto source = juce::Desktop::getInstance().getMainMouseSource();
            const auto centre = slider.getLocalBounds().getCentre().toFloat();
            const auto now = juce::Time::getCurrentTime();
            const juce::MouseEvent press(source, centre, juce::ModifierKeys::leftButtonModifier,
                                         juce::MouseInputSource::defaultPressure, 0.0f, 0.0f, 0.0f, 0.0f, &slider, &slider,
                                         now, centre, now, 1, false);
            slider.mouseDown(press);
            slider.mouseDrag(press);
            slider.mouseUp(press);
            settle(*processor, 0.1);
            const auto after = processor->getAppliedAlignment();
            logMessage(juce::String("  clicked ") + id + ": parameter " + juce::String(getParameter(*processor, id), 4)
                       + ", applied " + describe(after));
            expect(getParameter(*processor, rotate ? ids::alignRotateAuto : ids::alignDelayAuto) < 0.5f,
                   juce::String(id) + ": Manual after the click");
            expectWithinAbsoluteError((double) getParameter(*processor, id), shown, rotate ? 0.01 : 1.0e-5,
                                      juce::String(id) + ": the parameter holds the auto value");
            expect(after.sameStructure(before), juce::String(id) + ": same structure: " + describe(after));
            if (after.allpass != aa::AllpassType::none)
                expectWithinAbsoluteError(std::log2(after.allpassHz / before.allpassHz), 0.0, 0.005,
                                          juce::String(id) + ": no allpass jump");
            expectWithinAbsoluteError(after.cleanDelayMs, before.cleanDelayMs, 0.0006, juce::String(id) + ": no delay jump");
        }
    }

    void restoreTieTests()
    {
        beginTest("Session: a stored fit is used only for the capture and high-band cab it was fitted on and the settings "
                  "it was fitted at; anything else (a changed file, a missing cab, Drive moved, a fit in progress) "
                  "measures");
        Scratch scratch;
        const auto capturePath = scratch.dir.getChildFile("capture.nam");
        const auto storeFor = [&](UmbrielProcessor& p)
        { p.getModelStore().setRoot(scratch.dir.getChildFile("store-" + juce::Uuid().toDashedString())); };
        const auto stateOf = [](UmbrielProcessor& p)
        {
            juce::MemoryBlock block;
            p.getStateInformation(block);
            return block;
        };
        const auto storedFit = [](const juce::MemoryBlock& block)
        {
            const auto tree = umbriel::state::parseBlob(block.getData(), (int) block.getSize());
            return aa::deserialiseStored(tree.getChildWithName("Alignment").getProperty("data").toString());
        };
        const auto reopen = [&](const juce::MemoryBlock& block, int& probes)
        {
            auto p = makeProcessor();
            storeFor(*p); // empty: only the files at their paths can load
            const int before = p->getAlignProbeCount();
            p->setStateInformation(block.getData(), (int) block.getSize());
            expect(p->waitForAutoAlign());
            probes = p->getAlignProbeCount() - before;
            return p;
        };
        expect(modelFixtures.getChildFile("tiny-wavenet.nam").copyFileTo(capturePath), "precondition: capture copied");

        auto a = makeProcessor();
        storeFor(*a);
        expectEquals(a->loadFile(Slot::model, capturePath), juce::String());
        expect(a->waitForAutoAlign());
        const auto fitted = a->getAlignTable();
        expect(fitted.valid && fitted.measured, "precondition: a measured fit");
        const auto saved = stateOf(*a);
        expect(storedFit(saved).has_value(), "precondition: the session stores the fit");
        int probes = 0;
        {
            auto same = reopen(saved, probes);
            expectEquals(probes, 0, "the same capture reopens with its stored fit");
        }

        // A different file at the path, and no copy of the original anywhere: it plays (flagged) and is measured.
        expect(modelFixtures.getChildFile("prelu-slopes.nam").copyFileTo(capturePath), "precondition: capture replaced");
        {
            auto changed = reopen(saved, probes);
            expect(changed->getSlotStatus(Slot::model).status == umbriel::state::SlotStatus::changed,
                   "precondition: the slot says changed (" + juce::String((int) changed->getSlotStatus(Slot::model).status) + ")");
            expectEquals(probes, 1, "a different capture is measured, not given the stored fit");
        }
        expect(modelFixtures.getChildFile("tiny-wavenet.nam").copyFileTo(capturePath), "precondition: capture restored");

        // A fit that included a cab on the high band is tied to that cab.
        const auto cabPath = writeIr(scratch.dir.getChildFile("cab.wav"), 256);
        expectEquals(a->loadFile(Slot::ir, cabPath), juce::String());
        a->updateAutoAlign(true);
        expect(a->waitForAutoAlign());
        const auto withCab = stateOf(*a);
        const auto stored = storedFit(withCab);
        expect(stored.has_value() && stored->cabSha.isNotEmpty(), "precondition: the stored fit records the cab");
        {
            auto same = reopen(withCab, probes);
            expectEquals(probes, 0, "the same capture and cab reopen with the stored fit");
            expect(same->getAlignTable() == a->getAlignTable(), "bit-identical");
        }

        // Drive moved past the re-fit threshold, saved before the re-fit (debounce or fit still running): measures.
        setParameter(*a, ids::drive, 6.0f);
        const auto stale = stateOf(*a);
        {
            auto reopened = reopen(stale, probes);
            expectEquals(probes, 1, "a fit made at another Drive is measured again");
        }
        setParameter(*a, ids::drive, 0.0f);

        // Saved while a fit runs: no fit is stored.
        a->realign();
        const bool busy = a->isAutoAlignBusy();
        const auto during = stateOf(*a);
        expect(a->waitForAutoAlign());
        if (busy)
            expect(!storedFit(during).has_value(), "a fit in progress isn't stored");
        else
            logMessage("  (the re-fit finished before the save: the in-progress case wasn't exercised)");

        // The cab is gone: the fit, which had the cab's phase in it, isn't used.
        expect(cabPath.deleteFile(), "precondition: cab removed");
        {
            auto noCab = reopen(withCab, probes);
            expect(noCab->getSlotStatus(Slot::ir).status == umbriel::state::SlotStatus::missing,
                   "precondition: the cab is missing");
            expectEquals(probes, 1, "a fit that included a cab that didn't load is measured again");
        }
    }

    void sessionTests()
    {
        beginTest("Session: reopening restores the stored fit bit-identically without probing; a session without one "
                  "measures on load");
        const auto capture = modelFixtures.getChildFile("tiny-wavenet.nam");
        expect(capture.existsAsFile(), "precondition: " + capture.getFullPathName());
        auto a = makeProcessor();
        expectEquals(a->loadFile(Slot::model, capture), juce::String());
        expect(a->waitForAutoAlign());
        const auto fitted = a->getAlignTable();
        expect(fitted.valid, "precondition: a fit");
        a->updateLevelLock(true);
        expect(a->waitForLevelLock());
        juce::MemoryBlock state;
        a->getStateInformation(state);

        auto b = makeProcessor();
        const int probesBefore = b->getAlignProbeCount();
        b->setStateInformation(state.getData(), (int) state.getSize());
        expect(b->waitForAutoAlign());
        expectEquals(b->getAlignProbeCount(), probesBefore, "no probe ran on reopen");
        expect(b->getAlignTable() == fitted, "the stored table comes back bit-identical");
        b->updateLevelLock(true);
        expect(b->waitForLevelLock());

        // The same audio from both, from the same state (prepare resets every filter and the capture).
        for (auto* p : { a.get(), b.get() })
            p->prepareToPlay(fs, block);
        const auto input = multiSine((size_t) fs);
        const auto outA = render(*a, input, { block });
        const auto outB = render(*b, input, { block });
        expect(outA == outB, "reopened session plays bit-identically");
        expect(b->getAppliedAlignment() == a->getAppliedAlignment());

        // Old sessions (no stored fit) measure on load.
        auto tree = umbriel::state::parseBlob(state.getData(), (int) state.getSize());
        expect(tree.getChildWithName("Alignment").isValid(), "precondition: the session stores the fit");
        tree.removeChild(tree.getChildWithName("Alignment"), nullptr);
        juce::MemoryBlock old;
        umbriel::state::writeBlob(tree, old);
        auto c = makeProcessor();
        const int probesC = c->getAlignProbeCount();
        c->setStateInformation(old.getData(), (int) old.getSize());
        expect(c->waitForAutoAlign());
        expectEquals(c->getAlignProbeCount(), probesC + 1, "an old session measures on load");
        expect(c->getAlignTable() == fitted, "deterministic: the same fit");

        // A damaged stored fit is rejected (measured instead), never played.
        expect(!aa::deserialise("v1;garbage").has_value());
        expect(!aa::deserialise(aa::serialise(fitted).replace("v1;", "v9;")).has_value());
        const auto roundTrip = aa::deserialise(aa::serialise(fitted));
        expect(roundTrip.has_value() && *roundTrip == fitted, "serialise round trip is exact");
    }

    void triggerTests()
    {
        beginTest("Re-fit triggers: Drive > 3 dB and a cab on the high band re-fit after the debounce; smaller or "
                  "quick changes don't (once)");
        auto processor = makeProcessor();
        if (!loadProblem(*processor))
            return;
        const int fitted = processor->getAlignProbeCount();
        const auto waitDebounce = [&]
        {
            processor->updateAutoAlign();
            juce::Thread::sleep(UmbrielProcessor::autoAlignDebounceMs + 80);
            processor->updateAutoAlign();
            expect(processor->waitForAutoAlign());
        };

        setParameter(*processor, ids::drive, 2.0f);
        waitDebounce();
        expectEquals(processor->getAlignProbeCount(), fitted, "Drive +2 dB: no re-fit");

        setParameter(*processor, ids::drive, 4.0f);
        processor->updateAutoAlign();
        processor->updateAutoAlign();
        expect(!processor->isAutoAlignBusy(), "debounced: nothing requested yet");
        expectEquals(processor->getAlignProbeCount(), fitted, "debounced: nothing yet");
        juce::Thread::sleep(UmbrielProcessor::autoAlignDebounceMs + 80);
        processor->updateAutoAlign();
        expect(processor->waitForAutoAlign());
        expectEquals(processor->getAlignProbeCount(), fitted + 1, "Drive +4 dB: one re-fit");

        for (const float drive : { 8.0f, 10.0f, 12.0f })
        {
            setParameter(*processor, ids::drive, drive);
            processor->updateAutoAlign();
            expect(!processor->isAutoAlignBusy(), "a quick move requests nothing");
        }
        waitDebounce();
        expectEquals(processor->getAlignProbeCount(), fitted + 2, "three quick moves: one re-fit");

        // Grunt and Attack by more than 3 dB.
        setParameter(*processor, ids::grunt, 5.0f);
        waitDebounce();
        expectEquals(processor->getAlignProbeCount(), fitted + 3, "Grunt +5 dB: a re-fit");

        // A cab loaded on the high band (Cab on: High band is the default) joins the amp path.
        expectEquals(processor->loadModel(Slot::ir, problemCapture(), nullptr, problemCapture()), juce::String());
        waitDebounce();
        expectEquals(processor->getAlignProbeCount(), fitted + 4, "a cab load re-fits");
        setParameter(*processor, ids::irEnabled, 0.0f);
        waitDebounce();
        expectEquals(processor->getAlignProbeCount(), fitted + 5, "cab off re-fits");
        expect(processor->getAlignChip().chip != Chip::measuring, "the chip settles");
    }

    void realtimeTests()
    {
        beginTest("Automation fuzz of the Phase controls, Split, slope and mode: no allocation, no NaN; chunk "
                  "invariance");
        auto processor = makeProcessor();
        if (!loadProblem(*processor))
            return;
        settle(*processor);
        std::mt19937 rng(1234);
        std::uniform_real_distribution<float> unit(0.0f, 1.0f);
        const auto input = multiSine((size_t) (2.0 * fs));
        juce::AudioBuffer<float> buffer(2, 128);
        juce::MidiBuffer midi;
        int allocations = 0;
        bool finite = true;
        for (size_t start = 0; start + 128 <= input.size(); start += 128)
        {
            setParameter(*processor, ids::alignPolarity, (float) (int) (3.0f * unit(rng)));
            setParameter(*processor, ids::alignRotateAuto, unit(rng) < 0.5f ? 0.0f : 1.0f);
            setParameter(*processor, ids::alignRotate, 360.0f * unit(rng));
            setParameter(*processor, ids::alignDelayAuto, unit(rng) < 0.5f ? 0.0f : 1.0f);
            setParameter(*processor, ids::alignDelay, 2.0f * unit(rng));
            setParameter(*processor, ids::splitFreq, 50.0f * std::pow(20.0f, unit(rng)));
            setParameter(*processor, ids::splitSlope, unit(rng) < 0.5f ? 0.0f : 1.0f);
            setParameter(*processor, ids::mode, unit(rng) < 0.7f ? (float) ids::modeSplit : (float) ids::modeBlend);
            buffer.clear();
            buffer.copyFrom(0, 0, input.data() + start, 128);
            alloc_tracker::begin();
            processor->processBlock(buffer, midi);
            allocations += alloc_tracker::end();
            for (int i = 0; i < 128; ++i)
                finite = finite && std::isfinite(buffer.getSample(0, i));
        }
        expectEquals(allocations, 0, "no allocation on the audio thread");
        expect(finite, "no NaN");
        expectEquals(processor->getNanTripCount(), 0);

        // Chunk invariance with a fit in place (restored from a session, so both start identical without probing).
        setManualNeutral(*processor, false);
        setParameter(*processor, ids::splitFreq, 180.0f);
        setParameter(*processor, ids::splitSlope, 1.0f);
        setParameter(*processor, ids::mode, (float) ids::modeSplit);
        const auto capture = modelFixtures.getChildFile("tiny-wavenet.nam");
        auto source = makeProcessor();
        expectEquals(source->loadFile(Slot::model, capture), juce::String());
        expect(source->waitForAutoAlign());
        setParameter(*source, ids::splitFreq, 180.0f); // between grid points: an interpolated correction
        juce::MemoryBlock state;
        source->getStateInformation(state);
        std::vector<std::unique_ptr<UmbrielProcessor>> twins;
        for (int i = 0; i < 2; ++i)
        {
            twins.push_back(makeProcessor());
            twins.back()->setStateInformation(state.getData(), (int) state.getSize());
            twins.back()->updateLevelLock(true);
            expect(twins.back()->waitForLevelLock());
            twins.back()->prepareToPlay(fs, block);
        }
        expect(twins[0]->getAlignTable().valid, "precondition: a restored fit");
        int chunkAllocations = 0;
        const auto even = render(*twins[0], input, { block }, &chunkAllocations);
        const auto odd = render(*twins[1], input, { 1, 17, 300, 512, 77, 256, 3 }, &chunkAllocations);
        expect(even == odd, "bit-identical whatever the host's block sizes");
        expectEquals(chunkAllocations, 0);
    }

    void latencyTests()
    {
        beginTest("The correction never changes the reported latency (44.1, 48, 96 kHz)");
        for (const double rate : { 44100.0, 48000.0, 96000.0 })
        {
            auto processor = makeProcessor(rate, block);
            const int empty = processor->getLatencySamples();
            if (!loadProblem(*processor))
                return;
            const int aligned = processor->getLatencySamples();
            setParameter(*processor, ids::alignDelayAuto, 0.0f);
            setParameter(*processor, ids::alignDelay, 2.0f);
            const int manual = processor->getLatencySamples();
            logMessage("  " + juce::String(rate, 0) + " Hz: latency " + juce::String(empty) + " / " + juce::String(aligned)
                       + " / " + juce::String(manual) + " samples");
            expectEquals(aligned, empty, juce::String(rate, 0) + " Hz: fit");
            expectEquals(manual, empty, juce::String(rate, 0) + " Hz: 2 ms manual delay");
        }
    }

    void realCaptureTests()
    {
        beginTest("Real captures (A2, wavenet) at Split 150 Hz: no notch deeper than 3 dB after the fit (14's "
                  "acceptance)");
#if defined(NDEBUG) && !UMBRIEL_SANITIZED_BUILD
        for (const auto* name : { "A2.nam", "wavenet.nam" })
        {
            const auto file = exampleModels.getChildFile(name);
            auto processor = makeProcessor();
            expectEquals(processor->loadFile(Slot::model, file), juce::String());
            expect(processor->waitForAutoAlign());
            const auto table = processor->getAlignTable();
            expect(table.valid && table.measured, juce::String(name) + ": precondition: a measured fit");
            for (const int slope : { 1, 0 })
            {
                setParameter(*processor, ids::splitFreq, 150.0f);
                setParameter(*processor, ids::splitSlope, (float) slope);
                const auto label = juce::String(name) + (slope == 1 ? " LR4" : " LR2") + " 150 Hz";
                const auto aligned = bandNotch(*processor, 150.0);
                setManualNeutral(*processor, true);
                const auto raw = bandNotch(*processor, 150.0);
                setManualNeutral(*processor, false);
                const auto chip = processor->getAlignChip();
                logMessage("  " + label + ": aligned " + juce::String(aligned.db, 2) + " dB at "
                           + juce::String(aligned.hz, 0) + " Hz (uncorrected " + juce::String(raw.db, 2) + " dB), "
                           + describe(processor->getAutoAlignment()) + ", chip " + chip.text);
                expect(aligned.db <= 3.0, label + ": aligned notch " + juce::String(aligned.db, 2) + " dB");
            }
        }
#else
        logMessage("  (Debug or sanitizer build: the real-capture fits run in plain Release only; NAM is ~10x slower)");
#endif
    }
};

static AutoAlignTests autoAlignTests;
} // namespace
