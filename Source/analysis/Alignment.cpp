// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "Alignment.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <limits>

namespace umbriel::analysis
{
namespace
{
using cplx = std::complex<double>;
using dsp::pi;
using Clock = std::chrono::steady_clock;

constexpr double sweepStartHz = 10.0;
constexpr double gridStartHz = 10.0;
constexpr int gridPointsPerOctave = 48;
constexpr int curveStep = gridPointsPerOctave / 12; // the curve is every 4th grid point, from 20 Hz
constexpr int irPreSamples = 1024, irLengthSamples = 16384, irFadeInSamples = 256, irFadeOutSamples = 4096;
constexpr int welchSize = 8192;
constexpr int maxBulkLagMs = 100;

// Search grid. The allpass corner spans Split +-3 octaves in 1/6-octave steps and the 2nd-order Q 0.35..4 in
// half-octave steps (refinement reaches 0.29..4.9), then two refinement stages.
constexpr int apStepsPerOctave = 6, apOctaves = 3;
constexpr double apQs[] = { 0.3535533905932738, 0.5, 0.7071067811865476, 1.0,
                            1.4142135623730951, 2.0, 2.8284271247461903, 4.0 };
constexpr double coarseDelayStepMs = 0.02;
constexpr int candidatesPerStructure = 2;
constexpr int maxLadderLevels = 24;

// Correction structures. Bit 0: amp polarity inverted. s >> 1: 0 delay only, 1 AP1 on the amp band, 2 AP1 on the
// clean band, 3 AP2 on the amp band, 4 AP2 on the clean band. Each costs one unit per allpass order (FitSettings).
constexpr int numStructures = 10;
constexpr double allpassOrder[] = { 0.0, 1.0, 1.0, 2.0, 2.0 };
// Where each band carries the signal, for the group-delay cost: the clean band up to 2 x Split, the amp band above
// Split / 2 (both full range in Blend).
constexpr double lowestHz = 20.0, highestHz = 20000.0;

double nyquistLimit(double sampleRate)
{
    return 0.45 * sampleRate;
}

void fft(std::vector<cplx>& a, bool inverse)
{
    const size_t n = a.size();
    for (size_t i = 1, j = 0; i < n; ++i)
    {
        size_t bit = n >> 1;
        for (; (j & bit) != 0; bit >>= 1)
            j ^= bit;
        j ^= bit;
        if (i < j)
            std::swap(a[i], a[j]);
    }
    for (size_t len = 2; len <= n; len <<= 1)
    {
        const size_t half = len / 2;
        const double angle = (inverse ? 2.0 : -2.0) * pi / (double) len;
        for (size_t k = 0; k < half; ++k)
        {
            const cplx w = std::polar(1.0, angle * (double) k);
            for (size_t i = k; i < n; i += len)
            {
                const cplx u = a[i], v = a[i + half] * w;
                a[i] = u + v;
                a[i + half] = u - v;
            }
        }
    }
    if (inverse)
        for (auto& x : a)
            x /= (double) n;
}

size_t nextPow2(size_t n)
{
    size_t p = 1;
    while (p < n)
        p <<= 1;
    return p;
}

std::vector<float> makeSweep(double fs, double f2, double seconds, double amplitude)
{
    const int n = std::max(1, (int) std::lround(seconds * fs));
    const double f1 = sweepStartHz;
    const double rate = std::log(f2 / f1);
    // No fade-in: the sweep starts at phase 0, so it is continuous. A fade-in would be a time-varying level, which
    // through a compressive capture is a time-varying gain whose residue lands inside the linear response window
    // (measured: 5 deg phase error at 20 Hz for tanh(3x)/3 at -12 dBFS, 0.1 deg without). The end fades out.
    const int fadeOut = std::min(n / 4, (int) (0.005 * fs));
    std::vector<float> x((size_t) n);
    for (int i = 0; i < n; ++i)
    {
        const double t = i / fs;
        double v = std::sin(2.0 * pi * f1 * seconds / rate * (std::exp(t * rate / seconds) - 1.0));
        if (i >= n - fadeOut)
            v *= 0.5 - 0.5 * std::cos(pi * (n - 1 - i) / fadeOut);
        x[(size_t) i] = (float) (amplitude * v);
    }
    return x;
}

std::vector<double> analysisGrid(double sampleRate)
{
    std::vector<double> hz;
    for (int i = 0;; ++i)
    {
        const double f = gridStartHz * std::exp2((double) i / gridPointsPerOctave);
        if (f > nyquistLimit(sampleRate))
            break;
        hz.push_back(f);
    }
    return hz;
}

struct SegmentAnalysis
{
    std::vector<cplx> response;
    std::vector<double> coherence;
    bool bulkValid = false;
    double bulkDelaySamples = 0.0;
    bool bulkInverted = false;
};

// GCC-PHAT bulk delay with parabolic interpolation of the peak.
void bulkDelay(const std::vector<cplx>& x, const std::vector<cplx>& y, double fs, SegmentAnalysis& out)
{
    const size_t n = x.size();
    double maxPower = 0.0;
    for (const auto& v : x)
        maxPower = std::max(maxPower, std::norm(v));
    std::vector<cplx> g(n, 0.0);
    for (size_t k = 0; k < n; ++k)
    {
        const double f = (double) std::min(k, n - k) * fs / (double) n;
        if (f < 2.0 * sweepStartHz || f > 0.9 * nyquistLimit(fs) || std::norm(x[k]) < 1.0e-10 * maxPower)
            continue;
        const cplx c = y[k] * std::conj(x[k]);
        const double m = std::abs(c);
        if (m > 0.0)
            g[k] = c / m;
    }
    fft(g, true);
    const auto at = [&](long lag) { return g[(size_t) ((lag % (long) n + (long) n) % (long) n)].real(); };
    const long maxLag = std::min((long) n / 4, (long) (maxBulkLagMs * 0.001 * fs));
    long best = 0;
    for (long lag = -64; lag <= maxLag; ++lag)
        if (std::abs(at(lag)) > std::abs(at(best)))
            best = lag;
    const double peak = at(best);
    out.bulkValid = std::isfinite(peak) && std::abs(peak) > 0.05;
    if (!out.bulkValid)
        return;
    out.bulkInverted = peak < 0.0;
    const double a = std::abs(at(best - 1)), b = std::abs(peak), c = std::abs(at(best + 1));
    const double denominator = a - 2.0 * b + c;
    const double offset = denominator < 0.0 ? std::clamp(0.5 * (a - c) / denominator, -0.5, 0.5) : 0.0;
    out.bulkDelaySamples = (double) best + offset;
}

// Magnitude-squared coherence by Welch averaging (Hann, 50% overlap), sampled at the grid frequencies.
std::vector<double> welchCoherence(const float* x, const float* y, size_t length, double fs, const std::vector<double>& hz)
{
    const size_t bins = welchSize / 2 + 1;
    std::vector<double> sxx(bins, 0.0), syy(bins, 0.0);
    std::vector<cplx> sxy(bins, 0.0), fx(welchSize), fy(welchSize);
    for (size_t start = 0; start + welchSize <= length; start += welchSize / 2)
    {
        for (int i = 0; i < welchSize; ++i)
        {
            const double w = 0.5 - 0.5 * std::cos(2.0 * pi * i / welchSize);
            fx[(size_t) i] = w * x[start + (size_t) i];
            fy[(size_t) i] = w * y[start + (size_t) i];
        }
        fft(fx, false);
        fft(fy, false);
        for (size_t k = 0; k < bins; ++k)
        {
            sxx[k] += std::norm(fx[k]);
            syy[k] += std::norm(fy[k]);
            sxy[k] += std::conj(fx[k]) * fy[k];
        }
    }
    std::vector<double> coherence(hz.size(), 0.0);
    for (size_t i = 0; i < hz.size(); ++i)
    {
        const auto k = std::min(bins - 1, (size_t) std::lround(hz[i] * welchSize / fs));
        const double d = sxx[k] * syy[k];
        coherence[i] = d > 0.0 ? std::clamp(std::norm(sxy[k]) / d, 0.0, 1.0) : 0.0;
    }
    return coherence;
}

// One sweep: deconvolve, window the linear impulse response, evaluate it on the grid.
// reference: place the window from that segment's bulk delay instead of this one's.
SegmentAnalysis analyseSegment(const float* x, const float* y, size_t length, double fs, const std::vector<double>& hz,
                               bool withCoherence, const SegmentAnalysis* reference)
{
    SegmentAnalysis out;
    const size_t n = nextPow2(length + irPreSamples);
    std::vector<cplx> fx(n, 0.0), fy(n, 0.0);
    for (size_t i = 0; i < length; ++i)
    {
        fx[i] = x[i];
        fy[i] = y[i];
    }
    fft(fx, false);
    fft(fy, false);
    bulkDelay(fx, fy, fs, out);

    double maxPower = 0.0;
    for (const auto& v : fx)
        maxPower = std::max(maxPower, std::norm(v));
    const double eps = 1.0e-8 * maxPower;
    std::vector<cplx> h(n);
    for (size_t k = 0; k < n; ++k)
        h[k] = fy[k] * std::conj(fx[k]) / (std::norm(fx[k]) + eps);
    fft(h, true);

    // The quiet sweep reuses the main window so both responses share one time reference.
    const auto& placement = reference != nullptr ? *reference : out;
    const long centre = placement.bulkValid ? (long) std::floor(placement.bulkDelaySamples) : 0;
    const long start = centre - irPreSamples;
    const int windowLength = irPreSamples + irLengthSamples;
    std::vector<double> ir((size_t) windowLength);
    for (int m = 0; m < windowLength; ++m)
    {
        double w = 1.0;
        if (m < irFadeInSamples)
            w = 0.5 - 0.5 * std::cos(pi * m / irFadeInSamples);
        else if (m >= windowLength - irFadeOutSamples)
            w = 0.5 - 0.5 * std::cos(pi * (windowLength - 1 - m) / irFadeOutSamples);
        const long index = ((start + m) % (long) n + (long) n) % (long) n;
        ir[(size_t) m] = w * h[(size_t) index].real();
    }

    out.response.resize(hz.size());
    for (size_t i = 0; i < hz.size(); ++i)
    {
        const double omega = 2.0 * pi * hz[i] / fs;
        const cplx step = std::polar(1.0, -omega);
        cplx phasor = std::polar(1.0, -omega * (double) start), sum = 0.0;
        for (int m = 0; m < windowLength; ++m)
        {
            sum += ir[(size_t) m] * phasor;
            phasor *= step;
            if ((m & 1023) == 1023) // renormalise so the recurrence doesn't drift
                phasor = std::polar(1.0, -omega * (double) (start + m + 1));
        }
        out.response[i] = sum;
    }
    if (withCoherence)
        out.coherence = welchCoherence(x, y, length, fs, hz);
    return out;
}

bool allFinite(const std::vector<cplx>& v)
{
    return std::all_of(v.begin(), v.end(), [](const cplx& c) { return std::isfinite(c.real()) && std::isfinite(c.imag()); });
}

cplx normalisedS(double hz, double cornerHz, double fs)
{
    return { 0.0, std::tan(pi * dsp::clampCutoff(hz, fs) / fs) / dsp::prewarp(cornerHz, fs) };
}

cplx allpass1(double hz, double cornerHz, double fs)
{
    const cplx s = normalisedS(hz, cornerHz, fs);
    return (1.0 - s) / (1.0 + s);
}

cplx allpass2(double hz, double cornerHz, double q, double fs)
{
    const cplx s = normalisedS(hz, cornerHz, fs);
    const double k = 1.0 / std::max(0.05, q);
    return (s * s - k * s + 1.0) / (s * s + k * s + 1.0);
}

cplx allpassResponse(AllpassType type, double hz, double cornerHz, double q, double fs)
{
    switch (type)
    {
        case AllpassType::firstOrder: return allpass1(hz, cornerHz, fs);
        case AllpassType::secondOrder: return allpass2(hz, cornerHz, q, fs);
        case AllpassType::none: break;
    }
    return 1.0;
}

// ---- Fit ----------------------------------------------------------------------------------------------------------

Correction structureCorrection(int s)
{
    Correction c;
    c.invertAmp = (s & 1) != 0;
    const int group = s >> 1;
    c.allpass = group == 0 ? AllpassType::none : (group <= 2 ? AllpassType::firstOrder : AllpassType::secondOrder);
    c.allpassOnAmp = group == 1 || group == 3;
    return c;
}

// The amp band as it plays: the high-pass, then the path driven at the level the high-pass leaves at f.
cplx inUseAmp(const Measurement& m, size_t i, bool split, double splitHz, Slope slope, double levelOffsetDb,
              const FitSettings& settings)
{
    const double f = m.hz[i];
    const cplx hp = split ? highBandResponse(f, splitHz, slope, settings.overlapOct, m.sampleRate) : cplx(1.0);
    const double hpDb = 20.0 * std::log10(std::max(std::abs(hp), 1.0e-12));
    return hp * responseAtLevel(m, i, hpDb + levelOffsetDb) * settings.ampGain;
}

struct Band
{
    double fs = 48000.0;
    std::vector<double> hz;
    std::vector<cplx> clean, amp; // uncorrected band responses
    std::vector<double> invDen;   // 1 / (|clean| + |amp|)^2; corrections are allpass so it never changes
    std::vector<double> coherence;
};

Band makeBand(const Measurement& m, double levelOffsetDb, double lo, double hi, bool split, double splitHz, Slope slope,
              const FitSettings& settings)
{
    Band b;
    b.fs = m.sampleRate;
    for (size_t i = 0; i < m.hz.size(); ++i)
    {
        const double f = m.hz[i];
        if (f < lo || f > hi)
            continue;
        b.hz.push_back(f);
        b.clean.push_back(split ? lowBandResponse(f, splitHz, slope, settings.overlapOct, b.fs) : cplx(1.0));
        b.amp.push_back(inUseAmp(m, i, split, splitHz, slope, levelOffsetDb, settings));
        b.coherence.push_back(m.coherence.empty() ? 1.0 : m.coherence[i]);
    }
    double maxSum = 0.0;
    for (size_t k = 0; k < b.hz.size(); ++k)
        maxSum = std::max(maxSum, std::abs(b.clean[k]) + std::abs(b.amp[k]));
    for (size_t k = 0; k < b.hz.size(); ++k)
    {
        const double sum = std::abs(b.clean[k]) + std::abs(b.amp[k]);
        b.invDen.push_back(sum > 1.0e-6 * maxSum ? 1.0 / (sum * sum) : 0.0); // 0: too quiet to matter, skipped
    }
    return b;
}

struct Candidate
{
    Correction c;
    double ratio = -1.0; // min over the band of |C + A|^2 / (|C| + |A|)^2; higher is better
    int worst = 0;
};

// Finds the best correction of every structure.
class Fitter
{
public:
    Fitter(const Band& bandToUse, const FitSettings& settingsToUse, double centreHz)
        : b(bandToUse), settings(settingsToUse), n(bandToUse.hz.size())
    {
        for (int k = -apOctaves * apStepsPerOctave; k <= apOctaves * apStepsPerOctave; ++k)
            apCorners.push_back(std::clamp(centreHz * std::exp2((double) k / apStepsPerOctave), sweepStartHz,
                                           nyquistLimit(b.fs)));
        const int delays = (int) std::floor(settings.maxDelayMs / coarseDelayStepMs + 1.0e-9) + 1;
        for (int i = 0; i < delays; ++i)
            coarseDelays.push_back(i * coarseDelayStepMs);
        coarsePhasors = phasorTable(coarseDelays);
        hc.resize(n);
        ha.resize(n);
    }

    std::array<Candidate, numStructures> run()
    {
        std::array<Candidate, numStructures> best;
        for (int s = 0; s < numStructures; ++s)
        {
            std::vector<Candidate> top;
            coarse(s, top);
            for (auto candidate : top)
            {
                refine(candidate);
                if (candidate.ratio > best[(size_t) s].ratio)
                    best[(size_t) s] = candidate;
            }
        }
        return best;
    }

    static double notchDb(double ratio) { return ratio > 0.0 ? -10.0 * std::log10(ratio) : std::numeric_limits<double>::infinity(); }

private:
    std::vector<cplx> phasorTable(const std::vector<double>& delaysMs) const
    {
        std::vector<cplx> table(delaysMs.size() * n);
        for (size_t d = 0; d < delaysMs.size(); ++d)
            for (size_t k = 0; k < n; ++k)
                table[d * n + k] = std::polar(1.0, -2.0 * pi * b.hz[k] * delaysMs[d] * 0.001);
        return table;
    }

    void prepareStructure(const Correction& c)
    {
        const double pol = c.invertAmp ? -1.0 : 1.0;
        for (size_t k = 0; k < n; ++k)
        {
            const cplx a = c.allpass == AllpassType::none ? cplx(1.0)
                                                          : allpassResponse(c.allpass, b.hz[k], c.allpassHz, c.allpassQ, b.fs);
            hc[k] = c.allpassOnAmp ? b.clean[k] : b.clean[k] * a;
            ha[k] = pol * (c.allpassOnAmp ? b.amp[k] * a : b.amp[k]);
        }
    }

    // Min ratio over the band for one delay row; stops early once it can't beat `cutoff`.
    double evaluate(const cplx* phasors, double cutoff, int& worst) const
    {
        double m = std::numeric_limits<double>::infinity();
        for (size_t k = 0; k < n; ++k)
        {
            if (b.invDen[k] == 0.0)
                continue;
            const double re = hc[k].real() * phasors[k].real() - hc[k].imag() * phasors[k].imag() + ha[k].real();
            const double im = hc[k].real() * phasors[k].imag() + hc[k].imag() * phasors[k].real() + ha[k].imag();
            const double r = (re * re + im * im) * b.invDen[k];
            if (r < m)
            {
                m = r;
                worst = (int) k;
                if (m <= cutoff)
                    break;
            }
        }
        return std::isfinite(m) ? m : 0.0;
    }

    static void offer(std::vector<Candidate>& top, const Candidate& c)
    {
        if ((int) top.size() == candidatesPerStructure && c.ratio <= top.back().ratio)
            return;
        auto it = std::find_if(top.begin(), top.end(), [&](const Candidate& t) { return c.ratio > t.ratio; });
        top.insert(it, c);
        if ((int) top.size() > candidatesPerStructure)
            top.pop_back();
    }

    void scanDelays(Candidate base, std::vector<Candidate>& top)
    {
        prepareStructure(base.c);
        for (size_t d = 0; d < coarseDelays.size(); ++d)
        {
            const double cutoff = (int) top.size() == candidatesPerStructure ? top.back().ratio : -1.0;
            int worst = 0;
            const double r = evaluate(&coarsePhasors[d * n], cutoff, worst);
            if (r <= cutoff)
                continue;
            base.c.cleanDelayMs = coarseDelays[d];
            base.ratio = r;
            base.worst = worst;
            offer(top, base);
        }
    }

    void coarse(int s, std::vector<Candidate>& top)
    {
        Candidate base;
        base.c = structureCorrection(s);
        if (base.c.allpass == AllpassType::none)
        {
            scanDelays(base, top);
            return;
        }
        for (const double corner : apCorners)
        {
            base.c.allpassHz = corner;
            if (base.c.allpass == AllpassType::firstOrder)
            {
                base.c.allpassQ = 0.0;
                scanDelays(base, top);
            }
            else
                for (const double q : apQs)
                {
                    base.c.allpassQ = q;
                    scanDelays(base, top);
                }
        }
    }

    void refine(Candidate& candidate)
    {
        struct Stage
        {
            double cornerStepOct;
            int cornerSteps;
            double qStepOct;
            int qSteps;
            double delayStepMs;
            int delaySteps;
        };
        static constexpr Stage stages[] = { { 1.0 / 48.0, 4, 1.0 / 8.0, 2, 0.002, 10 },
                                            { 1.0 / 384.0, 8, 1.0 / 32.0, 2, 0.0002, 10 } };
        for (const auto& stage : stages)
        {
            const Candidate centre = candidate;
            std::vector<double> delays;
            for (int i = -stage.delaySteps; i <= stage.delaySteps; ++i)
                delays.push_back(std::clamp(centre.c.cleanDelayMs + i * stage.delayStepMs, 0.0, settings.maxDelayMs));
            const auto table = phasorTable(delays);

            // Evaluate the centre first so that ties keep it.
            prepareStructure(centre.c);
            {
                int worst = 0;
                const size_t mid = (size_t) stage.delaySteps;
                candidate.ratio = evaluate(&table[mid * n], -1.0, worst);
                candidate.worst = worst;
            }
            const bool hasAllpass = centre.c.allpass != AllpassType::none;
            const int cornerSteps = hasAllpass ? stage.cornerSteps : 0;
            const int qSteps = centre.c.allpass == AllpassType::secondOrder ? stage.qSteps : 0;
            for (int ci = -cornerSteps; ci <= cornerSteps; ++ci)
                for (int qi = -qSteps; qi <= qSteps; ++qi)
                {
                    Correction c = centre.c;
                    if (hasAllpass)
                        c.allpassHz = std::clamp(centre.c.allpassHz * std::exp2(ci * stage.cornerStepOct), sweepStartHz,
                                                 nyquistLimit(b.fs));
                    if (qSteps > 0)
                        c.allpassQ = std::clamp(centre.c.allpassQ * std::exp2(qi * stage.qStepOct), 0.1, 10.0);
                    prepareStructure(c);
                    for (size_t d = 0; d < delays.size(); ++d)
                    {
                        int worst = 0;
                        const double r = evaluate(&table[d * n], candidate.ratio, worst);
                        if (r > candidate.ratio)
                        {
                            candidate.c = c;
                            candidate.c.cleanDelayMs = delays[d];
                            candidate.ratio = r;
                            candidate.worst = worst;
                        }
                    }
                }
        }
    }

    const Band& b;
    const FitSettings& settings;
    size_t n;
    std::vector<double> apCorners, coarseDelays;
    std::vector<cplx> coarsePhasors, hc, ha;
};

double bandNotch(const Band& b, const Correction& c, int& worst)
{
    double m = std::numeric_limits<double>::infinity();
    for (size_t k = 0; k < b.hz.size(); ++k)
    {
        if (b.invDen[k] == 0.0)
            continue;
        const cplx s = b.clean[k] * cleanCorrectionResponse(c, b.hz[k], b.fs) + b.amp[k] * ampCorrectionResponse(c, b.hz[k], b.fs);
        const double r = std::norm(s) * b.invDen[k];
        if (r < m)
        {
            m = r;
            worst = (int) k;
        }
    }
    return Fitter::notchDb(std::isfinite(m) ? m : 0.0);
}

// Group delay of an allpass at hz, in ms (analog prototype; the bilinear warping is negligible at these frequencies).
double allpassDelayMs(AllpassType type, double hz, double cornerHz, double q)
{
    if (type == AllpassType::none || !(cornerHz > 0.0))
        return 0.0;
    const double w = hz / cornerHz, wc = 2.0 * pi * cornerHz;
    if (type == AllpassType::firstOrder)
        return 1000.0 * 2.0 / (wc * (1.0 + w * w));
    const double k = 1.0 / std::max(0.05, q);
    return 1000.0 * 2.0 * k * (1.0 + w * w) / (wc * ((1.0 - w * w) * (1.0 - w * w) + k * k * w * w));
}

// The most group delay a correction adds anywhere in [lo, hi] (1/24-octave steps), in ms, on the band it sits on.
double maxAllpassDelayMs(const Correction& c, double lo, double hi)
{
    double most = 0.0;
    for (double f = lo; f <= hi * (1.0 + 1.0e-9); f *= std::exp2(1.0 / 24.0))
        most = std::max(most, allpassDelayMs(c.allpass, f, c.allpassHz, c.allpassQ));
    return most;
}

// The group delay the correction adds where each band plays: the clean delay and any allpass, at their worst.
double addedDelayMs(const Correction& c, FitMode mode, double splitHz, double sampleRate)
{
    const double top = std::min(highestHz, nyquistLimit(sampleRate));
    const bool split = mode == FitMode::split;
    const double lo = split && c.allpassOnAmp ? 0.5 * splitHz : lowestHz;
    const double hi = split && !c.allpassOnAmp ? 2.0 * splitHz : top;
    return c.cleanDelayMs + (c.allpass == AllpassType::none ? 0.0 : maxAllpassDelayMs(c, lo, hi));
}

std::string format(const char* pattern, double a, double b = 0.0)
{
    char text[256];
    std::snprintf(text, sizeof(text), pattern, a, b);
    return text;
}

Fit fallbackFit(const Measurement& m, FitMode mode, double splitHz, Slope slope, const FitSettings& settings,
                const std::string& why)
{
    Fit fit;
    fit.mode = mode;
    fit.splitHz = splitHz;
    fit.slope = slope;
    fit.overlapOct = settings.overlapOct;
    if (m.bulkValid)
    {
        fit.correction.invertAmp = m.bulkInverted;
        fit.correction.cleanDelayMs = std::clamp(m.bulkDelaySamples / m.sampleRate * 1000.0, 0.0, settings.maxDelayMs);
    }
    fit.predicted = false;
    fit.notchDb = fit.bestNotchDb = std::numeric_limits<double>::infinity();
    fit.status = Status::check;
    fit.reason = "Alignment failed (" + why + "): playing with polarity + delay fallback";
    return fit;
}

// One band's search: the best correction of every structure, before choosing between them.
struct BandSearch
{
    FitMode mode = FitMode::split;
    double splitHz = 0.0, lo = 0.0, hi = 0.0;
    Slope slope = Slope::lr4;
    std::string failure; // non-empty: no fit, fall back
    Band band;
    std::array<Correction, numStructures> corrections {};
    std::array<double, numStructures> notchDb {};
    std::array<int, numStructures> worst {};
    std::array<double, numStructures> addedMs {}; // group delay the correction adds (addedDelayMs)
    double bestNotchDb = std::numeric_limits<double>::infinity();
};

using Costs = std::array<double, numStructures>;

BandSearch searchBand(const Measurement& m, FitMode mode, double splitHz, Slope slope, double lo, double hi,
                      double centreHz, const FitSettings& settings)
{
    BandSearch o;
    o.mode = mode;
    o.splitHz = splitHz;
    o.slope = slope;
    if (!m.valid)
    {
        o.failure = m.failure;
        return o;
    }
    o.lo = std::max(lo, m.hz.front());
    o.hi = std::min(hi, m.hz.back());
    o.band = makeBand(m, 0.0, o.lo, o.hi, mode == FitMode::split, splitHz, slope, settings);
    if (o.band.hz.empty())
    {
        o.failure = "empty band";
        return o;
    }
    const auto best = Fitter(o.band, settings, centreHz).run();
    for (size_t s = 0; s < (size_t) numStructures; ++s)
    {
        o.notchDb[s] = std::numeric_limits<double>::infinity();
        if (best[s].ratio < 0.0)
            continue;
        Correction c = best[s].c;
        if (c.allpass == AllpassType::none)
        {
            c.allpassOnAmp = false;
            c.allpassHz = c.allpassQ = 0.0;
        }
        o.corrections[s] = c;
        o.notchDb[s] = bandNotch(o.band, c, o.worst[s]);
        o.bestNotchDb = std::min(o.bestNotchDb, o.notchDb[s]);
        o.addedMs[s] = addedDelayMs(c, mode, splitHz, m.sampleRate);
    }
    if (!std::isfinite(o.bestNotchDb))
        o.failure = "no candidate";
    return o;
}

// Each structure's cost at one grid point: its allpass order + its notch + the group delay it adds (FitSettings), or
// infinite unless its notch is within simplicityDb of the best.
Costs structureCosts(const BandSearch& o, const FitSettings& settings)
{
    Costs costs;
    const double limit = o.bestNotchDb + std::max(0.0, settings.simplicityDb);
    for (size_t s = 0; s < (size_t) numStructures; ++s)
        costs[s] = std::isfinite(o.notchDb[s]) && o.notchDb[s] <= limit
                       ? allpassOrder[s >> 1] + settings.notchCostPerDb * o.notchDb[s]
                             + settings.delayCostPerMs * o.addedMs[s]
                       : std::numeric_limits<double>::infinity();
    return costs;
}

// One structure per grid point, minimising the summed cost plus switchCost per change between neighbours (Viterbi).
// Strict comparisons in a fixed order keep it deterministic; ties go to the lower structure index.
std::vector<int> chooseStructures(const std::vector<Costs>& costs, double switchCost)
{
    const size_t points = costs.size();
    std::vector<int> choice(points, 0);
    if (points == 0)
        return choice;
    switchCost = std::max(0.0, switchCost);
    std::vector<Costs> total(points);
    std::vector<std::array<int, numStructures>> from(points);
    total[0] = costs[0];
    for (size_t i = 1; i < points; ++i)
        for (size_t s = 0; s < (size_t) numStructures; ++s)
        {
            double best = std::numeric_limits<double>::infinity();
            int arg = (int) s;
            for (size_t p = 0; p < (size_t) numStructures; ++p)
            {
                const double v = total[i - 1][p] + (p == s ? 0.0 : switchCost);
                if (v < best)
                {
                    best = v;
                    arg = (int) p;
                }
            }
            total[i][s] = best + costs[i][s];
            from[i][s] = arg;
        }
    int s = 0;
    for (int k = 1; k < numStructures; ++k)
        if (total[points - 1][(size_t) k] < total[points - 1][(size_t) s])
            s = k;
    for (size_t i = points; i-- > 0;)
    {
        choice[i] = s;
        if (i > 0)
            s = from[i][(size_t) s];
    }
    return choice;
}

Fit finishFit(const Measurement& m, const BandSearch& o, int structure, const FitSettings& settings)
{
    if (!o.failure.empty())
        return fallbackFit(m, o.mode, o.splitHz, o.slope, settings, o.failure);

    const bool split = o.mode == FitMode::split;
    const auto s = (size_t) structure;
    Fit fit;
    fit.mode = o.mode;
    fit.splitHz = o.splitHz;
    fit.slope = o.slope;
    fit.overlapOct = settings.overlapOct;
    fit.correction = o.corrections[s];
    fit.notchDb = o.notchDb[s];
    fit.notchHz = o.band.hz[(size_t) o.worst[s]];
    fit.bestNotchDb = o.bestNotchDb;
    fit.predicted = true;

    double coherence = 0.0;
    for (const double c : o.band.coherence)
        coherence += c;
    fit.coherence = coherence / (double) o.band.coherence.size();

    fit.quietNotchDb = fit.notchDb;
    if (m.quietOffsetDb != 0.0)
    {
        const Band quiet = makeBand(m, m.quietOffsetDb, o.lo, o.hi, split, o.splitHz, o.slope, settings);
        int quietWorst = 0;
        fit.quietNotchDb = bandNotch(quiet, fit.correction, quietWorst);
    }

    const auto curve = curveFrequencies(m.sampleRate);
    for (size_t j = 0; j < curve.size(); ++j)
    {
        const size_t i = (size_t) gridPointsPerOctave + j * (size_t) curveStep; // grid index of 20 Hz * 2^(j/12)
        const double f = m.hz[i];
        const cplx c = split ? lowBandResponse(f, o.splitHz, o.slope, settings.overlapOct, m.sampleRate) : cplx(1.0);
        const cplx a = inUseAmp(m, i, split, o.splitHz, o.slope, 0.0, settings);
        const cplx sum = c * cleanCorrectionResponse(fit.correction, f, m.sampleRate)
                         + a * ampCorrectionResponse(fit.correction, f, m.sampleRate);
        fit.sumDb.push_back(20.0 * std::log10(std::max(std::abs(sum), 1.0e-15)));
    }

    const std::string where = split ? format("at %.0f Hz", o.splitHz) : std::string("in Blend");
    if (!std::isfinite(fit.notchDb))
        return fallbackFit(m, o.mode, o.splitHz, o.slope, settings, "non-finite fit");
    if (fit.coherence < settings.minCoherence)
    {
        fit.status = Status::check;
        fit.reason = format("Low coherence (%.2f) around the crossover: the capture is very noisy or not repeatable. "
                            "Try Overlap -0.3, a higher Split, or Blend mode",
                            fit.coherence);
    }
    else if (fit.quietNotchDb > settings.levelShiftDb && fit.quietNotchDb > fit.notchDb + 1.0)
    {
        fit.status = Status::check;
        fit.reason = format("This capture shifts phase with level (%.1f dB notch %.0f dB quieter). "
                            "Try Overlap -0.3, a higher Split, or Blend mode",
                            fit.quietNotchDb, -m.quietOffsetDb);
    }
    else if (fit.notchDb < settings.lockedDb)
    {
        fit.status = Status::locked;
        fit.reason = "Phase locked " + where;
    }
    else if (fit.notchDb <= settings.okDb)
    {
        fit.status = Status::ok;
        fit.reason = format("Small dip (%.1f dB) near %.0f Hz. Try X-ray to hear it", fit.notchDb, fit.notchHz);
    }
    else
    {
        fit.status = Status::check;
        fit.reason = format("%.1f dB notch near %.0f Hz after alignment. Try Overlap -0.3, a higher Split, or Blend mode",
                            fit.notchDb, fit.notchHz);
    }
    return fit;
}

Fit fitAlone(const Measurement& m, const BandSearch& o, const FitSettings& settings)
{
    if (!o.failure.empty())
        return finishFit(m, o, 0, settings);
    return finishFit(m, o, chooseStructures({ structureCosts(o, settings) }, 0.0).front(), settings);
}

BandSearch searchSplit(const Measurement& m, double splitHz, Slope slope, const FitSettings& settings)
{
    splitHz = std::clamp(splitHz, dsp::LinkwitzRileyCrossover::minSplitHz, dsp::LinkwitzRileyCrossover::maxSplitHz);
    return searchBand(m, FitMode::split, splitHz, slope, 0.5 * splitHz, 2.0 * splitHz, splitHz, settings);
}

BandSearch searchBlend(const Measurement& m, const FitSettings& settings)
{
    const double centre = std::sqrt(settings.blendLowHz * settings.blendHighHz);
    return searchBand(m, FitMode::blend, centre, Slope::lr4, settings.blendLowHz, settings.blendHighHz, centre, settings);
}
} // namespace

std::vector<double> splitGrid()
{
    // 3 steps of 0.53 octave up to the default, 6 of 0.46 octave above it.
    constexpr double lo = dsp::LinkwitzRileyCrossover::minSplitHz, mid = dsp::LinkwitzRileyCrossover::defaultSplitHz,
                     hi = dsp::LinkwitzRileyCrossover::maxSplitHz;
    std::vector<double> grid;
    for (int i = 0; i < 3; ++i)
        grid.push_back(lo * std::pow(mid / lo, i / 3.0));
    grid.push_back(mid);
    for (int i = 1; i < 6; ++i)
        grid.push_back(mid * std::pow(hi / mid, i / 6.0));
    grid.push_back(hi);
    return grid;
}

std::vector<double> curveFrequencies(double sampleRate)
{
    std::vector<double> hz;
    const double top = std::min(20000.0 * (1.0 + 1.0e-9), nyquistLimit(sampleRate));
    for (int j = 0;; ++j)
    {
        const double f = gridStartHz * std::exp2((double) (gridPointsPerOctave + j * curveStep) / gridPointsPerOctave);
        if (f > top)
            break;
        hz.push_back(f);
    }
    return hz;
}

namespace
{
// The sweep levels relative to the calibrated one, descending: 0, the ladder, and the level-check level.
std::vector<double> probeLevels(const ProbeSettings& settings)
{
    std::vector<double> levels { 0.0 };
    const double step = settings.ladderStepDb, depth = settings.ladderDepthDb;
    if (std::isfinite(step) && std::isfinite(depth) && step > 0.0)
        for (int k = 1; k * step <= depth + 1.0e-9 && (int) levels.size() < maxLadderLevels; ++k)
            levels.push_back(-k * step);
    if (std::isfinite(settings.quietOffsetDb) && std::abs(settings.quietOffsetDb) > 1.0e-6)
        levels.push_back(settings.quietOffsetDb);
    std::sort(levels.begin(), levels.end(), std::greater<>());
    levels.erase(std::unique(levels.begin(), levels.end(), [](double a, double b) { return std::abs(a - b) < 1.0e-9; }),
                 levels.end());
    return levels;
}

bool cancelled(const ProbeSettings& settings)
{
    return settings.cancel != nullptr && settings.cancel->load(std::memory_order_relaxed);
}

// Why the probe must stop now, or nothing.
const char* stopReason(const ProbeSettings& settings, Clock::time_point deadline)
{
    return cancelled(settings) ? "cancelled" : Clock::now() >= deadline ? "timed out" : nullptr;
}

Measurement measureWithDeadline(const AmpPath& path, const ProbeSettings& settings, Clock::time_point deadline)
{
    Measurement m;
    m.sampleRate = settings.sampleRate;
    const bool quiet = std::isfinite(settings.quietOffsetDb) && std::abs(settings.quietOffsetDb) > 1.0e-6;
    m.quietOffsetDb = quiet ? settings.quietOffsetDb : 0.0;
    if (!(settings.sampleRate >= 8000.0) || settings.blockSize < 1 || !(settings.sweepSeconds > 0.0) || !path)
    {
        m.failure = "invalid probe settings";
        return m;
    }
    m.hz = analysisGrid(settings.sampleRate);

    const double fs = settings.sampleRate;
    const double amplitude = std::pow(10.0, settings.levelDbfs / 20.0);
    const double sweepEnd = settings.sweepEndHz > 0.0 ? std::min(settings.sweepEndHz, nyquistLimit(fs)) : nyquistLimit(fs);
    const auto levels = probeLevels(settings);
    const auto calibrated = (size_t) (std::find(levels.begin(), levels.end(), 0.0) - levels.begin());
    const auto unit = makeSweep(fs, sweepEnd, settings.sweepSeconds, 1.0);
    const size_t segment = unit.size() + (size_t) std::lround(std::max(0.0, settings.tailSeconds) * fs);
    std::vector<float> x(segment * levels.size(), 0.0f), y(x.size(), 0.0f);
    for (size_t k = 0; k < levels.size(); ++k)
    {
        const double a = amplitude * std::pow(10.0, levels[k] / 20.0);
        for (size_t i = 0; i < unit.size(); ++i)
            x[k * segment + i] = (float) (a * unit[i]);
    }

    try
    {
        for (size_t pos = 0; pos < x.size(); pos += (size_t) settings.blockSize)
        {
            if (const auto* why = stopReason(settings, deadline))
            {
                m.failure = why;
                return m;
            }
            const int count = (int) std::min((size_t) settings.blockSize, x.size() - pos);
            path(x.data() + pos, y.data() + pos, count);
        }
    }
    catch (...)
    {
        m.failure = "amp path threw";
        return m;
    }

    double energyIn = 0.0, energyOut = 0.0;
    for (size_t i = 0; i < y.size(); ++i)
    {
        if (!std::isfinite(y[i]))
        {
            m.failure = "amp path produced NaN or infinity";
            return m;
        }
        energyIn += (double) x[i] * x[i];
        energyOut += (double) y[i] * y[i];
    }
    if (!(energyOut > 1.0e-12 * energyIn))
    {
        m.failure = "amp path is silent";
        return m;
    }

    // The calibrated sweep sets the bulk delay and coherence, and places every other sweep's window.
    const size_t offset = calibrated * segment;
    auto main = analyseSegment(x.data() + offset, y.data() + offset, segment, fs, m.hz, true, nullptr);
    m.bulkValid = main.bulkValid;
    m.bulkDelaySamples = main.bulkDelaySamples;
    m.bulkInverted = main.bulkInverted;
    m.levelsDb = levels;
    m.levelResponses.resize(levels.size());
    for (size_t k = 0; k < levels.size(); ++k)
    {
        if (const auto* why = stopReason(settings, deadline))
        {
            m.failure = why;
            return m;
        }
        auto response = k == calibrated
                            ? main.response
                            : analyseSegment(x.data() + k * segment, y.data() + k * segment, segment, fs, m.hz, false, &main)
                                  .response;
        if (!allFinite(response))
        {
            m.failure = "non-finite response";
            return m;
        }
        m.levelResponses[k] = std::move(response);
    }
    // A delay the engine matches on the clean band isn't the path's to correct (N13): advance it out.
    if (std::isfinite(settings.pathDelaySamples) && settings.pathDelaySamples != 0.0)
    {
        for (auto& response : m.levelResponses)
            for (size_t i = 0; i < response.size(); ++i)
                response[i] *= std::polar(1.0, 2.0 * pi * m.hz[i] * settings.pathDelaySamples / fs);
        m.bulkDelaySamples -= settings.pathDelaySamples;
    }
    m.response = m.levelResponses[calibrated];
    m.coherence = std::move(main.coherence);
    if (const auto* why = stopReason(settings, deadline))
    {
        m.failure = why;
        return m;
    }
    m.valid = true;
    return m;
}

Clock::time_point deadlineAfter(double seconds)
{
    const double s = std::isfinite(seconds) ? std::clamp(seconds, 0.0, 3600.0) : 3600.0;
    return Clock::now() + std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(s));
}
} // namespace

Measurement measure(const AmpPath& path, const ProbeSettings& settings)
{
    return measureWithDeadline(path, settings, deadlineAfter(settings.timeoutSeconds));
}

Fit fitSplit(const Measurement& measurement, double splitHz, Slope slope, const FitSettings& settings)
{
    return fitAlone(measurement, searchSplit(measurement, splitHz, slope, settings), settings);
}

Fit fitBlend(const Measurement& measurement, const FitSettings& settings)
{
    return fitAlone(measurement, searchBlend(measurement, settings), settings);
}

Result align(const AmpPath& path, const ProbeSettings& probe, const FitSettings& fit)
{
    const auto started = Clock::now();
    const auto deadline = deadlineAfter(probe.timeoutSeconds);
    Result result;
    result.measurement = measureWithDeadline(path, probe, deadline);
    result.curveHz = curveFrequencies(probe.sampleRate);

    const auto& m = result.measurement;
    const auto grid = splitGrid();
    // Timed out or cancelled (N13): the remaining searches are skipped, and every fit falls back below.
    // The grid also has its own budget from here (ProbeSettings::fitTimeoutSeconds).
    const auto fitDeadline = std::isfinite(probe.fitTimeoutSeconds)
                                 ? std::min(deadline, deadlineAfter(probe.fitTimeoutSeconds))
                                 : deadline;
    const char* stopped = stopReason(probe, fitDeadline);
    const auto skipped = [&](FitMode mode, double splitHz, Slope slope)
    {
        BandSearch o;
        o.mode = mode;
        o.splitHz = splitHz;
        o.slope = slope;
        o.failure = stopped;
        return o;
    };
    result.splitFits.resize(grid.size() * 2);
    for (const Slope slope : { Slope::lr2, Slope::lr4 })
    {
        // Search every Split, then choose structures along the grid, with continuity, among the successful ones.
        std::vector<BandSearch> searches;
        std::vector<Costs> costs;
        std::vector<size_t> found;
        for (size_t i = 0; i < grid.size(); ++i)
        {
            searches.push_back(stopped != nullptr ? skipped(FitMode::split, grid[i], slope)
                                                  : searchSplit(m, grid[i], slope, fit));
            if (searches.back().failure.empty())
            {
                costs.push_back(structureCosts(searches.back(), fit));
                found.push_back(i);
            }
            if (stopped == nullptr)
                stopped = stopReason(probe, fitDeadline);
        }
        std::vector<int> structure(grid.size(), 0);
        const auto chosen = chooseStructures(costs, fit.structureSwitchCost);
        for (size_t j = 0; j < found.size(); ++j)
            structure[found[j]] = chosen[j];
        for (size_t i = 0; i < grid.size(); ++i)
            result.splitFits[2 * i + (slope == Slope::lr4 ? 1 : 0)] = finishFit(m, searches[i], structure[i], fit);
    }
    const double blendCentre = std::sqrt(fit.blendLowHz * fit.blendHighHz);
    result.blendFit = fitAlone(m, stopped != nullptr ? skipped(FitMode::blend, blendCentre, Slope::lr4) : searchBlend(m, fit),
                               fit);
    if (stopped == nullptr)
        stopped = stopReason(probe, fitDeadline);

    if (stopped != nullptr && m.valid)
    {
        for (auto& f : result.splitFits)
            f = fallbackFit(m, FitMode::split, f.splitHz, f.slope, fit, stopped);
        result.blendFit = fallbackFit(m, FitMode::blend, result.blendFit.splitHz, Slope::lr4, fit, stopped);
    }
    result.seconds = std::chrono::duration<double>(Clock::now() - started).count();
    return result;
}

std::complex<double> responseAtLevel(const Measurement& m, size_t index, double levelDb)
{
    const auto& levels = m.levelsDb;
    const auto& r = m.levelResponses;
    if (levels.empty() || r.size() != levels.size() || index >= r.front().size())
        return index < m.response.size() ? m.response[index] : cplx(0.0);
    if (!(levelDb < levels.front())) // also NaN
        return r.front()[index];
    if (levelDb <= levels.back())
        return r.back()[index];
    size_t k = 1;
    while (levels[k] > levelDb)
        ++k;
    // levels[k - 1] > levelDb >= levels[k]: geometric interpolation (log magnitude and phase) from k - 1 to k.
    const double t = (levels[k - 1] - levelDb) / (levels[k - 1] - levels[k]);
    const cplx a = r[k - 1][index], b = r[k][index];
    if (std::abs(a) <= 0.0 || std::abs(b) <= 0.0)
        return a + t * (b - a);
    const cplx ratio = b / a;
    return a * std::pow(std::abs(ratio), t) * std::polar(1.0, t * std::arg(ratio));
}

std::complex<double> lowBandResponse(double hz, double splitHz, Slope slope, double overlapOct, double sampleRate)
{
    const double corner = splitHz * std::exp2(0.5 * std::clamp(overlapOct, -1.0, 1.0));
    const double k = slope == Slope::lr4 ? std::sqrt(2.0) : 2.0;
    const cplx s = normalisedS(hz, corner, sampleRate);
    const cplx lp = 1.0 / (s * s + k * s + 1.0);
    return slope == Slope::lr4 ? lp * lp : lp;
}

std::complex<double> highBandResponse(double hz, double splitHz, Slope slope, double overlapOct, double sampleRate)
{
    const double corner = splitHz * std::exp2(-0.5 * std::clamp(overlapOct, -1.0, 1.0));
    const double k = slope == Slope::lr4 ? std::sqrt(2.0) : 2.0;
    const cplx s = normalisedS(hz, corner, sampleRate);
    const cplx hp = s * s / (s * s + k * s + 1.0);
    return slope == Slope::lr4 ? hp * hp : -hp; // the LR2 high band is polarity-inverted (Crossover.h)
}

std::complex<double> cleanCorrectionResponse(const Correction& c, double hz, double sampleRate)
{
    cplx r = std::polar(1.0, -2.0 * pi * hz * c.cleanDelayMs * 0.001);
    if (c.allpass != AllpassType::none && !c.allpassOnAmp)
        r *= (c.allpassInvert ? -1.0 : 1.0) * allpassResponse(c.allpass, hz, c.allpassHz, c.allpassQ, sampleRate);
    return r;
}

std::complex<double> ampCorrectionResponse(const Correction& c, double hz, double sampleRate)
{
    cplx r = c.invertAmp ? -1.0 : 1.0;
    if (c.allpass != AllpassType::none && c.allpassOnAmp)
        r *= (c.allpassInvert ? -1.0 : 1.0) * allpassResponse(c.allpass, hz, c.allpassHz, c.allpassQ, sampleRate);
    return r;
}

const char* toString(Status status)
{
    switch (status)
    {
        case Status::locked: return "Locked";
        case Status::ok: return "OK";
        case Status::check: return "Check";
    }
    return "Check";
}
} // namespace umbriel::analysis
