// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

// N3 readouts (lane U4): the envelope filter's cutoff, Low Glue's gain reduction, the audio callback's load and the
// latency in ms, as the editor reads them through UiModel. Each is published by the audio thread without allocating
// and reading them never changes the audio. Category "Readouts". Drives the real processor.

#include <algorithm>
#include <cmath>
#include <cstring>
#include <vector>

#include <juce_audio_processors/juce_audio_processors.h>

#include "AllocationTracker.h"
#include "PluginProcessor.h"
#include "TestDsp.h"
#include "TestSignals.h"
#include "ui/UiModel.h"

namespace
{
using Slot = UmbrielProcessor::Slot;
namespace ids = umbriel::params;

constexpr double rate = 48000.0;

std::unique_ptr<UmbrielProcessor> makeProcessor(double sampleRate = rate, int blockSize = 512)
{
    auto processor = std::make_unique<UmbrielProcessor>();
    processor->selectProfile({}); // uncalibrated, whatever an earlier test left selected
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

// Renders mono input (channel 0 of a stereo buffer) in host blocks cycling through `pattern`; afterBlock(k) runs on
// this thread after each block (where the editor's timer would read).
template <typename AfterBlock>
Render renderWith(UmbrielProcessor& processor, const std::vector<float>& input, const std::vector<int>& pattern,
                  AfterBlock&& afterBlock)
{
    Render result;
    result.output.resize(input.size());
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
        result.allocations += alloc_tracker::end();
        std::copy_n(buffer.getReadPointer(0), n, result.output.begin() + (std::ptrdiff_t) position);
        position += (size_t) n;
        afterBlock((int) k);
    }
    return result;
}

Render render(UmbrielProcessor& processor, const std::vector<float>& input, const std::vector<int>& pattern = { 512 })
{
    return renderWith(processor, input, pattern, [](int) {});
}

// One bass-like pluck at t = 0 (fundamental + 3 harmonics, 0.25 s decay), then the rest of `seconds` decaying out.
std::vector<float> pluck(double sampleRate, double seconds, float peak = 0.5f, double f0 = 55.0)
{
    std::vector<float> out((size_t) (seconds * sampleRate), 0.0f);
    for (size_t i = 0; i < out.size(); ++i)
    {
        const double t = (double) i / sampleRate;
        double v = 0.0;
        for (int h = 1; h <= 4; ++h)
            v += std::sin(2.0 * test_signals::pi * f0 * h * t) / h;
        out[i] = (float) (peak / 1.6 * v * std::exp(-t / 0.25) * std::min(1.0, t / 0.002));
    }
    return out;
}

std::vector<float> concat(std::vector<float> a, const std::vector<float>& b)
{
    a.insert(a.end(), b.begin(), b.end());
    return a;
}

bool bitIdentical(const std::vector<float>& a, const std::vector<float>& b)
{
    return a.size() == b.size() && std::memcmp(a.data(), b.data(), a.size() * sizeof(float)) == 0;
}

// Split mode with an identity capture (so the clean band, and Low Glue, are heard) and the envelope filter on.
void splitWithEnvelope(UmbrielProcessor& processor)
{
    processor.loadModel(Slot::model, test_dsp::identity(rate));
    setParameter(processor, ids::mode, (float) ids::modeSplit);
    setParameter(processor, ids::lowGlue, 100.0f);
    setParameter(processor, ids::compOn, 1.0f);
    setParameter(processor, ids::compAmount, 10.0f);
    setParameter(processor, ids::envOn, 1.0f);
}
} // namespace

class ReadoutTests : public juce::UnitTest
{
public:
    ReadoutTests() : juce::UnitTest("Umbriel Bass: Readouts", "Readouts") {}

    void runTest() override
    {
        envelopeCutoff();
        lowGlueReduction();
        lowGlueReductionIsPeakHeld();
        cpuLoad();
        latencyMs();
        readingNeverChangesTheAudio();
    }

private:
    // The cutoff after every block of a pluck (1 s of silence first, then the pluck and 1.5 s of it dying out).
    std::vector<float> cutoffTrack(UmbrielProcessor& processor, umbriel::ui::UiModel& model, size_t& pluckBlock)
    {
        const auto input = concat(std::vector<float>((size_t) rate, 0.0f), pluck(rate, 2.5));
        pluckBlock = (size_t) rate / 512;
        std::vector<float> track;
        const auto r = renderWith(processor, input, { 512 }, [&](int) { track.push_back(model.getEnvCutoffHz()); });
        expectEquals(r.allocations, 0, "the audio thread doesn't allocate while publishing the readouts");
        return track;
    }

    void envelopeCutoff()
    {
        beginTest("Envelope cutoff: rises on a pluck and falls back, tracks Sweep, 0 with the filter off");
        auto processor = makeProcessor();
        umbriel::ui::UiModel model(*processor);
        expectEquals(model.getEnvCutoffHz(), 0.0f, "nothing processed, filter off: 0");
        setParameter(*processor, ids::envOn, 1.0f);
        setParameter(*processor, ids::envDirection, 0.0f); // Up
        setParameter(*processor, ids::envSweep, 1.0f);

        size_t pluckBlock = 0;
        const auto narrow = cutoffTrack(*processor, model, pluckBlock);
        expect(narrow.size() > pluckBlock + 100, "the track covers the pluck");
        const float rest = narrow[pluckBlock - 1];
        const float peakNarrow = *std::max_element(narrow.begin() + (std::ptrdiff_t) pluckBlock, narrow.end());
        const float end = narrow.back();
        expectGreaterThan(rest, 20.0f, "on and at rest: the resting cutoff (Hz), not 0");
        expectGreaterThan(peakNarrow, rest * 1.4f,
                          "a pluck opens the filter (rest " + juce::String(rest) + " Hz, peak " + juce::String(peakNarrow)
                              + " Hz)");
        expectWithinAbsoluteError(std::log2(end / rest), 0.0f, 0.15f,
                                  "it falls back to rest once the note has died (end " + juce::String(end) + " Hz)");
        expectWithinAbsoluteError(end, (float) processor->getEngine().getEnvelopeCutoffHz(), 0.01f * end,
                                  "the readout is the filter's own cutoff");

        // Sweep: 4 octaves opens it further than 1 on the same pluck.
        setParameter(*processor, ids::envSweep, 4.0f);
        const auto wide = cutoffTrack(*processor, model, pluckBlock);
        const float peakWide = *std::max_element(wide.begin() + (std::ptrdiff_t) pluckBlock, wide.end());
        expectGreaterThan(std::log2(peakWide / rest), std::log2(peakNarrow / rest) + 1.0f,
                          "Sweep 4 oct opens the filter at least an octave further than Sweep 1 (peak "
                              + juce::String(peakWide) + " Hz)");

        // Off: 0 throughout, pluck or not.
        setParameter(*processor, ids::envOn, 0.0f);
        const auto off = cutoffTrack(*processor, model, pluckBlock);
        expectEquals(*std::max_element(off.begin(), off.end()), 0.0f, "filter off: 0 on every block");
    }

    void lowGlueReduction()
    {
        beginTest("Low Glue gain reduction: > 0 when driven, 0 when off (readout and meter), the comp meter's sign and units");
        auto processor = makeProcessor();
        umbriel::ui::UiModel model(*processor);
        splitWithEnvelope(*processor);
        expectEquals(model.getLowGlueReductionDb(), 0.0f, "nothing processed: 0");
        auto& meters = processor->getMeters();
        const auto note = concat(pluck(rate, 0.5, 0.9f), pluck(rate, 0.5, 0.9f));
        render(*processor, std::vector<float>((size_t) (0.2 * rate), 0.0f)); // the split fades in

        float maxGlue = 0.0f, maxComp = 0.0f, minGlue = 0.0f;
        int matched = 0;
        meters.lowGlueGainReductionDb.exchange(0.0f);
        renderWith(*processor, note, { 512 },
                   [&](int)
                   {
                       const float glue = model.getLowGlueReductionDb();
                       const float peakHold = meters.lowGlueGainReductionDb.exchange(0.0f);
                       maxGlue = std::max(maxGlue, glue);
                       minGlue = std::min(minGlue, glue);
                       maxComp = std::max(maxComp, meters.compGainReductionDb.exchange(0.0f));
                       // One block per read: the readout holds at least that block's peak (the peak-hold meter's).
                       if (glue > 0.0f)
                       {
                           expectGreaterOrEqual(glue, peakHold - 1.0e-6f, "the readout holds the meter's block max");
                           ++matched;
                       }
                   });
        expectGreaterThan(maxGlue, 1.0f, "driven at 100 %: Low Glue reduces (dB, positive like the comp meter)");
        expectGreaterThan(maxComp, 1.0f, "precondition: the comp meter reads positive dB on the same note");
        expectGreaterOrEqual(minGlue, 0.0f, "never negative (reduction is positive dB, as compGainReductionDb)");
        expectGreaterThan(matched, 10, "compared on the driven blocks");

        setParameter(*processor, ids::lowGlue, 0.0f);
        render(*processor, std::vector<float>((size_t) (0.2 * rate), 0.0f));
        float maxOff = 0.0f, maxOffMeter = 0.0f;
        meters.lowGlueGainReductionDb.exchange(0.0f);
        renderWith(*processor, note, { 512 },
                   [&](int)
                   {
                       maxOff = std::max(maxOff, std::abs(model.getLowGlueReductionDb()));
                       maxOffMeter = std::max(maxOffMeter, std::abs(meters.lowGlueGainReductionDb.exchange(0.0f)));
                   });
        expectLessThan(maxOff, 1.0e-3f, "Low Glue at 0 %: no reduction");
        // F3: the peak-hold meter is gated the same way (its detector keeps running at 0 %).
        expectLessThan(maxOffMeter, 1.0e-3f, "Low Glue at 0 %: the peak-hold meter reads no reduction either");

        setParameter(*processor, ids::lowGlue, 100.0f);
        setParameter(*processor, ids::mode, (float) ids::modeAmp); // the clean band isn't heard
        render(*processor, std::vector<float>((size_t) (0.3 * rate), 0.0f));
        maxOff = 0.0f;
        renderWith(*processor, note, { 512 },
                   [&](int) { maxOff = std::max(maxOff, std::abs(model.getLowGlueReductionDb())); });
        expectEquals(maxOff, 0.0f, "Amp mode (no clean band): 0");
    }

    // A UI timer reads the readout far less often than small host blocks arrive, and an oversized host block is
    // processed in several chunks: either way the readout must show every chunk's peak since the last read (what the
    // comp-style exchange() meter collects), yet let go within the hold (2 x readoutHoldSeconds plus a chunk).
    void lowGlueReductionIsPeakHeld()
    {
        beginTest("Low Glue gain reduction: peak-held between UI reads (64-sample blocks, 1536-sample blocks)");
        struct Case
        {
            int hostBlock, blocksPerRead;
        };
        for (const auto c : { Case { 64, 25 }, Case { 1536, 1 } }) // ~33 ms between reads, as a 30 Hz timer
        {
            auto processor = makeProcessor(rate, 512);
            umbriel::ui::UiModel model(*processor);
            splitWithEnvelope(*processor);
            auto& meters = processor->getMeters();
            render(*processor, std::vector<float>((size_t) (0.2 * rate), 0.0f), { c.hostBlock }); // the split fades in
            meters.lowGlueGainReductionDb.exchange(0.0f);

            const auto note = concat(pluck(rate, 0.5, 0.9f), pluck(rate, 0.5, 0.9f));
            const int holdBlocks = (int) std::ceil((2.0 * engine::Engine::readoutHoldSeconds * rate + 512.0) / c.hostBlock)
                                   + 1;
            std::vector<float> perBlock; // the meter's peak in each host block
            float sinceRead = 0.0f, maxRead = 0.0f;
            int reads = 0, underReads = 0, overHolds = 0;
            const auto r = renderWith(*processor, note, { c.hostBlock },
                                      [&](int k)
                                      {
                                          perBlock.push_back(meters.lowGlueGainReductionDb.exchange(0.0f));
                                          sinceRead = std::max(sinceRead, perBlock.back());
                                          if ((k + 1) % c.blocksPerRead != 0)
                                              return;
                                          const float glue = model.getLowGlueReductionDb();
                                          float recent = 0.0f;
                                          const auto from = perBlock.size() > (size_t) holdBlocks
                                                                ? perBlock.size() - (size_t) holdBlocks
                                                                : (size_t) 0;
                                          for (size_t i = from; i < perBlock.size(); ++i)
                                              recent = std::max(recent, perBlock[i]);
                                          if (glue < sinceRead - 1.0e-6f)
                                              ++underReads;
                                          if (glue > recent + 1.0e-6f)
                                              ++overHolds;
                                          maxRead = std::max(maxRead, glue);
                                          sinceRead = 0.0f;
                                          ++reads;
                                      });
            const juce::String where = " (" + juce::String(c.hostBlock) + "-sample blocks)";
            expectEquals(r.allocations, 0, "holding the peak doesn't allocate" + where);
            expectGreaterThan(reads, 20, "precondition: read through the note" + where);
            expectGreaterThan(maxRead, 1.0f, "precondition: Low Glue reduces on the note" + where);
            expectEquals(underReads, 0, "no read under-reads the peak since the last read" + where);
            expectEquals(overHolds, 0, "the hold lets go: never above the meter's recent peak" + where);
        }
    }

    void cpuLoad()
    {
        beginTest("CPU load: 0 before processing, in (0, 1] while processing, 0 again after prepareToPlay");
        auto processor = makeProcessor();
        umbriel::ui::UiModel model(*processor);
        expectEquals(model.getCpuLoad(), 0.0f, "nothing processed: 0");
        splitWithEnvelope(*processor);
        const auto r = render(*processor, test_signals::sine(rate, 55.0, (size_t) rate, 0.5f));
        expectEquals(r.allocations, 0, "timing the block doesn't allocate");
        const float load = model.getCpuLoad();
        expectGreaterThan(load, 0.0f, "processing: some load");
        expectLessOrEqual(load, 1.0f, "a proportion of the block's real time");
        processor->prepareToPlay(rate, 512);
        expectEquals(model.getCpuLoad(), 0.0f, "re-prepared: starts again at 0");
    }

    void latencyMs()
    {
        beginTest("Latency ms: the reported latency over the host rate (44.1, 48, 96 kHz)");
        for (const double hostRate : { 44100.0, 48000.0, 96000.0 })
        {
            auto processor = makeProcessor(hostRate, 256);
            umbriel::ui::UiModel model(*processor);
            const int samples = processor->getLatencySamples();
            if (hostRate != 48000.0)
                expectGreaterThan(samples, 0, "precondition: resampling at " + juce::String(hostRate) + " Hz adds delay");
            const double expected = 1000.0 * samples / hostRate;
            expectWithinAbsoluteError((double) model.getLatencyMs(), expected, 1.0e-4,
                                      juce::String(hostRate) + " Hz: " + juce::String(samples) + " samples");
            render(*processor, std::vector<float>(4096, 0.0f), { 256 });
            expectWithinAbsoluteError((double) model.getLatencyMs(), expected, 1.0e-4, "unchanged while processing");
        }
    }

    void readingNeverChangesTheAudio()
    {
        beginTest("Readouts: reading them never changes the audio; the output is chunk-invariant; no allocation");
        const auto input = concat(pluck(rate, 1.0, 0.8f), pluck(rate, 1.0, 0.6f, 82.4));
        const auto rendered = [&](const std::vector<int>& pattern, bool read)
        {
            auto processor = makeProcessor();
            umbriel::ui::UiModel model(*processor);
            splitWithEnvelope(*processor);
            float sink = 0.0f;
            int readAllocations = 0;
            const auto r = renderWith(*processor, input, pattern,
                                      [&](int)
                                      {
                                          if (!read)
                                              return;
                                          alloc_tracker::begin();
                                          sink += model.getEnvCutoffHz() + model.getLowGlueReductionDb()
                                                  + model.getCpuLoad() + model.getLatencyMs();
                                          readAllocations += alloc_tracker::end();
                                      });
            expectEquals(r.allocations, 0, "no audio-thread allocation");
            expectEquals(readAllocations, 0, "reading the readouts doesn't allocate");
            expect(std::isfinite(sink), "finite readouts");
            return r.output;
        };
        const auto quiet = rendered({ 512 }, false);
        expectGreaterThan(test_signals::rms(quiet), 1.0e-3, "precondition: the rig makes sound");
        expect(bitIdentical(quiet, rendered({ 512 }, true)), "reading every block: bit-identical");
        expect(bitIdentical(quiet, rendered({ 100, 333, 79, 512, 1 }, true)), "irregular host blocks: bit-identical");
        expect(bitIdentical(quiet, rendered({ 1536 }, true)), "oversized host blocks: bit-identical");
    }
};

static ReadoutTests readoutTests;
