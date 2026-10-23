// SPDX-FileCopyrightText: 2026 TONE3000
// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: MIT AND AGPL-3.0-or-later
//
// Adapted from TONE3000's TunerDetector (https://github.com/tone-3000/tone3000-plugin, commit
// ab5e5ae4388753184687d67816815aa481f2cea9, plugin/src/TunerDetector.cpp). The full MIT notice, which applies to the
// TONE3000 portions of this file, is in Tuner.h. Copyright (c) 2026 TONE3000.

#include "Tuner.h"

#include <algorithm>
#include <cmath>

#include "../dsp/DspCore.h"

namespace umbriel::analysis
{
namespace
{
int nextPowerOfTwo(int n)
{
    int p = 1;
    while (p < n)
        p <<= 1;
    return p;
}
} // namespace

Tuner::Tuner()
{
    prepare(48000.0);
}

void Tuner::prepare(double newSampleRate)
{
    sampleRate = newSampleRate > 0.0 && std::isfinite(newSampleRate) ? newSampleRate : 48000.0;
    // TONE3000: /4 at 44.1/48 kHz, /8 at 96 kHz, /16 at 192 kHz, so the decimated rate stays near 12 kHz and the lowest
    // note always fits the YIN lag range.
    decimation = juce::jlimit(1, maxDecimation, juce::roundToInt(sampleRate / targetAnalysisRate));

    // ~350 ms of headroom: a consumer polling at 30 Hz never lets it fill.
    fifoCapacity = nextPowerOfTwo(juce::roundToInt(0.35 * sampleRate));
    // AbstractFifo holds one less than its size, and its indices span the whole size.
    fifoBuffer.assign((size_t) fifoCapacity + 1, 0.0f);
    fifo.setTotalSize(fifoCapacity + 1);
    fifo.reset();
    droppedSamples.store(0, std::memory_order_relaxed);

    const int rawCount = windowSize * decimation + filterWarmup;
    history.assign((size_t) nextPowerOfTwo(rawCount), 0.0f);
    historyMask = (int) history.size() - 1;
    historyWrite = 0;
    rawWindow.assign((size_t) rawCount, 0.0f);
    filtered.assign((size_t) rawCount, 0.0);
    window.assign((size_t) windowSize, 0.0f);
    yin.assign((size_t) windowSize / 2, 0.0f);
}

void Tuner::setReferenceHz(double hz) noexcept
{
    if (std::isfinite(hz))
        referenceHz.store(std::clamp(hz, minReferenceHz, maxReferenceHz), std::memory_order_relaxed);
}

void Tuner::pushSamples(const float* samples, int numSamples) noexcept
{
    if (numSamples <= 0 || !enabled.load(std::memory_order_relaxed))
        return;

    int start1 = 0, size1 = 0, start2 = 0, size2 = 0;
    fifo.prepareToWrite(numSamples, start1, size1, start2, size2);
    std::copy(samples, samples + size1, fifoBuffer.data() + start1);
    std::copy(samples + size1, samples + size1 + size2, fifoBuffer.data() + start2);
    fifo.finishedWrite(size1 + size2);

    if (const int dropped = numSamples - size1 - size2; dropped > 0)
        droppedSamples.fetch_add((std::uint64_t) dropped, std::memory_order_relaxed);
}

TunerReading Tuner::analyse() noexcept
{
    int start1 = 0, size1 = 0, start2 = 0, size2 = 0;
    fifo.prepareToRead(fifo.getNumReady(), start1, size1, start2, size2);
    for (int i = 0; i < size1; ++i, historyWrite = (historyWrite + 1) & historyMask)
        history[(size_t) historyWrite] = fifoBuffer[(size_t) (start1 + i)];
    for (int i = 0; i < size2; ++i, historyWrite = (historyWrite + 1) & historyMask)
        history[(size_t) historyWrite] = fifoBuffer[(size_t) (start2 + i)];
    fifo.finishedRead(size1 + size2);

    TunerReading reading;
    if (detect(reading))
        describeNote(reading, getReferenceHz());
    return reading;
}

bool Tuner::detect(TunerReading& reading) noexcept
{
    // Newest rawCount samples, oldest first.
    const int rawCount = (int) rawWindow.size();
    const int start = (historyWrite - rawCount) & historyMask;
    for (int i = 0; i < rawCount; ++i)
        rawWindow[(size_t) i] = history[(size_t) ((start + i) & historyMask)];

    // TONE3000: decimate by averaging groups of `decimation` samples (a crude low-pass that is plenty for fundamentals
    // below 1.5 kHz), skipping the refinement filter's warm-up at the front.
    const float* analysed = rawWindow.data() + filterWarmup;
    double sumSquares = 0.0;
    for (int i = 0; i < windowSize; ++i)
    {
        float acc = 0.0f;
        for (int d = 0; d < decimation; ++d)
            acc += analysed[i * decimation + d];
        const float s = acc / (float) decimation;
        window[(size_t) i] = s;
        sumSquares += (double) s * (double) s;
    }

    const double rms = std::sqrt(sumSquares / windowSize);
    reading.levelDb = rms > 1.0e-9 ? 20.0 * std::log10(rms) : -120.0;
    if (reading.levelDb < silenceDb)
        return false;

    const double decimatedRate = sampleRate / decimation;
    const int tauMax = std::min((int) (decimatedRate / minFrequency), windowSize / 2 - 1);
    const int tauMin = std::max(2, (int) (decimatedRate / maxFrequency));

    // TONE3000: YIN difference function + cumulative mean normalised difference.
    const int integrationLength = windowSize - tauMax;
    yin[0] = 1.0f;
    double runningSum = 0.0;
    for (int tau = 1; tau <= tauMax; ++tau)
    {
        double diff = 0.0;
        for (int i = 0; i < integrationLength; ++i)
        {
            const double delta = (double) window[(size_t) i] - (double) window[(size_t) (i + tau)];
            diff += delta * delta;
        }
        runningSum += diff;
        yin[(size_t) tau] = runningSum > 0.0 ? (float) (diff * tau / runningSum) : 1.0f;
    }

    // Absolute-threshold step: first tau under the threshold, refined to its local minimum.
    int bestTau = -1;
    for (int tau = tauMin; tau <= tauMax; ++tau)
    {
        if (yin[(size_t) tau] < yinThreshold)
        {
            while (tau + 1 <= tauMax && yin[(size_t) (tau + 1)] < yin[(size_t) tau])
                ++tau;
            bestTau = tau;
            break;
        }
    }

    if (bestTau < 0)
    {
        // Fall back to the global minimum if it is at least somewhat periodic.
        float minValue = 1.0f;
        for (int tau = tauMin; tau <= tauMax; ++tau)
        {
            if (yin[(size_t) tau] < minValue)
            {
                minValue = yin[(size_t) tau];
                bestTau = tau;
            }
        }
        if (bestTau < 0 || minValue > 0.3f)
            return false;
    }

    // Parabolic interpolation around the minimum for sub-sample precision.
    double refinedTau = bestTau;
    if (bestTau > tauMin && bestTau < tauMax)
    {
        const double y0 = yin[(size_t) (bestTau - 1)];
        const double y1 = yin[(size_t) bestTau];
        const double y2 = yin[(size_t) (bestTau + 1)];
        const double denom = y0 - 2.0 * y1 + y2;
        if (std::abs(denom) > 1.0e-12)
            refinedTau = bestTau + 0.5 * (y0 - y2) / denom;
    }

    const double period = refinePeriod(refinedTau * decimation);
    if (!(period > 0.0))
        return false;

    reading.hz = sampleRate / period;
    reading.confidence = std::clamp(1.0 - (double) yin[(size_t) bestTau], 0.0, 1.0);
    return reading.hz >= minFrequency && reading.hz <= maxFrequency;
}

// The decimated YIN estimate is good to a few cents. This refines it at the full rate: the normalised correlation
// between the window and itself one period later peaks at exactly the period even while the note decays (an
// exponential decay only scales the delayed copy), and a 4th-order low-pass at 2 kHz rounds the peak off so parabolic
// interpolation isn't biased by the sharp correlation peak of a harmonic-rich tone.
double Tuner::refinePeriod(double coarsePeriod) noexcept
{
    using namespace umbriel::dsp;
    const auto lowPass = SvfCoeffs::make(2000.0, 1.0 / std::sqrt(2.0), sampleRate);
    SvfState first, second;
    const int rawCount = (int) rawWindow.size();
    for (int i = 0; i < rawCount; ++i)
        filtered[(size_t) i] = second.tick(lowPass, first.tick(lowPass, (double) rawWindow[(size_t) i]).low).low;

    const double* x = filtered.data() + filterWarmup;
    const int length = rawCount - filterWarmup;
    const int reach = decimation + 2;
    const int lo = std::max(2, (int) std::floor(coarsePeriod) - reach);
    const int hi = (int) std::ceil(coarsePeriod) + reach;
    if (hi + 2 >= length / 2)
        return coarsePeriod;
    const int integration = length - (hi + 1);

    auto correlation = [x, integration](int lag)
    {
        double cross = 0.0, e0 = 0.0, e1 = 0.0;
        for (int i = 0; i < integration; ++i)
        {
            cross += x[i] * x[i + lag];
            e0 += x[i] * x[i];
            e1 += x[i + lag] * x[i + lag];
        }
        const double norm = std::sqrt(e0 * e1);
        return norm > 0.0 ? cross / norm : 0.0;
    };

    int bestLag = lo;
    double best = -2.0;
    for (int lag = lo; lag <= hi; ++lag)
    {
        if (const double c = correlation(lag); c > best)
        {
            best = c;
            bestLag = lag;
        }
    }
    if (bestLag == lo || bestLag == hi) // peak not inside the search span: keep the YIN estimate
        return coarsePeriod;

    const double c0 = correlation(bestLag - 1), c2 = correlation(bestLag + 1);
    const double denom = c0 - 2.0 * best + c2;
    return std::abs(denom) > 1.0e-15 ? bestLag + 0.5 * (c0 - c2) / denom : (double) bestLag;
}

void Tuner::describeNote(TunerReading& reading, double reference) noexcept
{
    static constexpr const char* names[12] = { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B" };
    if (!(reading.hz > 0.0) || !(reference > 0.0))
    {
        reading.hasNote = false;
        return;
    }
    const double midi = 69.0 + 12.0 * std::log2(reading.hz / reference);
    const int nearest = (int) std::lround(midi);
    reading.hasNote = true;
    reading.midiNote = nearest;
    reading.cents = 100.0 * (midi - nearest);
    reading.noteName = names[((nearest % 12) + 12) % 12];
    reading.octave = (nearest >= 0 ? nearest / 12 : (nearest - 11) / 12) - 1;
}
} // namespace umbriel::analysis
