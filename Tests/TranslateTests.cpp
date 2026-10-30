// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

// Translate and phone preview blocks (Source/dsp/Translate.h, Source/dsp/PhonePreview.h) against 15 §4.9: harmonics
// 2-5 of a low E at the stated levels with no fundamental, level independence over 24 dB, exact silence at Amount 0,
// the harmonic range moving the band-pass, aliasing at zero added latency, smoothing, chunk invariance, real-time
// safety, non-finite recovery, denormal tails, the phone preview's response and its "audible on phone" estimate, CPU.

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
#include "dsp/PhonePreview.h"
#include "dsp/Translate.h"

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
using umbriel::dsp::translate::PhonePreview;
using umbriel::dsp::translate::Translate;

constexpr double fs = 48000.0;
constexpr double pi = 3.14159265358979323846;
constexpr double lowE = 41.2;

double toDb(double g)
{
    return 20.0 * std::log10(std::max(g, 1.0e-30));
}

// Bilinear (TPT) Butterworth sections, independent of the blocks: s normalised to the corner, prewarped.
std::complex<double> sNorm(double hz, double cornerHz)
{
    return { 0.0, std::tan(pi * hz / fs) / std::tan(pi * cornerHz / fs) };
}

double lowPass2(double hz, double cornerHz, double k = std::sqrt(2.0))
{
    const auto s = sNorm(hz, cornerHz);
    return std::abs(1.0 / (s * s + k * s + 1.0));
}

double highPass2(double hz, double cornerHz, double k = std::sqrt(2.0))
{
    const auto s = sNorm(hz, cornerHz);
    return std::abs(s * s / (s * s + k * s + 1.0));
}

double lowPass4(double hz, double cornerHz)
{
    return lowPass2(hz, cornerHz, 2.0 * std::sin(pi / 8.0)) * lowPass2(hz, cornerHz, 2.0 * std::sin(3.0 * pi / 8.0));
}

double highPass4(double hz, double cornerHz)
{
    return highPass2(hz, cornerHz, 2.0 * std::sin(pi / 8.0)) * highPass2(hz, cornerHz, 2.0 * std::sin(3.0 * pi / 8.0));
}

// Translate's source band at hz (stated: HP2 25 Hz, LP4 150 Hz).
double sourceGain(double hz)
{
    return highPass2(hz, 25.0) * lowPass4(hz, 150.0);
}

// The stated weights at Character 0.5: 2nd 0 dB, 3rd -3, 4th -6, 5th -9, scaled to unit total power.
double statedWeight(int k)
{
    double power = 0.0;
    for (int j = 2; j <= 5; ++j)
        power += std::pow(10.0, -6.0 * (j - 2) / 20.0);
    return std::pow(10.0, -3.0 * (k - 2) / 20.0) / std::sqrt(power);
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

double rms(const std::vector<float>& y, size_t from, size_t to)
{
    double sum = 0.0;
    for (size_t i = from; i < to; ++i)
        sum += (double) y[i] * y[i];
    return std::sqrt(sum / (double) std::max<size_t>(1, to - from));
}

// In-place iterative radix-2 FFT (size a power of two).
void fft(std::vector<std::complex<double>>& a)
{
    const size_t n = a.size();
    for (size_t i = 1, j = 0; i < n; ++i)
    {
        size_t bit = n >> 1;
        for (; (j & bit) != 0; bit >>= 1)
            j ^= bit;
        j ^= bit;
        if (i < j)
            std::swap(a[i], a[j]);
    }
    for (size_t len = 2; len <= n; len <<= 1)
    {
        const double ang = -2.0 * pi / (double) len;
        for (size_t i = 0; i < n; i += len)
            for (size_t k = 0; k < len / 2; ++k)
            {
                const std::complex<double> w = std::polar(1.0, ang * (double) k);
                const auto u = a[i + k], v = a[i + k + len / 2] * w;
                a[i + k] = u + v;
                a[i + k + len / 2] = u - v;
            }
    }
}

// A synthetic plucked note: six harmonics, 2 ms rise, 0.8 s decay, scaled to the given peak.
std::vector<float> pluck(double hz, double peak, double seconds)
{
    const size_t n = (size_t) (seconds * fs);
    std::vector<double> note(n);
    double maxAbs = 0.0;
    for (size_t i = 0; i < n; ++i)
    {
        const double t = (double) i / fs;
        double v = 0.0;
        for (int h = 1; h <= 6; ++h)
            v += std::sin(2.0 * pi * h * hz * t + 0.7 * h) / h;
        note[i] = v * (1.0 - std::exp(-t / 0.002)) * std::exp(-t / 0.8);
        maxAbs = std::max(maxAbs, std::abs(note[i]));
    }
    std::vector<float> y(n);
    for (size_t i = 0; i < n; ++i)
        y[i] = (float) (note[i] * peak / maxAbs);
    return y;
}

// Four plucks (B0, E1, A1, D2) half a second apart.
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
    return y;
}

void prepared(Translate& t, double amount, double character = Translate::defaultCharacter,
              double lowHz = Translate::defaultRangeLowHz, double highHz = Translate::defaultRangeHighHz)
{
    t.setAmount(amount);
    t.setCharacter(character);
    t.setRange(lowHz, highHz);
    t.prepare(fs, 4096); // snaps the smoothers to their targets
}

std::vector<float> run(Translate& t, const std::vector<float>& x, int chunk = 512)
{
    std::vector<float> y(x.size());
    for (size_t p = 0; p < x.size(); p += (size_t) chunk)
        t.process(x.data() + p, y.data() + p, (int) std::min<size_t>((size_t) chunk, x.size() - p));
    return y;
}

void runPreview(PhonePreview& p, std::vector<float>& io, int chunk = 512)
{
    for (size_t i = 0; i < io.size(); i += (size_t) chunk)
        p.process(io.data() + i, (int) std::min<size_t>((size_t) chunk, io.size() - i));
}
} // namespace

class TranslateTests : public juce::UnitTest
{
public:
    TranslateTests() : juce::UnitTest("Translate and phone preview blocks", "Translate") {}

    void runTest() override
    {
        lowEHarmonics();
        levelIndependence();
        amountZeroIsSilence();
        harmonicRange();
        aliasing();
        smoothing();
        chunkInvariance();
        realtimeSafety();
        nonFinite();
        denormals();
        phonePreviewResponse();
        audibleOnPhone();
        cpu();
    }

private:
    void lowEHarmonics()
    {
        beginTest("Low E: harmonics at 82/123/164/205 Hz at the stated levels (+-0.25 dB), no fundamental, no latency");
        const double peak = 0.5;
        Translate t;
        prepared(t, 1.0);
        expectEquals(t.latencySamples(), 0, "latencySamples()");
        // The analysis window holds exactly 103 periods (2.5 s), so strong harmonics don't leak into small ones.
        const auto x = test_signals::sine(fs, lowE, (size_t) (3.5 * fs), (float) peak);
        const auto y = run(t, x);
        const size_t from = (size_t) fs, to = x.size();
        expect(rms(y, from, to) > 1.0e-3, "precondition: Translate produced output");

        double strongest = 0.0;
        for (int k = 2; k <= 5; ++k)
        {
            const double hz = k * lowE;
            const double measured = amplitudeAt(y, hz, from, to);
            const double expected =
                peak * sourceGain(lowE) * statedWeight(k) * highPass2(hz, 120.0) * lowPass2(hz, 1500.0);
            logMessage("  H" + juce::String(k) + " " + juce::String(hz, 1) + " Hz: " + juce::String(toDb(measured), 2)
                       + " dBFS (expected " + juce::String(toDb(expected), 2) + ")");
            expectWithinAbsoluteError(toDb(measured), toDb(expected), 0.25, "harmonic " + juce::String(k));
            strongest = std::max(strongest, measured);
        }
        const double fundamental = amplitudeAt(y, lowE, from, to);
        const double sixth = amplitudeAt(y, 6.0 * lowE, from, to), seventh = amplitudeAt(y, 7.0 * lowE, from, to);
        logMessage("  fundamental " + juce::String(toDb(fundamental / strongest), 1) + " dB, H6 "
                   + juce::String(toDb(sixth / strongest), 1) + " dB, H7 " + juce::String(toDb(seventh / strongest), 1)
                   + " dB re the strongest harmonic");
        expectLessThan(toDb(fundamental / strongest), -60.0, "41 Hz in Translate's output (dB re strongest harmonic)");
        expectLessThan(toDb(std::max(sixth, seventh) / strongest), -45.0, "harmonics 6 and 7 (dB re strongest)");

        // No added latency: an impulse is answered at the first sample.
        Translate fresh;
        prepared(fresh, 1.0);
        auto imp = test_signals::impulse(64, 0, 0.5f);
        const auto r = run(fresh, imp);
        expect(r[0] != 0.0f, "the output responds at sample 0");
    }

    void levelIndependence()
    {
        beginTest("Level independence: over 24 dB of playing level the harmonics scale 1:1 (within 0.01 dB)");
        const double hard = 0.8, soft = hard * std::pow(10.0, -24.0 / 20.0);
        for (const double character : { 0.0, 0.5, 1.0 })
        {
            Translate a, b;
            prepared(a, 0.7, character);
            prepared(b, 0.7, character);
            const auto yHard = run(a, phrase(hard, 2.0));
            const auto ySoft = run(b, phrase(soft, 2.0));
            const double rHard = rms(yHard, 0, yHard.size()) / hard, rSoft = rms(ySoft, 0, ySoft.size()) / soft;
            expect(rHard > 1.0e-3, "precondition: output");
            logMessage("  Character " + juce::String(character, 1) + ": harmonics re input, soft vs hard "
                       + juce::String(toDb(rSoft) - toDb(rHard), 4) + " dB");
            expectWithinAbsoluteError(toDb(rSoft) - toDb(rHard), 0.0, 0.01, "soft vs hard (dB)");
        }
    }

    void amountZeroIsSilence()
    {
        beginTest("Amount 0 is exact silence (fresh, and after turning Amount down while playing)");
        Translate t;
        prepared(t, 0.0);
        const auto x = phrase(0.9, 2.0);
        auto y = run(t, x);
        int nonZero = 0;
        for (const float v : y)
            nonZero += v != 0.0f ? 1 : 0;
        expectEquals(nonZero, 0, "non-zero samples at Amount 0");

        Translate u;
        prepared(u, 1.0);
        auto first = run(u, phrase(0.9, 1.0));
        expect(rms(first, 0, first.size()) > 1.0e-3, "precondition: Amount 1 is audible");
        u.setAmount(0.0);
        auto ramp = run(u, phrase(0.9, 2.0));
        nonZero = 0;
        for (size_t i = (size_t) fs; i < ramp.size(); ++i)
            nonZero += ramp[i] != 0.0f ? 1 : 0;
        expectEquals(nonZero, 0, "non-zero samples 1 s after Amount went to 0");
    }

    void harmonicRange()
    {
        beginTest("Harmonic range moves the band-pass: corner changes match the analytic filter (+-0.3 dB)");
        auto harmonicDb = [this](double noteHz, int k, double lowHz, double highHz)
        {
            Translate t;
            prepared(t, 1.0, 0.5, lowHz, highHz);
            const auto y = run(t, test_signals::sine(fs, noteHz, (size_t) (2.0 * fs), 0.5f));
            const double a = amplitudeAt(y, k * noteHz, (size_t) fs, y.size());
            expect(a > 1.0e-5, "precondition: harmonic present");
            return toDb(a);
        };
        // High-pass corner: H2 of low E at range lows 60 and 240 Hz.
        const double hpShift = harmonicDb(lowE, 2, 240.0, 1500.0) - harmonicDb(lowE, 2, 60.0, 1500.0);
        const double hpExpected = toDb(highPass2(2.0 * lowE, 240.0)) - toDb(highPass2(2.0 * lowE, 60.0));
        logMessage("  range low 60 -> 240 Hz: H2 moves " + juce::String(hpShift, 2) + " dB (expected "
                   + juce::String(hpExpected, 2) + ")");
        expectWithinAbsoluteError(hpShift, hpExpected, 0.3, "high-pass corner");
        expectLessThan(hpShift, -10.0, "the range low corner really cuts H2");
        // Low-pass corner: H5 of A1 (110 Hz -> 550 Hz) at range highs 4000 and 600 Hz.
        const double lpShift = harmonicDb(110.0, 5, 120.0, 600.0) - harmonicDb(110.0, 5, 120.0, 4000.0);
        const double lpExpected = toDb(lowPass2(550.0, 600.0)) - toDb(lowPass2(550.0, 4000.0));
        logMessage("  range high 4000 -> 600 Hz: H5 of A moves " + juce::String(lpShift, 2) + " dB (expected "
                   + juce::String(lpExpected, 2) + ")");
        expectWithinAbsoluteError(lpShift, lpExpected, 0.3, "low-pass corner");
    }

    void aliasing()
    {
        beginTest("Aliasing at zero added latency: inharmonic content <= -100 dB re the harmonics, bright 196 Hz note");
        // f0 sits on an FFT bin (268 periods in 65536 samples) and 48000 / f0 isn't an integer, so anything folded at
        // Nyquist lands between the harmonics. A bright note (60 partials up to 11.8 kHz) at 0.9 peak, Amount 100 %.
        constexpr size_t n = 65536, period = 268;
        const double f0 = (double) period * fs / (double) n;
        for (const double character : { 0.5, 1.0 })
        {
            Translate t;
            prepared(t, 1.0, character, Translate::minRangeLowHz, Translate::maxRangeHighHz);
            const size_t settle = (size_t) (2.0 * fs);
            std::vector<double> note(settle + n);
            double maxAbs = 0.0;
            for (size_t i = 0; i < note.size(); ++i)
            {
                double v = 0.0;
                for (int h = 1; h <= 60; ++h)
                    v += std::sin(2.0 * pi * h * f0 * (double) i / fs + 0.3 * h) / h;
                note[i] = v;
                maxAbs = std::max(maxAbs, std::abs(v));
            }
            std::vector<float> x(note.size());
            for (size_t i = 0; i < x.size(); ++i)
                x[i] = (float) (0.9 * note[i] / maxAbs);
            const auto y = run(t, x);
            std::vector<std::complex<double>> spec(n);
            for (size_t i = 0; i < n; ++i)
                spec[i] = y[settle + i];
            fft(spec);
            double harmonic = 0.0, other = 0.0;
            for (size_t bin = 1; bin < n / 2; ++bin)
                (bin % period == 0 ? harmonic : other) += std::norm(spec[bin]);
            expect(harmonic > 0.0, "precondition: harmonics");
            const double ratioDb = 10.0 * std::log10(std::max(other, 1.0e-300) / harmonic);
            logMessage("  Character " + juce::String(character, 1) + ": inharmonic " + juce::String(ratioDb, 1)
                       + " dB re harmonic power");
            expectLessThan(ratioDb, -100.0, "inharmonic power (dB)");
        }
    }

    void smoothing()
    {
        beginTest("Smoothing: an Amount jump glides (20 ms, monotone, no step), range glides too");
        Translate t;
        prepared(t, 0.0);
        const auto x = test_signals::sine(fs, lowE, 4800, 0.5f);
        std::vector<float> y(1);
        t.setAmount(1.0);
        double previous = t.getAmountGain(), maxStep = 0.0;
        bool monotone = true;
        int at63 = -1;
        for (int i = 0; i < 4800; ++i)
        {
            t.process(x.data() + i, y.data(), 1);
            const double g = t.getAmountGain();
            monotone = monotone && g >= previous;
            maxStep = std::max(maxStep, g - previous);
            if (at63 < 0 && g >= 1.0 - std::exp(-1.0))
                at63 = i + 1;
            previous = g;
        }
        expect(monotone, "gain rises monotonically");
        expectLessThan(maxStep, 1.1 / (Translate::smoothingSeconds * fs), "largest per-sample gain step");
        expectWithinAbsoluteError((double) at63 / fs, Translate::smoothingSeconds, 0.001, "63 % time (s)");

        t.setRange(400.0, 600.0);
        t.process(x.data(), y.data(), 1);
        expect(t.getRangeLowHz() > Translate::defaultRangeLowHz && t.getRangeLowHz() < 130.0,
               "range low corner moves gradually, not in one step");
        std::vector<float> rest(48000);
        t.process(test_signals::sine(fs, lowE, 48000).data(), rest.data(), 48000);
        expectWithinAbsoluteError(t.getRangeLowHz(), 400.0, 1.0e-3, "range low settles");
        expectWithinAbsoluteError(t.getRangeHighHz(), 600.0, 1.0e-3, "range high settles");
    }

    void chunkInvariance()
    {
        beginTest("Chunk invariance: blocks of 1, 17, 64 and 4096 are bit-identical through setting changes");
        const auto x = phrase(0.7, 2.0);
        auto render = [&x](int chunk)
        {
            Translate t;
            prepared(t, 0.3);
            std::vector<float> y(x.size());
            const size_t changes[] = { 24000, 48000, 72000, x.size() };
            size_t pos = 0;
            for (int c = 0; c < 4; ++c)
            {
                for (; pos < changes[c]; pos += std::min<size_t>((size_t) chunk, changes[c] - pos))
                    t.process(x.data() + pos, y.data() + pos, (int) std::min<size_t>((size_t) chunk, changes[c] - pos));
                if (c == 0)
                    t.setAmount(0.9);
                else if (c == 1)
                    t.setCharacter(0.2);
                else if (c == 2)
                    t.setRange(200.0, 900.0);
            }
            return y;
        };
        const auto reference = render(4096);
        expect(rms(reference, 0, reference.size()) > 1.0e-3, "precondition: output");
        for (const int chunk : { 1, 17, 64 })
        {
            const auto y = render(chunk);
            int diffs = 0;
            for (size_t i = 0; i < y.size(); ++i)
                diffs += y[i] != reference[i] ? 1 : 0;
            expectEquals(diffs, 0, "samples differing at block size " + juce::String(chunk));
        }
    }

    void realtimeSafety()
    {
        beginTest("process() and every setter don't allocate (Translate and phone preview)");
        Translate t;
        prepared(t, 0.5);
        PhonePreview p;
        p.prepare(fs, 512);
        auto x = phrase(0.6, 1.0);
        std::vector<float> y(x.size());
        alloc_tracker::begin();
        for (size_t pos = 0; pos + 512 <= x.size(); pos += 512)
        {
            t.setAmount((double) (pos % 3) * 0.4);
            t.setCharacter((double) (pos % 5) * 0.25);
            t.setRange(100.0 + (double) (pos % 7) * 30.0, 1000.0 + (double) (pos % 4) * 500.0);
            t.process(x.data() + pos, y.data() + pos, 512);
            p.process(y.data() + pos, 512);
            (void) p.getAudibilityDb();
        }
        const int allocations = alloc_tracker::end();
        expectEquals(allocations, 0, "heap operations on the audio path");
    }

    void nonFinite()
    {
        beginTest("Non-finite input and settings: one zero sample, then exactly like a fresh block");
        const auto clean = phrase(0.6, 2.0);
        auto x = clean;
        const size_t bad[] = { 20000, 40000, 60000 };
        x[bad[0]] = std::numeric_limits<float>::quiet_NaN();
        x[bad[1]] = std::numeric_limits<float>::infinity();
        x[bad[2]] = -std::numeric_limits<float>::infinity();
        Translate t;
        prepared(t, 0.8);
        const auto y = run(t, x);
        int nonFiniteOut = 0;
        for (const float v : y)
            nonFiniteOut += std::isfinite(v) ? 0 : 1;
        expectEquals(nonFiniteOut, 0, "non-finite output samples");
        expect(y[bad[2]] == 0.0f, "the bad sample outputs zero");

        Translate fresh;
        prepared(fresh, 0.8);
        const std::vector<float> tail(clean.begin() + (std::ptrdiff_t) bad[2] + 1, clean.end());
        const auto yFresh = run(fresh, tail);
        int diffs = 0;
        for (size_t i = 0; i < tail.size(); ++i)
            diffs += y[bad[2] + 1 + i] != yFresh[i] ? 1 : 0;
        expectEquals(diffs, 0, "samples after recovery differing from a fresh block");
        expect(rms(yFresh, 0, yFresh.size()) > 1.0e-3, "precondition: output after recovery");

        Translate s;
        prepared(s, 0.5, 0.5, 150.0, 1200.0);
        s.setAmount(std::numeric_limits<double>::quiet_NaN());
        s.setCharacter(std::numeric_limits<double>::infinity());
        s.setRange(std::numeric_limits<double>::quiet_NaN(), 900.0);
        std::vector<float> settle((size_t) fs);
        s.process(settle.data(), settle.data(), (int) settle.size());
        expectWithinAbsoluteError(s.getAmountGain(), 0.25, 1.0e-12, "NaN Amount ignored");
        expectWithinAbsoluteError(s.getCharacter(), 0.5, 1.0e-12, "Inf Character ignored");
        expectWithinAbsoluteError(s.getRangeLowHz(), 150.0, 1.0e-6, "NaN range low ignored");
        expectWithinAbsoluteError(s.getRangeHighHz(), 900.0, 1.0e-3, "finite range high applied");

        PhonePreview p;
        p.prepare(fs, 512);
        auto px = x;
        runPreview(p, px);
        nonFiniteOut = 0;
        for (const float v : px)
            nonFiniteOut += std::isfinite(v) ? 0 : 1;
        expectEquals(nonFiniteOut, 0, "phone preview: non-finite output samples");
        expect(std::isfinite(p.getAudibilityDb()), "phone preview: estimate stays finite");
    }

    void denormals()
    {
        beginTest("Denormal tail: after loud input and 10 s of silence the state and output are exactly zero");
        Translate t;
        prepared(t, 1.0, 0.7);
        PhonePreview p;
        p.prepare(fs, 512);
        auto y = run(t, phrase(0.9, 1.0));
        runPreview(p, y);
        std::vector<float> silence((size_t) (10.0 * fs), 0.0f);
        auto ty = run(t, silence);
        auto py = silence;
        runPreview(p, py);
        int subnormals = 0;
        for (size_t i = 0; i < silence.size(); ++i)
            subnormals += (std::fpclassify(ty[i]) == FP_SUBNORMAL ? 1 : 0)
                          + (std::fpclassify(py[i]) == FP_SUBNORMAL ? 1 : 0);
        expectEquals(subnormals, 0, "subnormal output samples");
        expect(t.signalStateIsZero(), "Translate state flushed to exact zero");
        expect(ty.back() == 0.0f && py.back() == 0.0f, "outputs exactly zero");
        expectWithinAbsoluteError(p.getAudibilityDb(), PhonePreview::minAudibilityDb, 1.0e-9,
                                  "estimate reads 'nothing playing'");
    }

    void phonePreviewResponse()
    {
        beginTest("Phone preview response: steep low cut, resonance, top roll-off");
        auto gainDb = [](double hz)
        {
            PhonePreview p;
            p.prepare(fs, 512);
            auto x = test_signals::sine(fs, hz, (size_t) (2.0 * fs), 0.5f);
            const auto in = x;
            runPreview(p, x);
            return toDb(amplitudeAt(x, hz, (size_t) fs, x.size()) / amplitudeAt(in, hz, (size_t) fs, in.size()));
        };
        const double g41 = gainDb(lowE), g100 = gainDb(100.0), g350 = gainDb(350.0), g900 = gainDb(900.0),
                     g16k = gainDb(16000.0);
        logMessage("  41 Hz " + juce::String(g41, 1) + " dB, 100 Hz " + juce::String(g100, 1) + " dB, 350 Hz "
                   + juce::String(g350, 1) + " dB, 900 Hz " + juce::String(g900, 1) + " dB, 16 kHz "
                   + juce::String(g16k, 1) + " dB");
        expectWithinAbsoluteError(g41, toDb(highPass4(lowE, 350.0)), 0.5, "41 Hz: 4th-order high-pass at 350 Hz");
        expectLessThan(g100, -40.0, "100 Hz");
        expect(g900 > 3.0 && g900 < 6.0, "900 Hz resonance between +3 and +6 dB");
        expectLessThan(g16k, -8.0, "16 kHz top roll-off");
    }

    void audibleOnPhone()
    {
        beginTest("Audible on phone: a bare low E is inaudible (<= -70 dB); with Translate 50 % it rises >= 25 dB");
        const auto note = test_signals::sine(fs, lowE, (size_t) (3.0 * fs), 0.5f);
        auto estimate = [&note](double amount)
        {
            Translate t;
            prepared(t, amount);
            const auto h = run(t, note);
            std::vector<float> mix(note.size());
            for (size_t i = 0; i < mix.size(); ++i)
                mix[i] = note[i] + h[i];
            PhonePreview p;
            p.prepare(fs, 512);
            runPreview(p, mix);
            return p.getAudibilityDb();
        };
        const double bare = estimate(0.0), translated = estimate(0.5), full = estimate(1.0);
        logMessage("  low E alone " + juce::String(bare, 1) + " dB, Translate 50 % " + juce::String(translated, 1)
                   + " dB, 100 % " + juce::String(full, 1) + " dB (meter "
                   + juce::String(PhonePreview::toMeter(bare), 2)
                   + " / " + juce::String(PhonePreview::toMeter(translated), 2) + " / "
                   + juce::String(PhonePreview::toMeter(full), 2) + ")");
        expectLessThan(bare, -70.0, "bare low E through the preview (dB)");
        expectGreaterThan(translated - bare, 25.0, "rise with Translate at 50 % (dB)");
        expectGreaterThan(full, translated, "more Translate reads more audible");
        expectLessThan(PhonePreview::toMeter(bare), 0.01, "meter reads empty for the bare note");
        expectGreaterThan(PhonePreview::toMeter(translated), 0.1, "meter shows Translate");
    }

    void cpu()
    {
        beginTest("CPU per instance (budget checked in plain Release only)");
        Translate t;
        prepared(t, 0.6);
        PhonePreview p;
        p.prepare(fs, 512);
        const auto x = phrase(0.5, 10.0);
        std::vector<float> y(x.size());
        const auto t0 = std::chrono::steady_clock::now();
        for (size_t pos = 0; pos < x.size(); pos += 512)
            t.process(x.data() + pos, y.data() + pos, (int) std::min<size_t>(512, x.size() - pos));
        const auto t1 = std::chrono::steady_clock::now();
        for (size_t pos = 0; pos < y.size(); pos += 512)
            p.process(y.data() + pos, (int) std::min<size_t>(512, y.size() - pos));
        const auto t2 = std::chrono::steady_clock::now();
        const double translatePercent = 100.0 * std::chrono::duration<double>(t1 - t0).count() / 10.0;
        const double previewPercent = 100.0 * std::chrono::duration<double>(t2 - t1).count() / 10.0;
        logMessage("  Translate CPU: " + juce::String(translatePercent, 3) + " % of one core at 48 kHz; phone preview "
                   + juce::String(previewPercent, 3) + " %");
        expect(std::isfinite(y.back()), "precondition: processed");
#if defined(NDEBUG) && !defined(__SANITIZE_ADDRESS__) && !UMBRIEL_SANITIZED_BUILD
        expectLessThan(translatePercent, 0.5, "Translate % of one core");
        expectLessThan(previewPercent, 0.3, "phone preview % of one core");
#else
        logMessage("  (Debug or sanitizer build: the CPU budget is checked in plain Release only)");
#endif
    }
};

static TranslateTests translateTests;
