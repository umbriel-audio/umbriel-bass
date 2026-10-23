// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

// Synthetic nam::DSP models with exactly known behaviour, wrapped with NamModel::fromDsp(), so latency
// and resampling tests don't depend on the example models. None of them supports arbitrary sample
// rates, so a host rate other than modelRate goes through the resampler like a real .nam model.

#include <algorithm>
#include <memory>
#include <vector>

#include "NamModel.h"

namespace test_dsp
{
// y[n] = x[n]
class Identity : public nam::DSP
{
public:
    explicit Identity(double modelRate) : nam::DSP(1, 1, modelRate) {}
};

// y[n] = gain * x[n]
class Gain : public nam::DSP
{
public:
    Gain(double modelRate, float gainToUse) : nam::DSP(1, 1, modelRate), gain(gainToUse) {}

    void process(NAM_SAMPLE** input, NAM_SAMPLE** output, const int numFrames) override
    {
        for (int i = 0; i < numFrames; ++i)
            output[0][i] = gain * input[0][i];
    }

private:
    float gain;
};

// y[n] = x[n - delay], in model-rate samples. The history is allocated up front; process() doesn't allocate.
class Delay : public nam::DSP
{
public:
    Delay(double modelRate, int delaySamples)
        : nam::DSP(1, 1, modelRate), history((size_t) std::max(1, delaySamples), 0.0f), delay(delaySamples)
    {
    }

    void process(NAM_SAMPLE** input, NAM_SAMPLE** output, const int numFrames) override
    {
        for (int i = 0; i < numFrames; ++i)
        {
            const float x = input[0][i];
            if (delay == 0)
            {
                output[0][i] = x;
                continue;
            }
            output[0][i] = history[position];
            history[position] = x;
            position = (position + 1) % history.size();
        }
    }

private:
    std::vector<float> history;
    size_t position = 0;
    int delay;
};

inline std::unique_ptr<NamModel> identity(double modelRate)
{
    return NamModel::fromDsp(std::make_unique<Identity>(modelRate), "test identity");
}

inline std::unique_ptr<NamModel> gain(double modelRate, float gainToUse)
{
    return NamModel::fromDsp(std::make_unique<Gain>(modelRate, gainToUse), "test gain");
}

inline std::unique_ptr<NamModel> delay(double modelRate, int delaySamples)
{
    return NamModel::fromDsp(std::make_unique<Delay>(modelRate, delaySamples), "test delay");
}
} // namespace test_dsp
