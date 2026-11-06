// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "ModelSlot.h"

#include <algorithm>
#include <cmath>
#include <exception>

namespace engine
{
ModelSlot::~ModelSlot()
{
    delete mailbox.exchange(nullptr);
    delete poisoned.exchange(nullptr);
    delete active;
    delete outgoing;
    delete held;
}

void ModelSlot::prepare(const EngineSpec& spec)
{
    // Audio is stopped, so do now what the audio thread would have done, deleting here instead of retiring.
    if (auto* next = mailbox.exchange(nullptr, std::memory_order_acq_rel))
    {
        delete active;
        active = next;
    }
    delete outgoing;
    outgoing = nullptr;
    delete held;
    held = nullptr;
    // A quarantined model comes back (it is re-prepared, i.e. reset, below) unless the slot has moved on.
    if (auto* quarantined = poisoned.exchange(nullptr, std::memory_order_acq_rel))
    {
        if (active == nullptr)
            active = quarantined;
        else
            delete quarantined;
    }
    activeSilenced = false;
    blockBegun = false;
    fading = false;
    fadingFlag = false;
    holdingFlag = false;
    heardEnabled = enabled;
    enableFading = false;

    const auto size = (size_t) std::max(1, spec.maxBlockSize);
    dry.assign(size, 0.0f);
    faded.assign(size, 0.0f);
    modelOut.assign(size, 0.0f);
    amounts.assign(size, 0.0f);
    fadeLength = std::max(1, (int) std::lround(fadeSeconds * spec.sampleRate));

    const float amount = gainAmount.getTargetValue();
    gainAmount.reset(spec.sampleRate, 0.02);
    gainAmount.setCurrentAndTargetValue(amount);

    if (active != nullptr && active->model != nullptr)
    {
        try
        {
            active->model->prepare(spec.sampleRate, spec.maxBlockSize);
        }
        catch (const std::exception&)
        {
            delete active;
            active = nullptr;
        }
    }
    installedDelay = delayOf(active);
    blockFade = { 0.0, installedDelay, false, 0, fadeLength };
}

void ModelSlot::reset()
{
    if (fading)
        endFade();
    heardEnabled = enabled;
    enableFading = false;
}

double ModelSlot::delayOf(const SlotInstance* instance)
{
    if (instance == nullptr || instance->model == nullptr)
        return 0.0;
    const auto* resampler = instance->model->getResampler();
    return resampler != nullptr ? resampler->getMeasuredDelay() : 0.0;
}

int ModelSlot::latencySamples() const
{
    return active != nullptr && active->model != nullptr ? active->model->getLatencySamples() : 0;
}

void ModelSlot::post(std::unique_ptr<SlotInstance> next)
{
    // The audio thread takes the mailbox with an exchange too, so a replaced instance was never seen by it.
    delete mailbox.exchange(next.release(), std::memory_order_acq_rel);
}

void ModelSlot::pickUp()
{
    auto* next = mailbox.exchange(nullptr, std::memory_order_acq_rel);
    if (next == nullptr)
        return;
    outgoing = active;
    if (activeSilenced)
    {
        // A silenced (poisoned) model is never faded from: retire it now and fade in from passthrough.
        // pickUp() only runs with nothing held, so `held` is free.
        if (outgoing != nullptr && !retireQueue.push(outgoing))
            held = outgoing;
        holdingFlag.store(held != nullptr, std::memory_order_relaxed);
        outgoing = nullptr;
        activeSilenced = false;
    }
    active = next;
    installedDelay = delayOf(next); // kept through bypass and quarantine, like the reported latency
    fading = true;
    fadePosition = 0;
    fadingFlag.store(true, std::memory_order_relaxed);
    swaps.fetch_add(1, std::memory_order_relaxed);
}

void ModelSlot::endFade()
{
    fading = false;
    fadingFlag.store(false, std::memory_order_relaxed);
    if (outgoing != nullptr)
    {
        if (!retireQueue.push(outgoing))
            held = outgoing; // never free here; retried every block
        outgoing = nullptr;
    }
    holdingFlag.store(held != nullptr, std::memory_order_relaxed);
}

bool ModelSlot::quarantine() noexcept
{
    if (fading)
        endFade(); // the outgoing instance retires as usual (it may be poisoned too; it was leaving anyway)
    if (active == nullptr || active->model == nullptr || activeSilenced)
        return false;

    SlotInstance* expected = nullptr;
    if (poisoned.compare_exchange_strong(expected, active, std::memory_order_acq_rel))
        active = nullptr;
    else
        activeSilenced = true;
    quarantines.fetch_add(1, std::memory_order_relaxed);
    return true;
}

void ModelSlot::render(const SlotInstance* instance, const float* input, float* output, int numSamples)
{
    if (instance == nullptr || instance->model == nullptr)
    {
        if (input != output)
            std::copy(input, input + numSamples, output);
        return;
    }

    instance->model->process(input, modelOut.data(), numSamples);
    const float gain = instance->gain;
    for (int i = 0; i < numSamples; ++i)
        output[i] = modelOut[(size_t) i] * (1.0f + amounts[(size_t) i] * (gain - 1.0f));
}

void ModelSlot::process(float* io, int numSamples)
{
    beginBlock();
    blockBegun = false;

    for (int i = 0; i < numSamples; ++i)
        amounts[(size_t) i] = gainAmount.getNextValue();

    processBlock(io, numSamples);
}

void ModelSlot::beginBlock()
{
    if (blockBegun)
        return;
    blockBegun = true;

    // A model silenced while the poisoned mailbox was full goes there as soon as it's free, so it gets reset too.
    if (activeSilenced)
    {
        SlotInstance* expected = nullptr;
        if (poisoned.compare_exchange_strong(expected, active, std::memory_order_acq_rel))
        {
            active = nullptr;
            activeSilenced = false;
        }
    }
    if (held != nullptr && retireQueue.push(held))
    {
        held = nullptr;
        holdingFlag.store(false, std::memory_order_relaxed);
    }
    // A bypass waiting for a swap's fade to end goes next: taking another swap now could hold it off indefinitely.
    const bool bypassWaiting = heardEnabled && !enabled;
    if (!fading && !enableFading && !bypassWaiting && held == nullptr)
        pickUp();

    // Bypass on/off crossfades over the slot's fade, one transition at a time: one that arrives during a swap starts
    // when the swap's fade ends (before any newer swap), and a swap posted during a bypass fade is taken when it ends.
    // F2: decided here (not in process()), so getWetWeights() knows this block's transition before process() runs.
    if (enabled != heardEnabled && !enableFading)
    {
        if (fading && !heardEnabled)
            endFade(); // taken while bypassed: nothing was heard of it
        if (!fading)
        {
            heardEnabled = enabled;
            enableFading = true;
            enablePosition = 0;
        }
    }
}

bool ModelSlot::isModelHeard() const noexcept
{
    return heardEnabled && hasActiveModel();
}

void ModelSlot::getWetWeights(float* dest, int numSamples) const noexcept
{
    const bool activePlays = hasActiveModel();
    const double step = juce::MathConstants<double>::pi / fadeLength;
    // The raised-cosine law processBlock() plays.
    const auto ramp = [&](int position)
    { return position >= fadeLength ? 1.0f : (float) (0.5 - 0.5 * std::cos(step * position)); };
    if (!heardEnabled && !enableFading)
    {
        std::fill(dest, dest + numSamples, 0.0f); // bypassed (a swap completes at once)
        return;
    }
    if (enableFading)
    {
        for (int i = 0; i < numSamples; ++i)
        {
            const float r = ramp(enablePosition + i);
            dest[i] = activePlays ? (heardEnabled ? r : 1.0f - r) : 0.0f;
        }
        return;
    }
    if (!fading)
    {
        std::fill(dest, dest + numSamples, activePlays ? 1.0f : 0.0f);
        return;
    }
    const bool outgoingPlays = outgoing != nullptr && outgoing->model != nullptr;
    for (int i = 0; i < numSamples; ++i)
    {
        const float w = ramp(fadePosition + i);
        dest[i] = (outgoingPlays ? 1.0f - w : 0.0f) + (activePlays ? w : 0.0f);
    }
}

void ModelSlot::processBlock(float* io, int numSamples)
{
    if (!heardEnabled && !enableFading)
    {
        // Bypassed: nothing to fade between, so a swap completes at once.
        if (fading)
            endFade();
        blockFade = { 0.0, 0.0, false, 0, fadeLength };
        return;
    }

    if (enableFading)
    {
        // No swap fade runs now: the active instance against passthrough, raised-cosine weights summing to one.
        const double wetDelay = activeSilenced ? 0.0 : delayOf(active);
        blockFade = heardEnabled ? umbriel::dsp::MatchedDelay::Fade { 0.0, wetDelay, true, enablePosition, fadeLength }
                                 : umbriel::dsp::MatchedDelay::Fade { wetDelay, 0.0, true, enablePosition, fadeLength };
        std::copy(io, io + numSamples, dry.begin());
        if (!activeSilenced)
            render(active, dry.data(), io, numSamples);
        const double step = juce::MathConstants<double>::pi / fadeLength;
        for (int i = 0; i < numSamples; ++i)
        {
            const int position = enablePosition + i;
            const float r = position >= fadeLength ? 1.0f : (float) (0.5 - 0.5 * std::cos(step * position));
            const float w = heardEnabled ? r : 1.0f - r;
            io[i] = dry[(size_t) i] + w * (io[i] - dry[(size_t) i]);
        }
        enablePosition += numSamples;
        if (enablePosition >= fadeLength)
            enableFading = false;
        return;
    }

    if (!fading)
    {
        blockFade = { 0.0, activeSilenced ? 0.0 : delayOf(active), false, 0, fadeLength };
        if (!activeSilenced)
            render(active, io, io, numSamples);
        return;
    }

    blockFade = { delayOf(outgoing), delayOf(active), true, fadePosition, fadeLength };
    // Both instances run on the same input; raised-cosine weights sum to one.
    std::copy(io, io + numSamples, dry.begin());
    render(active, dry.data(), io, numSamples);
    render(outgoing, dry.data(), faded.data(), numSamples);
    const double step = juce::MathConstants<double>::pi / fadeLength;
    for (int i = 0; i < numSamples; ++i)
    {
        const int position = fadePosition + i;
        const float w = position >= fadeLength ? 1.0f : (float) (0.5 - 0.5 * std::cos(step * position));
        io[i] = faded[(size_t) i] + w * (io[i] - faded[(size_t) i]);
    }

    fadePosition += numSamples;
    if (fadePosition >= fadeLength)
        endFade();
}
} // namespace engine
