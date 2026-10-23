// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <algorithm>
#include <cmath>
#include <cstring>
#include <stdexcept>
#include <vector>

// Linear-phase (Kaiser-windowed sinc) low-pass that runs before a decimating Lanczos stage. The Lanczos kernel
// is scaled to the input sample spacing, so on its own it lets everything between the output Nyquist and the
// input Nyquist fold back into the audio band. This keeps the band up to passbandFraction x the lower rate free of
// aliases: it passes that band flat and reaches full attenuation at (lower rate - pass edge), the lowest
// frequency that folds into it. What lies between may fold to above the pass edge (> 20 kHz), which keeps the
// filter short. When that stop edge is above the input Nyquist (e.g. 48 -> 44.1 kHz) no filter is needed.
// Being linear-phase, it adds exactly getLatencySamples() of delay.
//
// Threading: prepare() allocates (off the audio thread); process() and reset() are real-time safe.
class AntiAliasFilter
{
public:
    static constexpr double passbandFraction = 0.42; // of the lower (output) rate: 20.16 kHz at 48 kHz

    static double stopEdge(double outputRate) { return (1.0 - passbandFraction) * outputRate; }
    // Whether decimating sampleRate -> outputRate needs this filter to keep the passband alias-free.
    static bool isNeeded(double sampleRate, double outputRate)
    {
        return sampleRate > outputRate && stopEdge(outputRate) < 0.5 * sampleRate;
    }
    static constexpr double stopbandAttenuationDb = 80.0;

    void prepare(double sampleRate, double outputRate, int maxBlockSize)
    {
        if (!(outputRate > 0.0) || !isNeeded(sampleRate, outputRate) || maxBlockSize < 1)
            throw std::invalid_argument("Anti-alias filter needs a decimating rate pair and a positive block size");

        const double pi = 3.14159265358979323846;
        const double passHz = passbandFraction * outputRate;
        const double stopHz = stopEdge(outputRate);
        const double transition = 2.0 * pi * (stopHz - passHz) / sampleRate;
        const double a = stopbandAttenuationDb;
        const double beta = 0.1102 * (a - 8.7);

        // Kaiser's order estimate, rounded up to an odd length so the delay is a whole number of samples.
        int numTaps = (int) std::ceil((a - 8.0) / (2.285 * transition)) + 1;
        numTaps |= 1;

        const double cutoff = 0.5 * (passHz + stopHz) / sampleRate; // cycles per sample
        const int middle = numTaps / 2;
        taps.assign((size_t) numTaps, 0.0f);
        double sum = 0.0;
        std::vector<double> h((size_t) numTaps);
        for (int k = 0; k < numTaps; ++k)
        {
            const double m = k - middle;
            const double x = 2.0 * cutoff * m;
            const double sinc = m == 0 ? 1.0 : std::sin(pi * x) / (pi * x);
            const double r = m / (double) middle;
            const double window = besselI0(beta * std::sqrt(std::max(0.0, 1.0 - r * r))) / besselI0(beta);
            h[(size_t) k] = 2.0 * cutoff * sinc * window;
            sum += h[(size_t) k];
        }
        for (int k = 0; k < numTaps; ++k)
            taps[(size_t) k] = (float) (h[(size_t) k] / sum); // unity gain at DC

        maxBlock = maxBlockSize;
        history.assign((size_t) (numTaps - 1 + maxBlockSize), 0.0f);
    }

    void reset() { std::fill(history.begin(), history.end(), 0.0f); }

    int getLatencySamples() const { return taps.empty() ? 0 : (int) taps.size() / 2; }
    int getNumTaps() const { return (int) taps.size(); }

    // input may equal output. numSamples <= the prepared maxBlockSize.
    void process(const float* input, float* output, int numSamples)
    {
        const size_t numHistory = taps.size() - 1;
        float* const buffer = history.data();
        std::memcpy(buffer + numHistory, input, sizeof(float) * (size_t) numSamples);

        const float* const h = taps.data();
        const size_t numTaps = taps.size();
        for (int i = 0; i < numSamples; ++i)
        {
            const float* x = buffer + i;
            float acc = 0.0f;
            for (size_t k = 0; k < numTaps; ++k)
                acc += h[k] * x[k];
            output[i] = acc;
        }
        std::memmove(buffer, buffer + numSamples, sizeof(float) * numHistory);
    }

private:
    static double besselI0(double x)
    {
        double sum = 1.0, term = 1.0;
        for (int k = 1; k < 64; ++k)
        {
            term *= (x / (2.0 * k)) * (x / (2.0 * k));
            sum += term;
            if (term < 1.0e-12 * sum)
                break;
        }
        return sum;
    }

    std::vector<float> taps;
    std::vector<float> history;
    int maxBlock = 0;
};
