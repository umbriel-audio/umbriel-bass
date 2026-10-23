// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

// Deterministic test signals and measurements for the audio tests. Deliberately independent of the
// plugin's own code (e.g. RealtimeResampler's latency calibration), so a bug there can't hide here.

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

namespace test_signals
{
constexpr double pi = 3.14159265358979323846;

inline std::vector<float> impulse(size_t length, size_t position, float amplitude = 1.0f)
{
    std::vector<float> signal(length, 0.0f);
    if (position < length)
        signal[position] = amplitude;
    return signal;
}

inline std::vector<float> sine(double sampleRate, double frequency, size_t length, float amplitude = 0.5f)
{
    std::vector<float> signal(length);
    for (size_t i = 0; i < length; ++i)
        signal[i] = (float) (amplitude * std::sin(2.0 * pi * frequency * (double) i / sampleRate));
    return signal;
}

// Exponential sine sweep from f0 to f1 Hz.
inline std::vector<float> logSweep(double sampleRate, double f0, double f1, size_t length, float amplitude = 0.5f)
{
    std::vector<float> signal(length);
    const double seconds = (double) length / sampleRate;
    const double k = std::log(f1 / f0);
    for (size_t i = 0; i < length; ++i)
    {
        const double t = (double) i / sampleRate;
        signal[i] = (float) (amplitude * std::sin(2.0 * pi * f0 * seconds / k * (std::exp(t / seconds * k) - 1.0)));
    }
    return signal;
}

// White noise (fixed-seed LCG) low-passed below cutoffHz with a Blackman-windowed sinc, so it survives
// resampling to any rate whose Nyquist is above cutoffHz.
inline std::vector<float> bandLimitedNoise(double sampleRate, double cutoffHz, size_t length, std::uint32_t seed = 1)
{
    const double fc = cutoffHz / sampleRate;
    const int half = (int) std::ceil(4.0 / fc);
    std::vector<double> kernel((size_t) (2 * half + 1));
    for (int k = -half; k <= half; ++k)
    {
        const double x = 2.0 * fc * k;
        const double sinc = k == 0 ? 1.0 : std::sin(pi * x) / (pi * x);
        const double w = 2.0 * pi * (k + half) / (2.0 * half);
        kernel[(size_t) (k + half)] = 2.0 * fc * sinc * (0.42 - 0.5 * std::cos(w) + 0.08 * std::cos(2.0 * w));
    }

    std::vector<float> white(length + kernel.size());
    for (auto& s : white)
    {
        seed = seed * 1664525u + 1013904223u;
        s = (float) ((double) seed / 4294967296.0 * 2.0 - 1.0);
    }

    std::vector<float> signal(length);
    for (size_t i = 0; i < length; ++i)
    {
        double sum = 0.0;
        for (size_t k = 0; k < kernel.size(); ++k)
            sum += kernel[k] * white[i + k];
        signal[i] = (float) sum;
    }
    return signal;
}

inline double rms(const std::vector<float>& samples, size_t from = 0, size_t to = SIZE_MAX)
{
    to = std::min(to, samples.size());
    double sum = 0.0;
    for (size_t i = from; i < to; ++i)
        sum += (double) samples[i] * samples[i];
    return to > from ? std::sqrt(sum / (double) (to - from)) : 0.0;
}

struct DelayEstimate
{
    double delay = 0.0;       // samples, sub-sample via a parabola through the correlation peak
    double correlation = 0.0; // normalised peak correlation; ~1 when output is a delayed, scaled input
};

// Delay of `output` relative to `input`, searched over lags 0..maxLag.
inline DelayEstimate estimateDelay(const std::vector<float>& input, const std::vector<float>& output, int maxLag)
{
    std::vector<double> c((size_t) maxLag + 1, 0.0);
    for (int lag = 0; lag <= maxLag; ++lag)
    {
        double sum = 0.0;
        for (size_t i = 0; i + (size_t) lag < output.size() && i < input.size(); ++i)
            sum += (double) input[i] * output[i + (size_t) lag];
        c[(size_t) lag] = sum;
    }

    const auto peak = (size_t) (std::max_element(c.begin(), c.end()) - c.begin());
    DelayEstimate result;
    result.delay = (double) peak;
    if (peak > 0 && peak < (size_t) maxLag)
    {
        const double curvature = c[peak - 1] - 2.0 * c[peak] + c[peak + 1];
        if (curvature < 0.0)
            result.delay += 0.5 * (c[peak - 1] - c[peak + 1]) / curvature;
    }

    double inputEnergy = 0.0, outputEnergy = 0.0;
    for (size_t i = 0; i < input.size() && i + peak < output.size(); ++i)
    {
        inputEnergy += (double) input[i] * input[i];
        outputEnergy += (double) output[i + peak] * output[i + peak];
    }
    result.correlation = inputEnergy > 0.0 && outputEnergy > 0.0 ? c[peak] / std::sqrt(inputEnergy * outputEnergy) : 0.0;
    return result;
}
} // namespace test_signals
