// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

// Perf (N30): CPU of the default rig (two-band split with an A2 capture at Full, Comp on, a 2048-tap cab IR, the
// limiter) through the real processor at 48 kHz / 64 samples, against C1's 8%-of-one-core budget, and CPU in
// silence after 60 s of decay against CPU while playing (L5, denormals). Category "Perf"; its self-tests are in
// "SelfTest". Timing is never judged in Debug or sanitizer builds.

#include <algorithm>
#include <cmath>
#include <memory>
#include <vector>

#include "SoakHarness.h"
#include "PluginProcessor.h"

namespace
{
using Slot = UmbrielProcessor::Slot;
using soak::Inject;

constexpr double sampleRate = 48000.0;
constexpr int blockSize = 64;

struct PerfConfig
{
    double chunkSeconds = 5.0;
    int repeats = 6;
    double decaySeconds = 60.0;
    double cpuBudgetPercent = 8.0;
    double l5Tolerance = 0.10;
    Inject inject = Inject::none;
};

struct PerfReport
{
    double playingPercent = 0.0, silencePercent = 0.0, ratio = 0.0;
    double playingP99Micros = 0.0, silenceP99Micros = 0.0, playingMaxMicros = 0.0;
    double outputRms = 0.0;
    bool timingEvaluated = false;
    juce::StringArray failures, notes;

    bool passed() const { return failures.isEmpty(); }
    bool failedWith(const juce::String& key) const
    {
        for (const auto& f : failures)
            if (f.containsIgnoreCase(key))
                return true;
        return false;
    }
};

class PerfRig
{
public:
    PerfRig(const PerfConfig& c, juce::StringArray& failures) : config(c)
    {
        processor.setRateAndBufferSizeDetails(sampleRate, blockSize);
        processor.prepareToPlay(sampleRate, blockSize);
        if (config.inject != Inject::noModel)
        {
            if (const auto e = processor.loadFile(Slot::model, soak::exampleModel("A2.nam")); e.isNotEmpty())
                failures.addIfNotAlreadyThere("precondition: A2 capture didn't load: " + e);
            if (const auto e = processor.loadFile(Slot::ir, soak::writeTestIr(2048)); e.isNotEmpty())
                failures.addIfNotAlreadyThere("precondition: cab IR didn't load: " + e);
        }
        soak::setParameter(processor, "quality", 0.0f); // Full
        soak::setParameter(processor, "compOn", 1.0f);
        soak::setParameter(processor, "limiterOn", 1.0f);
        if (processor.getDescription(Slot::model).isEmpty())
            failures.addIfNotAlreadyThere("precondition: no capture loaded");
        if (!processor.isModelSlimmable())
            failures.addIfNotAlreadyThere("precondition: the capture isn't an A2 (Full/Lite) model");
        if (processor.getDescription(Slot::ir).isEmpty())
            failures.addIfNotAlreadyThere("precondition: no cab IR loaded");
    }

    // Processes `seconds` of the bass signal (or silence) and returns the time spent inside processBlock.
    double run(double seconds, bool silent, soak::BlockTimes* times = nullptr)
    {
        const auto blocks = (int) std::llround(seconds * sampleRate / blockSize);
        double total = 0.0, energy = 0.0;
        for (int b = 0; b < blocks; ++b)
        {
            buffer.clear();
            if (!silent)
            {
                auto* in = buffer.getWritePointer(0);
                for (int i = 0; i < blockSize; ++i)
                {
                    in[i] = signal[position];
                    position = (position + 1) % signal.size();
                }
            }
            const auto start = juce::Time::getHighResolutionTicks();
            processor.processBlock(buffer, midi);
            if (silent && config.inject == Inject::slowSilence)
                soak::busyWaitMicros(0.5e6 * blockSize / sampleRate);
            const double s = juce::Time::highResolutionTicksToSeconds(juce::Time::getHighResolutionTicks() - start);
            total += s;
            if (times != nullptr)
                times->add(s * 1.0e6);
            for (int i = 0; i < blockSize; ++i)
                energy += (double) buffer.getSample(0, i) * buffer.getSample(0, i);
        }
        lastRms = std::sqrt(energy / std::max(1.0, (double) blocks * blockSize));
        return total;
    }

    double lastRms = 0.0;

private:
    PerfConfig config;
    UmbrielProcessor processor;
    juce::AudioBuffer<float> buffer { 2, blockSize };
    juce::MidiBuffer midi;
    std::vector<float> signal = soak::bassSignal(sampleRate, 4.0);
    size_t position = 0;
};

PerfReport runPerf(const PerfConfig& config)
{
    PerfReport report;
    report.timingEvaluated = soak::timingIsMeaningful();

    // Two rigs, measured in alternating chunks so clock-speed drift hits both conditions alike.
    PerfRig playing(config, report.failures), silent(config, report.failures);
    if (!report.failures.isEmpty())
        return report;

    playing.run(2.0, false);
    silent.run(2.0, false);
    silent.run(config.decaySeconds, true); // the tail decays towards denormal range here

    auto playingTimes = std::make_unique<soak::BlockTimes>();
    auto silenceTimes = std::make_unique<soak::BlockTimes>();
    double bestPlaying = 1.0e9, bestSilence = 1.0e9;
    double playingRms = 1.0;
    for (int r = 0; r < config.repeats; ++r)
    {
        bestPlaying = std::min(bestPlaying, playing.run(config.chunkSeconds, false, playingTimes.get()));
        playingRms = std::min(playingRms, playing.lastRms);
        bestSilence = std::min(bestSilence, silent.run(config.chunkSeconds, true, silenceTimes.get()));
    }
    report.playingPercent = 100.0 * bestPlaying / config.chunkSeconds;
    report.silencePercent = 100.0 * bestSilence / config.chunkSeconds;
    report.ratio = report.silencePercent / std::max(1.0e-9, report.playingPercent);
    report.playingP99Micros = playingTimes->percentile(0.99);
    report.playingMaxMicros = playingTimes->maxObserved();
    report.silenceP99Micros = silenceTimes->percentile(0.99);
    report.outputRms = playingRms;

    if (playingRms < 1.0e-4)
        report.failures.add("precondition: the rig produced no audio (RMS " + juce::String(playingRms) + ")");
    if (report.timingEvaluated)
    {
        if (report.playingPercent > config.cpuBudgetPercent)
            report.failures.add("C1: default rig " + juce::String(report.playingPercent, 2) + "% of one core, budget "
                                + juce::String(config.cpuBudgetPercent, 2) + "%");
        if (report.ratio > 1.0 + config.l5Tolerance)
            report.failures.add("L5: CPU in silence is " + juce::String(report.ratio, 2) + "x CPU playing (allowed "
                                + juce::String(1.0 + config.l5Tolerance, 2) + "x)");
    }
    else
        report.notes.add("Timing not evaluated (Debug or sanitizer build); numbers are informational.");
    return report;
}

juce::var toJson(const PerfReport& r, const PerfConfig& c)
{
    auto* o = new juce::DynamicObject();
    o->setProperty("build", soak::buildDescription());
    o->setProperty("passed", r.passed());
    o->setProperty("rig", "48 kHz / 64 samples, split, A2.nam Full, Comp on, 2048-tap IR, limiter");
    o->setProperty("playingCpuPercent", r.playingPercent);
    o->setProperty("silenceCpuPercent", r.silencePercent);
    o->setProperty("silenceOverPlaying", r.ratio);
    o->setProperty("playingP99Micros", r.playingP99Micros);
    o->setProperty("playingMaxMicros", r.playingMaxMicros);
    o->setProperty("silenceP99Micros", r.silenceP99Micros);
    o->setProperty("cpuBudgetPercent", c.cpuBudgetPercent);
    o->setProperty("l5Tolerance", c.l5Tolerance);
    o->setProperty("chunkSeconds", c.chunkSeconds);
    o->setProperty("repeats", c.repeats);
    o->setProperty("decaySeconds", c.decaySeconds);
    o->setProperty("timingEvaluated", r.timingEvaluated);
    o->setProperty("failures", r.failures);
    o->setProperty("notes", r.notes);
    return juce::var(o);
}

juce::String toMarkdown(const PerfReport& r, const PerfConfig& c)
{
    juce::String md;
    md << "### Perf " << (r.passed() ? "PASSED" : "FAILED") << "\n\n";
    md << "Default rig at 48 kHz / 64 samples (split, A2 Full, Comp, 2048-tap IR, limiter); best of " << c.repeats
       << " x " << juce::String(c.chunkSeconds, 1) << " s.\n\n";
    md << "| Metric | Value | Limit |\n|---|---|---|\n";
    md << "| CPU playing (C1) | " << juce::String(r.playingPercent, 2) << "% of one core | "
       << juce::String(c.cpuBudgetPercent, 1) << "% |\n";
    md << "| CPU in silence after " << soak::whole(c.decaySeconds) << " s decay | "
       << juce::String(r.silencePercent, 2) << "% | |\n";
    md << "| Silence / playing (L5) | " << juce::String(r.ratio, 3) << " | " << juce::String(1.0 + c.l5Tolerance, 2)
       << " |\n";
    md << "| Block p99 playing / silence | " << soak::whole(r.playingP99Micros) << " / "
       << soak::whole(r.silenceP99Micros) << " us | 1333 us budget |\n";
    for (const auto& f : r.failures)
        md << "\n- FAIL: " << f;
    for (const auto& n : r.notes)
        md << "\n- " << n;
    md << "\n\n";
    return md;
}

PerfConfig configFromOptions()
{
    const auto& o = soak::options();
    PerfConfig c;
    c.chunkSeconds = o.perfSeconds;
    c.repeats = o.perfRepeats;
    c.decaySeconds = o.perfDecaySeconds;
    c.cpuBudgetPercent = o.cpuBudgetPercent;
    c.l5Tolerance = o.l5Tolerance;
    return c;
}
} // namespace

class PerfTests : public juce::UnitTest
{
public:
    PerfTests() : juce::UnitTest("Umbriel Bass: Perf", "Perf") {}

    void runTest() override
    {
        beginTest("Default rig CPU at 48 kHz / 64 within C1; silence after decay costs no more than playing (L5)");
        const auto config = configFromOptions();
        const auto report = runPerf(config);
        logMessage(soak::buildDescription());
        logMessage("Perf: playing " + juce::String(report.playingPercent, 2) + "%, silence "
                   + juce::String(report.silencePercent, 2) + "% (ratio " + juce::String(report.ratio, 3) + "), p99 "
                   + soak::whole(report.playingP99Micros) + " us");
        for (const auto& n : report.notes)
            logMessage(n);
        soak::writeReport("perf", toJson(report, config), toMarkdown(report, config));
        expect(report.passed(), report.failures.joinIntoString("; "));
    }
};

static PerfTests perfTests;

// The perf checks must be able to fail.
class PerfSelfTests : public juce::UnitTest
{
public:
    PerfSelfTests() : juce::UnitTest("Umbriel Bass: Perf self-test", "SelfTest") {}

    void runTest() override
    {
        PerfConfig quick;
        quick.chunkSeconds = 1.0;
        quick.repeats = 3;
        quick.decaySeconds = 2.0;

        beginTest("Perf fails without a capture (precondition)");
        {
            auto c = quick;
            c.inject = Inject::noModel;
            const auto r = runPerf(c);
            expect(r.failedWith("precondition"), "a perf run with no capture must fail; got: " + r.failures.joinIntoString("; "));
        }

        beginTest("Perf fails when silence costs more than playing (L5), and when over the CPU budget (C1)");
        {
            if (!soak::timingIsMeaningful())
            {
                logMessage("Skipped: timing is not judged in Debug or sanitizer builds.");
                return;
            }
            auto c = quick;
            c.inject = Inject::slowSilence;
            const auto r = runPerf(c);
            logMessage("Injected slow silence: ratio " + juce::String(r.ratio, 2));
            expect(r.failedWith("L5"), "extra work on silent blocks must fail L5; got: " + r.failures.joinIntoString("; "));

            auto tight = quick;
            tight.cpuBudgetPercent = 0.01;
            expect(runPerf(tight).failedWith("C1"), "a 0.01% budget must fail C1");

            // Control: without the injection the same short run passes L5 (looser here: 1 s chunks are noisy, and the
            // injection costs several times the playing CPU, so it fails by a wide margin either way).
            auto control = quick;
            control.l5Tolerance = 0.5;
            const auto clean = runPerf(control);
            expect(!clean.failedWith("L5"), "control: no injection, no L5 failure; got: " + clean.failures.joinIntoString("; "));
        }
    }
};

static PerfSelfTests perfSelfTests;
