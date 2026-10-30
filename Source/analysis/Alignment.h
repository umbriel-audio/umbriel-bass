// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <atomic>
#include <complex>
#include <functional>
#include <limits>
#include <string>
#include <vector>

#include "../dsp/Crossover.h"

// Alignment utility (14 §5, 09 §2.3): measures the amp path and fits the phase correction that makes the clean and
// amp bands sum without a notch. Offline only: it allocates freely and runs on a loader/worker thread, never on the
// audio thread. The results are coefficients for the dsp/Alignment.h blocks (FractionalDelay, Polarity, Allpass1/2).
//
// The amp path contract (what N13 hands to measure() and align()):
//   - It is the amp band from just after the crossover high-pass to just before the sum: Grunt/Attack shelves, drive,
//     capture, cab, fizz, in the state they will play in (capture size, drive and shelf settings).
//   - It must NOT include the crossover high-pass (the fit applies it, for every Split, slope and Overlap), the clean
//     band, the alignment blocks themselves, the amp level-match gain (FitSettings::ampGain, applied after the path),
//     anything common to both bands before the split (input gain, Comp, envelope filter: ProbeSettings::levelDbfs is
//     the level at the split input) or anything after the sum (EQ, gate, limiter).
//   - Its input must be exactly what the high-pass outputs in the engine: no level-changing block between the two,
//     because the fit models the capture's drive at frequency f as levelDbfs + 20 log10 |HP(f)|. The amp-side
//     Polarity and Allpass may sit before or after the path (neither changes a tone's level).
//
// 1. Probe: Farina exponential sine sweeps (10 Hz .. 0.45 fs) through the path: one at the calibrated level, then a
//    level ladder ladderStepDb apart down to ladderDepthDb below it, plus the level-check level (quietOffsetDb).
//    Behind the high-pass a sweep is still a tone, whose level at frequency f is levelDbfs + 20 log10 |HP(f)|, so the
//    band from Split down to Split/2 drives the capture 6-25 dB softer than a full-band sweep would. The fit
//    evaluates the capture at that level: H_amp(f) interpolated between the two ladder sweeps around it (log
//    magnitude and phase). So one probe still serves every Split, slope and Overlap, and the prediction describes the
//    regime the amp actually plays in. This was chosen over probing behind a few real high-passes because it is
//    exact at the ladder levels for any Split (nothing is interpolated across Splits, slopes or Overlaps) and costs a
//    fixed number of sweeps.
// 2. Estimate: H_amp(f) by regularised cross-spectral deconvolution, Y X* / (|X|^2 + eps). With an exponential sweep
//    the harmonics of a nonlinear path land at negative times in the impulse response, so a window around the linear
//    response removes them (Farina). Welch coherence of the calibrated sweep flags noisy, non-repeatable paths, and
//    its GCC-PHAT gives the bulk delay and broadband polarity, used to place every sweep's window and as the failure
//    fallback.
// 3. Fit: for each correction structure ({delay only, 1st- or 2nd-order allpass on the clean or the amp band} x amp
//    polarity), a deterministic grid search over the allpass corner and Q and a clean delay of 0-2 ms minimises the
//    deepest notch within Split +-1 octave. "Notch" is the cancellation loss 20 log10((|C| + |A|) / |C + A|): 0 dB
//    when the bands add in phase, whatever their levels, so Overlap gaps and level differences aren't mistaken for
//    phase problems.
// 4. Choose: structures whose notch is within simplicityDb of the best are acceptable, and the cheapest of those wins.
//    Cost = allpass order + notch + the group delay the correction adds where its band plays (the clean band up to
//    2 x Split, the amp band above Split / 2), so an allpass has to earn its place: a 2nd-order allpass at 76 Hz that
//    adds 14 ms to the low end loses to a plain delay that is nearly as good. Across the Split grid of one slope, a
//    dynamic programme also charges structureSwitchCost per change of structure between neighbours, so N13 can
//    interpolate within one structure wherever the path allows it. Continuity is weighted heavily on purpose: within
//    Split +-1 octave a delay mimics an allpass to a few hundredths of a dB, so a path that really is an allpass is
//    told apart only by the allpass being right at every Split.
//
// Deterministic: plain sequential double arithmetic and an in-house FFT, so the same input gives bit-identical
// coefficients. The only non-deterministic input is the wall clock, used solely for the timeout.
namespace umbriel::analysis
{
using Slope = dsp::LinkwitzRileyCrossover::Slope;

// Processes numSamples (<= ProbeSettings::blockSize) of the amp path, in -> out (never aliased). May throw.
using AmpPath = std::function<void(const float* input, float* output, int numSamples)>;

struct ProbeSettings
{
    double sampleRate = 48000.0;
    double levelDbfs = -12.0;     // sweep peak at the split input: the calibrated playing level
    double quietOffsetDb = -12.0; // level-check level, relative to levelDbfs; 0 disables the check
    double ladderStepDb = 6.0;    // level ladder below levelDbfs (see 1. above); 0: no ladder
    double ladderDepthDb = 36.0;  // deepest ladder level below levelDbfs; softer drive uses the deepest response
    double sweepSeconds = 1.0;
    double tailSeconds = 0.25;
    double sweepEndHz = 0.0;     // 0: 0.45 fs
    int blockSize = 512;
    double timeoutSeconds = 5.0; // probe + fit; exceeded -> fallback with status Check
    // N13: raised from another thread -> the probe and the grid stop at the next block or grid point and fall back
    // (status Check, "cancelled"), so a newer request never waits for a stale fit. Null: never cancelled.
    const std::atomic<bool>* cancel = nullptr;
    // N13: a delay of the path that the engine matches on the clean band (a capture's or cab's inner resampler), in
    // samples: removed from the measured responses and the bulk delay, so the fit corrects only what remains.
    double pathDelaySamples = 0.0;
    // N13: the grid's own budget once the probe has measured (also within timeoutSeconds); exceeded -> the polarity +
    // delay fallback from the measurement. Infinity: only timeoutSeconds applies.
    double fitTimeoutSeconds = std::numeric_limits<double>::infinity();
};

struct FitSettings
{
    double overlapOct = 0.0;
    double ampGain = 1.0;   // linear gain of the amp band relative to the clean band (the level match), after the path
    double maxDelayMs = 2.0;
    // Choosing a structure (see 4. above). Costs are in units of one allpass order.
    double simplicityDb = 0.3;         // a structure is acceptable within this of the best notch
    double notchCostPerDb = 20.0;      // per dB of notch: 0.05 dB is worth one allpass order
    double delayCostPerMs = 0.3;       // per ms of group delay added (clean delay + allpass, at its worst)
    double structureSwitchCost = 15.0; // per change of structure between neighbouring grid Splits
    double lockedDb = 1.5;  // Locked below this notch depth
    double okDb = 3.0;      // OK up to this; Check above
    double minCoherence = 0.8;
    double levelShiftDb = 3.0; // Check if the fitted correction leaves a deeper notch than this at the quiet level
    double blendLowHz = 30.0, blendHighHz = 2000.0; // Blend-mode fit band
};

enum class Status
{
    locked,
    ok,
    check
};

enum class AllpassType
{
    none,
    firstOrder, // dsp::Allpass1::setCornerHz(allpassHz)
    secondOrder // dsp::Allpass2::setCornerHz(allpassHz), setQ(allpassQ)
};

struct Correction
{
    bool invertAmp = false;   // dsp::Polarity on the amp path
    double cleanDelayMs = 0.0; // dsp::FractionalDelay on the clean path
    AllpassType allpass = AllpassType::none;
    bool allpassOnAmp = false; // else on the clean path
    double allpassHz = 0.0;
    double allpassQ = 0.0;
    // N13: the band carrying the allpass is also polarity-inverted. Never fitted; only manual Phase rotate sets it, so
    // a 1st-order allpass covers a full turn on one band without changing sides at 180 degrees (engine/AutoAlign.h).
    bool allpassInvert = false;

    bool operator==(const Correction&) const = default;

    // Same polarity, allpass type and side: corrections N13 can interpolate between.
    bool sameStructure(const Correction& other) const
    {
        return invertAmp == other.invertAmp && allpass == other.allpass
               && (allpass == AllpassType::none
                   || (allpassOnAmp == other.allpassOnAmp && allpassInvert == other.allpassInvert));
    }
};

struct Measurement
{
    bool valid = false;
    std::string failure;  // why it isn't valid
    double sampleRate = 48000.0;
    std::vector<double> hz; // analysis grid: 1/48 octave from 10 Hz to 0.45 fs
    std::vector<std::complex<double>> response; // H_amp at the calibrated level (== levelResponses[0])
    std::vector<double> levelsDb;               // sweep levels relative to levelDbfs, descending from 0
    std::vector<std::vector<std::complex<double>>> levelResponses; // H_amp at each of levelsDb
    std::vector<double> coherence;              // magnitude-squared coherence, 0..1
    bool bulkValid = false;
    double bulkDelaySamples = 0.0; // GCC-PHAT
    bool bulkInverted = false;
    double quietOffsetDb = 0.0;
};

enum class FitMode
{
    split,
    blend
};

struct Fit
{
    FitMode mode = FitMode::split;
    double splitHz = 0.0; // the band centre in Blend mode
    Slope slope = Slope::lr4;
    double overlapOct = 0.0;
    Correction correction;
    bool predicted = false;   // false for a failure fallback: there's no measurement to predict from
    double notchDb = 0.0;     // deepest in-use cancellation within the band (infinity when not predicted)
    double notchHz = 0.0;
    double bestNotchDb = 0.0; // the best notch any structure reached; notchDb is within simplicityDb of it
    double coherence = 0.0;   // mean over the band
    double quietNotchDb = 0.0;
    Status status = Status::check;
    std::string reason;
    std::vector<double> sumDb; // predicted |clean + amp| in dB at Result::curveHz
};

struct Result
{
    Measurement measurement;
    std::vector<double> curveHz;  // 1/12 octave, 20 Hz .. min(20 kHz, 0.45 fs)
    std::vector<Fit> splitFits;   // for each splitGrid() value: LR2, then LR4
    Fit blendFit;
    double seconds = 0.0;
};

// 10 Split values, 50 .. 1000 Hz, log-spaced on either side of the 150 Hz default, which is exactly on the grid.
std::vector<double> splitGrid();
std::vector<double> curveFrequencies(double sampleRate);

Measurement measure(const AmpPath& path, const ProbeSettings& settings);
// One Split on its own: the cheapest acceptable structure, without grid continuity (so it can differ from align()).
Fit fitSplit(const Measurement& measurement, double splitHz, Slope slope, const FitSettings& settings);
Fit fitBlend(const Measurement& measurement, const FitSettings& settings);
// Probe + the full grid (10 Splits x 2 slopes, continuity along each slope) + the Blend fit.
Result align(const AmpPath& path, const ProbeSettings& probe, const FitSettings& fit);

// H_amp at measurement.hz[index] with the path driven levelDb relative to the calibrated level: interpolated between
// the ladder levels around it (log magnitude and phase), clamped to the ladder's range.
std::complex<double> responseAtLevel(const Measurement& measurement, size_t index, double levelDb);

// The responses the fit uses: the bilinear-mapped analog prototypes the dsp blocks implement. FractionalDelay is taken
// as an ideal delay (its Lagrange droop is negligible below 2 kHz).
std::complex<double> lowBandResponse(double hz, double splitHz, Slope slope, double overlapOct, double sampleRate);
std::complex<double> highBandResponse(double hz, double splitHz, Slope slope, double overlapOct, double sampleRate);
std::complex<double> cleanCorrectionResponse(const Correction& correction, double hz, double sampleRate);
std::complex<double> ampCorrectionResponse(const Correction& correction, double hz, double sampleRate);

const char* toString(Status status);
} // namespace umbriel::analysis
