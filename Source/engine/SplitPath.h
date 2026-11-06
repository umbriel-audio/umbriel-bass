// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <array>
#include <vector>

#include <juce_audio_basics/juce_audio_basics.h>

#include "../dsp/Alignment.h"
#include "../dsp/Compressor.h"
#include "../dsp/Crossover.h"
#include "../dsp/Filters.h"
#include "../dsp/MatchedDelay.h"
#include "../dsp/ModeFilters.h"
#include "../dsp/Safety.h"
#include "AutoAlign.h"

namespace engine
{
// The split amp's modes (15 §3), in the order of the "mode" parameter's choices.
enum class Mode
{
    split = 0,
    blend = 1,
    amp = 2,
    di = 3
};

// The split amp's settings (15 §3, §4.3), in engine units. Gains are linear (0 = -inf).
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
    // N11b: modes (15 §3, §4.3). Init is DI (15 §6); the first capture load switches to Split (the processor's job).
    Mode mode = Mode::di;
    float blend = 0.5f;      // 0..1: more clean <-> more amp (cut-only band balance in Split, linear mix in Blend)
    bool levelLock = true;   // apply the per-mode makeup gains (LevelLockGains)
    bool cleanLpfOn = false; // Blend mode: low-pass the full-range clean path
    float cleanLpfHz = 1000.0f;
    bool ampHpfOn = false; // Blend mode: high-pass the full-range amp path before the capture
    float ampHpfHz = 30.0f;
    // N13: the manual Phase controls, laid over the fitted correction (autoalign::applyManual).
    autoalign::Manual align;
};

// Level lock's per-mode makeup gains (linear), relative to Split at Blend 50 % (1 by definition). Split and Blend
// are tabulated over Blend 0..100 % in equal steps and interpolated in dB. All 1: Level lock has nothing to do.
struct LevelLockGains
{
    static constexpr int points = 11;
    std::array<float, points> split, blend;
    float amp = 1.0f, di = 1.0f;

    LevelLockGains() noexcept
    {
        split.fill(1.0f);
        blend.fill(1.0f);
    }

    static float interpolate(const std::array<float, points>& table, float blend01) noexcept
    {
        const float x = std::clamp(std::isfinite(blend01) ? blend01 : 0.5f, 0.0f, 1.0f) * (float) (points - 1);
        const int i = std::min(points - 2, (int) x);
        const float f = x - (float) i;
        const float a = std::log(std::max(1.0e-6f, table[(size_t) i]));
        const float b = std::log(std::max(1.0e-6f, table[(size_t) i + 1]));
        return std::exp(a + f * (b - a));
    }

    float gainFor(Mode mode, float blend01) const noexcept
    {
        switch (mode)
        {
            case Mode::split: return interpolate(split, blend01);
            case Mode::blend: return interpolate(blend, blend01);
            case Mode::amp: return amp;
            case Mode::di: return di;
        }
        return 1.0f;
    }
};

// What the split path plays in a mode (15 §3; 14 §3.1 Blend law): the weight of each output (linear, Level lock gain
// included) and the band input shapes. The DI output is the full-range signal phase-matched to the crossover; the
// clean and amp bands take the crossover's bands (Split) or that same phase-matched full-range signal (Blend, Amp).
struct ModeMix
{
    float di = 1.0f, clean = 0.0f, amp = 0.0f;
    float cleanFullRange = 0.0f, ampFullRange = 0.0f; // 0 = the crossover's band, 1 = full range
    float cleanLpf = 0.0f, ampHpf = 0.0f;             // 1 = the Blend-mode filter is in

    // Split's cut-only law: t = (Blend - 50 %) / 50 %; t > 0 cuts the clean band by 12 t dB (pass -t for the amp band).
    static float splitCut(float t) noexcept { return std::pow(10.0f, -12.0f * std::clamp(t, 0.0f, 1.0f) / 20.0f); }

    // `previous` supplies the band shapes a mode leaves alone (DI keeps both, Amp the clean band's), so entering it
    // doesn't move the capture's input. gain: Level lock's makeup gain for this mode and Blend (1 when off).
    static ModeMix make(Mode mode, float blend01, const SplitParameters& p, float gain, const ModeMix& previous) noexcept
    {
        const float b = std::clamp(std::isfinite(blend01) ? blend01 : 0.5f, 0.0f, 1.0f);
        const float g = std::isfinite(gain) ? std::max(0.0f, gain) : 1.0f;
        ModeMix m;
        m.cleanFullRange = previous.cleanFullRange;
        m.ampFullRange = previous.ampFullRange;
        m.cleanLpf = p.cleanLpfOn ? 1.0f : 0.0f;
        switch (mode)
        {
            case Mode::split:
            {
                const float t = (b - 0.5f) / 0.5f;
                m.di = 0.0f;
                m.clean = g * splitCut(t);
                m.amp = g * splitCut(-t);
                m.cleanFullRange = m.ampFullRange = 0.0f;
                break;
            }
            case Mode::blend:
                m.di = 0.0f;
                m.clean = g * (1.0f - b);
                m.amp = g * b;
                m.cleanFullRange = m.ampFullRange = 1.0f;
                m.ampHpf = p.ampHpfOn ? 1.0f : 0.0f;
                break;
            case Mode::amp:
                m.di = m.clean = 0.0f;
                m.amp = g;
                m.ampFullRange = 1.0f;
                break;
            case Mode::di:
                m.di = g;
                m.clean = m.amp = 0.0f;
                break;
        }
        return m;
    }
};

// The split amp's paths (15 §2, §3), everything but the capture, which the engine runs between processPre() and
// processPost() on ampBand() in place:
//   DI:    the full-range signal through the crossover's allpass (CrossoverAllpass) -> matched delay
//   CLEAN: LR low-pass at Split (+ Overlap/2), or the full-range signal (-> Clean LPF in Blend) -> Low Glue
//          -> matched delay -> Align (N13: fine delay, allpass) -> Clean level
//   AMP:   LR high-pass at Split (- Overlap/2; inverted at LR2), or the full-range signal (-> Amp HPF in Blend)
//          -> Grunt (low shelf 250 Hz) -> Attack (high shelf 2.5 kHz) -> Drive -> [capture] -> DC block (5 Hz)
//          -> Fizz LPF -> Align (N13: polarity, allpass) -> Drive compensation -> Amp level
// Every path runs all the time; the mode only sets the weights of the three outputs and the band input shapes, each
// ramped linearly (40 ms for a mode change; the engine picks 20 ms for a capture load or Safe DI), so a mode change
// never cold-starts a filter or the capture. The "full-range" signal is the crossover's own allpass, so it sums with
// the bands at the same phase: a crossfade between any two modes (or the DI and the split on a capture load) doesn't
// cancel at Split, as fading a raw DI against the band sum did (-35 dB at Split mid-fade before N11b).
// The cab is the engine's: it is linear, so it commutes with the fizz, drive compensation and level, and the engine
// can place it on the amp band or after the sum with gains (see Engine::processAtEngineRate).
//
// Slope: both an LR2 and an LR4 crossover (and allpass) always run and the signals crossfade between them (20 ms), so
// a slope change never resets a filter and never clicks. LR2 needs its high band polarity-inverted to sum flat, and
// its allpass (LP - HP) is inverted above Split too. The capture takes the LR2 high band as the crossover returns it
// (inverted), so at LR2 it sees the signal above Split inverted in every mode (Split's band and Blend / Amp's full
// range alike) and nothing is inverted after it: a mode change at LR2 fades between signals of the same polarity, with
// no dip. (Inverting after the capture instead made the amp band sweep through zero on every Split <-> Blend / Amp
// change at LR2.) A slope change itself has to flip the polarity above Split (LR2's -1 against LR4's +1), so during
// its 20 ms crossfade everything above about twice Split passes through a null mid-fade (below -6 dB for about 10 ms,
// no click); at Split it dips about 3.5 dB, below Split hardly at all.
// Every setting is smoothed per sample: output doesn't depend on how the host chunks blocks. Zero latency.
class SplitPath
{
public:
    static constexpr double gruntHz = 250.0, attackHz = 2500.0;
    static constexpr double fizzAutoHz = 5500.0, fizzOffHz = 20000.0;
    static constexpr double fadeSeconds = 0.02; // slope crossfade, fizz on/off, band levels, Blend-mode filters on/off
    static constexpr double driveSmoothingSeconds = 0.02;
    static constexpr double modeFadeSeconds = 0.04; // mode changes (15 §3)

    void prepare(double rate, int maxBlockSize, int maxMatchDelaySamples, const SplitParameters& initial, bool cabInPath,
                 const ModeMix& initialMix = {}, const autoalign::Correction& initialAlignment = {})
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
        allpass.setSplitHzImmediate(initial.splitHz);
        allpass.prepare(rate, maxBlockSize);
        cleanLpf.setCutoffImmediate(initial.cleanLpfHz);
        cleanLpf.prepare(rate, maxBlockSize);
        ampHpf.setCutoffImmediate(initial.ampHpfHz);
        ampHpf.prepare(rate, maxBlockSize);
        glue.prepare(rate, maxBlockSize);
        grunt.setGainDbImmediate(initial.gruntDb);
        attack.setGainDbImmediate(initial.attackDb);
        grunt.prepare(rate, maxBlockSize);
        attack.prepare(rate, maxBlockSize);
        matchDelay.prepare(maxMatchDelaySamples);
        diDelay.prepare(maxMatchDelaySamples);
        alignStage.prepare(rate, maxBlockSize, initialAlignment);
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
        fizzAutoAmount.reset(rate, fadeSeconds);
        snapMix(initialMix);

        const auto size = (size_t) std::max(1, maxBlockSize);
        for (auto* buffer : { &low2, &high2, &low4, &high4, &ap2, &ap4, &full, &fullClean, &fullAmp, &clean, &amp, &di,
                              &slopes, &driveGains, &fizzed, &translateSource })
            buffer->assign(size, 0.0f);

        setParameters(initial);
        setCabInPath(cabInPath);
        fizz.setCutoffImmediate(fizzTargetHz);
        fizzAmount.setCurrentAndTargetValue(fizzAmount.getTargetValue());
        fizzAutoAmount.setCurrentAndTargetValue(fizzAutoAmount.getTargetValue());
        glue.reset();
    }

    void reset() noexcept
    {
        lr2.reset();
        lr4.reset();
        allpass.reset();
        cleanLpf.reset();
        ampHpf.reset();
        glue.reset();
        grunt.reset();
        attack.reset();
        matchDelay.reset();
        diDelay.reset();
        alignStage.reset();
        ampDcBlocker.reset();
        fizz.reset();
    }

    // Audio thread, after processPost(): whether the amp band's states after the capture (DC block, Fizz) are what
    // the NaN guard would pass (finite, within its runaway limit). A NaN or runaway poisons a recursive filter's
    // state, so an insane last output means an insane state.
    bool isPostCaptureSane(int numSamples) const noexcept
    {
        const auto last = (size_t) std::max(0, numSamples - 1);
        return umbriel::dsp::NanGuard::isSane(postCaptureLast) && umbriel::dsp::NanGuard::isSane(fizzed[last])
               && umbriel::dsp::NanGuard::isSane(alignStage.getLastAmpOut());
    }

    // Audio thread: clears what an insane capture output left behind after the capture.
    void resetPostCapture() noexcept
    {
        ampDcBlocker.reset();
        fizz.reset();
        alignStage.reset();
    }

    // N13, audio thread, once per block: the phase correction to play (Stage glides within a structure and crossfades
    // between structures).
    void setAlignment(const autoalign::Correction& correction) noexcept { alignStage.setTarget(correction); }
    const autoalign::Correction& getAlignment() const noexcept { return alignStage.getTarget(); }
    bool isAlignmentFading() const noexcept { return alignStage.isFading(); }

    // Audio thread, once per block. Fizz Auto takes effect at the next setCabInPath().
    void setParameters(const SplitParameters& p) noexcept
    {
        for (auto* x : { &lr2, &lr4 })
        {
            x->setSplitHz(p.splitHz);
            x->setOverlapOct(p.overlapOct);
        }
        allpass.setSplitHz(p.splitHz);
        cleanLpf.setCutoff(p.cleanLpfHz);
        ampHpf.setCutoff(p.ampHpfHz);
        slopeAmount.setTargetValue(p.lr4 ? 1.0f : 0.0f);
        cleanLevel.setTargetValue(std::isfinite(p.cleanGain) ? std::max(0.0f, p.cleanGain) : 0.0f);
        ampLevel.setTargetValue(std::isfinite(p.ampGain) ? std::max(0.0f, p.ampGain) : 0.0f);

        const bool glueOn = p.lowGluePercent > 0.0f;
        glueEnabled = glueOn;
        glue.setEnabled(glueOn);
        if (glueOn)
            glue.setAmountPercent(p.lowGluePercent);

        grunt.setGainDb(p.gruntDb);
        attack.setGainDb(p.attackDb);
        drive.setTarget(std::clamp((double) p.driveDb, -24.0, 24.0));

        fizzAuto = p.fizzAuto;
        fizzManualHz = p.fizzHz;
    }

    // Audio thread, once per block: what the outputs play from now on, reached over rampSamples (the Blend-mode
    // filters fade in or out over fadeSeconds).
    void setMix(const ModeMix& m, int rampSamples) noexcept
    {
        diWeight.setTarget(m.di, rampSamples);
        cleanWeight.setTarget(m.clean, rampSamples);
        ampWeight.setTarget(m.amp, rampSamples);
        cleanShape.setTarget(m.cleanFullRange, rampSamples);
        ampShape.setTarget(m.ampFullRange, rampSamples);
        const int filterRamp = (int) std::lround(fadeSeconds * sampleRate);
        cleanLpfAmount.setTarget(m.cleanLpf, filterRamp);
        ampHpfAmount.setTarget(m.ampHpf, filterRamp);
        mix = m;
    }

    // Jumps to a mix (prepare, offline renders).
    void snapMix(const ModeMix& m) noexcept
    {
        diWeight.snapTo(m.di);
        cleanWeight.snapTo(m.clean);
        ampWeight.snapTo(m.amp);
        cleanShape.snapTo(m.cleanFullRange);
        ampShape.snapTo(m.ampFullRange);
        cleanLpfAmount.snapTo(m.cleanLpf);
        ampHpfAmount.snapTo(m.ampHpf);
        mix = m;
    }

    // The mix last set (its targets), for the band shapes a mode leaves alone.
    const ModeMix& getMix() const noexcept { return mix; }

    // Whether the clean / amp band is heard in this block (weight above zero or ramping).
    bool isCleanHeard() const noexcept { return cleanWeight.isSmoothing() || cleanWeight.getTarget() > 0.0f; }
    bool isAmpHeard() const noexcept { return ampWeight.isSmoothing() || ampWeight.getTarget() > 0.0f; }

    // Audio thread, at the start of each engine block (cabInPath: an enabled cab holding an IR or model), once the cab slot has taken this block's occupant (so Fizz
    // Auto follows a cab load at the same sample however the host chunks blocks).
    // F2: cabWeights (optional, valid until the next processPost()): the cab model's weight in each output sample of
    // this block (ModelSlot::getWetWeights()). Given, Fizz Auto's amount is exactly 1 - that weight, so the fizz follows
    // the cab as it is heard, with the cab's own fade law: no fizz while a bypass waits for a swap's fade, and the two
    // fades complement each other sample by sample. Without it (offline renders) Auto follows cabInPath at once.
    // Auto <-> Manual crossfades between the two amounts over fadeSeconds.
    void setCabInPath(bool cabInPath, const float* cabWeights = nullptr) noexcept
    {
        cabWeightsThisBlock = cabWeights;
        cabInPathNow = cabInPath;
        const bool manualOn = std::isfinite(fizzManualHz) && fizzManualHz < fizzOffHz;
        if (fizzAuto)
        {
            fizzOn = !cabInPath;
            fizzTargetHz = fizzAutoHz;
        }
        else
        {
            fizzOn = manualOn;
            fizzTargetHz = fizzOn ? (double) fizzManualHz : fizzTargetHz;
        }
        fizz.setCutoff(fizzTargetHz);
        fizzAmount.setTargetValue(manualOn ? 1.0f : 0.0f); // the manual amount
        fizzAutoAmount.setTargetValue(fizzAuto ? 1.0f : 0.0f);
    }

    // Splits `in` (not modified) into the DI, the clean band (glued) and the amp band ready for the capture (ampBand()).
    void processPre(const float* in, int numSamples) noexcept
    {
        lr2.process(in, low2.data(), high2.data(), numSamples);
        lr4.process(in, low4.data(), high4.data(), numSamples);
        allpass.process(in, ap2.data(), ap4.data(), numSamples);
        for (int i = 0; i < numSamples; ++i)
        {
            const auto n = (size_t) i;
            const float k = slopeAmount.getNextValue();
            slopes[n] = k;
            full[n] = ap2[n] + k * (ap4[n] - ap2[n]);
        }
        cleanLpf.process(full.data(), fullClean.data(), numSamples);
        ampHpf.process(full.data(), fullAmp.data(), numSamples);
        for (int i = 0; i < numSamples; ++i)
        {
            const auto n = (size_t) i;
            const float k = slopes[n];
            const float lpf = cleanLpfAmount.getNextValue(), hpf = ampHpfAmount.getNextValue();
            const float c = cleanShape.getNextValue(), a = ampShape.getNextValue();
            const float fc = full[n] + lpf * (fullClean[n] - full[n]);
            const float fa = full[n] + hpf * (fullAmp[n] - full[n]);
            // The LR2 high band stays as the crossover returns it (inverted), like the LR2 allpass above Split, so the
            // shape crossfade between the band and the full-range signal never passes through zero.
            const float bandClean = low2[n] + k * (low4[n] - low2[n]);
            const float bandAmp = high2[n] + k * (high4[n] - high2[n]);
            clean[n] = bandClean + c * (fc - bandClean);
            amp[n] = bandAmp + a * (fa - bandAmp);
            di[n] = full[n];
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
    // which the clean band's and the DI's matched delays follow. Leaves each output scaled by its mode weight; a band
    // whose weight is 0 is exactly 0 (a capture that blew up must not reach the mix as 0 * NaN).
    void processPost(int numSamples, const umbriel::dsp::MatchedDelay::Fade& slotFade) noexcept
    {
        matchDelay.process(clean.data(), numSamples, slotFade);
        diDelay.process(di.data(), numSamples, slotFade);
        // N33W: the Translate tap (15 §2): the clean band after Low Glue, lined up with the amp band, before Align and
        // the mode weight, so Translate hears the clean band in every mode.
        std::copy(clean.begin(), clean.begin() + numSamples, translateSource.begin());

        ampDcBlocker.process(amp.data(), numSamples);
        postCaptureLast = amp[(size_t) std::max(0, numSamples - 1)];
        // The fizz LPF crossfaded in or out. The LPF always runs, so engaging it fades into a warm filter.
        std::copy(amp.begin(), amp.begin() + numSamples, fizzed.begin());
        fizz.process(fizzed.data(), numSamples);
        // F2: the amount is Auto's (1 - the cab's heard weight) or Manual's (its own 20 ms on/off), crossfaded on a
        // switch between them. A sample at amount 0 is left exactly as it was.
        const bool fizzIdle = !fizzAutoAmount.isSmoothing() && !fizzAmount.isSmoothing()
                              && (fizzAutoAmount.getTargetValue() >= 1.0f
                                      ? cabWeightsThisBlock == nullptr && cabInPathNow
                                      : fizzAmount.getTargetValue() <= 0.0f);
        if (!fizzIdle)
            for (int i = 0; i < numSamples; ++i)
            {
                const auto n = (size_t) i;
                const float autoShare = fizzAutoAmount.getNextValue(), manual = fizzAmount.getNextValue();
                const float automatic = cabWeightsThisBlock != nullptr ? 1.0f - cabWeightsThisBlock[n]
                                                                       : (cabInPathNow ? 0.0f : 1.0f);
                const float a = autoShare >= 1.0f ? automatic
                                                  : (autoShare <= 0.0f ? manual : manual + autoShare * (automatic - manual));
                if (a > 0.0f)
                    amp[n] += a * (fizzed[n] - amp[n]);
            }
        cabWeightsThisBlock = nullptr;

        // N13: the phase correction (clean delay, amp polarity, an allpass on either band).
        alignStage.process(clean.data(), amp.data(), numSamples);

        // Drive compensation (-Drive dB, the same smoothed value that drove the capture), the band levels and the
        // mode weights.
        for (int i = 0; i < numSamples; ++i)
        {
            const auto n = (size_t) i;
            const float wa = ampWeight.getNextValue(), wc = cleanWeight.getNextValue();
            const float la = ampLevel.getNextValue(), lc = cleanLevel.getNextValue();
            amp[n] = wa > 0.0f ? amp[n] * (wa * la / driveGains[n]) : 0.0f;
            clean[n] = wc > 0.0f ? clean[n] * (wc * lc) : 0.0f;
            di[n] *= diWeight.getNextValue();
        }
    }

    const float* cleanBand() const noexcept { return clean.data(); }
    const float* ampOut() const noexcept { return amp.data(); }
    const float* diOut() const noexcept { return di.data(); }
    const float* translateTap() const noexcept { return translateSource.data(); } // N33W

    float getGlueGainReductionDb() const noexcept { return glue.getBlockMaxGainReductionDb(); }
    // Low Glue is set on (Low Glue > 0 %); its detector also runs while off, so this says whether the reduction is applied.
    bool isGlueEnabled() const noexcept { return glueEnabled; }
    // N14b: LN-low from the active bass profile (detector units after the calibration gain). Audio thread.
    void setLowGlueLoudestNoteDb(double db) noexcept { glue.setLoudestNoteDb(db); }
    bool isFizzEngaged() const noexcept { return fizzOn; }
    double getFizzCutoffHz() const noexcept { return fizz.getEffectiveCutoff(); }

private:
    double sampleRate = 48000.0;
    umbriel::dsp::LinkwitzRileyCrossover lr2, lr4;
    umbriel::dsp::CrossoverAllpass allpass;
    umbriel::dsp::ModeFilter cleanLpf { umbriel::dsp::ModeFilter::Type::lowPass, 1000.0 };
    umbriel::dsp::ModeFilter ampHpf { umbriel::dsp::ModeFilter::Type::highPass, 30.0 };
    umbriel::dsp::comp::LowGlue glue;
    bool glueEnabled = true;
    umbriel::dsp::Shelf grunt { umbriel::dsp::Shelf::Type::low, gruntHz };
    umbriel::dsp::Shelf attack { umbriel::dsp::Shelf::Type::high, attackHz };
    umbriel::dsp::MatchedDelay matchDelay, diDelay;
    autoalign::Stage alignStage; // N13: the phase correction (Align)
    umbriel::dsp::FizzLpf fizz;
    umbriel::dsp::Smoother drive;
    juce::SmoothedValue<float> slopeAmount { 1.0f }, cleanLevel { 1.0f }, ampLevel { 1.0f }, fizzAmount { 1.0f };
    // F2: Fizz Auto's share of the fizz amount (1 = Auto, 0 = Manual), and this block's cab weights.
    juce::SmoothedValue<float> fizzAutoAmount { 1.0f };
    const float* cabWeightsThisBlock = nullptr;
    bool cabInPathNow = false;
    umbriel::dsp::LinearRamp diWeight, cleanWeight, ampWeight, cleanShape, ampShape, cleanLpfAmount, ampHpfAmount;
    ModeMix mix;
    umbriel::dsp::DcBlocker ampDcBlocker; // a capture's own DC offset (its bias shows on a quiet, high-passed input)
    bool fizzOn = true, fizzAuto = true;
    float fizzManualHz = (float) fizzAutoHz;
    float postCaptureLast = 0.0f;
    double fizzTargetHz = fizzAutoHz;
    std::vector<float> low2, high2, low4, high4, ap2, ap4, full, fullClean, fullAmp, clean, amp, di, slopes,
        driveGains, fizzed, translateSource;
};
} // namespace engine
