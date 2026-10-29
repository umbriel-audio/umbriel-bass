// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <vector>

#include <juce_audio_basics/juce_audio_basics.h>

#include "../dsp/Alignment.h"
#include "../dsp/Compressor.h"
#include "../dsp/Crossover.h"
#include "../dsp/Filters.h"
#include "../dsp/MatchedDelay.h"
#include "../dsp/Safety.h"

namespace engine
{
// The split amp's settings (15 §4.3), in engine units. Gains are linear (0 = -inf).
struct SplitParameters
{
    float splitHz = 150.0f;
    bool lr4 = true;
    float overlapOct = 0.0f;
    float cleanGain = 1.0f, ampGain = 1.0f;
    float lowGluePercent = 30.0f; // 0 bypasses Low Glue
    float driveDb = 0.0f, gruntDb = 0.0f, attackDb = 0.0f;
    bool cabWholeRig = false; // cab after the sum; otherwise on the amp band only
    bool fizzAuto = true;     // 5.5 kHz with no cab in the path, off with one
    float fizzHz = 5500.0f;   // manual cutoff; at or above fizzOffHz the fizz LPF is off
};

// The two bands of the split (15 §2), everything but the capture, which the engine runs between processPre() and
// processPost() on ampBand() in place:
//   CLEAN: LR low-pass at Split (+ Overlap/2) -> Low Glue -> Align (matched delay + fine delay; allpass slot for N13)
//          -> Clean level
//   AMP:   LR high-pass at Split (- Overlap/2) -> Grunt (low shelf 250 Hz) -> Attack (high shelf 2.5 kHz) -> Drive
//          -> [capture] -> DC block (5 Hz) -> polarity (LR2) -> Fizz LPF -> Drive compensation -> Amp level
// The cab is the engine's: it is linear, so it commutes with the fizz, drive compensation and level, and the engine
// can place it on the amp band or after the sum with gains (see Engine::processAtEngineRate).
//
// Slope: both an LR2 and an LR4 crossover always run and the band signals crossfade between them (20 ms), so a slope
// change never resets a filter and never clicks. LR2 needs one band polarity-inverted to sum flat; the inversion is
// applied after the capture (the "Polarity" stage of 15 §2), so the capture always sees the signal at its own
// polarity. During a slope change the amp band's polarity sweeps through zero (a short dip of the high band, no click).
// Every setting is smoothed per sample: output doesn't depend on how the host chunks blocks. Zero latency.
class SplitPath
{
public:
    static constexpr double gruntHz = 250.0, attackHz = 2500.0;
    static constexpr double fizzAutoHz = 5500.0, fizzOffHz = 20000.0;
    static constexpr double fadeSeconds = 0.02; // slope crossfade, fizz on/off, band levels
    static constexpr double driveSmoothingSeconds = 0.02;

    void prepare(double rate, int maxBlockSize, int maxMatchDelaySamples, const SplitParameters& initial, bool cabInPath)
    {
        sampleRate = rate;
        lr2.setSlope(umbriel::dsp::LinkwitzRileyCrossover::Slope::lr2);
        lr4.setSlope(umbriel::dsp::LinkwitzRileyCrossover::Slope::lr4);
        for (auto* x : { &lr2, &lr4 })
        {
            x->setSplitHzImmediate(initial.splitHz);
            x->setOverlapOctImmediate(initial.overlapOct);
            x->prepare(rate, maxBlockSize);
        }
        glue.prepare(rate, maxBlockSize);
        grunt.setGainDbImmediate(initial.gruntDb);
        attack.setGainDbImmediate(initial.attackDb);
        grunt.prepare(rate, maxBlockSize);
        attack.prepare(rate, maxBlockSize);
        matchDelay.prepare(maxMatchDelaySamples);
        fineDelay.setDelayMsImmediate(0.0);
        fineDelay.prepare(rate, maxBlockSize);
        fizz.prepare(rate, maxBlockSize);
        ampDcBlocker.prepare(rate, maxBlockSize);
        drive.prepare(rate, driveSmoothingSeconds, 1.0e-4);
        drive.snapTo(initial.driveDb);

        slopeAmount.reset(rate, fadeSeconds);
        slopeAmount.setCurrentAndTargetValue(initial.lr4 ? 1.0f : 0.0f);
        cleanLevel.reset(rate, fadeSeconds);
        cleanLevel.setCurrentAndTargetValue(initial.cleanGain);
        ampLevel.reset(rate, fadeSeconds);
        ampLevel.setCurrentAndTargetValue(initial.ampGain);
        fizzAmount.reset(rate, fadeSeconds);

        const auto size = (size_t) std::max(1, maxBlockSize);
        for (auto* buffer : { &low2, &high2, &low4, &high4, &clean, &amp, &slopes, &driveGains, &fizzed })
            buffer->assign(size, 0.0f);

        setParameters(initial);
        setCabInPath(cabInPath);
        fizz.setCutoffImmediate(fizzTargetHz);
        fizzAmount.setCurrentAndTargetValue(fizzOn ? 1.0f : 0.0f);
        glue.reset();
    }

    void reset() noexcept
    {
        lr2.reset();
        lr4.reset();
        glue.reset();
        grunt.reset();
        attack.reset();
        matchDelay.reset();
        fineDelay.reset();
        ampDcBlocker.reset();
        fizz.reset();
    }

    // Audio thread, after processPost(): whether the amp band's states after the capture (DC block, Fizz) are what
    // the NaN guard would pass (finite, within its runaway limit). A NaN or runaway poisons a recursive filter's
    // state, so an insane last output means an insane state.
    bool isPostCaptureSane(int numSamples) const noexcept
    {
        const auto last = (size_t) std::max(0, numSamples - 1);
        return umbriel::dsp::NanGuard::isSane(amp[last]) && umbriel::dsp::NanGuard::isSane(fizzed[last]);
    }

    // Audio thread: clears what an insane capture output left behind after the capture.
    void resetPostCapture() noexcept
    {
        ampDcBlocker.reset();
        fizz.reset();
    }

    // Audio thread, once per block. Fizz Auto takes effect at the next setCabInPath().
    void setParameters(const SplitParameters& p) noexcept
    {
        for (auto* x : { &lr2, &lr4 })
        {
            x->setSplitHz(p.splitHz);
            x->setOverlapOct(p.overlapOct);
        }
        slopeAmount.setTargetValue(p.lr4 ? 1.0f : 0.0f);
        cleanLevel.setTargetValue(std::isfinite(p.cleanGain) ? std::max(0.0f, p.cleanGain) : 0.0f);
        ampLevel.setTargetValue(std::isfinite(p.ampGain) ? std::max(0.0f, p.ampGain) : 0.0f);

        const bool glueOn = p.lowGluePercent > 0.0f;
        glue.setEnabled(glueOn);
        if (glueOn)
            glue.setAmountPercent(p.lowGluePercent);

        grunt.setGainDb(p.gruntDb);
        attack.setGainDb(p.attackDb);
        drive.setTarget(std::clamp((double) p.driveDb, -24.0, 24.0));

        fizzAuto = p.fizzAuto;
        fizzManualHz = p.fizzHz;
    }

    // Audio thread, at the start of each engine block (cabInPath: an enabled cab holding an IR or model), once the cab slot has taken this block's occupant (so Fizz
    // Auto follows a cab load at the same sample however the host chunks blocks).
    void setCabInPath(bool cabInPath) noexcept
    {
        if (fizzAuto)
        {
            fizzOn = !cabInPath;
            fizzTargetHz = fizzAutoHz;
        }
        else
        {
            fizzOn = std::isfinite(fizzManualHz) && fizzManualHz < fizzOffHz;
            fizzTargetHz = fizzOn ? (double) fizzManualHz : fizzTargetHz;
        }
        fizz.setCutoff(fizzTargetHz);
        fizzAmount.setTargetValue(fizzOn ? 1.0f : 0.0f);
    }

    // Splits `in` (not modified) into the clean band (glued) and the amp band ready for the capture (ampBand()).
    void processPre(const float* in, int numSamples) noexcept
    {
        lr2.process(in, low2.data(), high2.data(), numSamples);
        lr4.process(in, low4.data(), high4.data(), numSamples);
        for (int i = 0; i < numSamples; ++i)
        {
            const auto n = (size_t) i;
            const float k = slopeAmount.getNextValue();
            slopes[n] = k;
            // The LR2 crossover returns its high band inverted; undo that here, the capture sees true polarity.
            clean[n] = low2[n] + k * (low4[n] - low2[n]);
            amp[n] = -high2[n] + k * (high4[n] + high2[n]);
        }
        glue.process(clean.data(), numSamples);
        grunt.process(amp.data(), numSamples);
        attack.process(amp.data(), numSamples);
        for (int i = 0; i < numSamples; ++i)
        {
            const bool moving = drive.isSmoothing();
            const double db = drive.next();
            const float g = moving || i == 0 ? (float) std::pow(10.0, db / 20.0) : driveGains[(size_t) i - 1];
            driveGains[(size_t) i] = g;
            amp[(size_t) i] *= g;
        }
    }

    float* ampBand() noexcept { return amp.data(); }

    // After the capture ran on ampBand(). slotFade: the amp slot's block (its instances' delays and its crossfade),
    // which the clean band's matched delay follows.
    void processPost(int numSamples, const umbriel::dsp::MatchedDelay::Fade& slotFade) noexcept
    {
        matchDelay.process(clean.data(), numSamples, slotFade);
        fineDelay.process(clean.data(), numSamples);

        ampDcBlocker.process(amp.data(), numSamples);
        // Polarity for LR2 (+1 at LR4, -1 at LR2), then the fizz LPF crossfaded in or out. The LPF always runs, so
        // engaging it fades into a warm filter.
        for (int i = 0; i < numSamples; ++i)
            amp[(size_t) i] *= 2.0f * slopes[(size_t) i] - 1.0f;
        std::copy(amp.begin(), amp.begin() + numSamples, fizzed.begin());
        fizz.process(fizzed.data(), numSamples);
        if (fizzAmount.isSmoothing() || fizzAmount.getTargetValue() > 0.0f)
            for (int i = 0; i < numSamples; ++i)
            {
                const auto n = (size_t) i;
                amp[n] += fizzAmount.getNextValue() * (fizzed[n] - amp[n]);
            }

        // Drive compensation (-Drive dB, the same smoothed value that drove the capture), then the band levels.
        for (int i = 0; i < numSamples; ++i)
        {
            const auto n = (size_t) i;
            amp[n] *= ampLevel.getNextValue() / driveGains[n];
            clean[n] *= cleanLevel.getNextValue();
        }
    }

    const float* cleanBand() const noexcept { return clean.data(); }
    const float* ampOut() const noexcept { return amp.data(); }

    float getGlueGainReductionDb() const noexcept { return glue.getBlockMaxGainReductionDb(); }
    bool isFizzEngaged() const noexcept { return fizzOn; }
    double getFizzCutoffHz() const noexcept { return fizz.getEffectiveCutoff(); }

private:
    double sampleRate = 48000.0;
    umbriel::dsp::LinkwitzRileyCrossover lr2, lr4;
    umbriel::dsp::comp::LowGlue glue;
    umbriel::dsp::Shelf grunt { umbriel::dsp::Shelf::Type::low, gruntHz };
    umbriel::dsp::Shelf attack { umbriel::dsp::Shelf::Type::high, attackHz };
    umbriel::dsp::MatchedDelay matchDelay;
    umbriel::dsp::FractionalDelay fineDelay; // Align's fine delay: 0 until auto-fit (N13)
    umbriel::dsp::FizzLpf fizz;
    umbriel::dsp::Smoother drive;
    juce::SmoothedValue<float> slopeAmount { 1.0f }, cleanLevel { 1.0f }, ampLevel { 1.0f }, fizzAmount { 1.0f };
    umbriel::dsp::DcBlocker ampDcBlocker; // a capture's own DC offset (its bias shows on a quiet, high-passed input)
    bool fizzOn = true, fizzAuto = true;
    float fizzManualHz = (float) fizzAutoHz;
    double fizzTargetHz = fizzAutoHz;
    std::vector<float> low2, high2, low4, high4, clean, amp, slopes, driveGains, fizzed;
};
} // namespace engine
