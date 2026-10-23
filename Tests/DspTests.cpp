// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

// DSP block library (Source/dsp): responses against closed forms, crossover flatness, phase tools,
// modulation clicks, chunk invariance, real-time safety, denormals and the output safety stage.
//
// "Closed form" below is the analog prototype evaluated through the bilinear map the TPT filters implement:
// s = j tan(pi f / fs) / g. At f = corner this is exactly s = j, so the corner values (-3.01 dB Butterworth,
// -6.02 dB Linkwitz-Riley, half-gain shelf, -90/-180 deg allpass) are independent anchors.

#include <algorithm>
#include <cmath>
#include <complex>
#include <functional>
#include <limits>
#include <random>
#include <vector>

#include <juce_core/juce_core.h>

#include "AllocationTracker.h"
#include "dsp/Alignment.h"
#include "dsp/Crossover.h"
#include "dsp/Filters.h"
#include "dsp/Safety.h"

namespace
{
using namespace umbriel::dsp;
using cplx = std::complex<double>;

constexpr double testRates[] = { 44100.0, 48000.0, 96000.0 };

int irLength(double rate)
{
    return rate > 50000.0 ? 131072 : 65536;
}

// Third-octave-ish log grid, 20 Hz .. 20 kHz.
std::vector<double> frequencyGrid(int pointsPerOctave = 3)
{
    std::vector<double> f;
    for (double x = std::log2(20.0); x <= std::log2(20000.0) + 1.0e-9; x += 1.0 / pointsPerOctave)
        f.push_back(std::exp2(x));
    return f;
}

cplx dft(const std::vector<float>& h, double hz, double rate)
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

double db(double magnitude)
{
    return 20.0 * std::log10(std::max(magnitude, 1.0e-30));
}

// Normalised analog frequency for a TPT filter with corner g.
cplx sOf(double hz, double rate, double g)
{
    return { 0.0, std::tan(pi * hz / rate) / g };
}

template <typename Block>
std::vector<float> impulseResponse(Block& block, int length)
{
    std::vector<float> h((size_t) length, 0.0f);
    h[0] = 1.0f;
    block.process(h.data(), length);
    return h;
}

// Every block of the library in a plausible order, so invariance and safety tests cover them all.
struct Chain
{
    SubHpf subHpf;
    DcBlocker dc;
    Shelf grunt { Shelf::Type::low, 250.0 };
    Shelf attack { Shelf::Type::high, 2500.0 };
    LinkwitzRileyCrossover crossover;
    FractionalDelay delay;
    Polarity polarity;
    Allpass1 allpass1;
    Allpass2 allpass2;
    FizzLpf fizz;
    OutputLimiter limiter;
    NanGuard guard;
    std::vector<float> low, high;

    void prepare(double rate, int maxBlock)
    {
        subHpf.prepare(rate, maxBlock);
        dc.prepare(rate, maxBlock);
        grunt.prepare(rate, maxBlock);
        attack.prepare(rate, maxBlock);
        crossover.prepare(rate, maxBlock);
        delay.prepare(rate, maxBlock);
        polarity.prepare(rate, maxBlock);
        allpass1.prepare(rate, maxBlock);
        allpass2.prepare(rate, maxBlock);
        fizz.prepare(rate, maxBlock);
        limiter.prepare(rate, maxBlock);
        guard.prepare(rate, maxBlock);
        low.assign((size_t) maxBlock, 0.0f);
        high.assign((size_t) maxBlock, 0.0f);
    }

    // Moves every smoothed parameter, so smoothing is in flight across block boundaries.
    void setTargets()
    {
        subHpf.setOrder(4);
        subHpf.setCutoff(30.0);
        grunt.setGainDb(6.0);
        attack.setGainDb(-4.0);
        crossover.setSplitHz(600.0);
        crossover.setOverlapOct(0.4);
        delay.setDelayMs(0.73);
        polarity.setInverted(true);
        allpass1.setPhaseAt(60.0, 150.0);
        allpass2.setCornerHz(300.0);
        fizz.setCutoff(3000.0);
    }

    void process(float* io, int n)
    {
        subHpf.process(io, n);
        dc.process(io, n);
        crossover.process(io, low.data(), high.data(), n);
        delay.process(low.data(), n);
        allpass1.process(low.data(), n);
        allpass2.process(low.data(), n);
        grunt.process(high.data(), n);
        attack.process(high.data(), n);
        polarity.process(high.data(), n);
        fizz.process(high.data(), n);
        for (int i = 0; i < n; ++i)
            io[i] = 2.0f * (low[(size_t) i] + high[(size_t) i]); // +6 dB so the limiter works too
        limiter.process(io, n);
        guard.process(io, n, subHpf, dc, grunt, attack, crossover, delay, allpass1, allpass2, fizz, limiter);
    }
};

std::vector<float> noise(int length, float amplitude, unsigned seed = 1)
{
    std::mt19937 rng(seed);
    std::uniform_real_distribution<float> dist(-amplitude, amplitude);
    std::vector<float> x((size_t) length);
    for (auto& v : x)
        v = dist(rng);
    return x;
}
} // namespace

class DspTests : public juce::UnitTest
{
public:
    DspTests() : juce::UnitTest("DSP block library", "Dsp") {}

    // Checks a measured response against the closed form: within tolDb wherever the expected level is above
    // -60 dB, and within 1e-4 linear elsewhere (deep stopband, where float rounding dominates).
    void expectResponse(const std::vector<float>& h, double rate, const std::function<cplx(double)>& expected,
                        double tolDb, const juce::String& label)
    {
        double worst = 0.0;
        for (const double f : frequencyGrid())
        {
            if (f >= 0.49 * rate)
                continue;
            const double measured = std::abs(dft(h, f, rate));
            const double wanted = std::abs(expected(f));
            if (db(wanted) > -60.0)
                worst = std::max(worst, std::abs(db(measured) - db(wanted)));
            else
                expectWithinAbsoluteError(measured, wanted, 1.0e-4, label + " stopband at " + juce::String(f, 1));
        }
        expectLessThan(worst, tolDb, label + ": worst deviation from closed form (dB)");
    }

    // Two identically set-up blocks run the same noise; one gets every NaN/+-Inf setter call before each chunk.
    // Its output must stay finite and bit-identical to the clean one, i.e. no setting moved.
    template <typename BlockType, typename Process, typename Poison>
    void expectIgnoresNonFinite(const juce::String& name, const BlockType& prototype, Process&& process, Poison&& poison)
    {
        auto clean = prototype;
        auto poisoned = prototype;
        const auto input = noise(4800, 0.5f, 11);
        auto a = input;
        auto b = input;
        constexpr int chunk = 240;
        for (size_t position = 0; position < input.size(); position += chunk)
        {
            for (const double bad : { std::numeric_limits<double>::quiet_NaN(), std::numeric_limits<double>::infinity(),
                                      -std::numeric_limits<double>::infinity() })
                poison(poisoned, bad);
            process(clean, a.data() + position, chunk);
            process(poisoned, b.data() + position, chunk);
        }
        expect(std::all_of(b.begin(), b.end(), [](float v) { return std::isfinite(v); }), name + ": output stays finite");
        expect(a == b, name + ": settings unchanged (output differs from a clean run)");
        expect(a != input, "precondition: " + name + " changes the signal");
    }

    void runTest() override
    {
        beginTest("Sub HPF matches Butterworth (2nd and 4th order)");
        for (const double rate : testRates)
            for (const double fc : { 20.0, 24.0, 30.0, 35.0 })
                for (const int order : { 2, 4 })
                {
                    SubHpf hpf;
                    hpf.setCutoff(fc);
                    hpf.setOrder(order);
                    hpf.prepare(rate, 512);
                    const auto h = impulseResponse(hpf, irLength(rate));
                    const double g = std::tan(pi * fc / rate);
                    const auto label = "Sub HPF " + juce::String(fc) + " Hz order " + juce::String(order) + " @ "
                                       + juce::String(rate);
                    // |H|^2 = w^2N / (1 + w^2N) in the prewarped domain.
                    expectResponse(h, rate, [&](double f) {
                        const double w = std::abs(sOf(f, rate, g));
                        const double p = std::pow(w, 2.0 * order);
                        return cplx(std::sqrt(p / (1.0 + p)), 0.0);
                    }, 0.005, label);
                    expectWithinAbsoluteError(db(std::abs(dft(h, fc, rate))), -3.0103, 0.005, label + " corner");
                    expectWithinAbsoluteError(std::abs(dft(h, 1000.0, rate)), 1.0, 1.0e-4, label + " passband");
                }

        beginTest("DC blocker is a 5 Hz one-pole high-pass");
        for (const double rate : testRates)
        {
            DcBlocker dc;
            dc.prepare(rate, 512);
            const auto h = impulseResponse(dc, irLength(rate));
            const double g = std::tan(pi * DcBlocker::cutoffHz / rate);
            expectResponse(h, rate, [&](double f) {
                const auto s = sOf(f, rate, g);
                return s / (1.0 + s);
            }, 0.005, "DC blocker @ " + juce::String(rate));

            DcBlocker step;
            step.prepare(rate, 512);
            std::vector<float> dcIn((size_t) rate, 0.5f); // 1 s of DC
            step.process(dcIn.data(), (int) dcIn.size());
            expectLessThan(std::abs(dcIn.back()), 1.0e-6f, "DC removed after 1 s");
        }

        beginTest("Grunt / Attack shelves match the closed form");
        for (const double rate : testRates)
            for (const auto type : { Shelf::Type::low, Shelf::Type::high })
                for (const double gainDb : { -6.0, 3.0, 9.0 })
                {
                    const double fc = type == Shelf::Type::low ? 250.0 : 2500.0;
                    Shelf shelf(type, fc);
                    shelf.setGainDb(gainDb);
                    shelf.prepare(rate, 512);
                    const auto h = impulseResponse(shelf, irLength(rate));
                    const double a = std::pow(10.0, gainDb / 40.0), k = std::sqrt(2.0), g = std::tan(pi * fc / rate);
                    const auto label = juce::String(type == Shelf::Type::low ? "Low" : "High") + " shelf "
                                       + juce::String(gainDb) + " dB @ " + juce::String(rate);
                    expectResponse(h, rate, [&](double f) {
                        if (type == Shelf::Type::low)
                        {
                            const auto s = sOf(f, rate, g / std::sqrt(a));
                            return (s * s + k * a * s + a * a) / (s * s + k * s + 1.0);
                        }
                        const auto s = sOf(f, rate, g * std::sqrt(a));
                        return (a * a * s * s + k * a * s + 1.0) / (s * s + k * s + 1.0);
                    }, 0.005, label);
                    expectWithinAbsoluteError(db(std::abs(dft(h, fc, rate))), gainDb / 2.0, 0.005, label + " half gain at corner");
                    const double plateauHz = type == Shelf::Type::low ? 20.0 : 0.45 * rate;
                    expectWithinAbsoluteError(db(std::abs(dft(h, plateauHz, rate))), gainDb, 0.25,
                                              label + " plateau");
                }

        beginTest("Fizz LPF is a 12 dB/oct Butterworth low-pass");
        for (const double rate : testRates)
            for (const double fc : { 2000.0, 5500.0, 12000.0, 20000.0 })
            {
                FizzLpf fizz;
                fizz.setCutoff(fc);
                fizz.prepare(rate, 512);
                expectWithinAbsoluteError(fizz.getEffectiveCutoff(), fc, 1.0e-6, "fizz cutoff");
                const auto h = impulseResponse(fizz, irLength(rate));
                const double g = std::tan(pi * fc / rate);
                const auto label = "Fizz " + juce::String(fc) + " Hz @ " + juce::String(rate);
                expectResponse(h, rate, [&](double f) {
                    const auto s = sOf(f, rate, g);
                    return 1.0 / (s * s + std::sqrt(2.0) * s + 1.0);
                }, 0.005, label);
                if (fc < 0.45 * rate)
                    expectWithinAbsoluteError(db(std::abs(dft(h, fc, rate))), -3.0103, 0.005, label + " corner");
            }

        beginTest("Linkwitz-Riley bands match closed form; LR2 and LR4 sum flat +-0.05 dB");
        for (const double rate : testRates)
            for (const auto slope : { LinkwitzRileyCrossover::Slope::lr2, LinkwitzRileyCrossover::Slope::lr4 })
                for (const double split : { 50.0, 150.0, 400.0, 1000.0 })
                {
                    const bool lr4 = slope == LinkwitzRileyCrossover::Slope::lr4;
                    const auto label = juce::String(lr4 ? "LR4 " : "LR2 ") + juce::String(split) + " Hz @ " + juce::String(rate);
                    LinkwitzRileyCrossover x;
                    x.setSlope(slope);
                    x.setSplitHz(split);
                    x.prepare(rate, 512);
                    const int n = irLength(rate);
                    std::vector<float> in((size_t) n, 0.0f), lo((size_t) n), hi((size_t) n);
                    in[0] = 1.0f;
                    x.process(in.data(), lo.data(), hi.data(), n);

                    const double g = std::tan(pi * split / rate);
                    const auto lowForm = [&](double f) {
                        const auto s = sOf(f, rate, g);
                        return lr4 ? std::pow(1.0 / (s * s + std::sqrt(2.0) * s + 1.0), 2.0) : 1.0 / ((s + 1.0) * (s + 1.0));
                    };
                    const auto highForm = [&](double f) {
                        const auto s = sOf(f, rate, g);
                        return lr4 ? std::pow(s * s / (s * s + std::sqrt(2.0) * s + 1.0), 2.0) : -s * s / ((s + 1.0) * (s + 1.0));
                    };
                    expectResponse(lo, rate, lowForm, 0.005, label + " low band");
                    expectResponse(hi, rate, highForm, 0.005, label + " high band");
                    expectWithinAbsoluteError(db(std::abs(dft(lo, split, rate))), -6.0206, 0.005, label + " low at Split");
                    expectWithinAbsoluteError(db(std::abs(dft(hi, split, rate))), -6.0206, 0.005, label + " high at Split");

                    double worstSum = 0.0;
                    for (const double f : frequencyGrid(12))
                        if (f < 0.49 * rate)
                            worstSum = std::max(worstSum, std::abs(db(std::abs(dft(lo, f, rate) + dft(hi, f, rate)))));
                    expectLessThan(worstSum, 0.05, label + ": |low + high| deviation from 0 dB");
                }

        beginTest("Overlap moves the corners apart (+) and together (-)");
        for (const double overlapOct : { -1.0, -0.5, 0.5, 1.0 })
        {
            const double rate = 48000.0, split = 200.0;
            LinkwitzRileyCrossover x;
            x.setSplitHz(split);
            x.setOverlapOct(overlapOct);
            x.prepare(rate, 512);
            expectWithinAbsoluteError(x.getLowCornerHz(), split * std::exp2(overlapOct / 2.0), 1.0e-9, "low corner");
            expectWithinAbsoluteError(x.getHighCornerHz(), split * std::exp2(-overlapOct / 2.0), 1.0e-9, "high corner");
            const int n = irLength(rate);
            std::vector<float> in((size_t) n, 0.0f), lo((size_t) n), hi((size_t) n);
            in[0] = 1.0f;
            x.process(in.data(), lo.data(), hi.data(), n);
            const auto label = "Overlap " + juce::String(overlapOct);
            expectWithinAbsoluteError(db(std::abs(dft(lo, x.getLowCornerHz(), rate))), -6.0206, 0.005, label + " low corner -6 dB");
            expectWithinAbsoluteError(db(std::abs(dft(hi, x.getHighCornerHz(), rate))), -6.0206, 0.005, label + " high corner -6 dB");
            // At Split each band is louder than the -6 dB crossover point when they overlap, quieter with a gap.
            const double lowAtSplit = db(std::abs(dft(lo, split, rate))), highAtSplit = db(std::abs(dft(hi, split, rate)));
            const double r = std::exp2(std::abs(overlapOct) / 2.0); // corner-to-Split ratio
            const double expected = -10.0 * std::log10(1.0 + std::pow(overlapOct > 0.0 ? 1.0 / r : r, 4.0)) * 2.0;
            expectWithinAbsoluteError(lowAtSplit, expected, 0.05, label + " low band at Split");
            expectWithinAbsoluteError(highAtSplit, expected, 0.05, label + " high band at Split");
            if (overlapOct > 0.0)
                expectGreaterThan(lowAtSplit, -6.0, label + ": overlapping bands");
            else
                expectLessThan(lowAtSplit, -6.1, label + ": a gap");
        }

        beginTest("Allpasses: magnitude 1 +-1e-4 and exact phase at the corner");
        for (const double rate : testRates)
        {
            for (const double fc : { 50.0, 150.0, 1000.0 })
            {
                Allpass1 ap1;
                ap1.setCornerHz(fc);
                ap1.prepare(rate, 512);
                const auto h1 = impulseResponse(ap1, irLength(rate));
                for (const double q : { 0.5, 0.707, 2.0 })
                {
                    Allpass2 ap2;
                    ap2.setCornerHz(fc);
                    ap2.setQ(q);
                    ap2.prepare(rate, 512);
                    const auto h2 = impulseResponse(ap2, irLength(rate));
                    for (const double f : frequencyGrid())
                        if (f < 0.49 * rate)
                            expectWithinAbsoluteError(std::abs(dft(h2, f, rate)), 1.0, 1.0e-4, "AP2 magnitude");
                    expectWithinAbsoluteError(std::abs(std::arg(dft(h2, fc, rate))), pi, 1.0e-4, "AP2 -180 deg at corner");
                }
                for (const double f : frequencyGrid())
                    if (f < 0.49 * rate)
                        expectWithinAbsoluteError(std::abs(dft(h1, f, rate)), 1.0, 1.0e-4, "AP1 magnitude");
                expectWithinAbsoluteError(std::arg(dft(h1, fc, rate)), -pi / 2.0, 1.0e-4, "AP1 -90 deg at corner");
            }

            for (const double degrees : { 10.0, 45.0, 120.0, 170.0 })
            {
                Allpass1 ap;
                ap.setPhaseAt(degrees, 150.0);
                ap.prepare(rate, 512);
                const auto h = impulseResponse(ap, irLength(rate));
                expectWithinAbsoluteError(std::arg(dft(h, 150.0, rate)) * 180.0 / pi, -degrees, 0.01,
                                          "Phase rotate " + juce::String(degrees) + " deg at 150 Hz");
            }
        }

        beginTest("Fractional delay (Lagrange 3rd order) is accurate across Split +-1 octave");
        for (const double rate : testRates)
        {
            for (const double ms : { 0.0, 0.004, 0.011, 0.25, 0.7319, 1.5, 2.0 })
            {
                FractionalDelay d;
                d.setDelayMs(ms);
                d.prepare(rate, 512);
                const double samples = ms * 0.001 * rate;
                expectWithinAbsoluteError(d.getCurrentDelaySamples(), samples, 1.0e-9, "delay setting");
                const auto h = impulseResponse(d, 512);
                const auto label = juce::String(ms, 4) + " ms @ " + juce::String(rate);
                for (const double f : { 25.0, 100.0, 500.0, 1000.0, 2000.0 })
                {
                    const double w = 2.0 * pi * f / rate;
                    const auto response = dft(h, f, rate) * std::polar(1.0, w * samples);
                    expectWithinAbsoluteError(std::arg(response) / w, 0.0, 0.01, label + " phase delay error (samples) at " + juce::String(f));
                    expectWithinAbsoluteError(db(std::abs(response)), 0.0, 0.05, label + " magnitude at " + juce::String(f));
                }
            }

            // Integer delays are exact copies; requests beyond 2 ms are clamped.
            FractionalDelay d;
            d.setDelayMs(1000.0 * 7.0 / rate);
            d.prepare(rate, 512);
            auto x = noise(600, 0.5f);
            auto y = x;
            d.process(y.data(), (int) y.size());
            bool exact = true;
            for (size_t i = 7; i < y.size(); ++i)
                exact = exact && y[i] == x[i - 7];
            expect(exact, "integer delay is bit-exact");
            d.setDelayMsImmediate(10.0);
            expectWithinAbsoluteError(d.getCurrentDelaySamples(), 0.002 * rate, 1.0e-9, "clamped to 2 ms");
        }

        beginTest("Polarity flips through a ramp, never a jump");
        {
            Polarity p;
            p.prepare(48000.0, 512);
            std::vector<float> ones(2000, 0.5f);
            p.setInverted(true);
            p.process(ones.data(), (int) ones.size());
            float maxStep = 0.0f;
            for (size_t i = 1; i < ones.size(); ++i)
                maxStep = std::max(maxStep, std::abs(ones[i] - ones[i - 1]));
            expectEquals(ones.back(), -0.5f, "inverted after the ramp");
            expectLessThan(maxStep, 0.5f * 2.0f / 200.0f, "ramp step");
        }

        beginTest("Split sweeps 50<->1000 Hz in 100 ms and jumps don't click");
        for (const auto slope : { LinkwitzRileyCrossover::Slope::lr2, LinkwitzRileyCrossover::Slope::lr4 })
        {
            const double rate = 48000.0, sineHz = 220.0, amplitude = 0.5;
            LinkwitzRileyCrossover x;
            x.setSlope(slope);
            x.setSplitHz(50.0);
            x.prepare(rate, 64);
            const int hold = (int) (0.1 * rate), sweep = (int) (0.1 * rate), block = 64;
            // Schedule of Split targets, one per 64-sample block: hold, sweep up, hold, sweep down, hold, then the
            // same as instant jumps (automation or a click on the display), with Overlap thrown about too.
            const int total = 9 * hold;
            float worstLow = 0.0f, worstHigh = 0.0f, worstSum = 0.0f;
            std::vector<float> in((size_t) block), lo((size_t) block), hi((size_t) block);
            float prevLo[2] {}, prevHi[2] {}, prevSum[2] {};
            bool finite = true;
            for (int start = 0; start < total; start += block)
            {
                const double t = (double) start;
                double target = 50.0;
                double overlapTarget = 0.0;
                if (t < hold)
                    target = 50.0;
                else if (t < hold + sweep)
                    target = 50.0 * std::pow(20.0, (t - hold) / sweep);
                else if (t < 2 * hold + sweep)
                    target = 1000.0;
                else if (t < 2 * hold + 2 * sweep)
                    target = 1000.0 * std::pow(1.0 / 20.0, (t - 2 * hold - sweep) / sweep);
                else if (t < 3 * hold + 2 * sweep)
                    target = 50.0;
                else if (t < 4 * hold + 2 * sweep)
                    target = 1000.0;
                else if (t < 5 * hold + 2 * sweep)
                    target = 50.0;
                else if (t < 6 * hold + 2 * sweep)
                    overlapTarget = 1.0;
                else
                    overlapTarget = -1.0;
                x.setSplitHz(target);
                x.setOverlapOct(overlapTarget);
                for (int i = 0; i < block; ++i)
                    in[(size_t) i] = (float) (amplitude * std::sin(2.0 * pi * sineHz * (start + i) / rate));
                x.process(in.data(), lo.data(), hi.data(), block);
                for (int i = 0; i < block; ++i)
                {
                    const float l = lo[(size_t) i], h = hi[(size_t) i], s = l + h;
                    finite = finite && std::isfinite(l) && std::isfinite(h);
                    if (start + i >= 2)
                    {
                        worstLow = std::max(worstLow, std::abs(l - 2.0f * prevLo[0] + prevLo[1]));
                        worstHigh = std::max(worstHigh, std::abs(h - 2.0f * prevHi[0] + prevHi[1]));
                        worstSum = std::max(worstSum, std::abs(s - 2.0f * prevSum[0] + prevSum[1]));
                    }
                    prevLo[1] = prevLo[0];
                    prevLo[0] = l;
                    prevHi[1] = prevHi[0];
                    prevHi[0] = h;
                    prevSum[1] = prevSum[0];
                    prevSum[0] = s;
                }
            }
            // A click is a jump in value or slope, which shows up in the second difference. The sine's own peak
            // second difference is A w^2; the bound allows 3x that.
            const double w = 2.0 * pi * sineHz / rate;
            const float bound = (float) (3.0 * amplitude * w * w);
            const auto label = juce::String(slope == LinkwitzRileyCrossover::Slope::lr4 ? "LR4" : "LR2");
            expect(finite, label + ": no NaN/Inf");
            logMessage(label + " peak 2nd difference: low " + juce::String(worstLow, 6) + ", high " + juce::String(worstHigh, 6)
                       + ", sum " + juce::String(worstSum, 6) + " (bound " + juce::String(bound, 6) + ")");
            expectLessThan(worstLow, bound, label + " low band click");
            expectLessThan(worstHigh, bound, label + " high band click");
            expectLessThan(worstSum, bound, label + " sum click");
        }

        beginTest("Chunk invariance: block sizes 1/17/64/4096 are bit-identical");
        {
            const double rate = 48000.0;
            const auto input = noise(20000, 0.3f, 7);
            std::vector<std::vector<float>> outputs;
            for (const int block : { 4096, 1, 17, 64 })
            {
                Chain chain;
                chain.prepare(rate, 4096);
                chain.setTargets();
                auto y = input;
                for (int start = 0; start < (int) y.size(); start += block)
                    chain.process(y.data() + start, std::min(block, (int) y.size() - start));
                outputs.push_back(y);
            }
            double energy = 0.0;
            for (const float v : outputs[0])
                energy += (double) v * v;
            expectGreaterThan(energy, 1.0, "precondition: the chain passes signal");
            for (size_t k = 1; k < outputs.size(); ++k)
                expect(outputs[k] == outputs[0], "block size variant " + juce::String((int) k) + " differs from 4096");
        }

        beginTest("Setters ignore NaN and +-Inf: settings unchanged, output finite");
        {
            constexpr double nan = std::numeric_limits<double>::quiet_NaN();
            constexpr double inf = std::numeric_limits<double>::infinity();

            Smoother smoother(0.0);
            smoother.prepare(48000.0, 0.01, 1.0e-6);
            smoother.setTarget(2.0);
            for (const double bad : { nan, inf, -inf })
            {
                smoother.setTarget(bad);
                expectEquals(smoother.getTarget(), 2.0, "Smoother::setTarget");
                smoother.snapTo(bad);
                expectEquals(smoother.getTarget(), 2.0, "Smoother::snapTo target");
                expect(std::isfinite(smoother.getCurrent()), "Smoother::snapTo current");
            }
            for (int i = 0; i < 48000; ++i)
                smoother.next();
            expectEquals(smoother.getCurrent(), 2.0, "the smoother still reaches its target");

            constexpr double rate = 48000.0;
            {
                LinkwitzRileyCrossover x;
                x.prepare(rate, 512);
                x.setSplitHzImmediate(220.0);
                x.setOverlapOctImmediate(0.3);
                std::vector<float> high(512);
                expectIgnoresNonFinite(
                    "LinkwitzRileyCrossover", x,
                    [&high](LinkwitzRileyCrossover& c, float* io, int n) {
                        c.process(io, io, high.data(), n);
                        for (int i = 0; i < n; ++i)
                            io[i] += 0.37f * high[(size_t) i]; // both bands count
                    },
                    [](LinkwitzRileyCrossover& c, double bad) {
                        c.setSplitHz(bad);
                        c.setOverlapOct(bad);
                        c.setSplitHzImmediate(bad);
                        c.setOverlapOctImmediate(bad);
                    });
                for (const double bad : { nan, inf, -inf })
                {
                    x.setSplitHz(bad);
                    x.setOverlapOct(bad);
                    x.setSplitHzImmediate(bad);
                    x.setOverlapOctImmediate(bad);
                }
                expectWithinAbsoluteError(x.getCurrentSplitHz(), 220.0, 1.0e-9, "crossover split");
                expectWithinAbsoluteError(x.getCurrentOverlapOct(), 0.3, 1.0e-12, "crossover overlap");
            }
            {
                SubHpf hpf;
                hpf.prepare(rate, 512);
                hpf.setCutoff(30.0);
                expectIgnoresNonFinite("SubHpf", hpf, [](SubHpf& f, float* io, int n) { f.process(io, n); },
                                       [](SubHpf& f, double bad) { f.setCutoff(bad); });
                hpf.setCutoff(nan);
                expectEquals(hpf.getCutoff(), 30.0, "sub HPF cutoff");
            }
            for (const auto type : { Shelf::Type::low, Shelf::Type::high })
            {
                Shelf shelf(type, 250.0);
                shelf.prepare(rate, 512);
                shelf.setGainDbImmediate(6.0);
                expectIgnoresNonFinite("Shelf", shelf, [](Shelf& s, float* io, int n) { s.process(io, n); },
                                       [](Shelf& s, double bad) {
                                           s.setGainDb(bad);
                                           s.setGainDbImmediate(bad);
                                           s.setCornerHz(bad);
                                       });
                shelf.setCornerHz(inf);
                expectEquals(shelf.getCornerHz(), 250.0, "shelf corner");
            }
            {
                FizzLpf fizz;
                fizz.prepare(rate, 512);
                fizz.setCutoffImmediate(4000.0);
                expectIgnoresNonFinite("FizzLpf", fizz, [](FizzLpf& f, float* io, int n) { f.process(io, n); },
                                       [](FizzLpf& f, double bad) {
                                           f.setCutoff(bad);
                                           f.setCutoffImmediate(bad);
                                       });
                for (const double bad : { nan, inf, -inf })
                {
                    fizz.setCutoff(bad);
                    fizz.setCutoffImmediate(bad);
                }
                expectWithinAbsoluteError(fizz.getEffectiveCutoff(), 4000.0, 1.0e-9, "fizz cutoff");
            }
            {
                FractionalDelay delay;
                delay.prepare(rate, 512);
                delay.setDelayMsImmediate(1.234);
                expectIgnoresNonFinite("FractionalDelay", delay,
                                       [](FractionalDelay& d, float* io, int n) { d.process(io, n); },
                                       [](FractionalDelay& d, double bad) {
                                           d.setDelayMs(bad);
                                           d.setDelayMsImmediate(bad);
                                       });
                for (const double bad : { nan, inf, -inf })
                    delay.setDelayMsImmediate(bad);
                expectWithinAbsoluteError(delay.getCurrentDelaySamples(), 1.234e-3 * rate, 1.0e-9, "delay");
            }
            {
                Allpass1 allpass;
                allpass.prepare(rate, 512);
                allpass.setPhaseAt(60.0, 200.0);
                allpass.snapToTarget();
                const double corner = allpass.getCornerHz();
                expectIgnoresNonFinite("Allpass1", allpass, [](Allpass1& f, float* io, int n) { f.process(io, n); },
                                       [](Allpass1& f, double bad) {
                                           f.setCornerHz(bad);
                                           f.setPhaseAt(bad, 200.0);
                                           f.setPhaseAt(60.0, bad);
                                       });
                for (const double bad : { nan, inf, -inf })
                {
                    allpass.setCornerHz(bad);
                    allpass.setPhaseAt(bad, bad);
                }
                allpass.snapToTarget();
                expectEquals(allpass.getCornerHz(), corner, "allpass1 corner");
            }
            {
                Allpass2 allpass;
                allpass.prepare(rate, 512);
                allpass.setCornerHz(300.0);
                allpass.setQ(1.5);
                allpass.snapToTarget();
                expectIgnoresNonFinite("Allpass2", allpass, [](Allpass2& f, float* io, int n) { f.process(io, n); },
                                       [](Allpass2& f, double bad) {
                                           f.setCornerHz(bad);
                                           f.setQ(bad);
                                       });
            }
        }

        beginTest("process() and setters don't allocate");
        {
            Chain chain;
            chain.prepare(48000.0, 512);
            auto x = noise(512, 0.3f, 3);
            alloc_tracker::begin();
            for (int b = 0; b < 50; ++b)
            {
                if (b == 10)
                    chain.setTargets();
                if (b == 20)
                {
                    chain.crossover.setSlope(LinkwitzRileyCrossover::Slope::lr2);
                    chain.subHpf.setOrder(2);
                    chain.delay.setDelayMs(1.9);
                }
                chain.process(x.data(), 512);
            }
            const int allocations = alloc_tracker::end();
            expectEquals(allocations, 0, "allocations in process");
            expect(std::isfinite(x[0]), "precondition: processed");
        }

        beginTest("Denormal tails are flushed to exact zero");
        for (const double rate : { 44100.0, 96000.0 })
        {
            // Impulse, then 30 s of silence; no output sample may be subnormal and the last second must be exact
            // zeros. Runs without flush-to-zero (the test thread's default), so the blocks must do it themselves.
            const auto checkTail = [&](const juce::String& name, const std::function<void(float*, int)>& process) {
                int subnormals = 0;
                double lastNonzeroSeconds = -1.0;
                const int blocks = (int) (30.0 * rate / 4096);
                std::vector<float> buf(4096);
                for (int b = 0; b < blocks; ++b)
                {
                    std::fill(buf.begin(), buf.end(), 0.0f);
                    if (b == 0)
                        buf[0] = 1.0f;
                    process(buf.data(), 4096);
                    for (int i = 0; i < 4096; ++i)
                    {
                        subnormals += std::fpclassify(buf[(size_t) i]) == FP_SUBNORMAL ? 1 : 0;
                        if (buf[(size_t) i] != 0.0f)
                            lastNonzeroSeconds = (b * 4096 + i) / rate;
                    }
                }
                const auto label = name + " @ " + juce::String(rate);
                expectGreaterOrEqual(lastNonzeroSeconds, 0.0, "precondition: the impulse came through, " + label);
                expectLessThan(lastNonzeroSeconds, 29.0, label + ": seconds until the tail is exactly zero");
                expectEquals(subnormals, 0, label + ": subnormal output samples");
            };

            Chain chain;
            chain.prepare(rate, 4096);
            chain.setTargets();
            chain.subHpf.setCutoff(20.0);
            chain.crossover.setSplitHz(50.0); // lowest corner = slowest tail
            checkTail("whole chain", [&](float* io, int n) { chain.process(io, n); });
            checkTail("sub HPF", [&](float* io, int n) { chain.subHpf.process(io, n); });
            checkTail("DC blocker", [&](float* io, int n) { chain.dc.process(io, n); });
            checkTail("low shelf", [&](float* io, int n) { chain.grunt.process(io, n); });
            checkTail("high shelf", [&](float* io, int n) { chain.attack.process(io, n); });
            checkTail("crossover", [&](float* io, int n) {
                chain.crossover.process(io, chain.low.data(), chain.high.data(), n);
                for (int i = 0; i < n; ++i)
                    io[i] = chain.low[(size_t) i] + chain.high[(size_t) i];
            });
            checkTail("allpass 1", [&](float* io, int n) { chain.allpass1.process(io, n); });
            checkTail("allpass 2", [&](float* io, int n) { chain.allpass2.process(io, n); });
            checkTail("fizz", [&](float* io, int n) { chain.fizz.process(io, n); });
            checkTail("fractional delay", [&](float* io, int n) { chain.delay.process(io, n); });
        }

        beginTest("Limiter: never above -1 dBFS on a +12 dB burst, transparent below the knee");
        for (const double rate : testRates)
            for (const double hz : { 41.2, 220.0, 1000.0, 9000.0 })
            {
                OutputLimiter lim;
                lim.prepare(rate, 512);
                const int n = (int) (1.5 * rate);
                std::vector<float> x((size_t) n), original;
                for (int i = 0; i < n; ++i)
                {
                    const double t = i / rate;
                    const double level = t >= 0.25 && t < 0.5 ? std::pow(10.0, 12.0 / 20.0) : 0.5; // -6 dBFS, burst +12
                    x[(size_t) i] = (float) (level * std::sin(2.0 * pi * hz * t));
                }
                original = x;
                for (int start = 0; start < n; start += 512)
                    lim.process(x.data() + start, std::min(512, n - start));

                const float ceiling = (float) OutputLimiter::ceilingGain();
                float peak = 0.0f, burstPeak = 0.0f;
                bool transparentBefore = true, transparentAfter = true;
                for (int i = 0; i < n; ++i)
                {
                    peak = std::max(peak, std::abs(x[(size_t) i]));
                    const double t = i / rate;
                    if (t >= 0.25 && t < 0.5)
                        burstPeak = std::max(burstPeak, std::abs(original[(size_t) i]));
                    if (t < 0.25)
                        transparentBefore = transparentBefore && x[(size_t) i] == original[(size_t) i];
                    if (t > 1.2)
                        transparentAfter = transparentAfter && x[(size_t) i] == original[(size_t) i];
                }
                const auto label = juce::String(hz) + " Hz @ " + juce::String(rate);
                expectGreaterThan(burstPeak, 3.5f, "precondition: the burst is +12 dB");
                expectLessOrEqual(peak, ceiling, label + ": output peak vs -1 dBFS");
                expectGreaterThan(peak, 0.85f, label + ": it limits rather than mutes");
                expect(transparentBefore, label + ": bit-identical below the knee");
                expect(transparentAfter, label + ": recovers to bit-identical after release");
            }

        beginTest("NaN/Inf guard mutes, resets the chain, flags, and recovers");
        for (const float poison : { std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::infinity() })
        {
            const double rate = 48000.0;
            Chain chain, reference;
            chain.prepare(rate, 256);
            reference.prepare(rate, 256);
            const auto input = noise(256 * 400, 0.2f, 11);
            std::vector<float> out = input, ref = input;
            int tripsSeen = 0;
            const int poisonBlock = 50, recoveredBlock = 100;
            for (int b = 0; b < 400; ++b)
            {
                float* block = out.data() + b * 256;
                if (b == poisonBlock)
                    block[17] = poison; // poisons every recursive filter in the chain
                chain.process(block, 256);
                if (chain.guard.consumeTripped())
                    ++tripsSeen;
                if (b == poisonBlock)
                {
                    bool muted = true;
                    for (int i = 0; i < 256; ++i)
                        muted = muted && block[i] == 0.0f;
                    expect(muted, "poisoned block is muted");
                }
                // The reference starts fresh at the block after the trip, the state a reset chain is in.
                if (b > poisonBlock)
                    reference.process(ref.data() + b * 256, 256);
            }
            const auto label = juce::String(poison);
            expectEquals(tripsSeen, 1, label + ": tripped exactly once");
            expectEquals(chain.guard.getTripCount(), 1, label + ": trip count");
            bool allFinite = true, matchesFresh = true;
            double energy = 0.0;
            for (int i = recoveredBlock * 256; i < (int) out.size(); ++i)
            {
                allFinite = allFinite && std::isfinite(out[(size_t) i]);
                matchesFresh = matchesFresh && std::abs(out[(size_t) i] - ref[(size_t) i]) < 1.0e-6f;
                energy += (double) out[(size_t) i] * out[(size_t) i];
            }
            expect(allFinite, label + ": output finite after recovery");
            expectGreaterThan(energy, 1.0, label + ": sound is back after recovery");
            expect(matchesFresh, label + ": after recovery the chain behaves like a freshly reset one");
            expect(!chain.guard.isMuted(), label + ": unmuted");
        }

        beginTest("NaN guard also trips on a runaway (finite) sample");
        {
            NanGuard guard;
            guard.prepare(48000.0, 64);
            Allpass2 downstream;
            downstream.prepare(48000.0, 64);
            std::vector<float> fine(64, 0.5f), bad(64, 0.5f);
            bad[3] = 2.0f * NanGuard::runawayLimit;
            expect(!guard.process(fine.data(), 64, downstream), "normal block passes");
            expectEquals(fine[63], 0.5f, "normal block untouched");
            expect(guard.process(bad.data(), 64, downstream), "runaway block trips");
            expect(guard.consumeTripped(), "flag raised");
            expect(!guard.consumeTripped(), "flag consumed once");
        }
    }
};

static DspTests dspTests;
