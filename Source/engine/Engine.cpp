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
    gateDetector.prepare(rate, block);
    gateApplier.prepare(maxGateDelaySamples);
    applyParameters(initial);
    comp.prepare(rate, block);
    eq.prepare(rate, block);
    limiter.prepare(rate, block);
    nanGuard.prepare(rate, block);
    gateDetector.reset(); // settings jump to the initial ones

    captureAmount.reset(rate, safeDiFadeSeconds);
    captureAmount.setCurrentAndTargetValue(initial.safeDi ? 0.0f : 1.0f);
    gateAmount.reset(rate, gateFadeSeconds);
    gateAmount.setCurrentAndTargetValue(initial.gate.enabled ? 1.0f : 0.0f);
    dry.assign((size_t) block, 0.0f);
    gateGains.assign((size_t) block, 1.0f);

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

    eq.setSettings(p.eq);
    captureAmount.setTargetValue(p.safeDi ? 0.0f : 1.0f);
    limiterEnabled = p.limiterEnabled;
    bypassInputFilters = p.bypassInputFilters;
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
    calibrationGain.process(io, numSamples);
    if (!bypassInputFilters)
    {
        subHpf.process(io, numSamples);
        dcBlocker.process(io, numSamples);
    }
    raise(meters.inputPeakDb, peakDb(io, numSamples));

    // Taps, before compression.
    tuner.pushSamples(io, numSamples);
    const auto detected = gateDetector.process(io, numSamples);
    meters.gateOpen.store(gateDetector.isOpen(), std::memory_order_relaxed);

    comp.process(io, numSamples);
    // The detector also runs while Comp is off (so engaging never grabs); show only reduction that is applied.
    if (compActive)
        raise(meters.compGainReductionDb, comp.getBlockMaxGainReductionDb());

    // The capture keeps running under Safe DI, so switching back crossfades into a warm model.
    std::copy(io, io + numSamples, dry.begin());
    amp.process(io, numSamples);
    if (captureAmount.isSmoothing() || captureAmount.getTargetValue() < 1.0f)
        for (int i = 0; i < numSamples; ++i)
        {
            // Fully out means the DI alone: 0 * NaN is NaN, so a capture that blew up must not reach the mix.
            const float amount = captureAmount.getNextValue();
            io[i] = amount > 0.0f ? dry[(size_t) i] + amount * (io[i] - dry[(size_t) i]) : dry[(size_t) i];
        }
    cab.process(io, numSamples);

    // Gate: the gains line up with the audio through the slots' (inner resampler) latency.
    const int count = std::min(numSamples, detected.count);
    for (int i = 0; i < count; ++i)
        gateGains[(size_t) i] = 1.0f + gateAmount.getNextValue() * (detected.data[i] - 1.0f);
    gateApplier.setDelaySamples(amp.latencySamples() + cab.latencySamples());
    gateApplier.process(io, numSamples, { gateGains.data(), count });

    eq.process(io, numSamples);

    if (limiterEnabled)
    {
        limiter.process(io, numSamples);
        raise(meters.limiterReductionDb, limiter.getLastBlockReductionDb());
    }

    nanGuard.process(io, numSamples, chainReset);

    outputGain.process(io, numSamples);
    // Metered before the mute: while tuning silently the meters keep running (15 §5).
    raise(meters.outputPeakDb, peakDb(io, numSamples));
    muteGain.process(io, numSamples);
}

void Engine::ChainReset::reset() noexcept
{
    auto& e = engine;
    e.subHpf.reset();
    e.dcBlocker.reset();
    e.comp.reset();
    e.amp.quarantine();
    e.cab.quarantine();
    e.eq.reset();
    e.limiter.reset();
}
} // namespace engine
