// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

// Compressor engine, Comp and Low Glue (Source/dsp/Compressor.h) against 13 §6: static curve vs the analytic soft
// knee, Low Guard, attack/release laws and their history, low-B distortion, auto gain, Mix, Amount calibration,
// chunk invariance, real-time safety, denormal tails and non-finite settings.

#include <algorithm>
#include <chrono>
#include <cmath>
#include <complex>
#include <functional>
#include <limits>
#include <vector>

#include <juce_core/juce_core.h>

#include "AllocationTracker.h"
#include "TestSignals.h"
#include "dsp/Compressor.h"

namespace
{
using namespace umbriel::dsp::comp;
using umbriel::dsp::pi;

constexpr double fs = 48000.0;
constexpr double rmsOffsetDb = -3.0102999566398120; // RMS detector reading of a sine, re its peak
constexpr Character characters[] = { Character::clean, Character::punch, Character::smooth };

juce::String nameOf(Character c)
{
    return c == Character::clean ? "Clean" : c == Character::punch ? "Punch" : "Smooth";
}

double sineDetectorDb(Character c, double peakDb)
{
    return Ballistics::forCharacter(c).detector == Detector::rms ? peakDb + rmsOffsetDb : peakDb;
}

double dbToGain(double db)
{
    return std::pow(10.0, db / 20.0);
}

template <typename B>
void processChunked(B& block, std::vector<float>& io, int chunk, size_t from = 0, size_t to = SIZE_MAX)
{
    to = std::min(to, io.size());
    for (size_t p = from; p < to; p += (size_t) chunk)
        block.process(io.data() + p, (int) std::min<size_t>((size_t) chunk, to - p));
}

double gainDb(const std::vector<float>& in, const std::vector<float>& out, size_t from, size_t to)
{
    return 20.0 * std::log10(test_signals::rms(out, from, to) / test_signals::rms(in, from, to));
}

std::vector<float> noise(size_t n, float amplitude, std::uint32_t seed)
{
    std::vector<float> v(n);
    for (auto& s : v)
    {
        seed = seed * 1664525u + 1013904223u;
        s = amplitude * (float) ((double) seed / 4294967296.0 * 2.0 - 1.0);
    }
    return v;
}

// Per-sample gain reduction (dB) of a positive DC input.
std::vector<double> grTrace(const std::vector<float>& in, const std::vector<float>& out)
{
    std::vector<double> gr(in.size());
    for (size_t i = 0; i < in.size(); ++i)
        gr[i] = 20.0 * std::log10((double) in[i] / (double) out[i]);
    return gr;
}

// Milliseconds from sample `from` until pred first holds (counting the sample itself), or -1.
double msUntil(const std::vector<double>& gr, size_t from, const std::function<bool(double)>& pred)
{
    for (size_t i = from; i < gr.size(); ++i)
        if (pred(gr[i]))
            return 1000.0 * (double) (i - from + 1) / fs;
    return -1.0;
}

// DC at baseDb, a burst at burstDb from `start` for burstSeconds, then baseDb again.
std::vector<float> dcBurst(double baseDb, double burstDb, size_t start, double burstSeconds, double totalSeconds)
{
    std::vector<float> v((size_t) (totalSeconds * fs), (float) dbToGain(baseDb));
    const size_t end = start + (size_t) (burstSeconds * fs);
    std::fill(v.begin() + (long) start, v.begin() + (long) end, (float) dbToGain(burstDb));
    return v;
}

// Least-squares fit of a sin + b cos + c at hz; returns rms(residual) / rms(fitted sinusoid).
double thdPlusN(const std::vector<float>& y, double hz, size_t from, size_t to)
{
    double m[3][3] = {}, r[3] = {};
    for (size_t i = from; i < to; ++i)
    {
        const double ph = 2.0 * pi * hz * (double) i / fs;
        const double basis[3] = { std::sin(ph), std::cos(ph), 1.0 };
        for (int a = 0; a < 3; ++a)
        {
            r[a] += basis[a] * y[i];
            for (int b = 0; b < 3; ++b)
                m[a][b] += basis[a] * basis[b];
        }
    }
    const auto det3 = [](double q[3][3]) {
        return q[0][0] * (q[1][1] * q[2][2] - q[1][2] * q[2][1]) - q[0][1] * (q[1][0] * q[2][2] - q[1][2] * q[2][0])
               + q[0][2] * (q[1][0] * q[2][1] - q[1][1] * q[2][0]);
    };
    const double d = det3(m);
    double coef[3];
    for (int k = 0; k < 3; ++k)
    {
        double q[3][3];
        for (int a = 0; a < 3; ++a)
            for (int b = 0; b < 3; ++b)
                q[a][b] = b == k ? r[a] : m[a][b];
        coef[k] = det3(q) / d;
    }
    double residual = 0.0;
    for (size_t i = from; i < to; ++i)
    {
        const double ph = 2.0 * pi * hz * (double) i / fs;
        const double e = y[i] - (coef[0] * std::sin(ph) + coef[1] * std::cos(ph) + coef[2]);
        residual += e * e;
    }
    const double fundamentalRms = std::sqrt(0.5 * (coef[0] * coef[0] + coef[1] * coef[1]));
    return std::sqrt(residual / (double) (to - from)) / fundamentalRms;
}

// Analog 2nd-order Butterworth high-pass through the bilinear map the TPT SVF implements.
double butterworthHpDb(double hz, double cornerHz)
{
    const std::complex<double> s(0.0, std::tan(pi * hz / fs) / std::tan(pi * cornerHz / fs));
    return 20.0 * std::log10(std::abs(s * s / (s * s + std::sqrt(2.0) * s + 1.0)));
}

// Engine set up as a plain static-curve device: no Low Guard, no auto gain, wet only.
void setUpPlain(Engine& e, const Ballistics& b, double thresholdDb, double ratio, double kneeDb)
{
    e.setBallistics(b);
    e.setThresholdDb(thresholdDb);
    e.setRatio(ratio);
    e.setKneeDb(kneeDb);
    e.setLowGuardEnabled(false);
    e.setAutoGain(false);
    e.setMix(1.0);
    e.setOutputDb(0.0);
}

// The detector with no averaging and no hold, so a timing test sees the attack/release law alone.
Ballistics flat(Ballistics b)
{
    b.detector = Detector::peak;
    b.rmsMs = 0.0;
    b.holdMs = 0.0;
    return b;
}

// Detector level of a steady signal, read from the level meter (as the N14 calibration will measure LN).
template <typename B>
double measureLevelDb(B& block, std::vector<float> signal)
{
    block.setLoudestNoteDb(60.0); // threshold far above: no reduction while measuring
    block.reset();
    processChunked(block, signal, 512);
    return block.getBlockMaxLevelDb();
}
} // namespace

class CompressorTests : public juce::UnitTest
{
public:
    CompressorTests() : juce::UnitTest("Compressor engine, Comp and Low Glue", "Compressor") {}

    void runTest() override
    {
        staticCurve();
        amountMapping();
        lowGuard();
        timing();
        lawSwitches();
        lowB();
        autoGain();
        mix();
        calibration();
        chunkInvariance();
        realtime();
        denormals();
        nonFinite();
        cpu();
    }

private:
    void staticCurve()
    {
        beginTest("Static curve within 0.1 dB of the analytic soft knee (Character x ratio x knee x threshold)");
        const double ratios[] = { 1.5, 2.0, 4.0, 10.0, 20.0, Engine::limitRatio };
        const size_t step = (size_t) (0.2 * fs), window = (size_t) (0.05 * fs);
        double worstOverall = 0.0;
        int checkedInKnee = 0;
        for (const auto c : characters)
            for (const double ratio : ratios)
                for (const double knee : { 0.0, 6.0, 12.0 })
                    for (const double threshold : { -30.0, -12.0 })
                    {
                        Engine e;
                        auto b = Ballistics::forCharacter(c);
                        setUpPlain(e, b, threshold, ratio, knee);
                        e.setAutoRelease(c != Character::punch);
                        e.prepare(fs, 512);

                        std::vector<double> levels;
                        for (double db = -60.0; db <= 0.0 + 1.0e-9; db += 6.0)
                            levels.push_back(db);
                        std::vector<float> in(levels.size() * step);
                        for (size_t i = 0; i < in.size(); ++i)
                            in[i] = (float) (dbToGain(levels[i / step]) * std::sin(2.0 * pi * 1000.0 * (double) i / fs));
                        auto out = in;
                        processChunked(e, out, 512);

                        double worst = 0.0;
                        for (size_t k = 0; k < levels.size(); ++k)
                        {
                            const size_t to = (k + 1) * step;
                            const double measured = gainDb(in, out, to - window, to);
                            const double level = sineDetectorDb(c, levels[k]);
                            const double expected = Engine::staticGainDb(level, threshold, ratio, knee);
                            worst = std::max(worst, std::abs(measured - expected));
                            if (knee > 0.0 && std::abs(level - threshold) < 0.5 * knee && ratio > 1.5)
                                ++checkedInKnee;
                        }
                        worstOverall = std::max(worstOverall, worst);
                        expectLessThan(worst, 0.1,
                                       nameOf(c) + " R " + juce::String(ratio) + " knee " + juce::String(knee) + " T "
                                           + juce::String(threshold) + ": worst |measured - analytic| (dB)");
                    }
        expectGreaterThan(checkedInKnee, 20, "precondition: levels inside the knee were measured");
        logMessage("Static curve worst deviation: " + juce::String(worstOverall, 4) + " dB");

        // Spot values of the analytic form itself (13 §5.1), so a wrong formula can't pass by matching itself.
        expectWithinAbsoluteError(Engine::staticGainDb(-10.0, -20.0, 4.0, 0.0), -7.5, 1.0e-12, "hard knee 4:1");
        expectWithinAbsoluteError(Engine::staticGainDb(-20.0, -20.0, 4.0, 12.0), -0.75 * 36.0 / 24.0, 1.0e-12,
                                  "knee midpoint = (1/R-1) (W/2)^2 / 2W");
        expectWithinAbsoluteError(Engine::staticGainDb(-26.0, -20.0, 4.0, 12.0), 0.0, 1.0e-12, "knee start");
        expectWithinAbsoluteError(Engine::staticGainDb(0.0, -20.0, Engine::limitRatio, 6.0), -20.0, 1.0e-12, "limit");
        expectWithinAbsoluteError(Engine::staticGainDb(0.0, -20.0, 1.0, 6.0), 0.0, 1.0e-12, "1:1");
    }

    void amountMapping()
    {
        beginTest("Amount maps through the static curve: GR on LN = Amount for every ratio and knee");
        double worst = 0.0;
        for (const double ratio : { 1.5, 2.0, 3.0, 4.0, 10.0, 20.0, Engine::limitRatio })
            for (const double knee : { 0.0, 3.0, 6.0, 12.0, 18.0 })
                for (const double amount : { 0.0, 0.5, 3.0, 6.0, 12.0, 20.0 })
                {
                    const double rel = Engine::thresholdRelForGr(amount, ratio, knee);
                    if (rel < Compressor::minThresholdRelDb)
                        continue; // beyond the Threshold range (e.g. 20 dB at 1.5:1)
                    worst = std::max(worst, std::abs(-Engine::staticGainDb(0.0, rel, ratio, knee) - amount));
                }
        expectLessThan(worst, 1.0e-9, "worst |GR(LN) - Amount| (dB)");

        Compressor comp;
        comp.setStyle(Character::punch);
        comp.setAmountDb(8.0);
        expectWithinAbsoluteError(comp.getAmountDb(), 8.0, 1.0e-9, "Comp Amount view");
        comp.setStyle(Character::smooth);
        expectWithinAbsoluteError(comp.getAmountDb(), 8.0, 1.0e-9, "Style change keeps Amount");
        expectEquals(comp.getRatio(), 3.0, "Smooth ratio");

        LowGlue glue;
        for (const double p : { 0.0, 30.0, 100.0 })
        {
            glue.setAmountPercent(p);
            expectWithinAbsoluteError(glue.getAmountDb(), p / 10.0, 1.0e-9, "Low Glue " + juce::String(p) + " %");
        }

        expectEquals((int) factoryPresets.size(), 6, "six factory presets (no Bus Glue)");
        for (const auto& p : factoryPresets)
        {
            comp.applySettings(p.settings);
            expectWithinAbsoluteError(comp.getAmountDb(), p.settings.amountDb, 1.0e-9,
                                      juce::String("preset Amount: ") + p.name);
        }
    }

    void lowGuard()
    {
        beginTest("Low Guard: 40 vs 400 Hz with the HPF at 100 Hz, dGR = attenuation x (1 - 1/R)");
        const auto runTone = [](Engine& e, double hz) {
            auto in = test_signals::sine(fs, hz, (size_t) (1.5 * fs), (float) dbToGain(-10.0));
            auto out = in;
            e.reset();
            processChunked(e, out, 512);
            return -gainDb(in, out, (size_t) (1.0 * fs), in.size());
        };
        const double attenuation = butterworthHpDb(40.0, 100.0) - butterworthHpDb(400.0, 100.0);
        expectLessThan(attenuation, -10.0, "precondition: the filter attenuates 40 Hz");

        // A detector whose reading doesn't depend on frequency (peak with a 30 ms hold) isolates the filter.
        for (const double ratio : { 2.0, 4.0, Engine::limitRatio })
        {
            Engine e;
            auto b = Ballistics::forCharacter(Character::clean);
            b.detector = Detector::peak;
            setUpPlain(e, b, -45.0, ratio, 0.0);
            e.setLowGuardEnabled(true);
            e.setLowGuardHz(100.0);
            e.prepare(fs, 512);
            const double delta = runTone(e, 40.0) - runTone(e, 400.0);
            expectWithinAbsoluteError(delta, attenuation * Engine::slopeOf(ratio), 0.3,
                                      "peak detector, R " + juce::String(ratio) + ": dGR (dB)");
        }

        // The product Characters. Their RMS/hold detectors read low notes a little hot (a short RMS ripples at
        // 2f and the hold keeps the crest), so this is a looser sanity bound on the same law.
        for (const auto c : characters)
        {
            Engine e;
            setUpPlain(e, Ballistics::forCharacter(c), -45.0, 4.0, 0.0);
            e.setAutoRelease(c != Character::punch);
            e.setLowGuardEnabled(true);
            e.setLowGuardHz(100.0);
            e.prepare(fs, 512);
            const double gr400 = runTone(e, 400.0);
            const double delta = runTone(e, 40.0) - gr400;
            logMessage(nameOf(c) + ": dGR " + juce::String(delta, 3) + " dB, filter-only prediction "
                       + juce::String(attenuation * 0.75, 3) + " dB");
            expectWithinAbsoluteError(delta, attenuation * 0.75, 1.5, nameOf(c) + ": dGR (dB)");

            e.setLowGuardEnabled(false);
            const double offDelta = runTone(e, 40.0) - gr400;
            expectGreaterThan(offDelta, attenuation * 0.75 + 5.0, nameOf(c) + ": Low Guard off lets 40 Hz drive it");
        }

        beginTest("SC Listen solos the filtered sidechain");
        {
            Compressor comp;
            comp.setLowGuardHz(100.0);
            comp.setSidechainListen(true);
            comp.prepare(fs, 512);
            auto in = test_signals::sine(fs, 40.0, (size_t) fs, 0.3f);
            auto out = in;
            processChunked(comp, out, 512);
            expectWithinAbsoluteError(gainDb(in, out, (size_t) (0.5 * fs), in.size()), butterworthHpDb(40.0, 100.0), 0.05,
                                      "40 Hz through the 100 Hz HPF");
        }
    }

    void timing()
    {
        const size_t start = (size_t) (0.1 * fs);
        const auto runBurst = [&](Engine& e, double burstSeconds, double totalSeconds) {
            auto in = dcBurst(-40.0, -10.0, start, burstSeconds, totalSeconds);
            auto out = in;
            e.reset();
            processChunked(e, out, 256);
            return grTrace(in, out);
        };

        beginTest("Attack and release times within 10 % (63 % and 90 % points)");
        for (const double attack : { 1.0, 10.0, 50.0 })
        {
            Engine e;
            setUpPlain(e, flat(Ballistics::forCharacter(Character::clean)), -30.0, Engine::limitRatio, 0.0);
            e.setAttackMs(attack);
            e.setReleaseMs(100.0);
            e.prepare(fs, 256);
            const auto gr = runBurst(e, 1.0, 1.2);
            expectWithinAbsoluteError(gr[start + (size_t) (0.9 * fs)], 20.0, 0.01, "precondition: settled at 20 dB");
            const double t63 = msUntil(gr, start, [](double g) { return g >= 0.6321 * 20.0; });
            const double t90 = msUntil(gr, start, [](double g) { return g >= 0.9 * 20.0; });
            expectWithinAbsoluteError(t63, attack, 0.1 * attack, "attack " + juce::String(attack) + " ms: 63 % point");
            expectWithinAbsoluteError(t90, attack * std::log(10.0), 0.1 * attack * std::log(10.0),
                                      "attack " + juce::String(attack) + " ms: 90 % point");
        }
        for (const double release : { 50.0, 200.0, 1000.0 })
        {
            Engine e;
            setUpPlain(e, flat(Ballistics::forCharacter(Character::clean)), -30.0, Engine::limitRatio, 0.0);
            e.setAttackMs(1.0);
            e.setReleaseMs(release);
            e.prepare(fs, 256);
            const auto gr = runBurst(e, 0.3, 0.4 + 3.0 * release / 1000.0);
            const size_t end = start + (size_t) (0.3 * fs);
            const double grEnd = gr[end - 1];
            expectWithinAbsoluteError(grEnd, 20.0, 0.01, "precondition: 20 dB at burst end");
            const double t63 = msUntil(gr, end, [&](double g) { return g <= (1.0 - 0.6321) * grEnd; });
            const double t90 = msUntil(gr, end, [&](double g) { return g <= 0.1 * grEnd; });
            expectWithinAbsoluteError(t63, release, 0.1 * release, "release " + juce::String(release) + " ms: 63 % point");
            expectWithinAbsoluteError(t90, release * std::log(10.0), 0.1 * release * std::log(10.0),
                                      "release " + juce::String(release) + " ms: 90 % point");
        }

        beginTest("Punch: 10 ms hold before the release, 80 ms release floor; Low Glue: 10 ms attack floor");
        {
            Engine e;
            setUpPlain(e, Ballistics::forCharacter(Character::punch), -30.0, Engine::limitRatio, 0.0);
            e.setAttackMs(1.0);
            e.prepare(fs, 256);
            const size_t end = start + (size_t) (0.3 * fs);
            for (const double release : { 200.0, 30.0 })
            {
                e.setReleaseMs(release);
                const auto gr = runBurst(e, 0.3, 1.5);
                const double t63 = msUntil(gr, end, [&](double g) { return g <= (1.0 - 0.6321) * gr[end - 1]; });
                const double tau = std::max(release, 80.0);
                expectWithinAbsoluteError(t63 - 10.0, tau, 0.1 * tau,
                                          "Punch release " + juce::String(release) + " ms: 63 % point after the hold");
            }

            Engine g;
            setUpPlain(g, flat(LowGlue::ballistics()), -30.0, Engine::limitRatio, 0.0);
            g.setAutoRelease(true);
            g.setAttackMs(1.0);
            g.prepare(fs, 256);
            const auto gr = runBurst(g, 0.3, 0.6);
            expectWithinAbsoluteError(msUntil(gr, start, [](double v) { return v >= 0.6321 * 20.0; }), 10.0, 1.0,
                                      "Low Glue attack floor: 63 % point (ms)");
        }

        beginTest("Auto release depends on history: 90 % release after 5 s >= 3x after 0.2 s");
        for (const auto c : { Character::clean, Character::smooth })
        {
            Engine e;
            setUpPlain(e, Ballistics::forCharacter(c), -30.0, 4.0, 6.0);
            e.setAutoRelease(true);
            e.setAttackMs(3.0);
            e.prepare(fs, 256);
            double t90[2] = {};
            int k = 0;
            for (const double burst : { 0.2, 5.0 })
            {
                const auto gr = runBurst(e, burst, burst + 8.0);
                const size_t end = start + (size_t) (burst * fs);
                const double grEnd = gr[end - 1];
                expectGreaterThan(grEnd, 10.0, "precondition: compressing at burst end");
                t90[k++] = msUntil(gr, end, [&](double g) { return g <= 0.1 * grEnd; });
            }
            logMessage(nameOf(c) + " Auto: 90 % release " + juce::String(t90[0], 1) + " ms after 0.2 s, "
                       + juce::String(t90[1], 1) + " ms after 5 s");
            expectGreaterThan(t90[0], 0.0, "release completes");
            expectGreaterOrEqual(t90[1], 3.0 * t90[0], nameOf(c) + ": 90 % release, 5 s burst vs 0.2 s");
        }

        beginTest("Auto-opto memory: after a 5 s squeeze the slow release is longer than the plain dual law's");
        {
            // Same weights and times; only the opto history differs, so this isolates tau_slow = 0.5 s (1 + k m).
            const auto opto = flat(Ballistics::forCharacter(Character::smooth));
            auto dual = opto;
            dual.autoLaw = ReleaseLaw::dual;
            double t90[2] = {}, historyAtEnd = 0.0;
            int k = 0;
            for (const auto& b : { opto, dual })
            {
                Engine e;
                setUpPlain(e, b, -25.0, Engine::limitRatio, 0.0); // 15 dB GR
                e.setAutoRelease(true);
                e.setAttackMs(10.0);
                e.prepare(fs, 256);
                const size_t end = start + (size_t) (5.0 * fs);
                auto in = dcBurst(-40.0, -10.0, start, 5.0, 14.0);
                auto out = in;
                e.reset();
                processChunked(e, out, 256, 0, end);
                if (k == 0)
                    historyAtEnd = e.getOptoHistoryDb();
                processChunked(e, out, 256, end);
                const auto gr = grTrace(in, out);
                expectWithinAbsoluteError(gr[end - 1], 15.0, 0.01, "precondition: 15 dB GR at burst end");
                t90[k++] = msUntil(gr, end, [&](double g) { return g <= 0.1 * gr[end - 1]; });
            }
            logMessage("Opto history after 5 s at 15 dB GR: " + juce::String(historyAtEnd, 2) + " dB; 90 % release "
                       + juce::String(t90[0], 1) + " ms opto vs " + juce::String(t90[1], 1) + " ms dual");
            expectWithinAbsoluteError(historyAtEnd, 15.0 * (1.0 - std::exp(-1.0)), 0.5,
                                      "history = leaky integral of GR (tau 5 s) after 5 s at 15 dB");
            expectGreaterThan(t90[1], 0.0, "precondition: dual release completes");
            expectGreaterOrEqual(t90[0], 2.0 * t90[1], "opto 90 % release >= 2x the dual law's after a 5 s squeeze");
        }

        // Ruled (for now): the 60 ms target applies to the release law alone, so this test uses a flat (peak, no hold)
        // detector. It does NOT describe the shipped Smooth feel: with the specified Smooth detector (RMS 20 ms + 30 ms
        // hold) the shipped character recovers 50 % in ~140 ms (logged below). Whether that feels right is a listening-
        // session item for the maintainer, not something this test claims.
        beginTest("Auto-opto law: half the reduction back in 60 +- 15 ms (release law alone, flat detector)");
        for (const double burst : { 0.2, 1.0, 5.0 })
        {
            Engine e;
            setUpPlain(e, flat(Ballistics::forCharacter(Character::smooth)), -30.0, Engine::limitRatio, 0.0);
            e.setAutoRelease(true);
            e.setAttackMs(1.0);
            e.prepare(fs, 256);
            const auto gr = runBurst(e, burst, burst + 1.0);
            const size_t end = start + (size_t) (burst * fs);
            const double t50 = msUntil(gr, end, [&](double g) { return g <= 0.5 * gr[end - 1]; });
            expectWithinAbsoluteError(t50, 60.0, 15.0, "50 % recovered after a " + juce::String(burst) + " s burst (ms)");
        }
        // Why the shipped Smooth figure can't be 60 ms with any law: the 30 ms hold delays the drop, and the 20 ms RMS
        // needs 20 ms x ln 10 = 46 ms to fall the 10 dB that halves 20 dB of GR at infinite ratio, so 76 ms > 75 ms
        // even with an instant release. Logged, not asserted, so the figure stays visible for the listening session.
        {
            Engine e;
            setUpPlain(e, Ballistics::forCharacter(Character::smooth), -30.0, Engine::limitRatio, 0.0);
            e.setAutoRelease(true);
            e.setAttackMs(1.0);
            e.prepare(fs, 256);
            const auto gr = runBurst(e, 1.0, 2.0);
            const size_t end = start + (size_t) fs;
            logMessage("Shipped Smooth (RMS 20 ms + 30 ms hold): 50 % recovered "
                       + juce::String(msUntil(gr, end, [&](double g) { return g <= 0.5 * gr[end - 1]; }), 1)
                       + " ms after a 1 s burst at 20 dB GR (law alone: 60 ms)");
        }
    }

    void lawSwitches()
    {
        beginTest("Release-law switches mid-release don't step the gain reduction");
        // DC drops from 15 dB GR to below threshold; the switch lands 0.3 s into the release, where the slow branch
        // dominates. A step shows as one large sample-to-sample change in GR.
        struct Case
        {
            const char* name;
            Character from, to;
            bool autoFrom, autoTo;
        };
        const Case cases[] = {
            { "Clean Auto -> Manual", Character::clean, Character::clean, true, false },
            { "Smooth Auto -> Manual", Character::smooth, Character::smooth, true, false },
            { "Clean Auto -> Smooth Auto (dual -> opto)", Character::clean, Character::smooth, true, true },
            { "Smooth Auto -> Clean Auto (opto -> dual)", Character::smooth, Character::clean, true, true },
            { "Clean Manual -> Auto", Character::clean, Character::clean, false, true },
        };
        const size_t start = (size_t) (0.1 * fs), end = start + (size_t) (5.0 * fs);
        const size_t switchAt = end + (size_t) (0.3 * fs) + 5; // off the control grid
        for (const auto& c : cases)
        {
            Engine e;
            setUpPlain(e, Ballistics::forCharacter(c.from), -25.0, Engine::limitRatio, 0.0);
            e.setAutoRelease(c.autoFrom);
            e.setAttackMs(10.0);
            e.setReleaseMs(1000.0);
            e.prepare(fs, 256);
            auto in = dcBurst(-40.0, -10.0, start, 5.0, 6.0);
            auto out = in;
            processChunked(e, out, 256, 0, switchAt);
            e.setCharacter(c.to);
            e.setAutoRelease(c.autoTo);
            processChunked(e, out, 256, switchAt);
            const auto gr = grTrace(in, out);
            double worstStep = 0.0;
            for (size_t i = switchAt - 64; i < switchAt + 2048; ++i)
                worstStep = std::max(worstStep, std::abs(gr[i] - gr[i - 1]));
            expectGreaterThan(gr[switchAt - 1], 2.0, juce::String("precondition: ") + c.name + " still reducing");
            expectLessThan(worstStep, 0.01, juce::String(c.name) + ": largest GR change per sample (dB)");
        }
    }

    void lowB()
    {
        beginTest("Low-B THD+N at 10 dB GR: < 1 % Clean / Smooth / Low Glue, < 5 % Punch");
        for (const double hz : { 30.9, 41.2 })
        {
            const auto in = test_signals::sine(fs, hz, (size_t) (3.0 * fs), 0.5f);
            const size_t from = (size_t) (2.0 * fs), to = in.size();
            for (const auto c : characters)
            {
                Compressor comp;
                comp.setStyle(c);
                comp.setLowGuardEnabled(false); // worst case: all of low B reaches the detector
                comp.prepare(fs, 512);
                const double ln = measureLevelDb(comp, in);
                comp.setLoudestNoteDb(ln);
                comp.setAmountDb(10.0);
                comp.reset();
                auto out = in;
                processChunked(comp, out, 512);
                const double gr = comp.getBlockMaxGainReductionDb();
                const double thd = thdPlusN(out, hz, from, to);
                const auto label = nameOf(c) + " @ " + juce::String(hz) + " Hz";
                logMessage(label + ": GR " + juce::String(gr, 2) + " dB, THD+N " + juce::String(100.0 * thd, 3) + " %");
                expectWithinAbsoluteError(gr, 10.0, 0.5, "precondition: " + label + " at 10 dB GR");
                expectLessThan(thd, c == Character::punch ? 0.05 : 0.01, label + ": THD+N");
            }
            {
                LowGlue glue;
                glue.prepare(fs, 512);
                const double ln = measureLevelDb(glue, in);
                glue.setLoudestNoteDb(ln);
                glue.setAmountPercent(100.0);
                glue.reset();
                auto out = in;
                processChunked(glue, out, 512);
                const double gr = glue.getBlockMaxGainReductionDb();
                const double thd = thdPlusN(out, hz, from, to);
                const auto label = "Low Glue @ " + juce::String(hz) + " Hz";
                logMessage(label + ": GR " + juce::String(gr, 2) + " dB, THD+N " + juce::String(100.0 * thd, 3) + " %");
                expectWithinAbsoluteError(gr, 10.0, 0.5, "precondition: " + label + " at 10 dB GR");
                expectLessThan(thd, 0.01, label + ": THD+N");
            }
        }
    }

    void autoGain()
    {
        beginTest("Auto Gain: a tone at the typical level comes out within 0.2 dB");
        const double ln = Compressor::uncalibratedLoudestNoteDb;
        const double typical = ln + Compressor::defaultTypicalBelowLoudestDb;
        double worst = 0.0, worstWithout = 0.0;
        for (const auto c : characters)
            for (const double amount : { 3.0, 6.0, 12.0, 20.0 })
                for (const double ratio : { 1.5, 4.0, 20.0, Engine::limitRatio })
                    for (const double knee : { 0.0, 6.0, 12.0 })
                        for (const bool on : { true, false })
                        {
                            Compressor comp;
                            comp.setStyle(c);
                            comp.setRatio(ratio);
                            comp.setKneeDb(knee);
                            comp.setAmountDb(amount);
                            comp.setAutoGain(on);
                            comp.prepare(fs, 512);
                            const double peakDb = sineDetectorDb(c, 0.0) < 0.0 ? typical - rmsOffsetDb : typical;
                            auto in = test_signals::sine(fs, 1000.0, (size_t) (0.4 * fs), (float) dbToGain(peakDb));
                            auto out = in;
                            processChunked(comp, out, 512);
                            const double g = std::abs(gainDb(in, out, (size_t) (0.3 * fs), in.size()));
                            (on ? worst : worstWithout) = std::max(on ? worst : worstWithout, g);
                            if (on)
                                expectLessThan(g, 0.2, nameOf(c) + " A " + juce::String(amount) + " R " + juce::String(ratio)
                                                           + " knee " + juce::String(knee) + ": level change (dB)");
                        }
        expectGreaterThan(worstWithout, 3.0, "precondition: without Auto Gain the typical level is reduced");
        logMessage("Auto Gain worst: " + juce::String(worst, 4) + " dB (without: " + juce::String(worstWithout, 2) + " dB)");

        // Low notes: a short RMS window ripples at 2f and the hold keeps the crest, so a 41 Hz tone reads hotter
        // than its true RMS. Levels are in detector units, so set LN-low from the tone's measured reading, as the
        // calibration does.
        for (const double p : { 30.0, 100.0 })
        {
            LowGlue glue;
            glue.prepare(fs, 512);
            auto in = test_signals::sine(fs, 41.2, (size_t) (1.0 * fs), (float) dbToGain(typical - rmsOffsetDb));
            const double reading = measureLevelDb(glue, in);
            glue.setLoudestNoteDb(reading - Compressor::defaultTypicalBelowLoudestDb);
            glue.setAmountPercent(p);
            glue.reset();
            auto out = in;
            processChunked(glue, out, 512);
            expectGreaterThan(glue.getBlockMaxGainReductionDb(), 0.05f, "precondition: Low Glue compresses the tone");
            expectLessThan(std::abs(gainDb(in, out, (size_t) (0.5 * fs), in.size())), 0.2,
                           "Low Glue " + juce::String(p) + " %: level change at the typical level (dB)");
        }
    }

    void mix()
    {
        beginTest("Mix = 0 is the dry signal (<= 1e-6); 50 % below threshold is flat +-0.05 dB");
        {
            Compressor comp;
            comp.setStyle(Character::punch);
            comp.setAmountDb(20.0);
            comp.setMix(0.0);
            comp.prepare(fs, 512);
            const auto in = noise((size_t) fs, 0.9f, 5);
            auto out = in;
            processChunked(comp, out, 512);
            float worst = 0.0f;
            for (size_t i = 0; i < in.size(); ++i)
                worst = std::max(worst, std::abs(out[i] - in[i]));
            expectLessThan(worst, 1.0e-6f, "|wet 0 - dry|");
            expectGreaterThan(comp.getBlockMaxGainReductionDb(), 10.0f, "precondition: the wet path is compressing");
        }
        {
            Compressor comp;
            comp.setMix(0.5);
            comp.prepare(fs, 512);
            const auto in = test_signals::logSweep(fs, 20.0, 20000.0, (size_t) (4.0 * fs), (float) dbToGain(-50.0));
            auto out = in;
            processChunked(comp, out, 512);
            double lo = 1.0e9, hi = -1.0e9;
            const size_t segment = (size_t) (0.1 * fs);
            for (size_t p = segment; p + segment <= in.size(); p += segment)
            {
                const double g = gainDb(in, out, p, p + segment);
                lo = std::min(lo, g);
                hi = std::max(hi, g);
            }
            expectLessThan(hi - lo, 0.1, "50 % Mix: spread of the gain across the sweep (dB)");
            expectEquals((double) comp.getBlockMaxGainReductionDb(), 0.0, "precondition: below threshold");
        }
    }

    void calibration()
    {
        beginTest("Amount calibration: GR on a synthetic loudest note = Amount +-0.5 dB");
        // A sustained A-string note with harmonics, as a DI's loudest note.
        std::vector<float> note((size_t) (1.5 * fs));
        for (size_t i = 0; i < note.size(); ++i)
        {
            const double t = (double) i / fs;
            note[i] = (float) (0.4 * std::sin(2.0 * pi * 55.0 * t) + 0.15 * std::sin(2.0 * pi * 110.0 * t + 0.3)
                               + 0.05 * std::sin(2.0 * pi * 165.0 * t + 1.1));
        }
        for (const auto c : characters)
            for (const double amount : { 3.0, 8.0, 15.0 })
            {
                Compressor comp;
                comp.setStyle(c);
                comp.prepare(fs, 512);
                const double ln = measureLevelDb(comp, note);
                comp.setLoudestNoteDb(ln);
                comp.setAmountDb(amount);
                comp.reset();
                auto out = note;
                processChunked(comp, out, 512);
                expectWithinAbsoluteError((double) comp.getBlockMaxGainReductionDb(), amount, 0.5,
                                          nameOf(c) + " Amount " + juce::String(amount) + ": GR on LN (dB)");
            }
        for (const double p : { 30.0, 100.0 })
        {
            LowGlue glue;
            glue.prepare(fs, 512);
            const auto low = test_signals::sine(fs, 41.2, (size_t) (1.5 * fs), 0.4f);
            const double ln = measureLevelDb(glue, low);
            glue.setLoudestNoteDb(ln);
            glue.setAmountPercent(p);
            glue.reset();
            auto out = low;
            processChunked(glue, out, 512);
            expectWithinAbsoluteError((double) glue.getBlockMaxGainReductionDb(), p / 10.0, 0.5,
                                      "Low Glue " + juce::String(p) + " %: GR on LN-low (dB)");
        }
    }

    // Music-like input: noise bursts over a low-B note, so every law attacks and releases.
    static std::vector<float> program(size_t n)
    {
        auto v = noise(n, 0.6f, 9);
        for (size_t i = 0; i < n; ++i)
        {
            const double t = (double) i / fs;
            const double envelope = std::fmod(t, 0.37) < 0.12 ? 1.0 : 0.05;
            v[i] = (float) (envelope * v[i] + 0.3 * std::sin(2.0 * pi * 30.9 * t));
        }
        return v;
    }

    struct Rig
    {
        Compressor smooth, punch;
        LowGlue glue;

        void setUp()
        {
            smooth.applySettings(factoryPresets[0].settings);
            punch.applySettings(factoryPresets[4].settings);
            glue.setAmountPercent(60.0);
            for (auto* c : { &smooth, &punch })
                c->prepare(fs, 4096);
            glue.prepare(fs, 4096);
            // Targets in flight from the first sample.
            smooth.setAmountDb(12.0);
            smooth.setLowGuardHz(150.0);
            punch.setMix(0.8);
            punch.setOutputDb(3.0);
        }

        void change()
        {
            smooth.setStyle(Character::clean);
            smooth.setRatio(Engine::limitRatio);
            smooth.setSidechainListen(true);
            punch.setEnabled(false);
            punch.setLowGuardEnabled(false);
            glue.setAmountPercent(10.0);
            glue.setAutoRelease(false);
            glue.setReleaseMs(300.0);
        }

        void process(float* io, int n)
        {
            smooth.process(io, n);
            punch.process(io, n);
            glue.process(io, n);
        }
    };

    void chunkInvariance()
    {
        beginTest("Output is bit-identical for host blocks of 1 / 17 / 64 / 4096 samples");
        const auto input = program((size_t) (2.5 * fs));
        const size_t changeAt = (size_t) (1.25 * fs) + 7; // off the control grid
        std::vector<float> reference;
        for (const int chunk : { 1, 17, 64, 4096 })
        {
            Rig rig;
            rig.setUp();
            auto io = input;
            const auto run = [&](size_t from, size_t to) {
                for (size_t p = from; p < to; p += (size_t) chunk)
                    rig.process(io.data() + p, (int) std::min<size_t>((size_t) chunk, to - p));
            };
            run(0, changeAt);
            rig.change();
            run(changeAt, io.size());
            if (reference.empty())
            {
                reference = io;
                expect(io != input, "precondition: the rig changes the signal");
            }
            else
            {
                expect(io == reference, "chunk " + juce::String(chunk) + " matches chunk 1 bit for bit");
            }
        }
    }

    void realtime()
    {
        beginTest("process() and every setter don't allocate");
        Rig rig;
        rig.setUp();
        auto x = program(512);
        alloc_tracker::begin();
        for (int b = 0; b < 200; ++b)
        {
            if (b == 50)
                rig.change();
            if (b % 20 == 0)
            {
                rig.smooth.applySettings(factoryPresets[(size_t) (b / 20) % factoryPresets.size()].settings);
                rig.punch.setStyle(characters[(size_t) (b / 20) % 3]);
                rig.punch.setLoudestNoteDb(-14.0 + b * 0.01);
                rig.glue.setLoudestNoteDb(-16.0);
                rig.glue.setMakeupTrimDb(1.0);
            }
            rig.process(x.data(), 512);
            (void) rig.smooth.getBlockMaxGainReductionDb();
            (void) rig.glue.getBlockMaxLevelDb();
        }
        const int allocations = alloc_tracker::end();
        expectEquals(allocations, 0, "allocations in process and setters");
        expect(std::isfinite(x[0]), "precondition: processed");
    }

    void denormals()
    {
        beginTest("Denormal tail: state decays to exact zero, no subnormal output");
        const auto check = [&](const juce::String& name, auto& block, auto& engine) {
            block.prepare(fs, 4096);
            int subnormals = 0;
            std::vector<float> buf(4096);
            const int burstBlocks = (int) (0.5 * fs / 4096);
            const int blocks = (int) (60.0 * fs / 4096);
            double peakGr = 0.0;
            for (int b = 0; b < blocks; ++b)
            {
                if (b < burstBlocks)
                    buf = noise(4096, 0.9f, (std::uint32_t) b + 1);
                else
                    std::fill(buf.begin(), buf.end(), 0.0f);
                block.process(buf.data(), 4096);
                peakGr = std::max(peakGr, (double) block.getBlockMaxGainReductionDb());
                for (const float v : buf)
                    subnormals += std::fpclassify(v) == FP_SUBNORMAL ? 1 : 0;
            }
            expectGreaterThan(peakGr, 3.0, "precondition: " + name + " compressed the burst");
            expectEquals(subnormals, 0, name + ": subnormal output samples");
            expect(engine.signalStateIsZero(), name + ": detector, gain and history state are exactly zero");
        };
        {
            Compressor comp;
            comp.applySettings(factoryPresets[5].settings); // Leveler: Smooth, opto history
            check("Comp Smooth", comp, comp.getEngine());
        }
        {
            Compressor comp;
            comp.setStyle(Character::punch);
            comp.setAmountDb(12.0);
            check("Comp Punch", comp, comp.getEngine());
        }
        {
            LowGlue glue;
            glue.setAmountPercent(100.0);
            check("Low Glue", glue, glue.getEngine());
        }
    }

    void nonFinite()
    {
        beginTest("Non-finite settings are ignored; non-finite input resets the detector");
        constexpr double nan = std::numeric_limits<double>::quiet_NaN(), inf = std::numeric_limits<double>::infinity();
        {
            Compressor clean, poisoned;
            for (auto* c : { &clean, &poisoned })
            {
                c->setStyle(Character::clean);
                c->setAmountDb(9.0);
                c->setMix(0.7);
                c->prepare(fs, 512);
            }
            const auto input = program((size_t) fs);
            auto a = input, b = input;
            for (size_t p = 0; p < input.size(); p += 240)
            {
                for (const double bad : { nan, inf, -inf })
                {
                    poisoned.setLoudestNoteDb(bad);
                    poisoned.setTypicalLevelDb(bad);
                    poisoned.setAmountDb(bad);
                    poisoned.setThresholdRelDb(bad);
                    poisoned.setRatio(bad);
                    poisoned.setKneeDb(bad);
                    poisoned.setAttackMs(bad);
                    poisoned.setReleaseMs(bad);
                    poisoned.setMix(bad);
                    poisoned.setLowGuardHz(bad);
                    poisoned.setOutputDb(bad);
                    auto ballistics = Ballistics::forCharacter(Character::smooth);
                    ballistics.holdMs = bad;
                    poisoned.getEngine().setBallistics(ballistics);
                    poisoned.getEngine().setThresholdDb(bad);
                    poisoned.getEngine().setAutoGainReferenceDb(bad);
                }
                const int n = (int) std::min<size_t>(240, input.size() - p);
                clean.process(a.data() + p, n);
                poisoned.process(b.data() + p, n);
            }
            expect(std::all_of(b.begin(), b.end(), [](float v) { return std::isfinite(v); }), "Comp output stays finite");
            expect(a == b, "Comp settings unchanged (output differs from a clean run)");
            expect(a != input, "precondition: Comp changes the signal");
        }
        {
            LowGlue clean, poisoned;
            for (auto* g : { &clean, &poisoned })
                g->prepare(fs, 512);
            const auto input = program((size_t) fs);
            auto a = input, b = input;
            for (size_t p = 0; p < input.size(); p += 240)
            {
                for (const double bad : { nan, inf, -inf })
                {
                    poisoned.setLoudestNoteDb(bad);
                    poisoned.setAmountPercent(bad);
                    poisoned.setThresholdRelDb(bad);
                    poisoned.setRatio(bad);
                    poisoned.setAttackMs(bad);
                    poisoned.setReleaseMs(bad);
                    poisoned.setMakeupTrimDb(bad);
                }
                const int n = (int) std::min<size_t>(240, input.size() - p);
                clean.process(a.data() + p, n);
                poisoned.process(b.data() + p, n);
            }
            expect(a == b, "Low Glue settings unchanged");
            expect(a != input, "precondition: Low Glue changes the signal");
        }
        {
            Compressor comp, reference;
            for (auto* c : { &comp, &reference })
            {
                c->setAmountDb(10.0);
                c->prepare(fs, 512);
            }
            auto x = program(4800);
            auto y = x;
            x[1000] = std::numeric_limits<float>::quiet_NaN();
            processChunked(comp, x, 512);
            processChunked(reference, y, 512);
            expect(comp.consumeNonFiniteReset(), "NaN input flagged");
            expect(!comp.consumeNonFiniteReset(), "flag consumed once");
            expect(!reference.consumeNonFiniteReset(), "precondition: clean input isn't flagged");
            expect(std::all_of(x.begin() + 1100, x.end(), [](float v) { return std::isfinite(v); }),
                   "output finite again after the reset");

            // The detector must work again afterwards, not just read silence.
            auto tail = noise((size_t) (0.5 * fs), 0.7f, 21);
            auto tailRef = tail;
            processChunked(comp, tail, 512);
            processChunked(reference, tailRef, 512);
            expectGreaterThan(reference.getBlockMaxGainReductionDb(), 3.0f, "precondition: the tail is compressed");
            expectWithinAbsoluteError(comp.getBlockMaxGainReductionDb(), reference.getBlockMaxGainReductionDb(), 0.1f,
                                      "GR after a NaN matches a clean run");
        }
    }

    void cpu()
    {
        beginTest("CPU estimate (logged, not a gate)");
        Rig rig;
        rig.setUp();
        auto x = program((size_t) (10.0 * fs));
        const auto t0 = std::chrono::steady_clock::now();
        for (size_t p = 0; p < x.size(); p += 512)
            rig.process(x.data() + p, (int) std::min<size_t>(512, x.size() - p));
        const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        const double perInstance = 100.0 * seconds / 10.0 / 3.0;
        logMessage("Compressor CPU: " + juce::String(perInstance, 3) + " % of one core per instance at 48 kHz ("
                   + juce::String(1.0e9 * seconds / (double) x.size() / 3.0, 1) + " ns/sample)");
        expect(std::isfinite(x.back()), "precondition: processed");
    }
};

static CompressorTests compressorTests;
