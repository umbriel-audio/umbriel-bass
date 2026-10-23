// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <juce_audio_basics/juce_audio_basics.h>

#include "Block.h"

namespace engine
{
// A smoothed linear gain (20 ms ramps).
class GainBlock
{
public:
    void prepare(const EngineSpec& spec)
    {
        const float target = gain.getTargetValue();
        gain.reset(spec.sampleRate, 0.02);
        gain.setCurrentAndTargetValue(target);
    }

    void process(float* io, int numSamples)
    {
        if (!gain.isSmoothing())
        {
            juce::FloatVectorOperations::multiply(io, gain.getTargetValue(), numSamples);
            return;
        }
        for (int i = 0; i < numSamples; ++i)
            io[i] *= gain.getNextValue();
    }

    void reset() { gain.setCurrentAndTargetValue(gain.getTargetValue()); }
    int latencySamples() const { return 0; }

    void setTarget(float linearGain) { gain.setTargetValue(linearGain); }
    void snapTo(float linearGain) { gain.setCurrentAndTargetValue(linearGain); }

private:
    juce::SmoothedValue<float> gain { 1.0f };
};

static_assert(Block<GainBlock>);
} // namespace engine
