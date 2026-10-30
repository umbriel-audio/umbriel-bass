// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <algorithm>
#include <array>
#include <cmath>

#include "DspCore.h"

// Translate (15 §4.9): psychoacoustic bass harmonics, so a bass reads on phones and laptop speakers that can't
// reproduce its fundamental (the ear infers the missing fundamental from harmonics 2-5). A pure DSP block, mono, zero
// added latency (no delay lines, no lookahead, no oversampling). The engine (N33W) feeds it the clean band after Low
// Glue (the Translate tap) and adds its output, which is harmonics only, after the sum and the Bass EQ.
//
// Per sample: source band (2nd-order Butterworth high-pass at 25 Hz, 4th-order Butterworth low-pass at 150 Hz) ->
// a 90-degree allpass pair (two chains of four TPT first-order allpasses, 0.26 degree max error, 18 Hz - 1.5 kHz)
// gives the analytic signal z = |z| e^(j theta) with no delay -> harmonics h = |z| * sum_k w_k cos(k theta), k = 2..5,
// computed as Re(u^k) of the unit phasor u = z / |z| -> harmonic-range band-pass (2nd-order Butterworth high-pass and
// low-pass) -> Amount gain.
//
// Why this generator: |z| cos(k theta) is homogeneous of degree one, so the harmonics scale exactly with the playing
// level (Amount means the same on soft and hard notes) without an envelope follower and its attack/release errors. A
// steady note gives exactly harmonics 2-5 at the stated weights and no fundamental (a waveshaper or Chebyshev
// polynomial on an envelope-normalised signal leaks fundamental from its odd terms whenever the follower's estimate is
// off, which is all the time on a decaying note). Aliasing: the generator only sees the source band, and for a note
// in it the output is band-limited to 5x the note's frequency, far below Nyquist; content high enough to fold
// (above fs / 10) reaches it at least 120 dB down through the 4th-order source low-pass. The only singularity is at
// z = 0, where the output is |z| times something bounded, so it vanishes there. The cost of the method is the 0.26
// degree quadrature error: it leaks each harmonic into its neighbours two up and two down at about -50 dB (the
// fundamental from the 3rd harmonic, DC from the 2nd), and the harmonic-range high-pass takes those further down.
//
// Levels: at Character 0.5 the weights fall 3 dB per harmonic (2nd 0 dB, 3rd -3, 4th -6, 5th -9). Character moves the
// balance: 0 = even harmonics only (octave-up, warm), 1 = odd only (hollow, reedy). The weights are normalised so the
// harmonics' total power equals the source note's power at Amount 100 %, at any Character. Amount uses a square law
// (gain = Amount^2: 50 % = -12 dB, 71 % = -6 dB), the taper of an audio pot, so the low half of the knob is fine
// control where Translate stays subtle on full-range systems. Amount 0 gives exact silence.
//
// Smoothing: Amount (gain), Character (weights) and the harmonic range (log2 corners) glide per sample with 20 ms time
// constants, so output is bit-identical however the host chunks its blocks. Setters only change targets. A non-finite
// input sample resets the signal state and outputs 0 for that sample; the block then runs exactly like a fresh one.
//
// Threading: prepare() doesn't allocate (all state is fixed-size) but resets; call it while nothing is processing.
// Everything else is real-time safe and belongs to the audio thread.
namespace umbriel::dsp::translate
{
class Translate
{
public:
    static constexpr double sourceHighPassHz = 25.0, sourceLowPassHz = 150.0;
    static constexpr double minRangeLowHz = 60.0, maxRangeLowHz = 400.0, defaultRangeLowHz = 120.0;
    static constexpr double minRangeHighHz = 600.0, maxRangeHighHz = 4000.0, defaultRangeHighHz = 1500.0;
    static constexpr double defaultCharacter = 0.5;
    static constexpr double smoothingSeconds = 0.02;
    static constexpr int firstHarmonic = 2, lastHarmonic = 5;
    static constexpr int numHarmonics = lastHarmonic - firstHarmonic + 1;

    // Pole frequencies (Hz) of the 90-degree pair, optimised (minimax phase error, chain b mirrors chain a
    // about the band's geometric centre) for 18 Hz - 1.5 kHz: chain a leads chain b by 90 degrees +- 0.26 degree there.
    static constexpr std::array<double, 4> polesA { 23.723010, 113.748805, 501.420926, 4041.627293 };
    static constexpr std::array<double, 4> polesB { 6.680477, 53.846975, 237.365130, 1138.135513 };

    // Relative weights (linear) of harmonics 2..5 for a Character value, normalised to unit total power: a steady
    // source note of peak A gives harmonic k at peak A * w_k at Amount 100 % (before the harmonic-range band-pass).
    static std::array<double, numHarmonics> harmonicWeights(double character) noexcept
    {
        const double c = std::clamp(character, 0.0, 1.0);
        const double even = std::min(1.0, 2.0 * (1.0 - c)), odd = std::min(1.0, 2.0 * c);
        std::array<double, numHarmonics> w {};
        double power = 0.0;
        for (int i = 0; i < numHarmonics; ++i)
        {
            const int k = firstHarmonic + i;
            w[(size_t) i] = std::pow(10.0, -3.0 * i / 20.0) * (k % 2 == 0 ? even : odd);
            power += w[(size_t) i] * w[(size_t) i];
        }
        const double norm = power > 0.0 ? 1.0 / std::sqrt(power) : 0.0;
        for (auto& v : w)
            v *= norm;
        return w;
    }

    static double amountToGain(double amount) noexcept
    {
        const double a = std::clamp(amount, 0.0, 1.0);
        return a * a;
    }

    void prepare(double sampleRateToUse, int /*maxBlockSize*/)
    {
        sampleRate = sampleRateToUse;
        gain.prepare(sampleRate, smoothingSeconds, 1.0e-7);
        character.prepare(sampleRate, smoothingSeconds, 1.0e-6);
        logLow.prepare(sampleRate, smoothingSeconds, 1.0e-6);
        logHigh.prepare(sampleRate, smoothingSeconds, 1.0e-6);

        sourceHp = SvfCoeffs::make(sourceHighPassHz, 1.0 / std::sqrt(2.0), sampleRate);
        const double gLp = prewarp(sourceLowPassHz, sampleRate);
        sourceLp1 = SvfCoeffs::fromG(gLp, 2.0 * std::sin(pi / 8.0));
        sourceLp2 = SvfCoeffs::fromG(gLp, 2.0 * std::sin(3.0 * pi / 8.0));
        for (size_t i = 0; i < polesA.size(); ++i)
        {
            const double ga = prewarp(polesA[i], sampleRate), gb = prewarp(polesB[i], sampleRate);
            allpassGainA[i] = ga / (1.0 + ga);
            allpassGainB[i] = gb / (1.0 + gb);
        }
        updateWeights(character.getCurrent());
        updateBand(logLow.getCurrent(), logHigh.getCurrent());
        reset();
    }

    // Amount 0-1 (the UI's 0-100 %).
    void setAmount(double amount) noexcept
    {
        if (std::isfinite(amount))
            gain.setTarget(amountToGain(amount));
    }

    // 0 = even harmonics only, 0.5 = balanced, 1 = odd only.
    void setCharacter(double value) noexcept
    {
        if (std::isfinite(value))
            character.setTarget(std::clamp(value, 0.0, 1.0));
    }

    // Harmonic range: the band-pass the harmonics are shaped by (high-pass corner, low-pass corner), each clamped to
    // its range. A non-finite corner is ignored on its own.
    void setRange(double lowHz, double highHz) noexcept
    {
        if (std::isfinite(lowHz))
            logLow.setTarget(std::log2(std::clamp(lowHz, minRangeLowHz, maxRangeLowHz)));
        if (std::isfinite(highHz))
            logHigh.setTarget(std::log2(std::clamp(highHz, minRangeHighHz, maxRangeHighHz)));
    }

    double getAmountGain() const noexcept { return gain.getCurrent(); }
    double getCharacter() const noexcept { return character.getCurrent(); }
    double getRangeLowHz() const noexcept { return std::exp2(logLow.getCurrent()); }
    double getRangeHighHz() const noexcept { return std::exp2(logHigh.getCurrent()); }

    void reset() noexcept
    {
        hp.reset();
        lp1.reset();
        lp2.reset();
        for (auto& s : chainA)
            s.reset();
        for (auto& s : chainB)
            s.reset();
        bandHp.reset();
        bandLp.reset();
    }

    // Test hook: true when every filter state is exactly zero.
    bool signalStateIsZero() const noexcept
    {
        // Run one zero sample through copies: a zero state gives exactly zero outputs.
        auto check = *this;
        double sum = std::abs(check.hp.tick(sourceHp, 0.0).high) + std::abs(check.lp1.tick(sourceLp1, 0.0).low)
                     + std::abs(check.lp2.tick(sourceLp2, 0.0).low)
                     + std::abs(check.bandHp.tick(bandHpCoeffs, 0.0).high)
                     + std::abs(check.bandLp.tick(bandLpCoeffs, 0.0).low);
        for (size_t i = 0; i < chainA.size(); ++i)
        {
            sum += std::abs(check.chainA[i].tick(allpassGainA[i], 0.0).low);
            sum += std::abs(check.chainB[i].tick(allpassGainB[i], 0.0).low);
        }
        return sum == 0.0;
    }

    // Harmonics of in[] into out[] (out may equal in). Any block size.
    void process(const float* in, float* out, int numSamples) noexcept
    {
        for (int i = 0; i < numSamples; ++i)
        {
            const double x = in[i];
            if (!std::isfinite(x))
            {
                reset();
                out[i] = 0.0f;
                continue;
            }
            if (character.isSmoothing())
                updateWeights(character.next());
            if (logLow.isSmoothing() || logHigh.isSmoothing())
                updateBand(logLow.next(), logHigh.next());

            double s = hp.tick(sourceHp, x).high;
            s = lp1.tick(sourceLp1, s).low;
            s = lp2.tick(sourceLp2, s).low;

            double a = s, b = s;
            for (size_t k = 0; k < chainA.size(); ++k)
            {
                const auto oa = chainA[k].tick(allpassGainA[k], a);
                a = oa.low - oa.high;
                const auto ob = chainB[k].tick(allpassGainB[k], b);
                b = ob.low - ob.high;
            }

            double h = 0.0;
            const double mag2 = a * a + b * b;
            if (mag2 > 1.0e-24) // below -240 dB the phase is meaningless; the harmonics are zero there anyway
            {
                const double mag = std::sqrt(mag2);
                const double ur = a / mag, ui = b / mag;
                const double u2r = ur * ur - ui * ui, u2i = 2.0 * ur * ui;
                const double u3r = u2r * ur - u2i * ui;
                const double u4r = u2r * u2r - u2i * u2i, u4i = 2.0 * u2r * u2i;
                const double u5r = u4r * ur - u4i * ui;
                h = mag * (weights[0] * u2r + weights[1] * u3r + weights[2] * u4r + weights[3] * u5r);
            }

            double y = bandHp.tick(bandHpCoeffs, h).high;
            y = bandLp.tick(bandLpCoeffs, y).low;
            out[i] = (float) (gain.next() * y);
        }
    }

    int latencySamples() const noexcept { return 0; }

private:
    void updateWeights(double c) noexcept { weights = harmonicWeights(c); }

    void updateBand(double log2Low, double log2High) noexcept
    {
        if (sampleRate <= 0.0)
            return;
        bandHpCoeffs = SvfCoeffs::make(std::exp2(log2Low), 1.0 / std::sqrt(2.0), sampleRate);
        bandLpCoeffs = SvfCoeffs::make(std::exp2(log2High), 1.0 / std::sqrt(2.0), sampleRate);
    }

    double sampleRate = 0.0;
    Smoother gain { 0.0 }, character { defaultCharacter };
    Smoother logLow { std::log2(defaultRangeLowHz) }, logHigh { std::log2(defaultRangeHighHz) };
    std::array<double, numHarmonics> weights = harmonicWeights(defaultCharacter);
    std::array<double, 4> allpassGainA {}, allpassGainB {};
    SvfCoeffs sourceHp, sourceLp1, sourceLp2, bandHpCoeffs, bandLpCoeffs;
    SvfState hp, lp1, lp2, bandHp, bandLp;
    std::array<OnePoleState, 4> chainA, chainB;
};
} // namespace umbriel::dsp::translate
