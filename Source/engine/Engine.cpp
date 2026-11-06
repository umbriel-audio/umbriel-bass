// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "Engine.h"

#include <algorithm>
#include <cmath>
#include <exception>

#include "../state/ParamIds.h"

namespace engine
{
namespace
{
// Single writer (the audio thread) raises; the reader takes and resets with exchange(). A peak that lands between
// a reset and the writer's store is kept, one that loses that race is at most one block old.
void raise(std::atomic<float>& meter, float value) noexcept
{
    if (value > meter.load(std::memory_order_relaxed))
        meter.store(value, std::memory_order_relaxed);
}

float peakDb(const float* io, int numSamples) noexcept
{
    float peak = 0.0f;
    for (int i = 0; i < numSamples; ++i)
        peak = std::max(peak, std::abs(io[i]));
    return peak > 1.0e-6f ? 20.0f * std::log10(peak) : Engine::meterFloorDb;
}

// What the NaN guard lets through: finite and below its runaway limit.
bool isSane(const float* io, int numSamples) noexcept
{
    bool sane = true;
    for (int i = 0; i < numSamples; ++i)
        sane &= umbriel::dsp::NanGuard::isSane(io[i]);
    return sane;
}

umbriel::dsp::comp::Character styleCharacter(int style) noexcept
{
    using umbriel::dsp::comp::Character;
    return style == 1 ? Character::punch : style == 2 ? Character::clean : Character::smooth;
}
} // namespace

Engine::~Engine()
{
    reapRetired(); // the slots delete what they still hold themselves
}

bool Engine::prepare(double hostSampleRate, int maxHostBlockSize, const Parameters& initial)
{
    hostRate = hostSampleRate;
    const int hostBlock = std::max(1, maxHostBlockSize);
    resampling = std::abs(hostSampleRate - engineRate) > 0.5;
    ready = true;

    spec.sampleRate = engineRate;
    spec.maxBlockSize = hostBlock;
    if (resampling)
    {
        try
        {
            boundary.prepare(hostSampleRate, engineRate, hostBlock);
            spec.maxBlockSize = boundary.getMaxModelBlockSize();
        }
        catch (const std::exception&)
        {
            resampling = false;
            ready = false;
        }
    }

    inputGain.snapTo(initial.inputGain);
    calibrationGain.snapTo(initial.calibrationGain);
    outputGain.snapTo(initial.outputGain);
    muteGain.snapTo(initial.mute || initial.tunerMute ? 0.0f : 1.0f);
    amp.snapGainAmount(initial.normalize ? 1.0f : 0.0f);
    cab.snapGainAmount(0.0f);
    cab.setEnabled(initial.cabEnabled);

    inputGain.prepare(spec);
    calibrationGain.prepare(spec);
    outputGain.prepare(spec);
    muteGain.prepare(spec);
    amp.prepare(spec);
    cab.prepare(spec);

    const double rate = spec.sampleRate;
    const int block = spec.maxBlockSize;
    subHpf.setOrder(4);
    subHpf.setCutoff(initial.subHpfHz);
    subHpf.prepare(rate, block);
    dcBlocker.prepare(rate, block);
    tuner.prepare(rate);
    calibrationRecorder.prepare(rate, maxCalibrationTakeSeconds); // N14b
    gateDetector.prepare(rate, block);
    gateApplier.prepare(maxGateDelaySamples);
    applyParameters(initial);
    comp.prepare(rate, block);
    eq.prepare(rate, block);
    limiter.prepare(rate, block);
    nanGuard.prepare(rate, block);
    gateDetector.reset(); // settings jump to the initial ones
    lowGlueHold = {};
    readoutHoldSamples = std::max(1, (int) std::lround(readoutHoldSeconds * rate));
    meters.lowGlueReductionDb.store(0.0f, std::memory_order_relaxed);

    lastCapturePresent = amp.hasActiveModel();
    lastSafeDi = initial.safeDi;
    // N13: the newest fitted table plays from the first sample, without a fade.
    if (const auto* table = alignTables.takeNewest())
        alignTable = *table;
    // Manual flags as they are now: no seeding (only a change while playing seeds).
    rotateLatch = { initial.split.align.rotateAuto, false, initial.split.align.rotateDeg };
    delayLatch = { initial.split.align.delayAuto, false, initial.split.align.delayMs };
    rotateParameterSeen.store(initial.split.align.rotateDeg);
    delayParameterSeen.store(initial.split.align.delayMs);
    seenManualGeneration = alignManualGeneration.load();
    rotateSeedPending.store(false);
    delaySeedPending.store(false);
    const auto alignment = alignmentFor(initial.split, false);
    split.prepare(rate, block, maxGateDelaySamples, initial.split, cab.isEnabled() && cab.hasActiveModel(),
                  mixFor(lastCapturePresent), alignment);
    publishAppliedAlignment(alignment);
    trueDiDelay.prepare(2 * maxGateDelaySamples);
    const double installedDelay = amp.getInstalledDelay() + cab.getInstalledDelay();
    trueDiFade = { installedDelay, installedDelay, false, 0, amp.getFadeLength() };
    cleanBypassDelay.prepare(maxGateDelaySamples);
    splitAmount.reset(rate, safeDiFadeSeconds);
    splitAmount.setCurrentAndTargetValue((initial.captureFullRange || amp.hasActiveModel()) && !initial.safeDi ? 1.0f : 0.0f);
    wholeRigAmount.reset(rate, SplitPath::fadeSeconds);
    wholeRigAmount.setCurrentAndTargetValue(initial.split.cabWholeRig ? 1.0f : 0.0f);
    trueDiAmount.reset(rate, trueDiFadeSeconds);
    trueDiAmount.setCurrentAndTargetValue(initial.trueDi ? 1.0f : 0.0f);
    gateAmount.reset(rate, gateFadeSeconds);
    gateAmount.setCurrentAndTargetValue(initial.gate.enabled ? 1.0f : 0.0f);
    limiterAmount.reset(rate, limiterFadeSeconds);
    limiterAmount.setCurrentAndTargetValue(initial.limiterEnabled ? 1.0f : 0.0f);
    limiterDry.assign((size_t) block, 0.0f);
    dry.assign((size_t) block, 0.0f);
    trueDry.assign((size_t) block, 0.0f);
    cleanBypass.assign((size_t) block, 0.0f);
    gateGains.assign((size_t) block, 1.0f);
    cabWeights.assign((size_t) block, 0.0f); // F2: the cab's heard weight per sample (Fizz Auto)

    // N33W: the envelope filter (applyParameters() above set its settings, so prepare() starts at them without a glide),
    // Translate, X-ray, phone preview, and the listen gains at the current requests.
    envFilter.prepare(rate, block); // allocates the follower's hold buffer
    translate.prepare(rate, block);
    translateGate.prepare(maxGateDelaySamples);
    phonePreview.prepare(rate, block);
    xray.prepare(rate);
    for (auto* buffer : { &envDetector, &envScratch, &translateTap, &translateOut, &phoneScratch })
        buffer->assign((size_t) block, 0.0f);
    const auto listen = getListen();
    listenClean.snapTo(listen == Listen::soloAmp ? 0.0f : 1.0f);
    listenTranslate.snapTo(listen == Listen::soloAmp ? 0.0f : 1.0f);
    listenAmp.snapTo(listen == Listen::soloClean ? 0.0f : 1.0f);
    listenXray.snapTo(listen == Listen::xray ? 1.0f : 0.0f);
    phoneAmount.snapTo(getPhonePreview() ? 1.0f : 0.0f);
    phonePublishCountdown = 0;

    reapRetired();
    return ready;
}

int Engine::getLatencySamples(const NamModel* ampModel, const NamModel* cabModel) const
{
    if (!ready)
        return 0;
    double delay = getBoundaryDelay();
    for (const auto* model : { ampModel, cabModel })
        if (model != nullptr && model->getResampler() != nullptr)
            delay += model->getResampler()->getMeasuredDelay() * hostRate / engineRate;
    return (int) std::lround(delay);
}

int Engine::reapRetired()
{
    int count = 0;
    while (auto* instance = retireQueue.pop())
    {
        delete instance;
        ++count;
    }
    return count;
}

void Engine::applyParameters(const Parameters& p)
{
    inputGain.setTarget(p.inputGain);
    calibrationGain.setTarget(p.calibrationGain);
    outputGain.setTarget(p.outputGain);
    muteGain.setTarget(p.mute || p.tunerMute ? 0.0f : 1.0f);
    amp.setGainAmount(p.normalize ? 1.0f : 0.0f);
    cab.setEnabled(p.cabEnabled);

    if (subHpf.getCutoff() != (double) p.subHpfHz)
        subHpf.setCutoff(p.subHpfHz);

    tuner.setOutputMuted(p.tunerMute);
    tuner.setReferenceHz(p.tunerReferenceHz);

    gateDetector.setThresholdDb(p.gate.thresholdDb);
    gateDetector.setHysteresisDb(p.gate.hysteresisDb);
    gateDetector.setReleaseSeconds(p.gate.releaseMs * 0.001);
    gateDetector.setRangeDb(p.gate.rangeDb);
    gateAmount.setTargetValue(p.gate.enabled ? 1.0f : 0.0f);

    // Style picks the detector and release law; the advanced controls are their own parameters (the editor
    // writes the style's values into them when Style changes). Amount last: it depends on ratio and knee.
    const auto& c = p.comp;
    compActive = c.enabled && !p.safeDi;
    comp.setEnabled(compActive);
    comp.setCharacter(styleCharacter(c.style));
    comp.setRatio(c.ratio >= umbriel::params::compRatioInfinity ? umbriel::dsp::comp::Engine::limitRatio : c.ratio);
    comp.setKneeDb(c.kneeDb);
    comp.setAttackMs(c.attackMs);
    comp.setReleaseMs(c.releaseMs);
    comp.setAutoRelease(c.autoRelease);
    comp.setMix(c.mix);
    comp.setLowGuardEnabled(c.lowGuard);
    comp.setLowGuardHz(c.lowGuardHz);
    comp.setSidechainListen(c.sidechainListen);
    comp.setAutoGain(c.autoGain);
    comp.setOutputDb(c.outputDb);
    comp.setAmountDb(c.amountDb);

    // N14b: the active bass profile's levels. Only on a change, so an uncalibrated chain never touches them; the
    // blocks smooth their thresholds, so a profile switch mid-stream doesn't click.
    const size_t styleIndex = (size_t) std::clamp(c.style, 0, 2);
    if (p.loudestNoteDb[styleIndex] != appliedLoudestNoteDb || p.typicalDb[styleIndex] != appliedTypicalDb)
    {
        appliedLoudestNoteDb = p.loudestNoteDb[styleIndex];
        appliedTypicalDb = p.typicalDb[styleIndex];
        comp.setLoudestNoteDb(appliedLoudestNoteDb);
        comp.setTypicalLevelDb(appliedTypicalDb); // after LN: it is stored relative to LN
    }
    if (p.loudestNoteLowDb != appliedLoudestNoteLowDb)
    {
        appliedLoudestNoteLowDb = p.loudestNoteLowDb;
        split.setLowGlueLoudestNoteDb(appliedLoudestNoteLowDb);
    }

    eq.setSettings(p.eq);
    safeDi = p.safeDi;
    split.setParameters(p.split);
    splitSettings = p.split;
    wholeRigAmount.setTargetValue(p.split.cabWholeRig ? 1.0f : 0.0f);
    trueDiAmount.setTargetValue(p.trueDi ? 1.0f : 0.0f);
    limiterEnabled = p.limiterEnabled;
    bypassInputFilters = p.bypassInputFilters;
    captureFullRange = p.captureFullRange;

    // N33W: the setters only change targets (both blocks smooth per sample or on their own control grid).
    envSettings = p.env;
    envFilter.setEnabled(p.env.enabled);
    envFilter.setSettings(p.env.settings);
    envFilter.setCalibration(envelopeCalibrationFor(p));
    translateSettings = p.translate;
    translate.setAmount(p.translate.amount);
    translate.setRange(p.translate.rangeLowHz, p.translate.rangeHighHz);
    translate.setCharacter(p.translate.character);
}

void Engine::process(float* io, int numHostSamples, const Parameters& parameters)
{
    if (!ready)
    {
        std::fill(io, io + numHostSamples, 0.0f);
        return;
    }

    // A non-finite host sample would poison the boundary resampler, which sits outside the NaN guard.
    for (int i = 0; i < numHostSamples; ++i)
        if (!std::isfinite(io[i]))
            io[i] = 0.0f;

    applyParameters(parameters);

    if (!resampling)
    {
        processAtEngineRate(io, numHostSamples);
        return;
    }

    boundary.process(io, io, numHostSamples, [this](float* in, float* out, int n) {
        std::copy(in, in + n, out);
        processAtEngineRate(out, n);
    });
}

void Engine::processAtEngineRate(float* io, int numSamples)
{
    inputGain.process(io, numSamples);
    calibrationRecorder.push(io, numSamples); // N14b: after Input trim, before the calibration gain (lock-free)
    calibrationGain.process(io, numSamples);
    if (!bypassInputFilters)
    {
        subHpf.process(io, numSamples);
        dcBlocker.process(io, numSamples);
    }
    raise(meters.inputPeakDb, peakDb(io, numSamples));

    // True DI's dry path starts here: after the input filters, before every tonal stage.
    std::copy(io, io + numSamples, trueDry.begin());
    const bool trueDiHeard = trueDiAmount.isSmoothing() || trueDiAmount.getTargetValue() > 0.0f;
    // Decided once per block, at its start (accepted: a True DI fade ending mid-block counts from the next block).
    const bool trueDiOnly = !trueDiAmount.isSmoothing() && trueDiAmount.getTargetValue() >= 1.0f;

    // Taps, before compression (N33W: the sonar tap and the envelope filter's detector below).
    tuner.pushSamples(io, numSamples);
    const auto detected = gateDetector.process(io, numSamples);
    meters.gateOpen.store(gateDetector.isOpen(), std::memory_order_relaxed);
    // N33W: the sonar tap and the envelope filter's detector (15 §2: the analysis taps are pre-compression).
    sonar.push(io, numSamples);
    std::copy(io, io + numSamples, envDetector.begin());
    updateListenTargets();

    comp.process(io, numSamples);
    // The detector also runs while Comp is off (so engaging never grabs); show only reduction that is applied.
    if (compActive && !trueDiOnly)
        raise(meters.compGainReductionDb, comp.getBlockMaxGainReductionDb());

    processEnvelopeFilter(io, numSamples); // N33W: after Comp, before the split (full range)
    meters.envCutoffHz.store(envSettings.enabled && !trueDiOnly ? (float) envFilter.getCutoffHz() : 0.0f,
                             std::memory_order_relaxed);

    std::copy(io, io + numSamples, dry.begin());
    if (captureFullRange)
    {
        // Test seam: the capture on the whole signal, as before the split (tests of the slot mechanics use it).
        amp.process(io, numSamples);
        std::fill(cleanBypass.begin(), cleanBypass.begin() + numSamples, 0.0f);
        std::fill(translateTap.begin(), translateTap.begin() + numSamples, 0.0f); // N33W: no clean band here
        for (auto* gain : { &listenClean, &listenAmp })
            gain->skip(numSamples);
        splitAmount.setTargetValue(safeDi ? 0.0f : 1.0f);
        if (splitAmount.isSmoothing() || splitAmount.getTargetValue() < 1.0f)
            for (int i = 0; i < numSamples; ++i)
            {
                const float s = splitAmount.getNextValue();
                io[i] = s > 0.0f ? dry[(size_t) i] + s * (io[i] - dry[(size_t) i]) : dry[(size_t) i];
            }
    }
    else
    {
        processSplit(io, numSamples);
    }
    cab.process(io, numSamples);
    // The clean band's cab bypass (High band placement) is delayed by the cab's own delay (a cab model trained at
    // another rate), as the amp band is. It is zero while the split isn't heard, so its tail still comes out.
    cleanBypassDelay.process(cleanBypass.data(), numSamples, cab.getBlockFade());
    juce::FloatVectorOperations::add(io, cleanBypass.data(), numSamples);

    // Gate: the gains line up with the audio through the slots' (inner resampler) latency.
    const int count = std::min(numSamples, detected.count);
    for (int i = 0; i < count; ++i)
        gateGains[(size_t) i] = 1.0f + gateAmount.getNextValue() * (detected.data[i] - 1.0f);
    gateApplier.setDelaySamples(amp.latencySamples() + cab.latencySamples());
    gateApplier.process(io, numSamples, { gateGains.data(), count });

    eq.process(io, numSamples);
    eqSpectrum.push(io, numSamples); // F2: the EQ page's spectrum, the EQ's output (lock-free, allocation-free)

    processTranslateAndListen(io, numSamples, count); // N33W: + Translate harmonics (gated), then X-ray

    // Fully in True DI the processed path isn't heard, so the NaN guard can't see it. A capture (or cab) that broke
    // meanwhile is quarantined here as the guard would, and the processed path's states are cleared, so nothing
    // non-finite is left to come back when True DI is released. The output (the dry path) isn't muted.
    if (trueDiOnly && !isSane(io, numSamples))
        resetProcessedPath();

    // True DI: the dry path, delayed as the reported latency says, crossfaded in.
    processTrueDiDelay(numSamples);
    if (trueDiHeard)
        for (int i = 0; i < numSamples; ++i)
        {
            // Fully in means the dry path alone (a NaN in the processed path must not reach it).
            const float t = trueDiAmount.getNextValue();
            io[i] = t >= 1.0f ? trueDry[(size_t) i] : io[i] + t * (trueDry[(size_t) i] - io[i]);
        }

    // Limiter on/off crossfades over 20 ms (while it fades the output can pass the ceiling). Fully off it is left out
    // and reset, so engaging starts from rest.
    limiterAmount.setTargetValue(limiterEnabled ? 1.0f : 0.0f);
    if (limiterAmount.isSmoothing())
    {
        std::copy(io, io + numSamples, limiterDry.begin());
        limiter.process(io, numSamples);
        raise(meters.limiterReductionDb, limiter.getLastBlockReductionDb());
        for (int i = 0; i < numSamples; ++i)
        {
            const float a = limiterAmount.getNextValue();
            io[i] = limiterDry[(size_t) i] + a * (io[i] - limiterDry[(size_t) i]);
        }
    }
    else if (limiterAmount.getTargetValue() > 0.0f)
    {
        limiter.process(io, numSamples);
        raise(meters.limiterReductionDb, limiter.getLastBlockReductionDb());
    }
    else
    {
        limiter.reset();
    }

    nanGuard.process(io, numSamples, chainReset);

    outputGain.process(io, numSamples);
    processPhonePreview(io, numSamples); // N33W: monitoring aid, after everything (runtime toggle, never saved)
    // Metered before the mute: while tuning silently the meters keep running (15 §5).
    raise(meters.outputPeakDb, peakDb(io, numSamples));
    muteGain.process(io, numSamples);
}

// Runs the split path around the amp slot and mixes its DI, amp band and (Whole rig) clean band into io for the cab,
// and leaves the clean band's cab bypass in cleanBypass (zero while the clean band isn't heard) for after the cab.
void Engine::processSplit(float* io, int numSamples)
{
    // Every path always runs, with the capture, so loading one, leaving Safe DI or changing mode crossfades into a warm
    // path.
    // Fizz Auto follows this block's cab as it is heard (F2): its bypass and swap fades, sample by sample, not the
    // requested bypass state (a bypass that waits for a swap's fade, or the fade itself, would otherwise play the fizz
    // with the cab still in).
    cab.beginBlock();
    cab.getWetWeights(cabWeights.data(), numSamples);
    split.setCabInPath(cab.isModelHeard(), cabWeights.data());
    // This block's slot occupant decides the mix (beginBlock() takes a posted capture now, so the mix and every ramp
    // start at this block's first sample however the host chunks): a capture load or clear (or Safe DI) ramps over
    // 20 ms, a mode, Blend or Level lock change over 40 ms.
    amp.beginBlock();
    const bool capturePresent = amp.hasActiveModel();
    const bool presenceChanged = capturePresent != lastCapturePresent || safeDi != lastSafeDi;
    lastCapturePresent = capturePresent;
    lastSafeDi = safeDi;
    const double rampSeconds = presenceChanged ? safeDiFadeSeconds : SplitPath::modeFadeSeconds;
    split.setMix(mixFor(capturePresent), (int) std::lround(rampSeconds * spec.sampleRate));
    // N13: the newest fitted table, the correction for this Split, slope and mode, with the manual controls over it.
    if (const auto* table = alignTables.takeNewest())
        alignTable = *table;
    const auto alignment = alignmentFor(splitSettings, true);
    split.setAlignment(alignment);
    publishAppliedAlignment(alignment);
    split.processPre(io, numSamples);
    amp.process(split.ampBand(), numSamples);
    split.processPost(numSamples, amp.getBlockFade());
    std::copy(split.translateTap(), split.translateTap() + numSamples, translateTap.begin()); // N33W

    // Mix. The cab is linear, so with w = Whole rig amount:
    //   cab(DI + amp + w clean) + (1 - w) clean
    // is the cab on the DI and the amp band at w = 0 and after the sum at w = 1, and every crossfade between them on one
    // cab instance. Each output already carries its mode weight, and a band at weight 0 is exactly 0.
    const float* di = split.diOut();
    const float* clean = split.cleanBand();
    const float* ampOut = split.ampOut();
    if (listenIsOff())
        for (int i = 0; i < numSamples; ++i)
        {
            const auto n = (size_t) i;
            const float w = wholeRigAmount.getNextValue();
            io[i] = di[n] + ampOut[n] + w * clean[n];
            cleanBypass[n] = (1.0f - w) * clean[n];
        }
    else
        // N33W: Solo Clean / Solo Amp (each band's listen gain). The DI output follows the clean band's gain: it carries
        // weight only in DI (no capture, DI mode, Safe DI), where it is the clean sound, so Solo Clean plays it and Solo
        // Amp is silent (ruled 2026-10-30); in the other modes it is exactly 0. A muted band is exactly 0.
        for (int i = 0; i < numSamples; ++i)
        {
            const auto n = (size_t) i;
            const float w = wholeRigAmount.getNextValue();
            const float gc = listenClean.getNextValue(), ga = listenAmp.getNextValue();
            const float c = gc > 0.0f ? gc * clean[n] : 0.0f;
            io[i] = (gc > 0.0f ? gc * di[n] : 0.0f) + (ga > 0.0f ? ga * ampOut[n] : 0.0f) + w * c;
            cleanBypass[n] = (1.0f - w) * c;
        }
    // The meter and the readout show only reduction that is applied (as the comp's): the detector also runs while Low
    // Glue is off.
    const bool glueApplied = split.isCleanHeard() && split.isGlueEnabled();
    if (glueApplied) // F3: gated like the readout (it read the detector at Low Glue 0 %)
        raise(meters.lowGlueGainReductionDb, split.getGlueGainReductionDb());
    // Peak-held like the comp's meter, but without a resetting reader, so any number of readers may load it: a UI timer
    // that samples one chunk in many (small host blocks) still sees every chunk's peak, and an oversized host block
    // reports the max of all its chunks.
    if (!glueApplied)
        lowGlueHold = {};
    else
    {
        lowGlueHold.currentMax = std::max(lowGlueHold.currentMax, split.getGlueGainReductionDb());
        lowGlueHold.samplesInCurrent += numSamples;
    }
    meters.lowGlueReductionDb.store(std::max(lowGlueHold.previousMax, lowGlueHold.currentMax), std::memory_order_relaxed);
    if (lowGlueHold.samplesInCurrent >= readoutHoldSamples)
        lowGlueHold = { lowGlueHold.currentMax, 0.0f, 0 };
    // Amp band not heard (DI, Safe DI, no capture): a capture that went non-finite (or ran away) must not leave it in
    // the amp band's filters, to trip the guard (and quarantine a healthy capture) when the band is heard again. The
    // capture itself stays: if it is still broken when the band returns, the NaN guard quarantines it then.
    if (!split.isAmpHeard() && !split.isPostCaptureSane(numSamples))
        split.resetPostCapture();
}

autoalign::Correction Engine::alignmentFor(const SplitParameters& p, bool latchSeeds) noexcept
{
    const bool blendMode = p.mode == Mode::blend;
    const auto selection = autoalign::select(alignTable, p.splitHz, p.lr4, blendMode);
    const double hz = autoalign::rotationHz(p.splitHz, blendMode);
    auto manual = p.align;
    if (latchSeeds)
    {
        // A session restore (resyncAlignManual()) takes the Manual flags as they are.
        if (const int generation = alignManualGeneration.load(); generation != seenManualGeneration)
        {
            seenManualGeneration = generation;
            rotateLatch = { manual.rotateAuto, false, manual.rotateDeg };
            delayLatch = { manual.delayAuto, false, manual.delayMs };
        }
        rotateParameterSeen.store(manual.rotateDeg);
        delayParameterSeen.store(manual.delayMs);
        // The seeds snap like the parameters, so the processor writes each at most once.
        namespace ids = umbriel::params;
        constexpr auto& rotateSpec = ids::registry[(size_t) ids::indexOf(ids::alignRotate)];
        constexpr auto& delaySpec = ids::registry[(size_t) ids::indexOf(ids::alignDelay)];
        const auto& fitted = selection.correction;
        latch(rotateLatch, manual.rotateAuto, manual.rotateDeg, { rotateSpec.step, rotateSpec.maxValue },
              [&] { return (float) autoalign::rotationDegrees(fitted, hz, spec.sampleRate); });
        latch(delayLatch, manual.delayAuto, manual.delayMs, { delaySpec.step, delaySpec.maxValue },
              [&] { return (float) std::clamp(fitted.cleanDelayMs, 0.0, autoalign::maxDelayMs); });
        rotateSeedValue.store(rotateLatch.seed);
        delaySeedValue.store(delayLatch.seed);
        seedGeneration.store(seenManualGeneration);
        rotateSeedPending.store(rotateLatch.latched);
        delaySeedPending.store(delayLatch.latched);
    }
    return autoalign::applyManual(selection.correction, manual, hz, spec.sampleRate);
}

Engine::AlignSeed Engine::getAlignSeed(bool rotate) const noexcept
{
    AlignSeed seed;
    seed.pending = (rotate ? rotateSeedPending : delaySeedPending).load();
    seed.generation = seedGeneration.load();
    seed.value = (rotate ? rotateSeedValue : delaySeedValue).load();
    return seed;
}

void Engine::publishAppliedAlignment(const autoalign::Correction& c) noexcept
{
    appliedAlignInvert.store(c.invertAmp, std::memory_order_relaxed);
    appliedAlignOnAmp.store(c.allpassOnAmp, std::memory_order_relaxed);
    appliedAlignApInvert.store(c.allpassInvert, std::memory_order_relaxed);
    appliedAlignType.store((int) c.allpass, std::memory_order_relaxed);
    appliedAlignDelayMs.store(c.cleanDelayMs, std::memory_order_relaxed);
    appliedAlignHz.store(c.allpassHz, std::memory_order_relaxed);
    appliedAlignQ.store(c.allpassQ, std::memory_order_relaxed);
    appliedAlignFading.store(split.isAlignmentFading(), std::memory_order_relaxed);
}

autoalign::Correction Engine::getAppliedAlignment() const noexcept
{
    autoalign::Correction c;
    c.invertAmp = appliedAlignInvert.load(std::memory_order_relaxed);
    c.allpassOnAmp = appliedAlignOnAmp.load(std::memory_order_relaxed);
    c.allpassInvert = appliedAlignApInvert.load(std::memory_order_relaxed);
    c.allpass = (autoalign::AllpassType) appliedAlignType.load(std::memory_order_relaxed);
    c.cleanDelayMs = appliedAlignDelayMs.load(std::memory_order_relaxed);
    c.allpassHz = appliedAlignHz.load(std::memory_order_relaxed);
    c.allpassQ = appliedAlignQ.load(std::memory_order_relaxed);
    return c;
}

ModeMix Engine::mixFor(bool capturePresent) const noexcept
{
    const bool heard = capturePresent && !safeDi;
    const auto mode = heard ? splitSettings.mode : Mode::di;
    const float gain = heard && splitSettings.levelLock
                           ? getLevelLockGains().gainFor(splitSettings.mode, splitSettings.blend)
                           : 1.0f;
    return ModeMix::make(mode, splitSettings.blend, splitSettings, gain, split.getMix());
}

void Engine::setLevelLockGains(const LevelLockGains& gains) noexcept
{
    constexpr auto points = (size_t) LevelLockGains::points;
    const auto sane = [](float g) { return std::isfinite(g) ? std::clamp(g, 0.0f, 16.0f) : 1.0f; };
    for (size_t i = 0; i < points; ++i)
    {
        levelLockGains[i].store(sane(gains.split[i]), std::memory_order_relaxed);
        levelLockGains[points + i].store(sane(gains.blend[i]), std::memory_order_relaxed);
    }
    levelLockGains[2 * points].store(sane(gains.amp), std::memory_order_relaxed);
    levelLockGains[2 * points + 1].store(sane(gains.di), std::memory_order_relaxed);
}

LevelLockGains Engine::getLevelLockGains() const noexcept
{
    constexpr auto points = (size_t) LevelLockGains::points;
    LevelLockGains gains;
    for (size_t i = 0; i < points; ++i)
    {
        gains.split[i] = levelLockGains[i].load(std::memory_order_relaxed);
        gains.blend[i] = levelLockGains[points + i].load(std::memory_order_relaxed);
    }
    gains.amp = levelLockGains[2 * points].load(std::memory_order_relaxed);
    gains.di = levelLockGains[2 * points + 1].load(std::memory_order_relaxed);
    return gains;
}

// Fully in True DI: what the NaN guard's chain reset does to the processed path (Comp, split, slots, EQ), leaving
// the dry path, the limiter and the input filters alone.
void Engine::resetProcessedPath() noexcept
{
    comp.reset();
    const bool ampQuarantined = amp.quarantine();
    const bool cabQuarantined = cab.quarantine();
    split.reset();
    cleanBypassDelay.reset();
    eq.reset();
    envFilter.reset(); // N33W
    translate.reset();
    xray.reset();
    // Flagged once per broken model, not per block: a runaway outside the slots is reset here every block it lasts.
    if (ampQuarantined || cabQuarantined)
        hiddenQuarantines.fetch_add(1, std::memory_order_relaxed);
}

// True DI's dry path is delayed by the slots' installed instances (ModelSlot::getInstalledDelay(): what
// getLatencySamples() counts), not by what they play this block, so a bypassed cab or a quarantined model doesn't
// move it. A change (a load or clear in either slot, or both) crossfades the two taps over the slots' fade, starting
// in the block the slot takes the new instance (so on an amp swap it matches the slot's own weights); a change that
// arrives during a fade starts when that fade ends.
void Engine::processTrueDiDelay(int numSamples) noexcept
{
    const double target = amp.getInstalledDelay() + cab.getInstalledDelay();
    if (!trueDiFade.fading && target != trueDiFade.to)
        trueDiFade = { trueDiFade.to, target, true, 0, amp.getFadeLength() };
    trueDiDelay.process(trueDry.data(), numSamples, trueDiFade);
    if (trueDiFade.fading)
    {
        trueDiFade.position += numSamples;
        if (trueDiFade.position >= trueDiFade.length)
            trueDiFade = { trueDiFade.to, trueDiFade.to, false, 0, trueDiFade.length };
    }
}

void Engine::ChainReset::reset() noexcept
{
    auto& e = engine;
    e.subHpf.reset();
    e.dcBlocker.reset();
    e.comp.reset();
    e.amp.quarantine();
    e.cab.quarantine();
    e.split.reset();
    e.cleanBypassDelay.reset();
    e.trueDiDelay.reset();
    e.eq.reset();
    e.limiter.reset();
    e.envFilter.reset(); // N33W
    e.translate.reset();
    e.xray.reset();
    e.phonePreview.reset();
}

// ---- N33W ---------------------------------------------------------------------------------------------------------

double Engine::compGainAtLoudestNoteDb(const CompParameters& c, double loudestNoteDb, double typicalDb) noexcept
{
    namespace cmp = umbriel::dsp::comp;
    using Curve = cmp::Engine;
    const double ratio = c.ratio >= umbriel::params::compRatioInfinity
                             ? Curve::limitRatio
                             : std::clamp((double) c.ratio, 1.0, cmp::Compressor::maxFiniteRatio);
    const double knee = std::clamp((double) c.kneeDb, 0.0, cmp::Compressor::maxKneeDb);
    const double amount = std::clamp((double) c.amountDb, 0.0, cmp::Compressor::maxAmountDb);
    const double thresholdRel = std::clamp(Curve::thresholdRelForGr(amount, ratio, knee),
                                           cmp::Compressor::minThresholdRelDb, cmp::Compressor::maxThresholdRelDb);
    const double grDb = -Curve::staticGainDb(0.0, thresholdRel, ratio, knee);
    const double makeupDb = c.autoGain ? -Curve::staticGainDb(typicalDb - loudestNoteDb, thresholdRel, ratio, knee) : 0.0;
    const double mix = std::clamp((double) c.mix, 0.0, 1.0);
    const double outputDb = std::clamp((double) c.outputDb, -cmp::Compressor::maxOutputDb, cmp::Compressor::maxOutputDb);
    const double gain = std::pow(10.0, outputDb / 20.0) * (mix * std::pow(10.0, (makeupDb - grDb) / 20.0) + 1.0 - mix);
    return 20.0 * std::log10(std::max(gain, 1.0e-6));
}

umbriel::dsp::envf::Calibration Engine::envelopeCalibrationFor(const Parameters& p) noexcept
{
    const double lowCut = p.env.settings.detectorLowCutHz;
    auto c = p.env.calibration.at(std::isfinite(lowCut) ? lowCut : 0.0);
    if (p.comp.enabled && !p.safeDi)
    {
        const size_t style = (size_t) std::clamp(p.comp.style, 0, 2);
        const double gainDb = compGainAtLoudestNoteDb(p.comp, p.loudestNoteDb[style], p.typicalDb[style]);
        c.audioDb += gainDb;
        if (p.env.detectorAfterComp)
        {
            c.smoothDb += gainDb;
            c.fastDb += gainDb;
        }
    }
    return c;
}

// Once per engine block, at its start: the listen gains' targets from the latest request (20 ms ramps).
void Engine::updateListenTargets() noexcept
{
    const auto mode = getListen();
    const int ramp = (int) std::lround(listenFadeSeconds * spec.sampleRate);
    listenClean.setTarget(mode == Listen::soloAmp ? 0.0f : 1.0f, ramp); // the clean band and the DI output
    listenTranslate.setTarget(mode == Listen::soloAmp ? 0.0f : 1.0f, ramp);
    listenAmp.setTarget(mode == Listen::soloClean ? 0.0f : 1.0f, ramp);
    listenXray.setTarget(mode == Listen::xray ? 1.0f : 0.0f, ramp);
}

bool Engine::listenIsOff() const noexcept
{
    for (const auto* gain : { &listenClean, &listenAmp })
        if (gain->isSmoothing() || gain->getTarget() != 1.0f)
            return false;
    return true;
}

// After Comp, before the split. Once off and faded out, the filter runs on a copy (it stays warm, so engaging never
// grabs) and the signal is left exactly as it was.
void Engine::processEnvelopeFilter(float* io, int numSamples) noexcept
{
    const float* detector = envSettings.detectorAfterComp ? nullptr : envDetector.data();
    if (!envSettings.enabled && envFilter.isFullyOff())
    {
        std::copy(io, io + numSamples, envScratch.begin());
        envFilter.process(envScratch.data(), detector, numSamples);
        return;
    }
    envFilter.process(io, detector, numSamples);
}

// After the Bass EQ: + Translate's harmonics (following the clean band's solo gain), then X-ray. Translate always runs
// (it stays warm); with Amount 0 and its gain at 0 nothing is added, so the output is bit-identical. The harmonics get
// the gate's gains (gateGains, still this block's), delayed by the tap's latency (the amp slot's, which the clean band's
// matched delay follows), as the summed signal got them, so the gate closes Translate too (ruled 2026-10-30); with the
// gate off those gains are exactly 1.
void Engine::processTranslateAndListen(float* io, int numSamples, int gateCount) noexcept
{
    const bool translateHeard = translateSettings.amount > 0.0f || translate.getAmountGain() > 0.0;
    translate.process(translateTap.data(), translateOut.data(), numSamples);
    translateGate.setDelaySamples(amp.latencySamples());
    translateGate.process(translateOut.data(), numSamples, { gateGains.data(), gateCount });
    if (translateHeard)
        for (int i = 0; i < numSamples; ++i)
            io[i] += listenTranslate.getNextValue() * translateOut[(size_t) i];
    else
        listenTranslate.skip(numSamples);

    if (listenXray.isSmoothing() || listenXray.getTarget() > 0.0f)
    {
        xray.setSplitHz(splitSettings.splitHz);
        for (int i = 0; i < numSamples; ++i)
        {
            const float band = xray.tick(io[i]);
            const float x = listenXray.getNextValue();
            io[i] = x >= 1.0f ? band : io[i] + x * (band - io[i]);
        }
    }
    else
    {
        xray.reset(); // re-entering starts from rest (under the 20 ms fade-in)
    }
}

// The output after the output gain. The simulation always runs on a copy, for the "audible on phone" estimate; while
// the toggle is on (or fading) the output crossfades to it.
void Engine::processPhonePreview(float* io, int numSamples) noexcept
{
    phoneAmount.setTarget(getPhonePreview() ? 1.0f : 0.0f, (int) std::lround(phoneFadeSeconds * spec.sampleRate));
    std::copy(io, io + numSamples, phoneScratch.begin());
    phonePreview.process(phoneScratch.data(), numSamples);
    if (phoneAmount.isSmoothing() || phoneAmount.getTarget() > 0.0f)
        for (int i = 0; i < numSamples; ++i)
        {
            const float a = phoneAmount.getNextValue();
            io[i] = a >= 1.0f ? phoneScratch[(size_t) i] : io[i] + a * (phoneScratch[(size_t) i] - io[i]);
        }
    phonePublishCountdown -= numSamples;
    if (phonePublishCountdown <= 0)
    {
        phoneAudibility.store((float) umbriel::dsp::translate::PhonePreview::toMeter(phonePreview.getAudibilityDb()),
                              std::memory_order_relaxed);
        phonePublishCountdown += (int) std::lround(phoneAudibilityPublishSeconds * spec.sampleRate);
    }
}
} // namespace engine
