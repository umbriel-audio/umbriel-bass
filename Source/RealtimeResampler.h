// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <memory>
#include <numeric>
#include <stdexcept>
#include <vector>

#include "IPlugResampler.h"
#include "engine/AntiAliasFilter.h"

// Runs a mono block function at another sample rate: host -> model rate -> host, using the two Lanczos
// (A = 12) stages from AudioDSPTools. A decimating stage is preceded by an AntiAliasFilter where needed, since
// the Lanczos kernel keeps the input-rate cutoff and would otherwise fold content above the output Nyquist back. Replaces dsp::ResamplingContainer, which on the audio thread can
// throw, writes to std::cerr when it underruns, calls through std::function, and reports its warm-up
// sample count as latency rather than the actual delay.
//
// Threading: prepare() validates everything, allocates, primes and measures the latency; it must run
// off the audio thread and throws std::invalid_argument for settings it can't run safely.
// process() never allocates, locks, throws or prints.
class RealtimeResampler
{
public:
    static constexpr size_t lanczosA = 12;
    using Lanczos = dsp::LanczosResampler<float, 1, lanczosA>;

    // Largest host chunk pushed at once; longer blocks are split, so the fixed Lanczos ring buffer and
    // its 32-bit phase counters stay bounded whatever block size the host prepares.
    static constexpr int maxChunkSize = 4096;
    // LanczosResampler's ring buffer length (its kBufferSize is private).
    static constexpr int lanczosBufferSize = 131072;

    // primeOutputs is the number of output samples the downsampler can deliver from warm-up silence alone.
    // The default margin of one model sample's worth of host samples is what keeps process() from
    // underrunning; tests pass 0 to exercise the underrun branch.
    static constexpr int defaultPriming = -1;

    void prepare(double hostSampleRate, double modelSampleRate, int maxBlockSize, int primeOutputs = defaultPriming)
    {
        if (!std::isfinite(hostSampleRate) || !std::isfinite(modelSampleRate) || hostSampleRate < 1000.0
            || modelSampleRate < 1000.0 || hostSampleRate > 1.0e6 || modelSampleRate > 1.0e6)
            throw std::invalid_argument("Unsupported sample rate for resampling");
        if (maxBlockSize < 1)
            throw std::invalid_argument("Block size must be positive");

        // The Lanczos phases are exact rationals of whole-number rates (fractional rates would be truncated,
        // with a std::cerr warning), so round here.
        hostRate = std::round(hostSampleRate);
        modelRate = std::round(modelSampleRate);
        const double ratio = hostRate / modelRate;
        if (ratio > 8.0 || ratio < 1.0 / 8.0)
            throw std::invalid_argument("Host and model sample rates are too far apart to resample");

        maxChunk = std::min(maxBlockSize, maxChunkSize);
        maxModelBlock = (int) std::ceil(maxChunk / ratio) + 2;
        if (primeOutputs < 0)
            primeOutputs = 1 + (int) std::ceil(ratio);

        // Backlog bound: the filter's history plus priming, in samples of each stage's input rate.
        const int backlog = 4 * ((int) lanczosA + 2) * (int) std::ceil(std::max(ratio, 1.0 / ratio)) + 4 * primeOutputs;
        if (maxChunk + backlog > lanczosBufferSize / 2 || maxModelBlock + backlog > lanczosBufferSize / 2)
            throw std::invalid_argument("Block too large for the resampler's buffer");

        // Phase numerators are `long` (32 bits on Windows) and grow by the other rate's reduced
        // numerator per pushed sample until the per-chunk renormalisation.
        const auto host = (std::int64_t) hostRate;
        const auto model = (std::int64_t) modelRate;
        const std::int64_t g = std::gcd(host, model);
        const std::int64_t limit = std::int64_t { 1 } << 30;
        if ((maxChunk + backlog) * (model / g) > limit || (maxModelBlock + backlog) * (host / g) > limit)
            throw std::invalid_argument("Sample rate ratio would overflow the resampler's phase counters");

        // Anti-alias low-pass ahead of whichever stage decimates (only where folding could reach the audio band).
        filterHostSide = AntiAliasFilter::isNeeded(hostRate, modelRate);
        filterModelSide = AntiAliasFilter::isNeeded(modelRate, hostRate);
        if (filterHostSide)
            hostSideFilter.prepare(hostRate, modelRate, maxChunk);
        if (filterModelSide)
            modelSideFilter.prepare(modelRate, hostRate, maxModelBlock);
        filtered.assign((size_t) maxChunk, 0.0f);

        modelIn.assign((size_t) maxModelBlock, 0.0f);
        modelOut.assign((size_t) maxModelBlock, 0.0f);
        priming = primeOutputs;

        // Measure the true end-to-end delay with an identity model on a fresh stream, then start the real
        // stream from the identical state, so the delay it reports is the delay it has.
        startStream();
        measuredDelay = measureDelay();
        latency = (int) std::lround(measuredDelay);
        startStream();
    }

    // Audio thread. modelFn(float* in, float* out, int numFrames) processes at the model rate, with
    // numFrames <= getMaxModelBlockSize().
    template <typename ModelFn>
    void process(const float* input, float* output, int numFrames, ModelFn&& modelFn)
    {
        float* modelInPtr[] = { modelIn.data() };
        float* modelOutPtr[] = { modelOut.data() };

        for (int start = 0; start < numFrames; start += maxChunk)
        {
            const int n = std::min(maxChunk, numFrames - start);
            float* in[] = { const_cast<float*>(input) + start };
            if (filterHostSide)
            {
                hostSideFilter.process(input + start, filtered.data(), n);
                in[0] = filtered.data();
            }
            float* out[] = { output + start };

            toModel->PushBlock(in, (size_t) n);
            while (toModel->GetNumSamplesRequiredFor(1) == 0)
            {
                const size_t got = toModel->PopBlock(modelInPtr, (size_t) maxModelBlock);
                if (got == 0)
                    break;
                modelFn(modelIn.data(), modelOut.data(), (int) got);
                if (filterModelSide)
                    modelSideFilter.process(modelOut.data(), modelOut.data(), (int) got);
                fromModel->PushBlock(modelOutPtr, got);
            }

            const auto produced = (int) fromModel->PopBlock(out, (size_t) n);
            if (produced < n)
            {
                // Unreachable with the default priming (tested); hold the last sample rather than leave junk.
                underruns.fetch_add(1, std::memory_order_relaxed);
                const float last = produced > 0 ? out[0][produced - 1] : 0.0f;
                std::fill(out[0] + produced, out[0] + n, last);
            }

            toModel->RenormalizePhases();
            fromModel->RenormalizePhases();
        }
    }

    // The measured host->model->host delay in host samples, rounded; this is what gets reported to the host.
    int getLatencySamples() const { return latency; }
    double getMeasuredDelay() const { return measuredDelay; }
    // The model-rate block size modelFn can receive; the model must be prepared for it.
    int getMaxModelBlockSize() const { return maxModelBlock; }
    int getUnderrunCount() const { return underruns.load(std::memory_order_relaxed); }
    // Silence pushed at warm-up: what ResamplingContainer::GetLatency() reported. Not the delay.
    int getWarmUpSamples() const { return warmUpSamples; }

private:
    void startStream()
    {
        // The first Lanczos constructed fills its shared static tables behind a plain bool; doing that inside
        // a function-local static makes it safe when two instances are prepared on different threads.
        [[maybe_unused]] static const bool tablesReady = [] { return std::make_unique<Lanczos>(48000.0f, 44100.0f) != nullptr; }();

        hostSideFilter.reset();
        modelSideFilter.reset();
        toModel = std::make_unique<Lanczos>((float) hostRate, (float) modelRate);
        fromModel = std::make_unique<Lanczos>((float) modelRate, (float) hostRate);
        underruns = 0;
        warmUpSamples = 0;
        if (priming <= 0)
            return;

        // Warm up with silence (a model is assumed silent for silent input) so the first real block can
        // already deliver all its output.
        const size_t modelSamples = fromModel->GetNumSamplesRequiredFor((size_t) priming);
        size_t hostSamples = toModel->GetNumSamplesRequiredFor(modelSamples);
        warmUpSamples = (int) hostSamples;

        std::vector<float> zeros((size_t) std::max(maxChunk, maxModelBlock), 0.0f);
        float* zeroPtr[] = { zeros.data() };
        float* modelInPtr[] = { modelIn.data() };
        while (hostSamples > 0)
        {
            const size_t n = std::min(hostSamples, (size_t) maxChunk);
            toModel->PushBlock(zeroPtr, n);
            hostSamples -= n;
        }
        for (size_t moved = 0; moved < modelSamples;)
        {
            const size_t got = toModel->PopBlock(modelInPtr, std::min((size_t) maxModelBlock, modelSamples - moved));
            if (got == 0)
                throw std::runtime_error("Resampler warm-up produced too few samples");
            fromModel->PushBlock(zeroPtr, got);
            moved += got;
        }
        toModel->RenormalizePhases();
        fromModel->RenormalizePhases();
    }

    double measureDelay()
    {
        // A band-limited pulse (windowed sinc below both Nyquists) through an identity model, located by
        // cross-correlation with a parabolic sub-sample peak.
        const double ratio = hostRate / modelRate;
        const double cutoff = 0.4 * std::min(1.0, 1.0 / ratio); // cycles per host sample
        const int half = 32 * (int) std::ceil(std::max(1.0, ratio));
        const int maxLag = 8 * ((int) lanczosA + 2) * (int) std::ceil(std::max(1.0, ratio)) + 4 * priming + 64
                           + (filterHostSide ? hostSideFilter.getLatencySamples() : 0)
                           + (filterModelSide ? (int) std::ceil(modelSideFilter.getLatencySamples() * ratio) : 0);

        std::vector<float> pulse((size_t) (2 * half + 1));
        for (int k = 0; k <= 2 * half; ++k)
        {
            const double x = 2.0 * cutoff * (k - half);
            const double sinc = x == 0.0 ? 1.0 : std::sin(3.14159265358979323846 * x) / (3.14159265358979323846 * x);
            const double w = 2.0 * 3.14159265358979323846 * k / (2.0 * half);
            const double blackman = 0.42 - 0.5 * std::cos(w) + 0.08 * std::cos(2.0 * w);
            pulse[(size_t) k] = (float) (2.0 * cutoff * sinc * blackman);
        }

        std::vector<float> input(pulse.size() + (size_t) maxLag + 64, 0.0f);
        std::copy(pulse.begin(), pulse.end(), input.begin());
        std::vector<float> output(input.size(), 0.0f);
        process(input.data(), output.data(), (int) input.size(),
                [](float* in, float* out, int n) { std::copy(in, in + n, out); });

        std::vector<double> correlation((size_t) maxLag + 1, 0.0);
        for (int lag = 0; lag <= maxLag; ++lag)
            for (size_t i = 0; i < pulse.size(); ++i)
                correlation[(size_t) lag] += (double) pulse[i] * output[i + (size_t) lag];

        const auto best = (int) (std::max_element(correlation.begin(), correlation.end()) - correlation.begin());
        double offset = 0.0;
        if (best > 0 && best < maxLag)
        {
            const double a = correlation[(size_t) best - 1], b = correlation[(size_t) best], c = correlation[(size_t) best + 1];
            const double denominator = a - 2.0 * b + c;
            if (denominator < 0.0)
                offset = 0.5 * (a - c) / denominator;
        }
        return best + offset;
    }

    double hostRate = 0.0, modelRate = 0.0;
    int maxChunk = 0, maxModelBlock = 0, priming = 0;
    int latency = 0, warmUpSamples = 0;
    double measuredDelay = 0.0;
    std::atomic<int> underruns { 0 };

    std::unique_ptr<Lanczos> toModel, fromModel;
    std::vector<float> modelIn, modelOut;
    AntiAliasFilter hostSideFilter, modelSideFilter;
    bool filterHostSide = false, filterModelSide = false;
    std::vector<float> filtered;
};
