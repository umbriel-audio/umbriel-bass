// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

// Envelope filter block (Source/dsp/EnvelopeFilter.h) against 16 §7, the tests that fit a standalone block: fixed-cutoff
// response vs the analytic bilinear ladder, bass keep at 41 Hz, Funk's in-phase dry blend, envelope timing, low-B
// ripple, Sweep relative to LN, no self-oscillation, aliasing at zero latency, Saturation across its range and
// LN-relative (makeup level, audioDb), parameter smoothing, chunk invariance, real-time safety, non-finite recovery,
// denormal tails and CPU.

#include <algorithm>
#include <chrono>
#include <cmath>
#include <complex>
#include <cstdint>
#include <limits>
#include <vector>

#include <juce_core/juce_core.h>

#include "AllocationTracker.h"
#include "TestSignals.h"
#include "dsp/EnvelopeFilter.h"

// Sanitizers slow everything several-fold, so timing budgets only apply to plain Release builds.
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
using namespace umbriel::dsp::envf;
using umbriel::dsp::pi;

constexpr double fs = 48000.0;
constexpr Sound sounds[] = { Sound::funk, Sound::growl, Sound::tuba, Sound::subtle };

juce::String nameOf(Sound s)
{
    return s == Sound::funk ? "Funk" : s == Sound::growl ? "Growl" : s == Sound::tuba ? "Tuba" : "Subtle";
}

enum class Tap
{
    lp4,
    lp2,
    bp2,
};

juce::String nameOf(Tap t)
{
    return t == Tap::lp4 ? "LP4" : t == Tap::lp2 ? "LP2" : "BP2";
}

double resonanceFor(double k)
{
    return k / EnvelopeFilter::maxFeedback * EnvelopeFilter::resonanceAtMaxFeedback;
}

// A static filter: Sweep 0, Saturation 0, Mix 100 %, bass keep 100 %.
Settings fixedSettings(Tap tap, double cutoffHz, double k)
{
    Settings s;
    s.voicing = tap == Tap::bp2 ? Voicing::bandPass : Voicing::lowPass;
    s.slope = tap == Tap::lp4 ? Slope::deep : Slope::bright;
    s.sweepOct = 0.0;
    s.cutoffHz = cutoffHz;
    s.resonance = resonanceFor(k);
    s.saturation = 0.0;
    s.mix = 1.0;
    s.bassKeep = 1.0;
    return s;
}

void setUp(EnvelopeFilter& f, const Settings& s, const Calibration& c = {})
{
    f.setSettings(s);
    f.setCalibration(c);
    f.prepare(fs, 4096);
}

void processChunked(EnvelopeFilter& f, std::vector<float>& io, const std::vector<float>* det, int chunk)
{
    for (size_t p = 0; p < io.size(); p += (size_t) chunk)
        f.process(io.data() + p, det != nullptr ? det->data() + p : nullptr,
                  (int) std::min<size_t>((size_t) chunk, io.size() - p));
}

double dbToGain(double db)
{
    return std::pow(10.0, db / 20.0);
}

double toDb(double g)
{
    return 20.0 * std::log10(std::max(g, 1.0e-30));
}

// DFT of h at hz (direct sum with a rotating phasor in double).
std::complex<double> dftAt(const std::vector<float>& h, double hz)
{
    const std::complex<double> rot = std::polar(1.0, -2.0 * pi * hz / fs);
    std::complex<double> ph(1.0, 0.0), sum(0.0, 0.0);
    for (size_t n = 0; n < h.size(); ++n)
    {
        sum += (double) h[n] * ph;
        ph *= rot;
        if ((n & 1023) == 1023)
            ph /= std::abs(ph);
    }
    return sum;
}

// The analytic ladder through the bilinear map the TPT loop implements.
// keepGain (bass keep) multiplies the low-pass taps only.
std::complex<double> analyticResponse(Tap tap, double hz, double cutoffHz, double k, double keepGain, double wetGain)
{
    const std::complex<double> s(0.0, std::tan(pi * hz / fs) / std::tan(pi * cutoffHz / fs));
    const std::complex<double> h1 = 1.0 / (1.0 + s);
    const std::complex<double> h2 = h1 * h1, h4 = h2 * h2;
    const std::complex<double> t = tap == Tap::lp4 ? h4 : tap == Tap::lp2 ? h2 : 2.0 * s / ((1.0 + s) * (1.0 + s));
    return wetGain * (tap == Tap::bp2 ? 1.0 : keepGain) * t / (1.0 + k * h4);
}

std::vector<float> impulseResponse(EnvelopeFilter& f, size_t length, float amplitude)
{
    auto h = test_signals::impulse(length, 0, amplitude);
    processChunked(f, h, nullptr, 4096);
    for (auto& v : h)
        v /= amplitude;
    return h;
}

// Least-squares amplitude of the hz component of y over [from, to).
double amplitudeAt(const std::vector<float>& y, double hz, size_t from, size_t to)
{
    double ss = 0.0, cc = 0.0, sc = 0.0, ys = 0.0, yc = 0.0;
    for (size_t i = from; i < to; ++i)
    {
        const double ph = 2.0 * pi * hz * (double) i / fs, s = std::sin(ph), c = std::cos(ph);
        ss += s * s;
        cc += c * c;
        sc += s * c;
        ys += y[i] * s;
        yc += y[i] * c;
    }
    const double det = ss * cc - sc * sc;
    const double a = (ys * cc - yc * sc) / det, b = (yc * ss - ys * sc) / det;
    return std::sqrt(a * a + b * b);
}

// A synthetic plucked note: six harmonics, 2 ms rise, 0.8 s decay, scaled to the given peak.
std::vector<float> pluck(double hz, double peak, double seconds, size_t offset = 0, size_t total = 0)
{
    const size_t n = (size_t) (seconds * fs);
    std::vector<float> y(std::max(total, offset + n), 0.0f);
    double maxAbs = 0.0;
    std::vector<double> note(n);
    for (size_t i = 0; i < n; ++i)
    {
        const double t = (double) i / fs;
        double v = 0.0;
        for (int h = 1; h <= 6; ++h)
            v += std::sin(2.0 * pi * h * hz * t + 0.7 * h) / h;
        note[i] = v * (1.0 - std::exp(-t / 0.002)) * std::exp(-t / 0.8);
        maxAbs = std::max(maxAbs, std::abs(note[i]));
    }
    for (size_t i = 0; i < n; ++i)
        y[offset + i] = (float) (note[i] * peak / maxAbs);
    return y;
}

// Four plucks (B0, E1, A1, D2) half a second apart at the given peak, plus a little noise.
std::vector<float> phrase(double peak, double seconds)
{
    const size_t total = (size_t) (seconds * fs);
    std::vector<float> y(total, 0.0f);
    const double notes[] = { 30.87, 41.2, 55.0, 73.42 };
    for (size_t k = 0; (double) k * 0.5 < seconds; ++k)
    {
        const auto p = pluck(notes[k % 4], peak, 0.5);
        for (size_t i = 0; i < p.size() && k * p.size() + i < total; ++i)
            y[k * p.size() + i] = p[i];
    }
    std::uint32_t seed = 7;
    for (auto& v : y)
    {
        seed = seed * 1664525u + 1013904223u;
        v += (float) (1.0e-3 * ((double) seed / 4294967296.0 * 2.0 - 1.0));
    }
    return y;
}

// Harmonic distortion of a steady tone at f0 (integer Hz, so a 1 s window puts every harmonic on a bin): the power of
// harmonics 2 and up, below Nyquist, re the fundamental (dB).
double thdDb(const std::vector<float>& w, double f0)
{
    const double h1 = std::abs(dftAt(w, f0));
    double rest = 0.0;
    for (int h = 2; h * f0 < 0.5 * fs; ++h)
        rest += std::norm(dftAt(w, h * f0));
    return 10.0 * std::log10(std::max(rest, 1.0e-30) / (h1 * h1));
}

// 63 % / 90 % times of a cascade of one-poles with time constants t1 and t2 (t2 = 0: a single pole).
double cascadeTime(double t1, double t2, double fraction)
{
    if (t2 <= 0.0)
        return -t1 * std::log(1.0 - fraction);
    double lo = 0.0, hi = 20.0 * (t1 + t2);
    for (int it = 0; it < 200; ++it)
    {
        const double t = 0.5 * (lo + hi);
        const double y = t1 == t2 ? 1.0 - (1.0 + t / t1) * std::exp(-t / t1)
                                  : 1.0 - (t1 * std::exp(-t / t1) - t2 * std::exp(-t / t2)) / (t1 - t2);
        (y < fraction ? lo : hi) = t;
    }
    return 0.5 * (lo + hi);
}
} // namespace

class EnvelopeFilterTests : public juce::UnitTest
{
public:
    EnvelopeFilterTests() : juce::UnitTest("Envelope filter block", "EnvelopeFilter") {}

    void runTest() override
    {
        fixedResponse();
        bassKeep();
        funkDryPhase();
        envelopeTiming();
        lowBRipple();
        sweepRelativeToLn();
        noSelfOscillation();
        aliasing();
        saturationAcrossRange();
        saturationLnRelative();
        smoothing();
        chunkInvariance();
        realtime();
        nonFinite();
        denormals();
        cpu();
    }

private:
    void fixedResponse()
    {
        beginTest("Fixed-cutoff response matches the analytic bilinear ladder (LP4, LP2, BP2)");
        const double cutoffs[] = { 50.0, 150.0, 500.0, 2000.0, 8000.0 };
        const double ks[] = { 0.0, 2.0, 3.0, 3.9 };
        std::vector<double> freqs;
        for (int i = 0; i <= 40; ++i)
            freqs.push_back(20.0 * std::pow(1000.0, i / 40.0));
        double worst = 0.0;
        juce::String worstAt;
        int compared = 0;
        for (const Tap tap : { Tap::lp4, Tap::lp2, Tap::bp2 })
        {
            for (const double fc : cutoffs)
            {
                for (const double k : ks)
                {
                    EnvelopeFilter f;
                    setUp(f, fixedSettings(tap, fc, k));
                    const double kEff = f.getEffectiveFeedback();
                    // The ring cap only lowers k at low cutoffs; elsewhere the requested k must be in force.
                    expectWithinAbsoluteError(kEff, std::min(k, EnvelopeFilter::ringCapFeedback(fc)), 1.0e-9,
                                              "effective k");
                    if (fc >= 500.0)
                        expectWithinAbsoluteError(kEff, k, 1.0e-9, "precondition: k not capped at " + juce::String(fc));
                    const auto h = impulseResponse(f, 1 << 16, 1.0e-5f);
                    double peakDb = -1000.0;
                    for (const double hz : freqs)
                        peakDb = std::max(peakDb, toDb(std::abs(analyticResponse(tap, hz, fc, kEff, f.getBassKeepGain(),
                                                                                 f.getWetGain()))));
                    for (const double hz : freqs)
                    {
                        const double expected = toDb(
                            std::abs(analyticResponse(tap, hz, fc, kEff, f.getBassKeepGain(), f.getWetGain())));
                        if (expected < peakDb - 80.0)
                            continue;
                        const double err = std::abs(toDb(std::abs(dftAt(h, hz))) - expected);
                        ++compared;
                        if (err > worst)
                        {
                            worst = err;
                            worstAt = nameOf(tap) + " fc " + juce::String(fc) + " k " + juce::String(kEff, 3) + " at "
                                      + juce::String(hz, 1) + " Hz";
                        }
                    }
                }
            }
        }
        logMessage("  worst deviation " + juce::String(worst, 4) + " dB (" + worstAt + "), " + juce::String(compared)
                   + " points");
        expectGreaterThan(compared, 2000, "precondition: points compared");
        expectLessThan(worst, 0.1, "deviation from the analytic ladder at " + worstAt);

        // LP4 at k = 0: -12.04 dB at the cutoff (four poles at -3.01 dB each), relative to the passband gain.
        for (const double fc : { 150.0, 500.0, 2000.0 })
        {
            EnvelopeFilter f;
            setUp(f, fixedSettings(Tap::lp4, fc, 0.0));
            const auto h = impulseResponse(f, 1 << 15, 1.0e-5f);
            const double rel = toDb(std::abs(dftAt(h, fc))) - toDb(f.getWetGain());
            expectWithinAbsoluteError(rel, -12.0412, 0.1, "LP4 k=0 gain at fc " + juce::String(fc));
            expect(toDb(std::abs(dftAt(h, fc * 1.01))) - toDb(f.getWetGain()) < -12.0412
                       && toDb(std::abs(dftAt(h, fc * 0.99))) - toDb(f.getWetGain()) > -12.0412,
                   "-12 dB point within 1 % of fc " + juce::String(fc));
        }

        // BP2 peak: at the cutoff +- 2 % without resonance; with resonance the ladder's own peak sits a little lower
        // (6 % at k = 3), and the measured peak must land where the analytic ladder puts it (+- 1 %).
        for (const double fc : { 150.0, 500.0, 2000.0 })
        {
            for (const double k : { 0.0, 3.0 })
            {
                EnvelopeFilter f;
                setUp(f, fixedSettings(Tap::bp2, fc, k));
                const auto h = impulseResponse(f, 1 << 15, 1.0e-5f);
                double bestHz = 0.0, best = -1.0, analyticHz = 0.0, analyticBest = -1.0;
                for (int i = -60; i <= 20; ++i)
                {
                    const double hz = fc * std::pow(2.0, i / 400.0);
                    const double m = std::abs(dftAt(h, hz));
                    if (m > best)
                    {
                        best = m;
                        bestHz = hz;
                    }
                    const double a = std::abs(analyticResponse(Tap::bp2, hz, fc, k, 1.0, 1.0));
                    if (a > analyticBest)
                    {
                        analyticBest = a;
                        analyticHz = hz;
                    }
                }
                const juce::String name = "BP2 peak at " + juce::String(bestHz, 1) + " Hz for fc " + juce::String(fc)
                                          + ", k " + juce::String(k);
                if (k < 0.5)
                    expectWithinAbsoluteError(bestHz / fc, 1.0, 0.02, name);
                expectWithinAbsoluteError(bestHz / analyticHz, 1.0, 0.01, name + " vs analytic " + juce::String(analyticHz, 1));
            }
        }
    }

    void bassKeep()
    {
        beginTest("Low end preserved: bass keep holds 41 Hz at any resonance; Funk's dry blend keeps the lows");
        const double hz = 41.2;
        const auto in = test_signals::sine(fs, hz, (size_t) (1.5 * fs), 0.01f); // -40 dBFS: linear region
        for (const Tap tap : { Tap::lp4, Tap::lp2 })
        {
            for (const double k : { 0.0, 2.0, 3.0, 3.95 })
            {
                for (const double keep : { 1.0, 0.0 })
                {
                    auto s = fixedSettings(tap, 1000.0, k);
                    s.bassKeep = keep;
                    EnvelopeFilter f;
                    setUp(f, s);
                    auto y = in;
                    processChunked(f, y, nullptr, 512);
                    const double gain = toDb(amplitudeAt(y, hz, (size_t) (0.5 * fs), y.size()) / 0.01)
                                        - toDb(f.getWetGain());
                    const double expected = keep > 0.0 ? 0.0 : -20.0 * std::log10(1.0 + k);
                    expectWithinAbsoluteError(gain, expected, 0.2,
                                              nameOf(tap) + " k " + juce::String(k) + " bass keep "
                                                  + juce::String(keep) + ": 41 Hz gain");
                }
            }
        }

        // Funk: the 41 Hz level never drops more than 1 dB below the dry share, whatever the cutoff.
        for (const double fc : { 30.0, 60.0, 120.0, 300.0, 1000.0 })
        {
            auto s = soundDefaults(Sound::funk);
            s.sweepOct = 0.0;
            s.cutoffHz = fc;
            s.saturation = 0.0;
            EnvelopeFilter f;
            setUp(f, s);
            auto y = in;
            processChunked(f, y, nullptr, 512);
            const double gain = toDb(amplitudeAt(y, hz, (size_t) (0.5 * fs), y.size()) / 0.01);
            expectGreaterThan(gain, toDb(1.0 - s.mix) - 1.0, "Funk 41 Hz level at cutoff " + juce::String(fc));
        }
    }

    void funkDryPhase()
    {
        beginTest("Funk dry phase: BP2 + 60 % Mix never dips more than 1 dB below the dry level");
        double worst = 100.0;
        juce::String worstAt;
        for (int c = 0; c <= 15; ++c)
        {
            const double fc = 100.0 * std::pow(2.0, c / 3.0);
            auto s = fixedSettings(Tap::bp2, fc, 3.0);
            s.mix = 0.6;
            EnvelopeFilter f;
            setUp(f, s);
            expectWithinAbsoluteError(f.getEffectiveFeedback(), 3.0, 1.0e-9, "precondition: k = 3");
            const auto h = impulseResponse(f, 1 << 14, 1.0e-5f);
            for (int i = 0; i <= 120; ++i)
            {
                const double hz = 30.0 * std::pow(2.0, i / 12.0);
                if (hz > 20000.0)
                    break;
                const double rel = toDb(std::abs(dftAt(h, hz))) - toDb(1.0 - s.mix);
                if (rel < worst)
                {
                    worst = rel;
                    worstAt = "fc " + juce::String(fc, 0) + " at " + juce::String(hz, 0) + " Hz";
                }
            }
        }
        logMessage("  deepest point " + juce::String(worst, 3) + " dB re dry (" + worstAt + ")");
        expectGreaterThan(worst, -1.0, "dip below the dry level at " + worstAt);
    }

    // Per-sample follower envelope for a detector signal.
    static std::vector<double> envelopeTrace(EnvelopeFilter& f, const std::vector<float>& det)
    {
        std::vector<double> env(det.size());
        std::vector<float> audio(det.size(), 0.0f);
        for (size_t i = 0; i < det.size(); ++i)
        {
            f.process(audio.data() + i, det.data() + i, 1);
            env[i] = f.getEnvelope();
        }
        return env;
    }

    // ms from sample `from` (counting it) until env crosses `level` in the given direction, or -1.
    static double msUntilCross(const std::vector<double>& env, size_t from, double level, bool rising)
    {
        for (size_t i = from; i < env.size(); ++i)
            if (rising ? env[i] >= level : env[i] <= level)
                return 1000.0 * (double) (i - from + 1) / fs;
        return -1.0;
    }

    void envelopeTiming()
    {
        beginTest("Envelope timing: attack / release 63 % and 90 % points within 10 % (DC steps and sine bursts)");
        const size_t holdSamples = (size_t) std::lround(Follower::holdMs * 1.0e-3 * fs);
        for (const Response r : { Response::fast, Response::smooth })
        {
            const bool fast = r == Response::fast;
            const double atk = fast ? Follower::fastAttackMs : Follower::smoothAttackMs;
            const double rel = fast ? Follower::fastReleaseMs : Follower::smoothReleaseMs;
            const double post = fast ? 0.0 : Follower::smoothPostMs;
            const juce::String name = fast ? "Fast" : "Smooth";

            // DC steps on the detector: -30 dB -> 0 dB (at LN) -> -30 dB.
            const double top = dbToGain(-12.0), base = top * dbToGain(-30.0);
            const size_t start = (size_t) (0.5 * fs), end = (size_t) (1.5 * fs), total = (size_t) (3.0 * fs);
            std::vector<float> det(total, (float) base);
            std::fill(det.begin() + (long) start, det.begin() + (long) end, (float) top);
            auto s = soundDefaults(Sound::funk);
            s.response = r;
            EnvelopeFilter f;
            Calibration c;
            c.fastDb = c.smoothDb = toDb(top);
            setUp(f, s, c);
            const auto env = envelopeTrace(f, det);
            const double b = (double) (float) base, t = (double) (float) top;
            for (const double fraction : { 0.632, 0.9 })
            {
                const double expectAtk = cascadeTime(atk, post, fraction);
                const double gotAtk = msUntilCross(env, start, b + fraction * (t - b), true);
                expectWithinAbsoluteError(gotAtk, expectAtk, 0.1 * expectAtk,
                                          name + " attack " + juce::String(fraction * 100, 0) + " % point (ms)");
                const double expectRel = cascadeTime(rel, post, fraction);
                const double gotRel = msUntilCross(env, end - 1 + holdSamples, t - fraction * (t - b), false);
                expectWithinAbsoluteError(gotRel, expectRel, 0.1 * expectRel,
                                          name + " release " + juce::String(fraction * 100, 0) + " % point (ms)");
                logMessage("  " + name + " " + juce::String(fraction * 100, 0) + " %: attack "
                           + juce::String(gotAtk, 2) + " ms (expected " + juce::String(expectAtk, 2) + "), release "
                           + juce::String(gotRel, 1) + " ms (expected " + juce::String(expectRel, 1) + ")");
            }

            // The sweep follows: at LN the filter is open exactly Sweep octaves, at -30 dB by 3.16 % of it.
            {
                EnvelopeFilter g;
                setUp(g, s, c);
                std::vector<float> audio(end, 0.0f);
                g.process(audio.data(), det.data(), (int) end); // up to the end of the plateau
                expectWithinAbsoluteError(std::log2(g.getCutoffHz() / s.cutoffHz), s.sweepOct, 0.01,
                                          name + ": LN opens Sweep octaves");
                EnvelopeFilter q;
                setUp(q, s, c);
                q.process(audio.data(), det.data(), (int) start);
                expectWithinAbsoluteError(std::log2(q.getCutoffHz() / s.cutoffHz), s.sweepOct * dbToGain(-30.0), 0.01,
                                          name + ": -30 dB re LN opens 3.2 % of Sweep");
            }

            // Sine bursts at 41.2 Hz and 1 kHz, starting on a crest: the hold reads the crest, so the timing holds.
            for (const double hz : { 41.2, 1000.0 })
            {
                std::vector<float> burst(total);
                const double period = fs / hz;
                const size_t lastCrest = start + (size_t) std::lround(std::floor((end - start) / period) * period);
                for (size_t i = 0; i < total; ++i)
                {
                    const double ph = 2.0 * pi * hz * ((double) i - (double) start) / fs;
                    const double amp = i >= start && i <= lastCrest ? top : base;
                    burst[i] = (float) (amp * std::cos(ph));
                }
                EnvelopeFilter g;
                setUp(g, s, c);
                const auto e = envelopeTrace(g, burst);
                const double plateau = e[lastCrest];
                const double expectAtk = cascadeTime(atk, post, 0.632);
                const double gotAtk = msUntilCross(e, start, b + 0.632 * (plateau - b), true);
                expectWithinAbsoluteError(gotAtk, expectAtk, 0.1 * expectAtk + 0.03,
                                          name + " attack at " + juce::String(hz) + " Hz (ms)");
                const double expectRel = cascadeTime(rel, post, 0.632);
                const double gotRel = msUntilCross(e, lastCrest + holdSamples, plateau - 0.632 * (plateau - b), false);
                expectWithinAbsoluteError(gotRel, expectRel, 0.1 * expectRel,
                                          name + " release at " + juce::String(hz) + " Hz (ms)");
            }
        }
    }

    void lowBRipple()
    {
        beginTest("Low-B ripple: a sustained low note doesn't wobble the cutoff");
        for (const Response r : { Response::smooth, Response::fast })
        {
            for (const double hz : { 30.87, 27.5 })
            {
                auto s = soundDefaults(Sound::funk);
                s.response = r;
                EnvelopeFilter f;
                setUp(f, s);
                auto x = test_signals::sine(fs, hz, (size_t) (2.0 * fs), (float) dbToGain(-12.0));
                double lo = 100.0, hi = -100.0;
                for (size_t p = 0; p < x.size(); p += EnvelopeFilter::controlInterval)
                {
                    f.process(x.data() + p, EnvelopeFilter::controlInterval);
                    if (p >= (size_t) fs)
                    {
                        const double oct = std::log2(f.getCutoffHz());
                        lo = std::min(lo, oct);
                        hi = std::max(hi, oct);
                    }
                }
                const double limit = r == Response::smooth ? 0.1 : 0.3;
                const juce::String name = (r == Response::smooth ? "Smooth " : "Fast ") + juce::String(hz) + " Hz";
                logMessage("  " + name + ": " + juce::String(hi - lo, 4) + " oct p-p");
                expectGreaterThan(hi - std::log2(s.cutoffHz), 2.0, "precondition: the note opens the filter");
                expectLessThan(hi - lo, limit, name + " cutoff ripple (oct p-p)");
                // The 40 ms hold spans a whole period of the note, so the cutoff is flat, not merely within the bound.
                expectLessThan(hi - lo, 0.01, name + ": the hold keeps the cutoff flat (oct p-p)");
            }
        }
    }

    void sweepRelativeToLn()
    {
        beginTest("Sweep is relative to LN: the same pluck at LN-12 and LN gives the same sweep after calibration");
        for (const Sound sound : { Sound::funk, Sound::growl })
        {
            std::vector<std::vector<double>> traces;
            for (const double peakDb : { -24.0, -12.0 })
            {
                const auto note = pluck(41.2, dbToGain(peakDb), 1.5);
                const auto cal = EnvelopeFilter::measureCalibration(note.data(), (int) note.size(), fs);
                EnvelopeFilter f;
                const auto s = soundDefaults(sound);
                setUp(f, s, cal);
                auto x = note;
                std::vector<double> trace;
                for (size_t p = 0; p + EnvelopeFilter::controlInterval <= x.size(); p += EnvelopeFilter::controlInterval)
                {
                    f.process(x.data() + p, note.data() + p, EnvelopeFilter::controlInterval);
                    trace.push_back(std::log2(f.getCutoffHz()));
                }
                const double peakOct = *std::max_element(trace.begin(), trace.end()) - std::log2(s.cutoffHz);
                expectWithinAbsoluteError(peakOct, s.sweepOct, 0.1,
                                          nameOf(sound) + " at " + juce::String(peakDb) + " dBFS: LN opens Sweep");
                traces.push_back(std::move(trace));
            }
            double worst = 0.0;
            for (size_t i = 0; i < traces[0].size(); ++i)
                worst = std::max(worst, std::abs(traces[0][i] - traces[1][i]));
            logMessage("  " + nameOf(sound) + ": trajectories differ by at most " + juce::String(worst, 5) + " oct");
            expectLessThan(worst, 0.05, nameOf(sound) + ": cutoff trajectories at LN-12 and LN (oct)");
        }

        // Uncalibrated, LN is -12 dBFS: a steady -12 dBFS detector level opens exactly Sweep octaves.
        EnvelopeFilter f;
        const auto s = soundDefaults(Sound::funk);
        setUp(f, s);
        std::vector<float> det((size_t) fs, (float) dbToGain(Calibration::uncalibratedDb)), audio(det.size(), 0.0f);
        f.process(audio.data(), det.data(), (int) det.size());
        expectWithinAbsoluteError(std::log2(f.getCutoffHz() / s.cutoffHz), s.sweepOct, 0.01,
                                  "uncalibrated fallback LN = -12 dBFS");
    }

    void noSelfOscillation()
    {
        beginTest("No self-oscillation: max resonance stays bounded and decays below -90 dBFS within 2 s");
        const double ln = dbToGain(Calibration::uncalibratedDb);
        const auto sweep = test_signals::logSweep(fs, 30.0, 5000.0, (size_t) (2.0 * fs), (float) (2.0 * ln));
        const auto plucks = phrase(2.0 * ln, 2.0);
        double worstPeakDb = -200.0, worstTailDb = -400.0;
        juce::String worstPeakAt;
        for (const Sound sound : sounds)
        {
            for (const double sat : { 0.0, 1.0 })
            {
                for (const double fc : { 30.0, 110.0, 300.0, 1000.0 })
                {
                    for (const auto* input : { &sweep, &plucks })
                    {
                        auto s = soundDefaults(sound);
                        s.resonance = 10.0;
                        s.saturation = sat;
                        s.cutoffHz = fc;
                        EnvelopeFilter f;
                        setUp(f, s);
                        std::vector<float> y(input->size() + (size_t) (2.0 * fs), 0.0f);
                        std::copy(input->begin(), input->end(), y.begin());
                        processChunked(f, y, nullptr, 512);
                        double peak = 0.0, tail = 0.0;
                        bool finite = true;
                        for (size_t i = 0; i < y.size(); ++i)
                        {
                            finite = finite && std::isfinite(y[i]);
                            peak = std::max(peak, (double) std::abs(y[i]));
                            if (i >= y.size() - (size_t) (0.1 * fs))
                                tail = std::max(tail, (double) std::abs(y[i]));
                        }
                        const juce::String name = nameOf(sound) + " sat " + juce::String(sat) + " fc "
                                                  + juce::String(fc) + (input == &sweep ? " sweep" : " plucks");
                        expect(finite, name + ": finite");
                        if (toDb(peak / ln) > worstPeakDb)
                            worstPeakAt = name;
                        worstPeakDb = std::max(worstPeakDb, toDb(peak / ln));
                        worstTailDb = std::max(worstTailDb, toDb(tail));
                        expectLessThan(toDb(peak / ln), 12.0, name + ": peak re LN (dB)");
                        expectLessThan(toDb(tail), -90.0, name + ": level 1.9-2 s into silence (dBFS)");
                    }
                }
            }
        }
        logMessage("  worst peak " + juce::String(worstPeakDb, 2) + " dB re LN (" + worstPeakAt + "), worst tail "
                   + juce::String(worstTailDb, 1) + " dBFS");
    }

    void aliasing()
    {
        beginTest("Aliasing at zero added latency: non-harmonic content <= -50 dB at max Saturation, k = 3.5 and 3.95");
        {
            EnvelopeFilter f;
            setUp(f, soundDefaults(Sound::subtle));
            expectEquals(f.latencySamples(), 0);
            auto x = test_signals::impulse(64, 0, 0.1f);
            f.process(x.data(), (int) x.size());
            expect(std::abs(x[0]) > 0.01f, "the dry path reaches the output on the same sample");
        }
        const double ln = dbToGain(Calibration::uncalibratedDb);
        double worst = -400.0, worstPerK[2] = { -400.0, -400.0 };
        juce::String worstAt;
        for (const double f0 : { 1031.0, 2063.0, 3089.0, 3967.0 })
        {
            for (const Tap tap : { Tap::lp4, Tap::bp2 })
            {
                // fc at f0 and 2 f0; k = 3.5 and, since Saturation's drive grows with k, the top of the range.
                for (int c = 0; c < 4; ++c)
                {
                    const double ratio = c % 2 == 0 ? 1.0 : 2.0, k = c < 2 ? 3.5 : EnvelopeFilter::maxFeedback;
                    auto s = fixedSettings(tap, f0 * ratio, k);
                    s.saturation = 1.0;
                    EnvelopeFilter f;
                    setUp(f, s);
                    expectWithinAbsoluteError(f.getEffectiveFeedback(), k, 1.0e-9, "precondition: k not capped");
                    const size_t settle = (size_t) (0.5 * fs), n = (size_t) fs; // 1 Hz bins: f0 lands on a bin
                    auto y = test_signals::sine(fs, f0, settle + n, (float) ln);
                    processChunked(f, y, nullptr, 512);
                    std::vector<float> w(y.begin() + (long) settle, y.end());
                    double total = 0.0, mean = 0.0;
                    for (const float v : w)
                        mean += v;
                    mean /= (double) n;
                    for (const float v : w)
                        total += ((double) v - mean) * ((double) v - mean);
                    double harmonic = 0.0;
                    for (int h = 1; h * f0 < 0.5 * fs; ++h)
                    {
                        const double m = std::abs(dftAt(w, h * f0)) * 2.0 / (double) n;
                        harmonic += 0.5 * m * m * (double) n;
                    }
                    const double ratioDb = 10.0 * std::log10(std::max(total - harmonic, 1.0e-30) / total);
                    worstPerK[c / 2] = std::max(worstPerK[c / 2], ratioDb);
                    if (ratioDb > worst)
                    {
                        worst = ratioDb;
                        worstAt = nameOf(tap) + " f0 " + juce::String(f0) + " fc " + juce::String(f0 * ratio) + " k "
                                  + juce::String(k);
                    }
                }
            }
        }
        logMessage("  worst non-harmonic level " + juce::String(worst, 1) + " dB re output (" + worstAt + "); k 3.5: "
                   + juce::String(worstPerK[0], 1) + " dB, k 3.95: " + juce::String(worstPerK[1], 1) + " dB");
        expectLessThan(worst, -50.0, "non-harmonic content at " + worstAt);
    }

    void saturationAcrossRange()
    {
        beginTest("Saturation works across its range at Funk's and Growl's settings: distortion at LN rises every 25 %");
        // A steady A2 with the pluck's six harmonics, peaking at LN. The shaper is the only nonlinearity, so the
        // power at harmonics 7 and up (absent from the input) re harmonics 1-6 measures the saturation.
        const double ln = dbToGain(Calibration::uncalibratedDb), f0 = 110.0;
        const size_t settle = (size_t) (0.5 * fs), n = (size_t) fs;
        std::vector<float> note(settle + n);
        {
            std::vector<double> v(note.size());
            double maxAbs = 0.0;
            for (size_t i = 0; i < v.size(); ++i)
            {
                for (int h = 1; h <= 6; ++h)
                    v[i] += std::sin(2.0 * pi * h * f0 * (double) i / fs + 0.7 * h) / h;
                maxAbs = std::max(maxAbs, std::abs(v[i]));
            }
            for (size_t i = 0; i < v.size(); ++i)
                note[i] = (float) (v[i] * ln / maxAbs);
        }
        const auto generatedDb = [&](const std::vector<float>& w) {
            double input = 0.0, generated = 0.0;
            for (int h = 1; h * f0 < 0.5 * fs; ++h)
                (h <= 6 ? input : generated) += std::norm(dftAt(w, h * f0));
            return 10.0 * std::log10(std::max(generated, 1.0e-30) / input);
        };
        const double minStepDb = 2.0, minRangeDb = 10.0;
        for (const Sound sound : { Sound::funk, Sound::growl })
        {
            std::vector<double> dist;
            for (int step = 0; step <= 4; ++step)
            {
                auto s = soundDefaults(sound);
                s.saturation = 0.25 * step;
                EnvelopeFilter f;
                setUp(f, s);
                auto y = note;
                processChunked(f, y, nullptr, 512);
                expectWithinAbsoluteError(std::log2(f.getCutoffHz() / s.cutoffHz), s.sweepOct, 0.05,
                                          "precondition: " + nameOf(sound) + " at LN opens Sweep octaves");
                expectWithinAbsoluteError(f.getEffectiveFeedback(), EnvelopeFilter::feedbackForResonance(s.resonance),
                                          1.0e-9, "precondition: " + nameOf(sound) + "'s resonance in force");
                dist.push_back(generatedDb(std::vector<float>(y.begin() + (long) settle, y.end())));
            }
            juce::String line;
            for (size_t i = 0; i < dist.size(); ++i)
                line << (i == 0 ? "" : ", ") << juce::String(dist[i], 1);
            logMessage("  " + nameOf(sound) + ": generated harmonics at Saturation 0/25/50/75/100 % = " + line + " dB");
            for (size_t i = 1; i < dist.size(); ++i)
                expectGreaterThan(dist[i] - dist[i - 1], minStepDb,
                                  nameOf(sound) + ": distortion rise from Saturation " + juce::String(25 * (i - 1))
                                      + " to " + juce::String(25 * i) + " % (dB)");
            expectGreaterThan(dist.back() - dist.front(), minRangeDb,
                              nameOf(sound) + ": distortion rise over the range (dB)");
        }
    }

    void saturationLnRelative()
    {
        beginTest("Saturation is LN-relative: makeup keeps an LN passband note at its level; audioDb sets the drive");
        {
            // A 55 Hz sine at LN through LP4/LP2 with the cutoff well above it: the output peak matches the linear
            // filter's (unity at DC with bass keep) at any Saturation and resonance.
            const double ln = dbToGain(Calibration::uncalibratedDb), hz = 55.0, fc = 2000.0;
            double worst = 0.0;
            juce::String worstAt;
            for (const Tap tap : { Tap::lp4, Tap::lp2 })
            {
                const double resonance7 = EnvelopeFilter::feedbackForResonance(7.0);
                for (const double k : { 0.0, 2.0, resonance7, EnvelopeFilter::maxFeedback })
                {
                    for (const double sat : { 0.0, 0.5, 1.0 })
                    {
                        auto s = fixedSettings(tap, fc, k);
                        s.saturation = sat;
                        EnvelopeFilter f;
                        setUp(f, s);
                        const size_t settle = (size_t) (0.5 * fs), n = (size_t) (0.5 * fs);
                        auto y = test_signals::sine(fs, hz, settle + n, (float) ln);
                        processChunked(f, y, nullptr, 512);
                        double peak = 0.0;
                        for (size_t i = settle; i < y.size(); ++i)
                            peak = std::max(peak, (double) std::abs(y[i]));
                        const double expected = ln * std::abs(analyticResponse(tap, hz, fc, k, 1.0 + k, 1.0));
                        const double err = toDb(peak / expected);
                        if (std::abs(err) > std::abs(worst))
                        {
                            worst = err;
                            worstAt = nameOf(tap) + " k " + juce::String(k, 3) + " Saturation " + juce::String(sat);
                        }
                        if (sat == 1.0 && k == 0.0)
                            expectGreaterThan(toDb(f.getWetGain()), 1.0,
                                              "precondition: the shaper compresses an LN note (makeup dB)");
                    }
                }
            }
            logMessage("  output peak re LN: worst " + juce::String(worst, 3) + " dB (" + worstAt + ")");
            expectLessThan(std::abs(worst), 0.03, "output peak re LN at " + worstAt + " (dB)");
        }

        // The same pluck at -24 and -12 dBFS, each calibrated (detector and audioDb from the snippet): the outputs are
        // the same waveform up to the level ratio, so the harmonic content is the same. With the detector calibrated
        // but audioDb left at -12 dBFS, the quiet pluck is driven 12 dB less and the waveform differs.
        {
            const auto run = [this](double peakDb, bool calibrateAudio) {
                const auto note = pluck(55.0, dbToGain(peakDb), 1.0);
                auto cal = EnvelopeFilter::measureCalibration(note.data(), (int) note.size(), fs);
                expectWithinAbsoluteError(cal.audioDb, peakDb, 1.0e-3, "precondition: audioDb is the pluck's peak");
                if (!calibrateAudio)
                    cal.audioDb = Calibration::uncalibratedDb;
                EnvelopeFilter f;
                setUp(f, soundDefaults(Sound::growl), cal);
                auto y = note;
                processChunked(f, y, nullptr, 512);
                for (auto& v : y)
                    v = (float) (v / dbToGain(peakDb));
                return y;
            };
            const auto residualDb = [](const std::vector<float>& a, const std::vector<float>& b) {
                double diff = 0.0, peak = 0.0;
                for (size_t i = 0; i < a.size(); ++i)
                {
                    diff = std::max(diff, (double) std::abs(a[i] - b[i]));
                    peak = std::max(peak, (double) std::abs(b[i]));
                }
                return toDb(diff / peak);
            };
            const auto loud = run(-12.0, true), quiet = run(-24.0, true), quietUncalibrated = run(-24.0, false);
            const double same = residualDb(quiet, loud), differs = residualDb(quietUncalibrated, loud);
            logMessage("  normalised residual -24 vs -12 dBFS pluck: " + juce::String(same, 1)
                       + " dB calibrated, " + juce::String(differs, 1) + " dB with audioDb uncalibrated");
            expectLessThan(same, -90.0, "calibrated: residual between the normalised outputs (dB re peak)");
            expectGreaterThan(differs, -40.0, "precondition: audioDb changes the drive audibly (residual dB re peak)");
            const double thdLoud = thdDb(std::vector<float>(loud.begin() + (long) (0.2 * fs), loud.end()), 55.0);
            const double thdQuiet = thdDb(std::vector<float>(quiet.begin() + (long) (0.2 * fs), quiet.end()), 55.0);
            expectWithinAbsoluteError(thdQuiet, thdLoud, 0.01,
                                      "calibrated: same harmonic profile (harmonics 2 and up re the fundamental, dB)");
        }
    }

    void smoothing()
    {
        beginTest("Parameter smoothing: a Cutoff jump glides (20 ms), never steps");
        auto s = fixedSettings(Tap::lp4, 200.0, 2.0);
        EnvelopeFilter f;
        setUp(f, s);
        std::vector<float> x((size_t) (0.2 * fs), 0.0f);
        s.cutoffHz = 2000.0;
        f.setSettings(s);
        const double span = std::log2(10.0);
        double previous = std::log2(200.0), maxStep = 0.0, t63 = -1.0;
        for (size_t p = 0; p < x.size(); p += EnvelopeFilter::controlInterval)
        {
            f.process(x.data() + p, EnvelopeFilter::controlInterval);
            const double now = std::log2(f.getCutoffHz());
            maxStep = std::max(maxStep, now - previous);
            if (t63 < 0.0 && now - std::log2(200.0) >= 0.632 * span)
                t63 = 1000.0 * (double) p / fs;
            previous = now;
        }
        logMessage("  63 % after " + juce::String(t63, 2) + " ms, largest grid step " + juce::String(maxStep, 4)
                   + " oct");
        expectWithinAbsoluteError(t63, 1000.0 * EnvelopeFilter::smoothingSeconds, 2.0, "63 % of the glide (ms)");
        expectLessThan(maxStep, 0.06, "largest cutoff step per 16-sample grid point (oct)");
        expectWithinAbsoluteError(previous, std::log2(2000.0), 1.0e-3, "arrives");
    }

    // A program that changes everything at sample positions shared by all chunkings (multiples of 17 x 4096).
    struct Script
    {
        static constexpr size_t period = 17 * 4096;
        std::vector<float> audio, detector;

        Script()
        {
            audio = phrase(0.3, 4.0 * period / fs);
            detector = audio;
            for (auto& v : detector)
                v *= 1.5f;
        }

        void apply(EnvelopeFilter& f, size_t position) const
        {
            const size_t step = position / period;
            auto s = soundDefaults(sounds[step % 4]);
            s.cutoffHz *= 1.0 + 0.3 * (double) step;
            s.direction = step == 2 ? Direction::down : Direction::up;
            s.curve = step == 3 ? Curve::even : Curve::classic;
            s.detectorLowCutHz = step == 1 ? 80.0 : 0.0;
            f.setSettings(s);
            f.setEnabled(step != 2);
        }
    };

    void runScript(EnvelopeFilter& f, const Script& script, std::vector<float>& io, int chunk)
    {
        setUp(f, soundDefaults(Sound::funk));
        for (size_t p = 0; p < io.size();)
        {
            if (p % Script::period == 0)
                script.apply(f, p);
            const size_t next = std::min({ io.size(), p + (size_t) chunk, (p / Script::period + 1) * Script::period });
            f.process(io.data() + p, script.detector.data() + p, (int) (next - p));
            p = next;
        }
    }

    void chunkInvariance()
    {
        beginTest("Chunk invariance: blocks of 1, 17, 64 and 4096 are bit-identical through Sound/On/automation changes");
        const Script script;
        EnvelopeFilter f;
        auto reference = script.audio;
        runScript(f, script, reference, 1);
        expect(reference != script.audio, "precondition: the filter changed the signal");
        for (const int chunk : { 17, 64, 4096 })
        {
            auto io = script.audio;
            runScript(f, script, io, chunk);
            expect(io == reference, "chunk " + juce::String(chunk) + " matches chunk 1 bit for bit");
        }
    }

    void realtime()
    {
        beginTest("process() and every setter don't allocate");
        EnvelopeFilter f;
        setUp(f, soundDefaults(Sound::growl));
        auto x = phrase(0.3, 1.0 + 512.0 * 200 / fs);
        x.resize(512 * 200);
        auto det = x;
        alloc_tracker::begin();
        for (int b = 0; b < 200; ++b)
        {
            if (b % 10 == 0)
            {
                auto s = soundDefaults(sounds[(size_t) (b / 10) % 4]);
                s.response = b % 30 == 0 ? Response::manual : s.response;
                s.detectorLowCutHz = b % 20 == 0 ? 100.0 : 0.0;
                f.setSettings(s);
                Calibration c;
                c.fastDb = -14.0 + b * 0.01;
                f.setCalibration(c);
                f.setEnabled(b % 40 != 0);
            }
            f.process(x.data() + b * 512, det.data() + b * 512, 512);
            (void) f.consumeNonFiniteReset();
            (void) f.getCutoffHz();
        }
        f.reset();
        const int allocations = alloc_tracker::end();
        expectEquals(allocations, 0, "allocations in process, setters and reset");
        expect(std::isfinite(x.back()), "precondition: processed");
    }

    void nonFinite()
    {
        beginTest("Non-finite input and settings: reset within one control interval, then exactly like a clean run");
        auto s = soundDefaults(Sound::growl);
        EnvelopeFilter f, reference;
        setUp(f, s);
        setUp(reference, s);
        auto x = phrase(0.25, 1.0);
        auto det = x, y = x, detRef = x;
        x[1000] = std::numeric_limits<float>::quiet_NaN();
        det[20000] = std::numeric_limits<float>::infinity();
        processChunked(f, x, &det, 512);
        processChunked(reference, y, &detRef, 512);
        expect(f.consumeNonFiniteReset(), "non-finite input flagged");
        expect(!f.consumeNonFiniteReset(), "flag consumed once");
        expect(!reference.consumeNonFiniteReset(), "precondition: clean input isn't flagged");
        const auto firstBad = [&](size_t from, size_t to) {
            for (size_t i = from; i < to; ++i)
                if (!std::isfinite(x[i]))
                    return (int) i;
            return -1;
        };
        expectEquals(firstBad(1001 + EnvelopeFilter::controlInterval, 20000), -1, "finite one grid step after NaN");
        expectEquals(firstBad(20001 + EnvelopeFilter::controlInterval, x.size()), -1, "finite one grid step after Inf");

        // After a silence long enough for both to flush to exact zero, both produce the same samples.
        std::vector<float> silence((size_t) (10.0 * fs), 0.0f), silenceRef = silence;
        processChunked(f, silence, nullptr, 512);
        processChunked(reference, silenceRef, nullptr, 512);
        expect(f.signalStateIsZero() && reference.signalStateIsZero(), "precondition: both flushed");
        auto tail = phrase(0.25, 0.5), tailRef = tail;
        processChunked(f, tail, nullptr, 512);
        processChunked(reference, tailRef, nullptr, 512);
        expect(tail == tailRef, "after recovery the filter plays exactly like a clean one");

        // Non-finite settings are ignored field by field.
        Settings bad = s;
        bad.cutoffHz = std::numeric_limits<double>::quiet_NaN();
        bad.resonance = std::numeric_limits<double>::infinity();
        bad.mix = 0.5;
        f.setSettings(bad);
        expectWithinAbsoluteError(f.getSettings().cutoffHz, s.cutoffHz, 1.0e-12, "NaN cutoff ignored");
        expectWithinAbsoluteError(f.getSettings().resonance, s.resonance, 1.0e-12, "Inf resonance ignored");
        expectWithinAbsoluteError(f.getSettings().mix, 0.5, 1.0e-12, "finite field applied");
        Calibration badCal;
        badCal.fastDb = std::numeric_limits<double>::quiet_NaN();
        badCal.smoothDb = -20.0;
        f.setCalibration(badCal);
        expectWithinAbsoluteError(f.getCalibration().fastDb, Calibration::uncalibratedDb, 1.0e-12, "NaN calibration ignored");
        expectWithinAbsoluteError(f.getCalibration().smoothDb, -20.0, 1.0e-12, "finite calibration applied");
    }

    void denormals()
    {
        beginTest("Denormal tail: after loud input and silence the state is exactly zero, output exactly zero");
        for (const Sound sound : sounds)
        {
            auto s = soundDefaults(sound);
            s.resonance = 10.0;
            EnvelopeFilter f;
            setUp(f, s);
            auto x = phrase(0.5, 1.0);
            processChunked(f, x, nullptr, 512);
            std::vector<float> silence((size_t) (10.0 * fs), 0.0f);
            processChunked(f, silence, nullptr, 512);
            int subnormals = 0;
            for (const float v : silence)
                subnormals += std::fpclassify(v) == FP_SUBNORMAL ? 1 : 0;
            expectEquals(subnormals, 0, nameOf(sound) + ": subnormal output samples");
            expect(f.signalStateIsZero(), nameOf(sound) + ": state flushed to exact zero");
            expect(silence.back() == 0.0f, nameOf(sound) + ": output exactly zero");
        }
    }

    void cpu()
    {
        beginTest("CPU per instance (budget checked in plain Release only)");
        EnvelopeFilter f;
        setUp(f, soundDefaults(Sound::growl));
        auto x = phrase(0.3, 10.0);
        const auto det = x;
        const auto t0 = std::chrono::steady_clock::now();
        for (size_t p = 0; p < x.size(); p += 512)
            f.process(x.data() + p, det.data() + p, (int) std::min<size_t>(512, x.size() - p));
        const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        const double percent = 100.0 * seconds / 10.0;
        logMessage("  Envelope filter CPU: " + juce::String(percent, 3) + " % of one core at 48 kHz ("
                   + juce::String(1.0e9 * seconds / (double) x.size(), 1) + " ns/sample)");
        expect(std::isfinite(x.back()), "precondition: processed");
#if defined(NDEBUG) && !defined(__SANITIZE_ADDRESS__) && !UMBRIEL_SANITIZED_BUILD
        expectLessThan(percent, 1.0, "% of one core (target 0.6 %)");
#else
        logMessage("  (Debug or sanitizer build: the CPU budget is checked in plain Release only)");
#endif
    }
};

static EnvelopeFilterTests envelopeFilterTests;
