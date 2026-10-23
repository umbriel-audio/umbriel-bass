// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "Engine.h"

#include <algorithm>
#include <cmath>
#include <exception>

namespace engine
{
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
    outputGain.snapTo(initial.outputGain);
    amp.snapGainAmount(initial.normalize ? 1.0f : 0.0f);
    cab.snapGainAmount(0.0f);
    cab.setEnabled(initial.cabEnabled);

    inputGain.prepare(spec);
    outputGain.prepare(spec);
    amp.prepare(spec);
    cab.prepare(spec);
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

void Engine::process(float* io, int numHostSamples, const Parameters& parameters)
{
    if (!ready)
    {
        std::fill(io, io + numHostSamples, 0.0f);
        return;
    }

    inputGain.setTarget(parameters.inputGain);
    outputGain.setTarget(parameters.outputGain);
    amp.setGainAmount(parameters.normalize ? 1.0f : 0.0f);
    cab.setEnabled(parameters.cabEnabled);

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
    amp.process(io, numSamples);
    cab.process(io, numSamples);
    outputGain.process(io, numSamples);
}
} // namespace engine
