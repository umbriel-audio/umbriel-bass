// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

// Measures model CPU as a percentage of one core: the time NamModel::process takes for a stretch of
// audio, divided by that audio's duration. Also the envelope filter block (each Sound), the same way. Not a gate
// (timings are machine-dependent), just a number to compare builds with.
// Run: UmbrielBassBench [blockSize] [seconds]   (defaults: 64, 10)

#include <algorithm>
#include <cmath>
#include <iostream>
#include <stdexcept>
#include <utility>
#include <vector>

#include <juce_core/juce_core.h>

#include "NamModel.h"
#include "dsp/EnvelopeFilter.h"

namespace
{
constexpr double sampleRate = 48000.0;
constexpr int repeats = 5;

#if defined(__AVX2__)
constexpr const char* arch = "AVX2";
#else
constexpr const char* arch = "baseline SIMD (no AVX2)";
#endif

std::vector<float> bassSignal(double rate, double seconds)
{
    std::vector<float> signal((size_t) (rate * seconds));
    const double twoPi = juce::MathConstants<double>::twoPi;
    for (size_t i = 0; i < signal.size(); ++i)
    {
        const double t = (double) i / rate;
        const double envelope = std::exp(-std::fmod(t, 0.5) * 6.0);
        signal[i] = (float) (envelope * (0.3 * std::sin(twoPi * 41.2 * t) + 0.15 * std::sin(twoPi * 82.4 * t)));
    }
    return signal;
}

double processSeconds(NamModel& model, const std::vector<float>& input, std::vector<float>& output, int blockSize)
{
    const auto start = juce::Time::getHighResolutionTicks();
    for (size_t position = 0; position < input.size(); position += (size_t) blockSize)
    {
        const int n = (int) std::min<size_t>((size_t) blockSize, input.size() - position);
        model.process(input.data() + position, output.data() + position, n);
    }
    return juce::Time::highResolutionTicksToSeconds(juce::Time::getHighResolutionTicks() - start);
}

// Best of several runs, as a percentage of real time; the minimum is the least noisy estimate.
double measureCpuPercent(const juce::File& file, bool lite, int blockSize, double seconds)
{
    auto model = NamModel::load(file);
    model->prepare(sampleRate, blockSize);
    if (lite)
    {
        auto* slimmable = model->getSlimmable();
        if (slimmable == nullptr)
            throw std::runtime_error(file.getFileName().toStdString() + " has no Lite size");
        slimmable->SetSlimmableSize(0.0);
    }

    const auto input = bassSignal(sampleRate, seconds);
    std::vector<float> output(input.size());
    processSeconds(*model, input, output, blockSize); // warm-up

    double best = 1.0e9;
    for (int i = 0; i < repeats; ++i)
        best = std::min(best, processSeconds(*model, input, output, blockSize));
    return 100.0 * best / seconds;
}

// The envelope filter on the bass signal (detector = the same signal), one Sound as shipped, best of several runs.
double measureEnvelopeFilterCpuPercent(umbriel::dsp::envf::Sound sound, int blockSize, double seconds)
{
    namespace envf = umbriel::dsp::envf;
    envf::EnvelopeFilter filter;
    filter.setSettings(envf::soundDefaults(sound));
    filter.prepare(sampleRate, blockSize);
    const auto input = bassSignal(sampleRate, seconds);
    std::vector<float> io(input.size());
    const auto run = [&]
    {
        std::copy(input.begin(), input.end(), io.begin());
        const auto start = juce::Time::getHighResolutionTicks();
        for (size_t position = 0; position < io.size(); position += (size_t) blockSize)
        {
            const int n = (int) std::min<size_t>((size_t) blockSize, io.size() - position);
            filter.process(io.data() + position, input.data() + position, n);
        }
        return juce::Time::highResolutionTicksToSeconds(juce::Time::getHighResolutionTicks() - start);
    };
    run(); // warm-up
    double best = 1.0e9;
    for (int i = 0; i < repeats; ++i)
        best = std::min(best, run());
    if (!std::isfinite(io.back()))
        throw std::runtime_error("the envelope filter produced a non-finite sample");
    return 100.0 * best / seconds;
}
} // namespace

int main(int argc, char* argv[])
{
    const int blockSize = argc > 1 ? juce::jmax(1, juce::String(argv[1]).getIntValue()) : 64;
    const double seconds = argc > 2 ? juce::jmax(1.0, juce::String(argv[2]).getDoubleValue()) : 10.0;
    const juce::File a2 = juce::File(UMBRIEL_EXAMPLE_MODELS).getChildFile("A2.nam");

    std::cout << "A2 example model, 48 kHz, block " << blockSize << ", " << seconds << " s x " << repeats
              << " runs (best), " << arch << std::endl;
    try
    {
        for (const bool lite : { false, true })
            std::cout << (lite ? "A2-Lite: " : "A2-Full: ")
                      << juce::String(measureCpuPercent(a2, lite, blockSize, seconds), 2) << "% of one core" << std::endl;
        namespace envf = umbriel::dsp::envf;
        for (const auto [sound, name] : { std::pair { envf::Sound::funk, "Funk" }, std::pair { envf::Sound::growl, "Growl" },
                                          std::pair { envf::Sound::tuba, "Tuba" }, std::pair { envf::Sound::subtle, "Subtle" } })
            std::cout << "Envelope filter (" << name << "): "
                      << juce::String(measureEnvelopeFilterCpuPercent(sound, blockSize, seconds), 3) << "% of one core"
                      << std::endl;
    }
    catch (const std::exception& e)
    {
        std::cerr << "Benchmark failed: " << e.what() << std::endl;
        return 1;
    }
    return 0;
}
