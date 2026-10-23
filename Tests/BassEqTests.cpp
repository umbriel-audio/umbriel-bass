// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

// Bass EQ (Source/dsp/BassEq.h): each band against the RBJ-cookbook closed form, flatness at 0 dB, the on/off ramp,
// click-free sweeps and jumps, the UI curve against the measured response, chunk invariance, real-time safety and
// non-finite parameter values.
//
// "Closed form" is the RBJ cookbook analog prototype through the bilinear transform prewarped at the band's centre:
// s = j tan(pi f / fs) / tan(pi f0 / fs). It is written out here independently of BassEq's SVF formulation.

#include <algorithm>
#include <cmath>
#include <complex>
#include <iterator>
#include <limits>
#include <random>
#include <vector>

#include <juce_core/juce_core.h>

#include "AllocationTracker.h"
#include "dsp/BassEq.h"

namespace
{
using umbriel::dsp::BassEq;
using umbriel::dsp::pi;
using Band = BassEq::Band;
using cplx = std::complex<double>;

constexpr double eqTestRates[] = { 44100.0, 48000.0, 96000.0 };

cplx eqDft(const std::vector<float>& h, double hz, double rate)
{
    const double w = 2.0 * pi * hz / rate;
    const cplx step = std::polar(1.0, -w);
    cplx phasor = 1.0, sum = 0.0;
    for (size_t n = 0; n < h.size(); ++n)
    {
        sum += (double) h[n] * phasor;
        phasor *= step;
        if ((n & 1023) == 1023) // renormalise so the recurrence doesn't drift
            phasor = std::polar(1.0, -w * (double) (n + 1));
    }
    return sum;
}

double toDb(double magnitude)
{
    return 20.0 * std::log10(std::max(magnitude, 1.0e-30));
}

// The slowest band (a +15 dB shelf at 40 Hz, effective corner 26 Hz) decays by e^-1 in ~9 ms; this is > 35 time
// constants at every rate.
int eqIrLength(double rate)
{
    return rate > 50000.0 ? 32768 : 16384;
}

std::vector<float> eqImpulseResponse(const BassEq::Settings& settings, double rate)
{
    BassEq eq;
    eq.setSettings(settings);
    const int length = eqIrLength(rate);
    eq.prepare(rate, length);
    std::vector<float> h((size_t) length, 0.0f);
    h[0] = 1.0f;
    eq.process(h.data(), length);
    return h;
}

// RBJ cookbook prototypes, A = 10^(dB/40).
cplx rbjResponse(Band band, double f, double f0, double db, double q, double rate)
{
    const double a = std::pow(10.0, db / 40.0);
    const cplx s(0.0, std::tan(pi * f / rate) / std::tan(pi * f0 / rate));
    const double sa = std::sqrt(a);
    switch (band)
    {
        case Band::bass: return a * (s * s + sa / q * s + a) / (a * s * s + sa / q * s + 1.0);
        case Band::treble: return a * (a * s * s + sa / q * s + 1.0) / (s * s + sa / q * s + a);
        default: return (s * s + s * (a / q) + 1.0) / (s * s + s / (a * q) + 1.0);
    }
}

std::vector<float> eqNoise(int length, float amplitude, unsigned seed)
{
    std::mt19937 rng(seed);
    std::uniform_real_distribution<float> dist(-amplitude, amplitude);
    std::vector<float> x((size_t) length);
    for (auto& v : x)
        v = dist(rng);
    return x;
}

// Peak |first| and |second difference| of a stream. A sine of peak P at w rad/sample has a first difference of at
// most P w and a second difference of at most P w^2. A step shows up in the first, a click (a jump in value or slope)
// in the second.
struct SecondDifference
{
    float prev[2] {};
    long count = 0;
    float worst = 0.0f, worstStep = 0.0f, peak = 0.0f;
    bool finite = true;

    void push(float y)
    {
        finite = finite && std::isfinite(y);
        peak = std::max(peak, std::abs(y));
        if (count >= 1)
            worstStep = std::max(worstStep, std::abs(y - prev[0]));
        if (count >= 2)
            worst = std::max(worst, std::abs(y - 2.0f * prev[0] + prev[1]));
        prev[1] = prev[0];
        prev[0] = y;
        ++count;
    }
};

BassEq::Settings busySettings()
{
    BassEq::Settings s;
    s.bassCorner = BassEq::BassCorner::hz40;
    s.bassDb = 12.0;
    s.lowMidDb = -9.0;
    s.lowMidHz = 250.0;
    s.lowMidQ = 1.2;
    s.highMidDb = 6.0;
    s.highMidHz = 2500.0;
    s.highMidQ = 3.0;
    s.trebleDb = -10.0;
    return s;
}

BassEq::Settings extremeSettings()
{
    BassEq::Settings s;
    s.bassCorner = BassEq::BassCorner::hz100;
    s.bassDb = -15.0;
    s.lowMidDb = 15.0;
    s.lowMidHz = 900.0;
    s.lowMidQ = 0.5;
    s.highMidDb = -15.0;
    s.highMidHz = 600.0;
    s.highMidQ = 4.0;
    s.trebleDb = 15.0;
    return s;
}
} // namespace

class BassEqTests : public juce::UnitTest
{
public:
    BassEqTests() : juce::UnitTest("Bass EQ", "BassEq") {}

    void runTest() override
    {
        beginTest("Each band matches the RBJ closed form at its centre and +-1 octave (44.1/48/96 kHz)");
        {
            struct Case
            {
                Band band;
                double hz, q;
                BassEq::BassCorner corner;
            };
            std::vector<Case> cases;
            for (const auto c : { BassEq::BassCorner::hz40, BassEq::BassCorner::hz80, BassEq::BassCorner::hz100 })
                cases.push_back({ Band::bass, BassEq::bassCornerHz(c), BassEq::shelfQ, c });
            for (const double hz : { 150.0, 400.0, 1000.0 })
                for (const double q : { 0.5, 0.7, 4.0 })
                    cases.push_back({ Band::lowMid, hz, q, BassEq::BassCorner::hz80 });
            for (const double hz : { 500.0, 1500.0, 4000.0 })
                for (const double q : { 0.5, 0.7, 4.0 })
                    cases.push_back({ Band::highMid, hz, q, BassEq::BassCorner::hz80 });
            cases.push_back({ Band::treble, BassEq::trebleHz, BassEq::shelfQ, BassEq::BassCorner::hz80 });

            for (const double rate : eqTestRates)
            {
                double worst = 0.0, worstAnchor = 0.0;
                int measured = 0;
                for (const auto& c : cases)
                    for (const double db : { 15.0, -15.0, 7.0 })
                    {
                        BassEq::Settings s;
                        s.bassCorner = c.corner;
                        switch (c.band)
                        {
                            case Band::bass: s.bassDb = db; break;
                            case Band::lowMid: s.lowMidDb = db; s.lowMidHz = c.hz; s.lowMidQ = c.q; break;
                            case Band::highMid: s.highMidDb = db; s.highMidHz = c.hz; s.highMidQ = c.q; break;
                            case Band::treble: s.trebleDb = db; break;
                        }
                        const auto h = eqImpulseResponse(s, rate);
                        const bool shelf = c.band == Band::bass || c.band == Band::treble;
                        // Anchor: at the centre a peak has its full gain and a shelf half of it, whatever the warping.
                        worstAnchor = std::max(worstAnchor, std::abs(toDb(std::abs(rbjResponse(c.band, c.hz, c.hz, db, c.q, rate)))
                                                                     - (shelf ? db / 2.0 : db)));
                        for (const double f : { c.hz / 2.0, c.hz, 2.0 * c.hz })
                        {
                            const double got = toDb(std::abs(eqDft(h, f, rate)));
                            const double want = toDb(std::abs(rbjResponse(c.band, f, c.hz, db, c.q, rate)));
                            worst = std::max(worst, std::abs(got - want));
                            ++measured;
                        }
                    }
                const auto label = juce::String(rate / 1000.0, 1) + " kHz";
                logMessage(label + ": worst deviation " + juce::String(worst, 5) + " dB over " + juce::String(measured) + " points");
                expectLessThan(worstAnchor, 1.0e-9, label + ": closed form anchors (test formula sanity)");
                expectLessThan(worst, 0.1, label + ": worst deviation from closed form (dB)");
            }
        }

        beginTest("All gains 0 dB is flat within +-0.01 dB (any frequency, Q and corner)");
        for (const double rate : eqTestRates)
        {
            BassEq::Settings s = busySettings();
            s.bassDb = s.lowMidDb = s.highMidDb = s.trebleDb = 0.0;
            const auto h = eqImpulseResponse(s, rate);
            double worst = 0.0;
            for (const double f : BassEq::curveFrequencies(64))
                if (f < 0.49 * rate)
                    worst = std::max(worst, std::abs(toDb(std::abs(eqDft(h, f, rate)))));
            expectLessThan(worst, 0.01, juce::String(rate / 1000.0, 1) + " kHz: deviation from flat (dB)");
        }

        beginTest("On/off ramps without a step; fully off passes the input untouched");
        {
            const double rate = 48000.0, sineHz = 220.0, amplitude = 0.25;
            BassEq::Settings s;
            s.bassCorner = BassEq::BassCorner::hz100;
            s.bassDb = s.lowMidDb = s.highMidDb = s.trebleDb = 15.0;
            s.lowMidHz = sineHz;
            BassEq eq;
            eq.setSettings(s);
            eq.prepare(rate, 64);
            const int offAt = (int) (0.2 * rate), onAt = (int) (0.4 * rate), offAgain = (int) (0.6 * rate),
                      reverseAt = offAgain + (int) (0.005 * rate), total = (int) (0.8 * rate);
            const int settled = (int) (0.025 * rate); // ramp (20 ms) + one control interval, with margin
            SecondDifference d;
            float wetPeak = 0.0f;
            bool bypassExact = true, reportedBypassed = true;
            constexpr int block = 64;
            std::vector<float> x((size_t) block);
            for (int start = 0; start < total; start += block)
            {
                if (start == offAt / block * block)
                    eq.setEnabled(false);
                if (start == onAt / block * block)
                    eq.setEnabled(true);
                if (start == offAgain / block * block)
                    eq.setEnabled(false);
                if (start == reverseAt / block * block)
                    eq.setEnabled(true); // reversed mid-ramp
                for (int i = 0; i < block; ++i)
                    x[(size_t) i] = (float) (amplitude * std::sin(2.0 * pi * sineHz * (start + i) / rate));
                const auto dry = x;
                eq.process(x.data(), block);
                const bool inBypass = start >= offAt / block * block + settled && start + block <= onAt / block * block;
                if (inBypass)
                    reportedBypassed = reportedBypassed && eq.isFullyBypassed();
                for (int i = 0; i < block; ++i)
                {
                    d.push(x[(size_t) i]);
                    if (start >= (int) (0.1 * rate) && start < offAt / block * block)
                        wetPeak = std::max(wetPeak, std::abs(x[(size_t) i]));
                    if (inBypass)
                        bypassExact = bypassExact && x[(size_t) i] == dry[(size_t) i];
                }
            }
            // The ramp is linear, so its ends and the reversal kink the envelope (a slope change, which the second
            // difference sees) but never step it: the largest sample-to-sample step stays within 25% of the sine's
            // own P w. An instant switch steps by |wet - dry| (~1.5 here), and a 1 ms ramp would add ~0.03 per sample.
            const double w = 2.0 * pi * sineHz / rate;
            const float bound = (float) (1.25 * d.peak * w);
            logMessage("wet peak " + juce::String(wetPeak, 3) + ", largest step " + juce::String(d.worstStep, 6) + " (bound "
                       + juce::String(bound, 6) + "), peak 2nd difference " + juce::String(d.worst, 6));
            expectGreaterThan(wetPeak, (float) (4.0 * amplitude), "precondition: on and off differ a lot (an instant switch would step)");
            expect(d.finite, "no NaN/Inf");
            expectLessThan(d.worstStep, bound, "on/off step (largest sample-to-sample change)");
            expect(bypassExact, "fully off: output is bit-identical to the input within 25 ms");
            expect(reportedBypassed, "fully off: isFullyBypassed()");
        }

        beginTest("Sweeping a mid 150->1000 Hz in 100 ms and jumping every control doesn't click");
        for (const double q : { 4.0, 0.7 })
        {
            const double rate = 48000.0, sineHz = 220.0, amplitude = 0.25;
            BassEq eq;
            eq.setGainDb(Band::lowMid, 15.0);
            eq.setFrequencyHz(Band::lowMid, 150.0);
            eq.setQ(Band::lowMid, q);
            eq.prepare(rate, 64);
            const int hold = (int) (0.1 * rate), sweep = (int) (0.1 * rate), jump = (int) (0.05 * rate), block = 64;
            const int sweepEnd = 3 * hold + 2 * sweep, total = sweepEnd + 14 * jump;
            SecondDifference d;
            std::vector<float> x((size_t) block);
            for (int start = 0; start < total; start += block)
            {
                const double t = (double) start;
                if (t < hold)
                    eq.setFrequencyHz(Band::lowMid, 150.0);
                else if (t < hold + sweep)
                    eq.setFrequencyHz(Band::lowMid, 150.0 * std::pow(1000.0 / 150.0, (t - hold) / sweep));
                else if (t < 2 * hold + sweep)
                    eq.setFrequencyHz(Band::lowMid, 1000.0);
                else if (t < 2 * hold + 2 * sweep)
                    eq.setFrequencyHz(Band::lowMid, 1000.0 * std::pow(150.0 / 1000.0, (t - 2 * hold - sweep) / sweep));
                else if (t < sweepEnd)
                    eq.setFrequencyHz(Band::lowMid, 150.0);
                else
                {
                    // Instant jumps of every control (automation, or a click on the curve), one per 50 ms.
                    switch ((start - sweepEnd) / jump)
                    {
                        case 0: eq.setFrequencyHz(Band::lowMid, 1000.0); break;
                        case 1: eq.setFrequencyHz(Band::lowMid, 220.0); break;
                        case 2: eq.setGainDb(Band::lowMid, -15.0); break;
                        case 3: eq.setGainDb(Band::lowMid, 15.0); break;
                        case 4: eq.setQ(Band::lowMid, 0.5); break;
                        case 5: eq.setQ(Band::lowMid, 4.0); break;
                        case 6: eq.setGainDb(Band::bass, 15.0); break;
                        case 7: eq.setBassCorner(BassEq::BassCorner::hz100); break;
                        case 8: eq.setBassCorner(BassEq::BassCorner::hz40); break;
                        case 9: eq.setGainDb(Band::highMid, 15.0); break;
                        case 10: eq.setFrequencyHz(Band::highMid, 500.0); break;
                        case 11: eq.setGainDb(Band::treble, -15.0); break;
                        case 12: eq.setGainDb(Band::bass, -15.0); break;
                        default: eq.setFrequencyHz(Band::highMid, 4000.0); break;
                    }
                }
                for (int i = 0; i < block; ++i)
                    x[(size_t) i] = (float) (amplitude * std::sin(2.0 * pi * sineHz * (start + i) / rate));
                eq.process(x.data(), block);
                for (const float y : x)
                    d.push(y);
            }
            const double w = 2.0 * pi * sineHz / rate;
            const float bound = (float) (3.0 * d.peak * w * w);
            const auto label = "Q " + juce::String(q, 1);
            logMessage(label + ": output peak " + juce::String(d.peak, 3) + ", peak 2nd difference " + juce::String(d.worst, 6)
                       + " (bound " + juce::String(bound, 6) + ")");
            expect(d.finite, label + ": no NaN/Inf");
            expectGreaterThan(d.peak, (float) (3.0 * amplitude), label + ": precondition: the boost passed the sine");
            expectLessThan(d.worst, bound, label + ": click (peak 2nd difference)");
        }

        beginTest("Live curve agrees with the measured response within 0.1 dB");
        for (const double rate : eqTestRates)
        {
            auto off = extremeSettings();
            off.enabled = false;
            const std::vector<std::pair<const char*, BassEq::Settings>> settingsToTry {
                { "busy", busySettings() }, { "extreme", extremeSettings() }, { "off", off }
            };
            for (const auto& [name, s] : settingsToTry)
            {
                const auto h = eqImpulseResponse(s, rate);
                const auto f = BassEq::curveFrequencies(64);
                const auto curve = BassEq::responseCurveDb(s, rate, 64);
                expectEquals((int) curve.size(), 64, "curve size");
                double worst = 0.0, range = 0.0;
                for (size_t i = 0; i < f.size(); ++i)
                {
                    if (f[i] >= 0.49 * rate)
                        continue;
                    worst = std::max(worst, std::abs(curve[i] - toDb(std::abs(eqDft(h, f[i], rate)))));
                    range = std::max(range, std::abs(curve[i]));
                }
                const auto label = juce::String(name) + " @ " + juce::String(rate / 1000.0, 1) + " kHz";
                if (s.enabled)
                    expectGreaterThan(range, 10.0, label + ": precondition: the curve isn't flat");
                expectLessThan(worst, 0.1, label + ": curve vs measured (dB)");
            }
        }

        beginTest("Chunk invariance: block sizes 1/17/64/4096 are bit-identical");
        {
            const double rate = 48000.0;
            const auto input = eqNoise(20000, 0.3f, 7);
            const int events[] = { 0, 6000, 9000, 9500, 15000 };
            std::vector<std::vector<float>> outputs;
            for (const int block : { 4096, 1, 17, 64 })
            {
                BassEq eq;
                eq.setSettings(busySettings());
                eq.prepare(rate, 4096);
                auto y = input;
                int start = 0, nextEvent = 0;
                while (start < (int) y.size())
                {
                    if (nextEvent < (int) std::size(events) && start == events[nextEvent])
                    {
                        switch (nextEvent++)
                        {
                            case 0: eq.setSettings(extremeSettings()); break; // smoothing in flight from sample 0
                            case 1: eq.setFrequencyHz(Band::lowMid, 150.0); break;
                            case 2: eq.setEnabled(false); break;
                            case 3: eq.setEnabled(true); break;
                            default: eq.setBassCorner(BassEq::BassCorner::hz40); break;
                        }
                    }
                    int end = std::min(start + block, (int) y.size());
                    if (nextEvent < (int) std::size(events))
                        end = std::min(end, events[nextEvent]);
                    eq.process(y.data() + start, end - start);
                    start = end;
                }
                outputs.push_back(y);
            }
            double changed = 0.0;
            for (size_t i = 0; i < input.size(); ++i)
                changed += std::abs((double) outputs[0][i] - input[i]);
            expectGreaterThan(changed, 100.0, "precondition: the EQ changes the signal");
            for (size_t k = 1; k < outputs.size(); ++k)
                expect(outputs[k] == outputs[0], "block size variant " + juce::String((int) k) + " differs from 4096");
        }

        beginTest("process() and setters don't allocate");
        {
            BassEq eq;
            eq.prepare(48000.0, 512);
            auto x = eqNoise(512, 0.3f, 3);
            alloc_tracker::begin();
            for (int b = 0; b < 50; ++b)
            {
                if (b == 10)
                    eq.setSettings(extremeSettings());
                if (b == 20)
                {
                    eq.setGainDb(Band::treble, 3.0);
                    eq.setFrequencyHz(Band::highMid, 3000.0);
                    eq.setQ(Band::lowMid, 2.0);
                    eq.setBassCorner(BassEq::BassCorner::hz40);
                }
                if (b == 30)
                    eq.setEnabled(false);
                if (b == 40)
                    eq.setEnabled(true);
                eq.process(x.data(), 512);
            }
            const int allocations = alloc_tracker::end();
            expectEquals(allocations, 0, "allocations in process/setters");
            expect(std::isfinite(x[0]), "precondition: processed");
        }

        beginTest("Non-finite parameter values are ignored: settings unchanged, output finite and identical");
        {
            constexpr double nan = std::numeric_limits<double>::quiet_NaN();
            constexpr double inf = std::numeric_limits<double>::infinity();
            BassEq clean, poisoned;
            clean.setSettings(busySettings());
            poisoned.setSettings(busySettings());
            clean.prepare(48000.0, 240);
            poisoned.prepare(48000.0, 240);
            const auto input = eqNoise(4800, 0.5f, 11);
            auto a = input;
            auto b = input;
            BassEq::Settings bad = busySettings();
            bad.bassDb = bad.lowMidDb = bad.highMidDb = inf;
            bad.trebleDb = -inf;
            bad.lowMidHz = bad.highMidHz = nan;
            bad.lowMidQ = inf;
            bad.highMidQ = nan;
            constexpr int chunk = 240;
            for (size_t position = 0; position < input.size(); position += chunk)
            {
                for (const double v : { nan, inf, -inf })
                    for (const auto band : { Band::bass, Band::lowMid, Band::highMid, Band::treble })
                    {
                        poisoned.setGainDb(band, v);
                        poisoned.setFrequencyHz(band, v);
                        poisoned.setQ(band, v);
                    }
                poisoned.setSettings(bad);
                clean.process(a.data() + position, chunk);
                poisoned.process(b.data() + position, chunk);
            }
            const auto& sc = clean.getSettings();
            const auto& sp = poisoned.getSettings();
            expect(sc.bassDb == sp.bassDb && sc.lowMidDb == sp.lowMidDb && sc.highMidDb == sp.highMidDb
                       && sc.trebleDb == sp.trebleDb && sc.lowMidHz == sp.lowMidHz && sc.highMidHz == sp.highMidHz
                       && sc.lowMidQ == sp.lowMidQ && sc.highMidQ == sp.highMidQ,
                   "settings unchanged");
            expect(std::all_of(b.begin(), b.end(), [](float v) { return std::isfinite(v); }), "output finite");
            expect(a == b, "output identical to the unpoisoned EQ");
            expect(a != input, "precondition: the EQ changes the signal");

            // The curve is just as robust: NaN settings and frequencies give finite values.
            const double f[] = { nan, inf, -inf, 1000.0 };
            double out[4] {};
            BassEq::magnitudeResponseDb(bad, 48000.0, f, out, 4);
            expect(std::all_of(std::begin(out), std::end(out), [](double v) { return std::isfinite(v); }), "curve finite");
        }
    }
};

static BassEqTests bassEqTests;
