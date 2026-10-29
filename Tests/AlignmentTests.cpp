// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

// Alignment utility (Source/analysis/Alignment): synthetic amp paths with known phase must be recovered, identity must
// need no correction and sum flat, unreliable paths must say Check with a reason, failures must fall back, the fit must
// be deterministic, and probe + grid must fit the 1.5 s budget with the A2 example model.

#include <algorithm>
#include <cmath>
#include <complex>
#include <functional>
#include <limits>
#include <memory>
#include <random>
#include <stdexcept>
#include <vector>

#include <juce_core/juce_core.h>

#include "NamModel.h"
#include "analysis/Alignment.h"
#include "dsp/Alignment.h"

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
namespace udsp = umbriel::dsp;
using namespace umbriel::analysis;
using cplx = std::complex<double>;
constexpr double fs = 48000.0;
constexpr double pi = udsp::pi;

// Known-phase amp path: an optional fractional delay, polarity and allpass, built from the same dsp blocks the engine
// uses, plus its exact (analog-prototype) response for checking the recovered alignment.
struct KnownPath
{
    double delayMs = 0.0;
    bool invert = false;
    AllpassType allpass = AllpassType::none;
    double allpassHz = 0.0, allpassQ = 0.7071;
    double drive = 0.0; // > 0: y = tanh(drive x) / drive after the linear part (a mild static nonlinearity)
    double lowpassHz = 0.0; // > 0: a one-pole low-pass (a cab-like top rolloff; not in response(), for delay-only checks)

    AmpPath make() const
    {
        auto delay = std::make_shared<udsp::FractionalDelay>();
        auto ap1 = std::make_shared<udsp::Allpass1>();
        auto ap2 = std::make_shared<udsp::Allpass2>();
        delay->prepare(fs, 512);
        delay->setDelayMsImmediate(delayMs);
        ap1->prepare(fs, 512);
        ap1->setCornerHz(allpassHz > 0.0 ? allpassHz : 100.0);
        ap1->snapToTarget();
        ap2->prepare(fs, 512);
        ap2->setCornerHz(allpassHz > 0.0 ? allpassHz : 100.0);
        ap2->setQ(allpassQ);
        ap2->snapToTarget();
        const KnownPath p = *this;
        auto lowpass = std::make_shared<double>(0.0);
        const double a = p.lowpassHz > 0.0 ? 1.0 - std::exp(-2.0 * pi * p.lowpassHz / fs) : 1.0;
        return [p, delay, ap1, ap2, lowpass, a](const float* in, float* out, int n)
        {
            std::copy(in, in + n, out);
            if (p.delayMs > 0.0)
                delay->process(out, n);
            if (p.allpass == AllpassType::firstOrder)
                ap1->process(out, n);
            if (p.allpass == AllpassType::secondOrder)
                ap2->process(out, n);
            for (int i = 0; i < n; ++i)
            {
                *lowpass += a * ((double) out[i] - *lowpass);
                float v = (float) (p.invert ? -*lowpass : *lowpass);
                if (p.drive > 0.0)
                    v = (float) (std::tanh(p.drive * v) / p.drive);
                out[i] = v;
            }
        };
    }

    cplx response(double hz) const
    {
        cplx h = std::polar(1.0, -2.0 * pi * hz * delayMs * 0.001) * (invert ? -1.0 : 1.0);
        if (allpass != AllpassType::none)
        {
            const cplx s(0.0, std::tan(pi * hz / fs) / std::tan(pi * allpassHz / fs));
            h *= allpass == AllpassType::firstOrder ? (1.0 - s) / (1.0 + s)
                                                    : (s * s - s / allpassQ + 1.0) / (s * s + s / allpassQ + 1.0);
        }
        return h;
    }
};

double wrap(double radians)
{
    return std::remainder(radians, 2.0 * pi);
}

// Residual misalignment at the band centre, in ms: the phase between the corrected clean and the corrected *true*
// amp band (the LR low and high bands are in phase at Split, so a perfect fit leaves 0).
double residualMs(const Fit& fit, const KnownPath& path)
{
    const double f = fit.splitHz;
    const bool split = fit.mode == FitMode::split;
    const cplx clean = (split ? lowBandResponse(f, fit.splitHz, fit.slope, fit.overlapOct, fs) : cplx(1.0))
                       * cleanCorrectionResponse(fit.correction, f, fs);
    const cplx amp = (split ? highBandResponse(f, fit.splitHz, fit.slope, fit.overlapOct, fs) : cplx(1.0))
                     * path.response(f) * ampCorrectionResponse(fit.correction, f, fs);
    return wrap(std::arg(clean) - std::arg(amp)) / (2.0 * pi * f) * 1000.0;
}

juce::String describe(const Fit& fit)
{
    const auto& c = fit.correction;
    juce::String s;
    s << (fit.mode == FitMode::blend ? "Blend" : (fit.slope == Slope::lr4 ? "LR4 " : "LR2 ") + juce::String(fit.splitHz, 1))
      << ": " << toString(fit.status) << ", notch " << juce::String(fit.notchDb, 3) << " dB, pol "
      << (c.invertAmp ? "inv" : "norm") << ", delay " << juce::String(c.cleanDelayMs, 4) << " ms";
    if (c.allpass != AllpassType::none)
        s << ", AP" << (c.allpass == AllpassType::firstOrder ? "1" : "2") << (c.allpassOnAmp ? " amp " : " clean ")
          << juce::String(c.allpassHz, 1) << " Hz Q " << juce::String(c.allpassQ, 3);
    s << ", quiet " << juce::String(fit.quietNotchDb, 2) << " (" << juce::String(fit.reason) << ")";
    return s;
}

// Default probe settings but a generous timeout: Debug builds fit ~10x slower than Release, and only the timeout
// test should ever time out.
ProbeSettings patient()
{
    ProbeSettings p;
    p.timeoutSeconds = 600.0;
    return p;
}

std::vector<const Fit*> allFits(const Result& r)
{
    std::vector<const Fit*> fits;
    for (const auto& f : r.splitFits)
        fits.push_back(&f);
    fits.push_back(&r.blendFit);
    return fits;
}

// A 1st-order allpass whose corner follows the input envelope: baseHz at the calibrated level (-12 dBFS), and
// (reference / envelope)^power times that below it. Steady at any one level, so only level-aware probing sees it.
AmpPath levelDependentPath(double baseHz, double power)
{
    auto ap = std::make_shared<udsp::Allpass1>();
    ap->prepare(fs, 512);
    auto envelope = std::make_shared<double>(0.0);
    const double reference = std::pow(10.0, -12.0 / 20.0);
    return [ap, envelope, reference, baseHz, power](const float* in, float* out, int n)
    {
        const double release = std::exp(-1.0 / (0.2 * fs)), attack = std::exp(-1.0 / (0.001 * fs));
        for (int i = 0; i < n; ++i)
        {
            const double level = std::abs((double) in[i]);
            double& e = *envelope;
            e = level > e ? level + attack * (e - level) : level + release * (e - level);
            ap->setCornerHz(std::clamp(baseHz * std::pow(reference / std::max(e, 1.0e-4), power), 50.0, 5000.0));
            out[i] = in[i];
            ap->process(out + i, 1);
        }
    };
}

// A gain that follows the input envelope from +1 at -13 dBFS and above to -1 at -19 dBFS and below (raised cosine in
// dB between): in phase at the playing level (-12 dBFS), inverted 12 dB softer.
AmpPath polarityFlipPath()
{
    auto envelope = std::make_shared<double>(0.0);
    return [envelope](const float* in, float* out, int n)
    {
        const double release = std::exp(-1.0 / (0.2 * fs)), attack = std::exp(-1.0 / (0.001 * fs));
        for (int i = 0; i < n; ++i)
        {
            const double level = std::abs((double) in[i]);
            double& e = *envelope;
            e = level > e ? level + attack * (e - level) : level + release * (e - level);
            const double t = std::clamp((20.0 * std::log10(std::max(e, 1.0e-6)) + 19.0) / 6.0, 0.0, 1.0);
            out[i] = (float) (-std::cos(pi * t) * in[i]);
        }
    };
}

// The notch as the rig plays it: a real dsp::LinkwitzRileyCrossover at the fit's Split, slope and Overlap; the low
// band through the fitted clean delay/allpass, the high band through a fresh amp path and the fitted polarity/allpass,
// both measured with one sweep at levelDbfs (default: the calibrated level), and the cancellation loss taken over
// Split +-1 octave as the fit does.
double inUseNotchDb(const std::function<AmpPath()>& makePath, const Fit& fit, double& notchHz,
                    double levelDbfs = -12.0)
{
    const auto& c = fit.correction;
    const auto branch = [&](bool amp) -> AmpPath
    {
        auto crossover = std::make_shared<udsp::LinkwitzRileyCrossover>();
        crossover->prepare(fs, 512);
        crossover->setSlope(fit.slope);
        crossover->setSplitHzImmediate(fit.splitHz);
        crossover->setOverlapOctImmediate(fit.overlapOct);
        auto delay = std::make_shared<udsp::FractionalDelay>();
        delay->prepare(fs, 512);
        delay->setDelayMsImmediate(c.cleanDelayMs);
        auto polarity = std::make_shared<udsp::Polarity>();
        polarity->prepare(fs, 512);
        polarity->setInvertedImmediate(c.invertAmp);
        auto ap1 = std::make_shared<udsp::Allpass1>();
        auto ap2 = std::make_shared<udsp::Allpass2>();
        ap1->prepare(fs, 512);
        ap2->prepare(fs, 512);
        if (c.allpass != AllpassType::none)
        {
            ap1->setCornerHz(c.allpassHz);
            ap1->snapToTarget();
            ap2->setCornerHz(c.allpassHz);
            ap2->setQ(c.allpassQ);
            ap2->snapToTarget();
        }
        const bool allpassHere = c.allpass != AllpassType::none && c.allpassOnAmp == amp;
        auto path = amp ? makePath() : AmpPath {};
        auto low = std::make_shared<std::vector<float>>(512), high = std::make_shared<std::vector<float>>(512);
        const auto type = c.allpass;
        return [=](const float* in, float* out, int n)
        {
            crossover->process(in, low->data(), high->data(), n);
            if (amp)
            {
                path(high->data(), out, n);
                polarity->process(out, n);
            }
            else
            {
                std::copy_n(low->data(), n, out);
                delay->process(out, n);
            }
            if (allpassHere && type == AllpassType::firstOrder)
                ap1->process(out, n);
            if (allpassHere && type == AllpassType::secondOrder)
                ap2->process(out, n);
        };
    };
    ProbeSettings single = patient();
    single.ladderStepDb = 0.0;
    single.quietOffsetDb = 0.0;
    single.levelDbfs = levelDbfs;
    const auto clean = measure(branch(false), single), amp = measure(branch(true), single);
    if (!clean.valid || !amp.valid)
        return std::numeric_limits<double>::quiet_NaN();
    double maxSum = 0.0, worst = 0.0;
    for (size_t i = 0; i < clean.hz.size(); ++i)
        maxSum = std::max(maxSum, std::abs(clean.response[i]) + std::abs(amp.response[i]));
    for (size_t i = 0; i < clean.hz.size(); ++i)
    {
        const double f = clean.hz[i];
        const double sum = std::abs(clean.response[i]) + std::abs(amp.response[i]);
        if (f < 0.5 * fit.splitHz || f > 2.0 * fit.splitHz || sum <= 1.0e-6 * maxSum)
            continue;
        const double loss = 20.0 * std::log10(sum / std::max(std::abs(clean.response[i] + amp.response[i]), 1.0e-15));
        if (loss > worst)
        {
            worst = loss;
            notchHz = f;
        }
    }
    return worst;
}

Status statusFor(double notchDb)
{
    const FitSettings defaults;
    return notchDb < defaults.lockedDb ? Status::locked : (notchDb <= defaults.okDb ? Status::ok : Status::check);
}

class AlignmentTests : public juce::UnitTest
{
public:
    AlignmentTests() : juce::UnitTest("Alignment utility", "Alignment") {}

    void runTest() override
    {
        beginTest("Grid shape: 10 Splits x 2 slopes plus Blend, with the 150 Hz default exactly on it");
        {
            const auto grid = splitGrid();
            expectEquals((int) grid.size(), 10);
            expectWithinAbsoluteError(grid.front(), 50.0, 1.0e-9);
            expectWithinAbsoluteError(grid.back(), 1000.0, 1.0e-9);
            expect(std::count(grid.begin(), grid.end(), udsp::LinkwitzRileyCrossover::defaultSplitHz) == 1,
                   "150 Hz isn't exactly a grid point");
            expect(std::is_sorted(grid.begin(), grid.end()) && std::adjacent_find(grid.begin(), grid.end()) == grid.end());
            for (size_t i = 1; i < grid.size(); ++i)
                expect(std::log2(grid[i] / grid[i - 1]) < 0.6, "grid gap above " + juce::String(grid[i - 1]));
            const auto r = align(KnownPath {}.make(), patient(), {});
            expectEquals((int) r.splitFits.size(), 20);
            expect(r.blendFit.mode == FitMode::blend);
        }

        beginTest("Known-phase paths are recovered within 0.05 ms with a notch < 1 dB");
        {
            KnownPath delay03, delay11, flip, ap1, ap2, delayAp, nonlinear;
            delay03.delayMs = 0.3;
            delay11.delayMs = 1.1;
            flip.invert = true;
            ap1.allpass = AllpassType::firstOrder;
            ap1.allpassHz = 120.0;
            ap2.allpass = AllpassType::secondOrder;
            ap2.allpassHz = 300.0;
            ap2.allpassQ = 0.7;
            delayAp.delayMs = 0.5;
            delayAp.allpass = AllpassType::firstOrder;
            delayAp.allpassHz = 200.0;
            nonlinear.delayMs = 0.6;
            nonlinear.drive = 3.0;

            struct Case
            {
                const char* name;
                KnownPath path;
                bool pureDelay;
            };
            for (const auto& c : { Case { "delay 0.3 ms", delay03, true }, Case { "delay 1.1 ms", delay11, true },
                                   Case { "polarity flip", flip, true }, Case { "1st-order allpass 120 Hz", ap1, false },
                                   Case { "2nd-order allpass 300 Hz Q 0.7", ap2, false },
                                   Case { "delay 0.5 ms + allpass 200 Hz", delayAp, false },
                                   Case { "tanh nonlinearity + delay 0.6 ms", nonlinear, true } })
                checkRecovery(c.name, c.path, c.pureDelay);
        }

        beginTest("Identity path: no correction, sum flat +-0.2 dB 20 Hz - 20 kHz");
        for (const double rate : { 44100.0, 48000.0, 88200.0, 96000.0 })
        {
            ProbeSettings probe = patient();
            probe.sampleRate = rate;
            const auto r = align([](const float* in, float* out, int n) { std::copy(in, in + n, out); }, probe, {});
            expect(r.measurement.valid, r.measurement.failure);
            for (const Fit* fit : allFits(r))
            {
                const auto& c = fit->correction;
                expect(fit->status == Status::locked, describe(*fit));
                expect(!c.invertAmp && c.allpass == AllpassType::none && c.cleanDelayMs == 0.0,
                       juce::String(rate) + " Hz, " + describe(*fit));
                expect(fit->notchDb < 0.01, describe(*fit));
                expectEquals((int) fit->sumDb.size(), (int) r.curveHz.size());
                // Split bands sum to unity; Blend adds two unity paths (+6.02 dB).
                const double expected = fit->mode == FitMode::blend ? 20.0 * std::log10(2.0) : 0.0;
                double worst = 0.0;
                for (const double db : fit->sumDb)
                    worst = std::max(worst, std::abs(db - expected));
                expect(worst <= 0.2, juce::String(rate) + " Hz: sum deviates " + juce::String(worst, 3) + " dB, "
                                         + describe(*fit));
            }
            expect(r.curveHz.front() >= 19.99 && r.curveHz.back() >= 0.94 * std::min(20000.0, 0.45 * rate));
        }

        beginTest("Level-dependent paths: Check with a level reason where playing 12 dB softer opens a notch");
        {
            // (a) Polarity that flips 12 dB below the playing level. Behind the high-pass part of the band already
            // plays that softly at the playing level, and the fit absorbs that part (an amp allpass mimics the flip),
            // so 12 dB softer leaves a ~3 dB notch at the upper Splits and more at the lower ones: most Splits must say
            // Check, and every Check must cite level.
            {
                const auto r = align(polarityFlipPath(), patient(), {});
                expect(r.measurement.valid, r.measurement.failure);
                int flagged = 0;
                for (const auto& fit : r.splitFits)
                {
                    logMessage("  polarity flip " + describe(fit));
                    if (fit.status == Status::check)
                    {
                        expect(juce::String(fit.reason).contains("level"), describe(fit));
                        ++flagged;
                    }
                }
                expect(flagged >= 14, "only " + juce::String(flagged) + " fits flagged");
            }
            // (b) The envelope-following allpass (100 Hz at the playing level, 16x higher 12 dB softer). Played behind
            // the high-pass it shifts far less than a full-band sweep suggests (0.3-4 dB of notch 12 dB softer, not
            // the 4-6.5 dB the full-band probe claimed), so the level check must agree with the real crossover at
            // -24 dBFS: level cited when that is clearly beyond levelShiftDb, never when clearly within. The sweep
            // through the real crossover reads this time-varying corner up to ~1 dB deeper than a steady note would
            // (the level-independent control below agrees to 0.01 dB), hence the asymmetric margins.
            {
                const auto make = [] { return levelDependentPath(100.0, 2.0); };
                const auto r = align(make(), patient(), {});
                expect(r.measurement.valid, r.measurement.failure);
                const FitSettings defaults;
                int clearlyFlagged = 0;
                for (const auto& fit : r.splitFits)
                {
                    double hz = 0.0;
                    const double quietInUse = inUseNotchDb(make, fit, hz, -24.0);
                    const auto label = describe(fit) + "; in use 12 dB softer " + juce::String(quietInUse, 2) + " dB";
                    logMessage("  level-dependent " + label);
                    expect(fit.predicted && std::isfinite(quietInUse), "precondition: " + label);
                    expect(fit.quietNotchDb > quietInUse - 1.2 && fit.quietNotchDb < quietInUse + 0.5, label);
                    const bool citesLevel = juce::String(fit.reason).contains("level");
                    if (quietInUse > defaults.levelShiftDb + 1.0 && quietInUse > fit.notchDb + 2.0)
                    {
                        expect(citesLevel && fit.status == Status::check, label);
                        ++clearlyFlagged;
                    }
                    if (quietInUse < defaults.levelShiftDb - 0.5)
                        expect(!citesLevel, label);
                }
                expect(clearlyFlagged >= 2, "precondition: only " + juce::String(clearlyFlagged)
                                                + " fits clearly beyond the level threshold");
            }
        }

        beginTest("Level-dependent paths: predicted notch within 0.5 dB of the in-use notch through the real crossover");
        {
            // Behind the high-pass, the band below Split drives the capture 6-25 dB softer than a full-band sweep. A fit
            // that ignores this predicts the wrong notch (it predicted 0.00 dB for in-use notches of 1.2-1.9 dB). The
            // linear allpass is the control: level-independent, so prediction and harness must agree to 0.05 dB.
            struct Path
            {
                const char* name;
                double baseHz, power;
            };
            struct Point
            {
                double splitHz;
                Slope slope;
                double overlapOct;
            };
            int compared = 0;
            double worstError = 0.0, worstInUse = 0.0;
            for (const auto& p : { Path { "linear allpass 100 Hz (control)", 100.0, 0.0 },
                                   Path { "corner 100 Hz x level^-2", 100.0, 2.0 },
                                   Path { "corner 150 Hz x level^-1", 150.0, 1.0 } })
            {
                const auto make = [p] { return levelDependentPath(p.baseHz, p.power); };
                const auto m = measure(make(), patient());
                expect(m.valid, m.failure);
                for (const auto& point : { Point { 97.3, Slope::lr4, 0.0 }, Point { 97.3, Slope::lr2, 0.0 },
                                           Point { 69.7, Slope::lr4, 0.0 }, Point { 150.0, Slope::lr4, 0.0 },
                                           Point { 150.0, Slope::lr2, 0.0 }, Point { 300.0, Slope::lr4, 0.0 },
                                           Point { 150.0, Slope::lr4, -0.3 } })
                {
                    FitSettings settings;
                    settings.overlapOct = point.overlapOct;
                    const auto fit = fitSplit(m, point.splitHz, point.slope, settings);
                    double hz = 0.0;
                    const double inUse = inUseNotchDb(make, fit, hz);
                    const auto label = juce::String(p.name) + ", overlap " + juce::String(point.overlapOct, 1) + ", "
                                       + describe(fit) + "; in use " + juce::String(inUse, 2) + " dB at "
                                       + juce::String(hz, 0) + " Hz";
                    logMessage("  " + label);
                    expect(fit.predicted && std::isfinite(inUse), "precondition: " + label);
                    expectWithinAbsoluteError(fit.notchDb, inUse, p.power == 0.0 ? 0.05 : 0.5, label);
                    // The status is the in-use notch's, unless the level check demoted it to Check: that looks at
                    // softer playing, which the calibrated in-use notch can't show.
                    const bool demoted = fit.status == Status::check && juce::String(fit.reason).contains("level");
                    expect(fit.status == statusFor(inUse) || demoted, "status: " + label);
                    if (p.power != 0.0)
                    {
                        worstError = std::max(worstError, std::abs(fit.notchDb - inUse));
                        worstInUse = std::max(worstInUse, inUse);
                    }
                    ++compared;
                }
            }
            expectEquals(compared, 21);
            logMessage("  level-dependent: worst |predicted - in use| " + juce::String(worstError, 3)
                       + " dB; deepest in-use notch " + juce::String(worstInUse, 2) + " dB");
        }

        beginTest("Identity and polarity/delay-only paths never get an allpass, at any Split or slope");
        {
            // At Overlap 0 (the default; the crossover sums to an allpass). With Overlap the crossover itself isn't
            // allpass, so the best correction is no longer the path's own delay, and a gap can need amp-side delay
            // that only an allpass supplies.
            KnownPath identity, delay03, delay19, flip, invertedDelay, nonlinear, cab, invertedCab;
            delay03.delayMs = 0.3;
            delay19.delayMs = 1.9;
            flip.invert = true;
            invertedDelay.invert = true;
            invertedDelay.delayMs = 0.7;
            nonlinear.delayMs = 0.6;
            nonlinear.drive = 3.0;
            // Delay plus a cab-like top rolloff: not exactly a delay, so an allpass can shave a few thousandths of a
            // dB off the notch; it must not be chosen for that.
            cab.delayMs = 0.4;
            cab.lowpassHz = 6000.0;
            invertedCab.invert = true;
            invertedCab.delayMs = 0.8;
            invertedCab.lowpassHz = 4000.0;
            int checked = 0;
            for (const auto* path :
                 { &identity, &delay03, &delay19, &flip, &invertedDelay, &nonlinear, &cab, &invertedCab })
            {
                const auto r = align(path->make(), patient(), {});
                expect(r.measurement.valid, r.measurement.failure);
                std::vector<Fit> fits;
                for (const Fit* fit : allFits(r))
                    fits.push_back(*fit);
                for (const double split : { 60.0, 85.0, 123.0, 222.0, 480.0, 800.0 })
                    for (const Slope slope : { Slope::lr2, Slope::lr4 })
                        fits.push_back(fitSplit(r.measurement, split, slope, {}));
                fits.push_back(fitBlend(r.measurement, {}));
                for (const auto& fit : fits)
                {
                    const auto label = describePath(*path) + ", " + describe(fit);
                    expect(fit.predicted && fit.correction.allpass == AllpassType::none, label);
                    expect(fit.correction.invertAmp == path->invert, label);
                    expectWithinAbsoluteError(fit.correction.cleanDelayMs, path->delayMs, 0.05, label);
                    ++checked;
                }
            }
            expectEquals(checked, 8 * (21 + 13));
        }

        beginTest("Smooth paths: neighbouring Split grid fits share one structure");
        {
            KnownPath ap1, ap2, delayAp, nonlinear, delay11, ap2Sharp;
            ap1.allpass = AllpassType::firstOrder;
            ap1.allpassHz = 120.0;
            ap2.allpass = AllpassType::secondOrder;
            ap2.allpassHz = 300.0;
            ap2.allpassQ = 0.7;
            delayAp.delayMs = 0.5;
            delayAp.allpass = AllpassType::firstOrder;
            delayAp.allpassHz = 200.0;
            nonlinear.delayMs = 0.6;
            nonlinear.drive = 3.0;
            delay11.delayMs = 1.1;
            for (const auto* path : { &ap1, &ap2, &delayAp, &nonlinear, &delay11 })
                checkContinuity(align(path->make(), patient(), {}), describePath(*path), 0);
            // A high-Q allpass far below the upper Splits adds ~18 ms of group delay to the clean low end, which those
            // Splits don't need: dropping it there is worth one change of structure, and only one.
            ap2Sharp.allpass = AllpassType::secondOrder;
            ap2Sharp.allpassHz = 90.0;
            ap2Sharp.allpassQ = 2.5;
            ap2Sharp.invert = true;
            checkContinuity(align(ap2Sharp.make(), patient(), {}), describePath(ap2Sharp), 1);
        }

        beginTest("Noisy path reports Check (low coherence) with a reason");
        {
            auto rng = std::make_shared<std::mt19937>(1234u);
            const auto path = [rng](const float* in, float* out, int n)
            {
                std::normal_distribution<float> noise(0.0f, 0.5f);
                for (int i = 0; i < n; ++i)
                    out[i] = in[i] + noise(*rng);
            };
            const auto r = align(path, patient(), {});
            expect(r.measurement.valid, r.measurement.failure);
            // The sweep is pink, so the lowest Splits keep enough coherence; there the quieter level-check sweep
            // (12 dB worse SNR) is what trips. Either way the fit must not claim Locked.
            int lowCoherence = 0;
            for (const Fit* fit : allFits(r))
            {
                const juce::String reason(fit->reason);
                expect(fit->status == Status::check, describe(*fit));
                expect(reason.contains("coherence") || reason.contains("level"), describe(*fit));
                lowCoherence += reason.contains("coherence") ? 1 : 0;
                if (fit->splitHz > 130.0)
                    expect(reason.contains("coherence"), describe(*fit));
            }
            expect(lowCoherence >= 14, juce::String(lowCoherence) + " fits cite coherence");
            logMessage("  noisy: coherence " + juce::String(r.splitFits[0].coherence, 3) + " at 50 Hz, "
                       + juce::String(r.splitFits[8].coherence, 3) + " at " + juce::String(r.splitFits[8].splitHz, 0)
                       + " Hz");
        }

        beginTest("Failures fall back to polarity + delay with status Check");
        {
            const auto nanPath = [](const float*, float* out, int n)
            { std::fill(out, out + n, std::numeric_limits<float>::quiet_NaN()); };
            const auto silent = [](const float*, float* out, int n) { std::fill(out, out + n, 0.0f); };
            const auto throws = [](const float*, float*, int) { throw std::runtime_error("boom"); };
            ProbeSettings instant;
            instant.timeoutSeconds = 0.0;
            struct Failure
            {
                const char* name;
                AmpPath path;
                ProbeSettings probe;
                const char* expected;
            };
            for (const auto& f : { Failure { "NaN", nanPath, patient(), "NaN" }, Failure { "silent", silent, patient(), "silent" },
                                   Failure { "throws", throws, patient(), "threw" },
                                   Failure { "timeout", KnownPath {}.make(), instant, "timed out" } })
            {
                const auto r = align(f.path, f.probe, {});
                expect(!r.measurement.valid, f.name);
                for (const Fit* fit : allFits(r))
                {
                    expect(fit->status == Status::check && !fit->predicted, juce::String(f.name) + ": " + describe(*fit));
                    expect(juce::String(fit->reason).contains(f.expected), juce::String(f.name) + ": " + fit->reason);
                    expect(fit->correction.allpass == AllpassType::none && std::isfinite(fit->correction.cleanDelayMs));
                }
            }

            // A measurement that is valid but whose fit overruns the deadline still falls back to GCC-PHAT polarity +
            // delay, which for a pure inverted delay is exactly right.
            const auto m = measure(KnownPath { 0.7, true }.make(), patient());
            expect(m.valid && m.bulkValid && m.bulkInverted, m.failure);
            expectWithinAbsoluteError(m.bulkDelaySamples / fs * 1000.0, 0.7, 0.02);
        }

        beginTest("Deterministic: same input gives bit-identical coefficients");
        {
            KnownPath p;
            p.delayMs = 0.37;
            p.allpass = AllpassType::secondOrder;
            p.allpassHz = 180.0;
            p.allpassQ = 1.2;
            p.drive = 2.0;
            const auto a = align(p.make(), patient(), {});
            const auto b = align(p.make(), patient(), {});
            const auto fa = allFits(a), fb = allFits(b);
            expectEquals((int) fa.size(), (int) fb.size());
            bool identical = true;
            for (size_t i = 0; i < fa.size(); ++i)
                identical = identical && fa[i]->correction == fb[i]->correction && fa[i]->notchDb == fb[i]->notchDb
                            && fa[i]->sumDb == fb[i]->sumDb && fa[i]->status == fb[i]->status;
            expect(identical);
        }

        beginTest("Probe + full grid fit within 1.5 s with A2-Full");
        {
            const auto file = juce::File(UMBRIEL_EXAMPLE_MODELS).getChildFile("A2.nam");
            std::shared_ptr<NamModel> model = NamModel::load(file);
            expect(model->getSlimmable() != nullptr, "A2 example model should be slimmable");
            model->prepare(fs, 512);
            if (auto* slimmable = model->getSlimmable())
                slimmable->SetSlimmableSize(1.0);
            ProbeSettings probe;
            probe.timeoutSeconds = 600.0; // Debug NAM is far slower; the budget itself is asserted below (Release)
            const auto r = align([model](const float* in, float* out, int n) { model->process(in, out, n); }, probe, {});
            expect(r.measurement.valid, r.measurement.failure);
            int predicted = 0;
            for (const Fit* fit : allFits(r))
                predicted += fit->predicted ? 1 : 0;
            expectEquals(predicted, 21);
            logMessage("  A2-Full probe + grid: " + juce::String(r.seconds, 3) + " s");
            for (const Fit* fit : allFits(r))
            {
                logMessage("  A2-Full " + describe(*fit) + ", best " + juce::String(fit->bestNotchDb, 3) + " dB");
                // The Q search must contain the optimum, not stop at its edge (refinement reaches ~0.29..4.9).
                if (fit->correction.allpass == AllpassType::secondOrder)
                    expect(fit->correction.allpassQ > 0.3 && fit->correction.allpassQ < 4.8,
                           "Q on the search limit: " + describe(*fit));
            }
            // The A2 Blend optimum is a 2nd-order allpass beyond the old Q search (0.5..1.5, refinement to ~1.85),
            // where that search stopped at its edge.
            expect(r.blendFit.correction.allpass == AllpassType::secondOrder && r.blendFit.correction.allpassQ > 1.9,
                   "Blend: " + describe(r.blendFit));
#if defined(NDEBUG) && !defined(__SANITIZE_ADDRESS__) && !UMBRIEL_SANITIZED_BUILD
            expect(r.seconds < 1.5, "took " + juce::String(r.seconds, 3) + " s");
#else
            logMessage("  (Debug or sanitizer build: the 1.5 s budget is checked in plain Release only)");
#endif
        }
    }

private:
    // Every grid fit Locked, and at most maxChanges changes of structure between neighbouring Splits per slope.
    void checkContinuity(const Result& r, const juce::String& name, int maxChanges)
    {
        expect(r.measurement.valid, r.measurement.failure);
        const auto grid = splitGrid();
        expectEquals((int) r.splitFits.size(), 2 * (int) grid.size(), "precondition: a full grid");
        for (const int slope : { 0, 1 })
        {
            juce::String structures, changes;
            int changed = 0;
            for (size_t i = 0; i < grid.size(); ++i)
            {
                const auto& fit = r.splitFits[2 * i + (size_t) slope];
                expect(fit.predicted && fit.status == Status::locked, name + ": " + describe(fit));
                structures << (i > 0 ? " | " : "") << describeStructure(fit.correction);
                const auto& previous = r.splitFits[2 * (i > 0 ? i - 1 : 0) + (size_t) slope];
                if (i > 0 && !fit.correction.sameStructure(previous.correction))
                {
                    ++changed;
                    changes << " [" << describe(previous) << " -> " << describe(fit) << "]";
                }
            }
            const auto label = name + (slope == 0 ? ", LR2: " : ", LR4: ") + structures;
            logMessage("  " + label);
            expect(changed <= maxChanges, label + "; " + juce::String(changed) + " structure changes:" + changes);
        }
    }

    static juce::String describePath(const KnownPath& p)
    {
        juce::String s;
        s << juce::String(p.delayMs, 1) << " ms" << (p.invert ? " inverted" : "") << (p.drive > 0.0 ? " tanh" : "")
          << (p.lowpassHz > 0.0 ? ", low-pass " + juce::String(p.lowpassHz, 0) + " Hz" : juce::String());
        if (p.allpass != AllpassType::none)
            s << ", AP" << (p.allpass == AllpassType::firstOrder ? "1 " : "2 ") << juce::String(p.allpassHz, 0) << " Hz"
              << (p.allpass == AllpassType::secondOrder ? " Q " + juce::String(p.allpassQ, 1) : juce::String());
        return s;
    }

    static juce::String describeStructure(const Correction& c)
    {
        juce::String s = c.invertAmp ? "inv" : "norm";
        if (c.allpass != AllpassType::none)
            s << " AP" << (c.allpass == AllpassType::firstOrder ? "1" : "2") << (c.allpassOnAmp ? " amp" : " clean");
        return s;
    }

    void checkRecovery(const char* name, const KnownPath& path, bool pureDelay)
    {
        const auto r = align(path.make(), patient(), {});
        expect(r.measurement.valid, r.measurement.failure);
        double worstResidual = 0.0, worstNotch = 0.0;
        for (const Fit* fit : allFits(r))
        {
            const double residual = residualMs(*fit, path);
            worstResidual = std::max(worstResidual, std::abs(residual));
            worstNotch = std::max(worstNotch, fit->notchDb);
            const auto label = juce::String(name) + ", " + describe(*fit) + ", residual " + juce::String(residual, 4) + " ms";
            expect(std::abs(residual) <= 0.05, label);
            expect(fit->notchDb < 1.0, label);
            expect(fit->status == Status::locked, label);
            if (pureDelay)
            {
                expect(fit->correction.allpass == AllpassType::none, label);
                expect(fit->correction.invertAmp == path.invert, label);
                expectWithinAbsoluteError(fit->correction.cleanDelayMs, path.delayMs, 0.05, label);
            }
        }
        logMessage("  " + juce::String(name) + ": worst residual " + juce::String(worstResidual * 1000.0, 2)
                   + " us, worst notch " + juce::String(worstNotch, 3) + " dB, e.g. " + describe(r.splitFits[7]));
    }
};

static AlignmentTests alignmentTests;
} // namespace
