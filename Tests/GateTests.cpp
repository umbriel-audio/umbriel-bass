// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

// Gate (Source/dsp/Gate.h): threshold and hysteresis, no chatter on a decaying low B, release timing, click-free gain,
// chunk invariance, real-time safety and non-finite setters.

#include <algorithm>
#include <cmath>
#include <limits>
#include <memory>
#include <random>
#include <vector>

#include <juce_core/juce_core.h>

#include "AllocationTracker.h"
#include "dsp/Gate.h"

namespace
{
using namespace umbriel::dsp;

constexpr double rate = 48000.0;
constexpr int maxBlock = 4096;

double fromDb(double db)
{
    return std::pow(10.0, db / 20.0);
}

std::vector<float> sine(double hz, double seconds, double amplitude)
{
    std::vector<float> out((size_t) (seconds * rate));
    for (size_t i = 0; i < out.size(); ++i)
        out[i] = (float) (amplitude * std::sin(2.0 * pi * hz * (double) i / rate));
    return out;
}

void append(std::vector<float>& a, const std::vector<float>& b)
{
    a.insert(a.end(), b.begin(), b.end());
}

// Harmonic-rich plucked note: band-limited sawtooth-ish spectrum (1/k), exponential decay.
std::vector<float> pluck(double hz, double seconds, double peak, double decaySeconds)
{
    std::vector<float> out((size_t) (seconds * rate));
    const int harmonics = std::min(40, (int) (0.45 * rate / hz));
    for (size_t i = 0; i < out.size(); ++i)
    {
        const double t = (double) i / rate;
        double s = 0.0;
        for (int k = 1; k <= harmonics; ++k)
            s += std::sin(2.0 * pi * hz * k * t) / k;
        out[i] = (float) (0.6 * peak * s * std::exp(-t / decaySeconds));
    }
    return out;
}

struct GateRun
{
    std::vector<float> gains;
    std::vector<bool> open; // isOpen() after each block
    int opens = 0, closes = 0;
};

// Runs the detector over the input in blocks; records every gain and the lamp state after each block.
GateRun runDetector(GateDetector& gate, const std::vector<float>& input, int block)
{
    GateRun run;
    run.gains.reserve(input.size());
    bool wasOpen = gate.isOpen();
    for (size_t start = 0; start < input.size(); start += (size_t) block)
    {
        const int n = (int) std::min((size_t) block, input.size() - start);
        const auto written = gate.process(input.data() + start, n);
        run.gains.insert(run.gains.end(), written.data, written.data + written.count);
        const bool nowOpen = gate.isOpen();
        run.open.push_back(nowOpen);
        if (nowOpen && !wasOpen)
            ++run.opens;
        if (!nowOpen && wasOpen)
            ++run.closes;
        wasOpen = nowOpen;
    }
    return run;
}

std::unique_ptr<GateDetector> makeGate(double thresholdDb = -40.0, double hysteresisDb = 6.0)
{
    auto gate = std::make_unique<GateDetector>();
    gate->setThresholdDb(thresholdDb);
    gate->setHysteresisDb(hysteresisDb);
    gate->prepare(rate, maxBlock);
    return gate;
}
} // namespace

class GateTests : public juce::UnitTest
{
public:
    GateTests() : juce::UnitTest("Gate (detector + gain applier)", "Gate") {}

    void runTest() override
    {
        beginTest("Opens above threshold, closes below threshold - hysteresis, holds in between");
        {
            const double threshold = -40.0, hysteresis = 6.0;
            // Starting closed (after silence): +1 dB opens, -1 dB stays closed.
            for (const double offset : { 1.0, -1.0 })
            {
                auto gate = makeGate(threshold, hysteresis);
                auto input = std::vector<float>((size_t) rate, 0.0f); // 1 s of silence closes it
                append(input, sine(100.0, 0.5, fromDb(threshold + offset)));
                const auto run = runDetector(*gate, input, 480);
                expect(!run.open[99], "precondition: closed after 1 s of silence");
                expectEquals((int) gate->isOpen(), offset > 0.0 ? 1 : 0,
                             "from closed at threshold " + juce::String(offset, 1) + " dB");
            }
            // Starting open (after a loud note): stays open 1 dB above the close level, closes 1 dB below it.
            for (const double offset : { 1.0, -1.0 })
            {
                auto gate = makeGate(threshold, hysteresis);
                auto input = sine(100.0, 0.5, fromDb(-10.0));
                append(input, sine(100.0, 1.0, fromDb(threshold - hysteresis + offset)));
                const auto run = runDetector(*gate, input, 480);
                expect(run.open[49], "precondition: open during the loud note");
                expectEquals((int) gate->isOpen(), offset > 0.0 ? 1 : 0,
                             "from open at threshold - hysteresis " + juce::String(offset, 1) + " dB");
                expectEquals(run.closes, offset > 0.0 ? 0 : 1, "close count");
            }
        }

        beginTest("No chatter on a decaying low B (30.87 Hz)");
        {
            auto gate = makeGate(-40.0, 6.0);
            auto input = pluck(30.87, 6.0, 0.5, 0.8); // falls through -40 dB a few seconds in
            const auto run = runDetector(*gate, input, 64);
            const float lastPeak = *std::max_element(input.end() - 4800, input.end());
            expect(lastPeak < fromDb(-46.0), "precondition: the note decays below the close level");
            expectEquals(run.opens, 0, "re-opens during the decay");
            expectEquals(run.closes, 1, "closes exactly once");
            expect(!gate->isOpen(), "closed at the end");
        }

        beginTest("Release timing within 10% (100 ms, 250 ms default, 1 s)");
        {
            for (const double release : { 0.1, GateDetector::defaultReleaseSeconds, 1.0 })
            {
                auto gate = makeGate(-40.0, 6.0);
                gate->setReleaseSeconds(release);
                auto input = sine(100.0, 0.5, 0.5);
                append(input, std::vector<float>((size_t) (2.0 * rate), 0.0f));
                const auto run = runDetector(*gate, input, 1);
                const float floor = (float) fromDb(GateDetector::defaultRangeDb);
                int firstDrop = -1, reachedFloor = -1;
                for (int i = 0; i < (int) run.gains.size(); ++i)
                {
                    if (firstDrop < 0 && run.gains[(size_t) i] < 1.0f)
                        firstDrop = i;
                    if (firstDrop >= 0 && run.gains[(size_t) i] <= floor * 1.0001f)
                    {
                        reachedFloor = i;
                        break;
                    }
                }
                expect(firstDrop > (int) (0.5 * rate), "precondition: open until the tone stops");
                expect(reachedFloor > firstDrop, "precondition: the gain reaches the floor");
                const double measured = (reachedFloor - firstDrop) / rate;
                logMessage("release " + juce::String(release, 3) + " s measured " + juce::String(measured, 4) + " s");
                expectWithinAbsoluteError(measured, release, 0.1 * release, "release time");
            }
        }

        beginTest("Gain is click-free: bounded per-sample step when opening and closing");
        {
            auto gate = makeGate(-40.0, 6.0);
            gate->setReleaseSeconds(0.1);
            std::vector<float> input((size_t) (0.5 * rate), 0.0f);
            for (int burst = 0; burst < 4; ++burst)
            {
                append(input, sine(55.0, 0.3, 0.5));
                append(input, std::vector<float>((size_t) (0.5 * rate), 0.0f));
            }
            const auto run = runDetector(*gate, input, 64);
            expectEquals(run.opens, 4, "precondition: opens on each burst");
            double worst = 0.0;
            for (size_t i = 1; i < run.gains.size(); ++i)
                worst = std::max(worst, std::abs((double) run.gains[i] - run.gains[i - 1]));
            // Raised cosine over 1 ms: max slope pi / (2 * 48) per sample.
            const double bound = 1.05 * pi / (2.0 * GateDetector::attackSeconds * rate);
            logMessage("worst gain step " + juce::String(worst, 5) + " (bound " + juce::String(bound, 5) + ")");
            expectLessThan(worst, bound, "gain step");

            // A Range change while closed is smoothed, not stepped.
            auto closed = makeGate(-40.0, 6.0);
            std::vector<float> silence((size_t) rate, 0.0f);
            runDetector(*closed, silence, 64);
            expect(!closed->isOpen(), "precondition: closed");
            closed->setRangeDb(0.0);
            const auto ramp = runDetector(*closed, silence, 64);
            double worstRange = 0.0;
            for (size_t i = 1; i < ramp.gains.size(); ++i)
                worstRange = std::max(worstRange, std::abs((double) ramp.gains[i] - ramp.gains[i - 1]));
            expectGreaterThan((double) ramp.gains.back(), 0.99, "precondition: the floor moved to 0 dB");
            expectLessThan(worstRange, 0.01, "range change step");
        }

        beginTest("Applier delays the gain by the tap latency");
        {
            auto gate = makeGate(-40.0, 6.0);
            GateGainApplier applier;
            applier.prepare(1024);
            applier.setDelaySamples(300);
            auto input = sine(100.0, 0.5, 0.5);
            append(input, std::vector<float>((size_t) rate, 0.0f));
            std::vector<float> ones(input.size(), 1.0f);
            std::vector<float> gains;
            for (size_t start = 0; start < input.size(); start += 512)
            {
                const int n = (int) std::min((size_t) 512, input.size() - start);
                const auto written = gate->process(input.data() + start, n);
                gains.insert(gains.end(), written.data, written.data + written.count);
                applier.process(ones.data() + start, n, written);
            }
            bool shifted = true;
            for (size_t i = 0; i < ones.size(); ++i)
                shifted = shifted && ones[i] == (i < 300 ? 1.0f : gains[i - 300]);
            expect(shifted, "applied gain is the detector gain 300 samples earlier");
            expect(gains.back() < 0.01f, "precondition: the gate closed");
        }

        beginTest("Chunk invariance: block sizes 1/17/64/4096 are bit-identical, with mid-stream changes");
        {
            // Changes land at sample 69632 = 17 * 4096, a block boundary for every size.
            constexpr int changeAt = 17 * 4096;
            std::vector<float> input;
            std::mt19937 rng(5);
            std::uniform_real_distribution<float> dist(-1.0f, 1.0f);
            for (int burst = 0; burst < 6; ++burst)
            {
                const double level = fromDb(-30.0 - 6.0 * burst);
                append(input, pluck(41.2 * (1 + burst % 3), 0.3, level, 0.2));
                for (int i = 0; i < (int) (0.2 * rate); ++i)
                    input.push_back(0.001f * dist(rng));
            }
            std::vector<std::vector<float>> outputs;
            for (const int block : { 4096, 1, 17, 64 })
            {
                auto gate = makeGate(-45.0, 4.0);
                GateGainApplier applier;
                applier.prepare(512);
                applier.setDelaySamples(123);
                auto y = input;
                for (int start = 0; start < (int) y.size(); start += block)
                {
                    if (start == changeAt)
                    {
                        gate->setThresholdDb(-55.0);
                        gate->setReleaseSeconds(0.13);
                        gate->setRangeDb(-20.0);
                    }
                    const int n = std::min(block, (int) y.size() - start);
                    applier.process(y.data() + start, n, gate->process(input.data() + start, n));
                }
                outputs.push_back(y);
            }
            expect((int) input.size() > 2 * changeAt, "precondition: the change happens mid-signal");
            expect(outputs[0] != input, "precondition: the gate changes the signal");
            for (size_t k = 1; k < outputs.size(); ++k)
                expect(outputs[k] == outputs[0], "block size variant " + juce::String((int) k) + " differs from 4096");
        }

        beginTest("Setters ignore NaN and +-Inf");
        {
            auto input = pluck(55.0, 0.4, 0.3, 0.2);
            append(input, std::vector<float>((size_t) (0.6 * rate), 0.0f));
            auto clean = makeGate(-40.0, 6.0);
            auto poisoned = makeGate(-40.0, 6.0);
            std::vector<float> a, b;
            for (size_t start = 0; start < input.size(); start += 240)
            {
                for (const double bad : { std::numeric_limits<double>::quiet_NaN(), std::numeric_limits<double>::infinity(),
                                          -std::numeric_limits<double>::infinity() })
                {
                    poisoned->setThresholdDb(bad);
                    poisoned->setHysteresisDb(bad);
                    poisoned->setReleaseSeconds(bad);
                    poisoned->setRangeDb(bad);
                }
                const int n = (int) std::min((size_t) 240, input.size() - start);
                clean->process(input.data() + start, n);
                poisoned->process(input.data() + start, n);
                a.insert(a.end(), clean->getGains().data, clean->getGains().data + clean->getGains().count);
                b.insert(b.end(), poisoned->getGains().data, poisoned->getGains().data + poisoned->getGains().count);
            }
            expect(std::all_of(b.begin(), b.end(), [](float v) { return std::isfinite(v); }), "gains stay finite");
            expect(a == b, "settings unchanged");
            expect(a.back() < 0.01f, "precondition: the gate closed during the run");
        }

        beginTest("An unchunked block can't read past the detector's gains");
        {
            // A caller that forgets to chunk: the detector is prepared for 64 samples and handed 256. Both halves
            // jassert (logged, not fatal, without a debugger); in any build the detector writes 64 gains and the
            // applier gates exactly those 64 samples and leaves the rest alone, instead of reading 192 gains that
            // were never written.
            constexpr int prepared = 64, oversized = 256;
            GateDetector gate;
            gate.setThresholdDb(-40.0);
            gate.prepare(rate, prepared);
            GateGainApplier applier;
            applier.prepare(0);
            const std::vector<float> silence((size_t) oversized, 0.0f);
            std::vector<float> scratch((size_t) prepared);
            for (int b = 0; b < (int) rate / prepared; ++b) // 1 s of silence closes the gate
                applier.process(scratch.data(), prepared, gate.process(silence.data(), prepared));
            expect(!gate.isOpen(), "precondition: the gate closed");

            const auto written = gate.process(silence.data(), oversized);
            expectEquals(written.count, prepared, "gains written");
            std::vector<float> io((size_t) oversized, 1.0f);
            const int applied = applier.process(io.data(), oversized, written);
            expectEquals(applied, prepared, "samples gated");
            const auto floor = (float) fromDb(GateDetector::defaultRangeDb);
            bool headGated = true, tailUntouched = true;
            for (int i = 0; i < prepared; ++i)
                headGated = headGated && std::abs(io[(size_t) i] - floor) < 1.0e-6f;
            for (int i = prepared; i < oversized; ++i)
                tailUntouched = tailUntouched && io[(size_t) i] == 1.0f;
            expect(headGated, "the written gains were applied");
            expect(tailUntouched, "samples past the written gains were modified (read past the detector's buffer)");
        }

        beginTest("Detector and applier don't allocate");
        {
            auto gate = makeGate();
            GateGainApplier applier;
            applier.prepare(1024);
            auto x = pluck(41.2, 0.5, 0.5, 0.2);
            x.resize(512 * 100, 0.0f);
            alloc_tracker::begin();
            for (int b = 0; b < 100; ++b)
            {
                if (b == 10)
                {
                    gate->setThresholdDb(-50.0);
                    gate->setHysteresisDb(3.0);
                    gate->setReleaseSeconds(0.5);
                    gate->setRangeDb(-30.0);
                    applier.setDelaySamples(200);
                }
                const auto written = gate->process(x.data() + b * 512, 512);
                applier.process(x.data() + b * 512, 512, written);
            }
            const bool lamp = gate->isOpen();
            const int allocations = alloc_tracker::end();
            expectEquals(allocations, 0, "allocations");
            expect(!lamp, "precondition: processed through to closing");
        }
    }
};

static GateTests gateTests;
