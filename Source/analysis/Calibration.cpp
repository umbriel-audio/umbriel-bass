// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "Calibration.h"

#include <algorithm>
#include <cmath>
#include <numeric>

namespace umbriel::analysis
{
namespace
{
using namespace umbriel::dsp;

constexpr int hop = comp::Engine::controlInterval;
constexpr double floorDb = comp::Engine::floorDb;

double gainToDb(double g)
{
    return g > 0.0 ? 20.0 * std::log10(g) : floorDb;
}

double meanOf(const std::vector<float>& x)
{
    if (x.empty())
        return 0.0;
    return std::accumulate(x.begin(), x.end(), 0.0) / (double) x.size();
}

int countClipped(const std::vector<float>& x)
{
    return (int) std::count_if(x.begin(), x.end(),
                               [](float s) { return std::abs(s) >= CalibrationAnalyser::clipLevel; });
}

std::vector<float> withoutDc(const std::vector<float>& x, double mean)
{
    std::vector<float> y(x.size());
    std::transform(x.begin(), x.end(), y.begin(), [mean](float s) { return (float) (s - mean); });
    return y;
}

double peakDbOf(const std::vector<float>& x)
{
    float peak = 0.0f;
    for (const float s : x)
        peak = std::max(peak, std::abs(s));
    return gainToDb(peak);
}

// Runs a block's detector over the signal in control-interval chunks and reads its level meter per chunk.
template <typename B>
std::vector<double> envelopeOf(B& block, std::vector<float> signal)
{
    block.setLoudestNoteDb(200.0); // threshold far above everything: the detector runs, nothing is reduced
    block.reset();
    std::vector<double> env;
    env.reserve(signal.size() / hop + 1);
    for (size_t p = 0; p < signal.size(); p += hop)
    {
        block.process(signal.data() + p, (int) std::min<size_t>(hop, signal.size() - p));
        env.push_back(block.getBlockMaxLevelDb());
    }
    return env;
}

double maxOf(const std::vector<double>& v)
{
    return v.empty() ? floorDb : *std::max_element(v.begin(), v.end());
}

double lowEnvelopeMax(const std::vector<float>& signal, double lowPassHz, double sampleRate)
{
    LinkwitzRileyCrossover crossover;
    crossover.prepare(sampleRate, (int) signal.size());
    crossover.setSlope(LinkwitzRileyCrossover::Slope::lr4);
    crossover.setSplitHzImmediate(lowPassHz);
    crossover.setOverlapOctImmediate(0.0);
    std::vector<float> low(signal.size()), high(signal.size());
    crossover.process(signal.data(), low.data(), high.data(), (int) signal.size());

    comp::LowGlue glue;
    glue.prepare(sampleRate, hop);
    return maxOf(envelopeOf(glue, std::move(low)));
}

void applyStyle(comp::Compressor& comp, dsp::comp::Character c, const CalibrationAnalyser::Options& options)
{
    auto settings = comp::styleDefaults(c);
    settings.lowGuardOn = options.lowGuardOn;
    settings.lowGuardHz = options.lowGuardHz;
    comp.applySettings(settings);
}

double maxGainReductionDb(comp::Compressor& comp, std::vector<float> signal)
{
    comp.reset();
    double gr = 0.0;
    for (size_t p = 0; p < signal.size(); p += 512)
    {
        comp.process(signal.data() + p, (int) std::min<size_t>(512, signal.size() - p));
        gr = std::max(gr, (double) comp.getBlockMaxGainReductionDb());
    }
    return gr;
}

// The detector maximum is where the static curve puts Amount. On a steady note the gain follows it; on a spiky
// input (a pick, a strummed chord beating under the peak detector) the attack can't reach a peak that lasts only
// the hold time, and the reduction falls short. So LN is nudged down until the Style, at its default settings, puts
// exactly the reference Amount on the snippet: "Amount = reduction on your loudest note" is what the player reads.
double refineLoudestNote(const std::vector<float>& signal, dsp::comp::Character c,
                         const CalibrationAnalyser::Options& options, double detectorMaxDb)
{
    comp::Compressor comp;
    applyStyle(comp, c, options);
    comp.prepare(options.sampleRate, 512);
    const double slope = comp::Engine::slopeOf(comp.getRatio());
    const double amount = CalibrationAnalyser::refineAmountDb;
    double ln = detectorMaxDb;
    for (int iteration = 0; iteration < 4; ++iteration)
    {
        comp.setLoudestNoteDb(ln);
        comp.setAmountDb(amount);
        const double error = maxGainReductionDb(comp, signal) - amount;
        if (std::abs(error) < 0.01)
            break;
        ln = std::clamp(ln + error / slope, detectorMaxDb - CalibrationAnalyser::maxRefineDb, detectorMaxDb);
    }
    return ln;
}

// Note levels: peaks of the detector envelope, separated by a fall and a rise of at least noteFallDb / noteRiseDb.
std::vector<double> noteLevels(const std::vector<double>& env, double gateDb)
{
    std::vector<double> notes;
    bool inNote = false;
    double runMax = floorDb, runMin = 1.0e9;
    for (const double e : env)
    {
        if (!inNote)
        {
            runMin = std::min(runMin, e);
            if (e > gateDb && e >= runMin + CalibrationAnalyser::noteRiseDb)
            {
                inNote = true;
                runMax = e;
            }
        }
        else if (e > runMax)
        {
            runMax = e;
        }
        else if (e < runMax - CalibrationAnalyser::noteFallDb || e <= gateDb)
        {
            notes.push_back(runMax);
            inNote = false;
            runMin = e;
        }
    }
    if (inNote)
        notes.push_back(runMax);
    return notes;
}

double median(std::vector<double> v)
{
    std::sort(v.begin(), v.end());
    const size_t n = v.size();
    return n % 2 == 1 ? v[n / 2] : 0.5 * (v[n / 2 - 1] + v[n / 2]);
}

juce::String signedDb(double db)
{
    return (db >= 0.0 ? "+" : "") + juce::String(db, 1) + " dB";
}
} // namespace

int styleIndex(dsp::comp::Character c) noexcept
{
    for (size_t i = 0; i < calibrationStyles.size(); ++i)
        if (calibrationStyles[i] == c)
            return (int) i;
    return 0;
}

const char* toString(CalibrationStatus s) noexcept
{
    switch (s)
    {
        case CalibrationStatus::ok: return "ok";
        case CalibrationStatus::noSignal: return "no signal";
        case CalibrationStatus::tooQuiet: return "too quiet";
        case CalibrationStatus::tooHot: return "too hot";
        case CalibrationStatus::tooShort: return "too short";
    }
    return "";
}

const char* toString(TakeStatus s) noexcept
{
    switch (s)
    {
        case TakeStatus::skipped: return "skipped";
        case TakeStatus::ok: return "ok";
        case TakeStatus::tooFewNotes: return "too few notes";
        case TakeStatus::noSignal: return "no signal";
        case TakeStatus::tooHot: return "too hot";
    }
    return "";
}

juce::String CalibrationResult::statusText() const
{
    switch (status)
    {
        case CalibrationStatus::ok:
            return "Calibrated: loudest note " + juce::String(peakDb, 1) + " dBFS peak, gain " + signedDb(gainDb);
        case CalibrationStatus::noSignal:
            return "No signal. Check the input and play your loudest note.";
        case CalibrationStatus::tooQuiet:
            return "Too quiet (" + juce::String(peakDb, 1) + " dBFS peak). Turn up the interface gain and try again.";
        case CalibrationStatus::tooHot:
            return "Too hot: the input clipped. Turn down the interface gain and try again.";
        case CalibrationStatus::tooShort:
            return "Too short. Let the note ring for about 2 seconds.";
    }
    return {};
}

juce::String CalibrationResult::takeStatusText() const
{
    switch (takeStatus)
    {
        case TakeStatus::skipped: return "Typical level: LN - 6 dB (\"play normally\" skipped)";
        case TakeStatus::ok: return "Typical level from " + juce::String(notesFound) + " notes";
        case TakeStatus::tooFewNotes:
            return "Only " + juce::String(notesFound) + " notes found; typical level set to LN - 6 dB";
        case TakeStatus::noSignal: return "No signal in the \"play normally\" take; typical level set to LN - 6 dB";
        case TakeStatus::tooHot: return "The \"play normally\" take clipped; typical level set to LN - 6 dB";
    }
    return {};
}

juce::String CalibrationResult::describe() const
{
    juce::String s = statusText();
    if (!isUsable())
        return s;
    s << "\n" << takeStatusText();
    static constexpr const char* names[] = { "Smooth", "Punch", "Clean" };
    for (size_t i = 0; i < calibrationStyles.size(); ++i)
        s << "\n" << names[i] << ": LN " << juce::String(loudestNoteDb[i] + gainDb, 1) << " dB, typical "
          << juce::String(typicalDb[i] + gainDb, 1) << " dB (detector units, after the gain)";
    s << "\nLN-low " << juce::String(loudestNoteLowDb + gainDb, 1) << " dB at " << juce::String(lowPassHz, 0) << " Hz";
    if (hasDcOffset())
        s << "\nDC offset " << juce::String(dcOffset, 4) << " removed";
    return s;
}

std::vector<double> CalibrationAnalyser::compEnvelope(const std::vector<float>& signal, dsp::comp::Character c,
                                                      const Options& options)
{
    comp::Compressor detector;
    applyStyle(detector, c, options);
    detector.prepare(options.sampleRate, hop);
    return envelopeOf(detector, signal);
}

CalibrationResult CalibrationAnalyser::analyse(const std::vector<float>& loudestNote, const std::vector<float>& take,
                                               const Options& options)
{
    CalibrationResult r;
    r.loudestNoteDb.fill(floorDb);
    r.typicalDb.fill(floorDb);
    r.lowPassHz = options.lowPassHz;

    if ((double) loudestNote.size() < minLoudestSeconds * options.sampleRate)
    {
        r.status = CalibrationStatus::tooShort;
        return r;
    }

    r.clippedSamples = countClipped(loudestNote);
    r.dcOffset = meanOf(loudestNote);
    const auto clean = withoutDc(loudestNote, r.dcOffset);
    r.peakDb = peakDbOf(clean);

    if (r.peakDb < silenceDb)
        r.status = CalibrationStatus::noSignal;
    else if (r.clippedSamples > maxClippedSamples)
        r.status = CalibrationStatus::tooHot;
    else if (r.peakDb < tooQuietDb)
        r.status = CalibrationStatus::tooQuiet;
    else
        r.status = CalibrationStatus::ok;
    if (!r.isUsable())
        return r;

    r.gainDb = std::clamp(CalibrationResult::referencePeakDb - r.peakDb, -maxGainDb, maxGainDb);
    for (size_t i = 0; i < calibrationStyles.size(); ++i)
        r.loudestNoteDb[i] = refineLoudestNote(clean, calibrationStyles[i], options,
                                               maxOf(compEnvelope(clean, calibrationStyles[i], options)));
    recomputeLow(r, loudestNote, options.lowPassHz, options.sampleRate);

    for (size_t i = 0; i < calibrationStyles.size(); ++i)
        r.typicalDb[i] = r.loudestNoteDb[i] + CalibrationResult::typicalBelowLoudestDb;

    if (take.empty())
        return r;

    const auto takeClean = withoutDc(take, meanOf(take));
    const double takePeakDb = peakDbOf(takeClean);
    if (takePeakDb < silenceDb)
    {
        r.takeStatus = TakeStatus::noSignal;
        return r;
    }
    if (countClipped(take) > maxClippedSamples)
    {
        r.takeStatus = TakeStatus::tooHot;
        return r;
    }

    std::array<double, 3> typical {};
    for (size_t i = 0; i < calibrationStyles.size(); ++i)
    {
        const auto env = compEnvelope(takeClean, calibrationStyles[i], options);
        const auto notes = noteLevels(env, std::max(silenceDb, maxOf(env) - noteGateBelowPeakDb));
        if (i == 0)
            r.notesFound = (int) notes.size();
        if ((int) notes.size() < minNotes)
        {
            r.takeStatus = TakeStatus::tooFewNotes;
            return r;
        }
        // The typical level can't be above the loudest note, nor absurdly far below it.
        typical[i] = std::clamp(median(notes), r.loudestNoteDb[i] - 30.0, r.loudestNoteDb[i]);
    }
    r.typicalDb = typical;
    r.takeStatus = TakeStatus::ok;
    return r;
}

void CalibrationAnalyser::recomputeLow(CalibrationResult& result, const std::vector<float>& loudestNote,
                                       double lowPassHz, double sampleRate)
{
    const double hz = std::clamp(lowPassHz, LinkwitzRileyCrossover::minSplitHz, LinkwitzRileyCrossover::maxSplitHz);
    result.lowPassHz = hz;
    result.loudestNoteLowDb = lowEnvelopeMax(withoutDc(loudestNote, meanOf(loudestNote)), hz, sampleRate);
}

bool CalibrationAnalyser::needsLowRecompute(double measuredAtHz, double currentHz) noexcept
{
    if (!(measuredAtHz > 0.0 && currentHz > 0.0 && std::isfinite(measuredAtHz) && std::isfinite(currentHz)))
        return true;
    return std::abs(std::log2(currentHz / measuredAtHz)) > lowRecomputeOctaves;
}

// ---- Recorder -------------------------------------------------------------------

void CalibrationRecorder::prepare(double newSampleRate, double maxTakeSeconds)
{
    sampleRate = newSampleRate > 0.0 && std::isfinite(newSampleRate) ? newSampleRate : 48000.0;
    armed.store(false, std::memory_order_relaxed);
    fifoCapacity = juce::nextPowerOfTwo(juce::roundToInt(fifoSeconds * sampleRate));
    // AbstractFifo holds one less than its size.
    fifoBuffer.assign((size_t) fifoCapacity + 1, 0.0f);
    fifo.setTotalSize(fifoCapacity + 1);
    fifo.reset();
    droppedSamples.store(0, std::memory_order_relaxed);
    take.assign((size_t) std::max(1.0, std::ceil(maxTakeSeconds * sampleRate)), 0.0f);
    taken = target = 0;
}

void CalibrationRecorder::push(const float* samples, int numSamples) noexcept
{
    if (numSamples <= 0 || !armed.load(std::memory_order_relaxed))
        return;

    int start1 = 0, size1 = 0, start2 = 0, size2 = 0;
    fifo.prepareToWrite(numSamples, start1, size1, start2, size2);
    std::copy(samples, samples + size1, fifoBuffer.data() + start1);
    std::copy(samples + size1, samples + size1 + size2, fifoBuffer.data() + start2);
    fifo.finishedWrite(size1 + size2);

    if (const int dropped = numSamples - size1 - size2; dropped > 0)
        droppedSamples.fetch_add((std::uint64_t) dropped, std::memory_order_relaxed);
}

void CalibrationRecorder::start(double seconds) noexcept
{
    armed.store(false, std::memory_order_relaxed);
    const int queued = fifo.getNumReady();
    int start1 = 0, size1 = 0, start2 = 0, size2 = 0;
    fifo.prepareToRead(queued, start1, size1, start2, size2);
    fifo.finishedRead(size1 + size2);
    taken = 0;
    target = std::min(take.size(), (size_t) std::max(0.0, std::round(seconds * sampleRate)));
    droppedSamples.store(0, std::memory_order_relaxed);
    drainedPeak = 0.0f;
    armed.store(target > 0, std::memory_order_relaxed);
}

bool CalibrationRecorder::drain() noexcept
{
    const int wanted = (int) std::min<size_t>((size_t) fifo.getNumReady(), target - std::min(target, taken));
    int start1 = 0, size1 = 0, start2 = 0, size2 = 0;
    fifo.prepareToRead(wanted, start1, size1, start2, size2);
    std::copy(fifoBuffer.data() + start1, fifoBuffer.data() + start1 + size1, take.data() + taken);
    std::copy(fifoBuffer.data() + start2, fifoBuffer.data() + start2 + size2, take.data() + taken + (size_t) size1);
    fifo.finishedRead(size1 + size2);
    for (size_t i = taken; i < taken + (size_t) (size1 + size2); ++i)
        drainedPeak = std::max(drainedPeak, std::abs(take[i]));
    taken += (size_t) (size1 + size2);

    if (isComplete())
    {
        armed.store(false, std::memory_order_relaxed);
        // Discard whatever arrived beyond the take.
        fifo.prepareToRead(fifo.getNumReady(), start1, size1, start2, size2);
        fifo.finishedRead(size1 + size2);
    }
    return isComplete();
}
} // namespace umbriel::analysis
