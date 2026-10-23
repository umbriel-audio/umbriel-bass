// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

// Calibration analysis and recorder (Source/analysis/Calibration.*): LN per Style and LN-low against analytic detector
// readings, the calibration gain equalising a passive and a 12 dB hotter active bass through the real Compressor,
// typical level from a known note distribution, the status cases, and the real-time recorder.

#include <algorithm>
#include <cmath>
#include <complex>
#include <vector>

#include <juce_core/juce_core.h>

#include "AllocationTracker.h"
#include "analysis/Calibration.h"

namespace
{
using namespace umbriel;
using namespace umbriel::analysis;
using dsp::comp::Character;
using dsp::comp::Compressor;

constexpr double fs = 48000.0;
constexpr double pi = dsp::pi;

juce::String nameOf(Character c)
{
    return c == Character::clean ? "Clean" : c == Character::punch ? "Punch" : "Smooth";
}

double dbToGain(double db)
{
    return std::pow(10.0, db / 20.0);
}

// Raised-cosine edges, so the sidechain HPF and the crossover don't overshoot on the onset.
double envelopeAt(double t, double attack, double sustain, double release)
{
    if (t < 0.0)
        return 0.0;
    if (t < attack)
        return 0.5 - 0.5 * std::cos(pi * t / attack);
    if (t < attack + sustain)
        return 1.0;
    if (t < attack + sustain + release)
        return 0.5 + 0.5 * std::cos(pi * (t - attack - sustain) / release);
    return 0.0;
}

struct Partial
{
    double hz, amplitude, phase = 0.0;
};

// Appends a note (sum of partials) with the given envelope, then a gap.
void appendNote(std::vector<float>& out, const std::vector<Partial>& partials, double attack, double sustain,
                double release, double gap)
{
    const size_t n = (size_t) ((attack + sustain + release + gap) * fs);
    for (size_t i = 0; i < n; ++i)
    {
        const double t = (double) i / fs;
        double x = 0.0;
        for (const auto& p : partials)
            x += p.amplitude * std::sin(2.0 * pi * p.hz * t + p.phase);
        out.push_back((float) (envelopeAt(t, attack, sustain, release) * x));
    }
}

// Analytic responses (bilinear, prewarped: the TPT filters are exactly these at the warped frequency).
double warped(double hz, double cornerHz)
{
    return std::tan(pi * hz / fs) / std::tan(pi * cornerHz / fs);
}
double butterworthHp(double hz, double cornerHz)
{
    const double w = warped(hz, cornerHz);
    return w * w / std::sqrt(1.0 + w * w * w * w);
}
double lr4Lp(double hz, double cornerHz)
{
    const double w = warped(hz, cornerHz);
    return 1.0 / (1.0 + w * w * w * w);
}

// Steady sine of peak A at hz through an RMS detector (one-pole on s^2 with time constant ms, then a hold longer than
// the ripple period): s^2 = A^2/2 (1 - cos 2wt), so the held maximum is A^2/2 (1 + |H(2f)|).
double rmsReadingDb(double amplitude, double hz, double ms)
{
    const double c = std::exp(-1000.0 / (ms * fs));
    const auto z = std::polar(1.0, -2.0 * pi * 2.0 * hz / fs);
    const double ripple = (1.0 - c) / std::abs(1.0 - c * z);
    return 10.0 * std::log10(0.5 * amplitude * amplitude * (1.0 + ripple));
}

// The Comp detector reading of a steady sine for a Style, with the default Low Guard (80 Hz).
double compReadingDb(Character c, double amplitude, double hz)
{
    const auto b = dsp::comp::Ballistics::forCharacter(c);
    const double a = amplitude * butterworthHp(hz, 80.0);
    return b.detector == dsp::comp::Detector::peak ? 20.0 * std::log10(a) : rmsReadingDb(a, hz, b.rmsMs);
}

// Largest gain reduction over the whole signal through a real Compressor.
double maxGrDb(Compressor& comp, std::vector<float> signal)
{
    double gr = 0.0;
    for (size_t p = 0; p < signal.size(); p += 512)
    {
        comp.process(signal.data() + p, (int) std::min<size_t>(512, signal.size() - p));
        gr = std::max(gr, (double) comp.getBlockMaxGainReductionDb());
    }
    return gr;
}

// Largest detector level through a real Compressor's meter (independent of the analyser's envelope code).
double meterLevelDb(Character c, std::vector<float> signal)
{
    Compressor comp;
    comp.applySettings(dsp::comp::styleDefaults(c));
    comp.setLoudestNoteDb(200.0);
    comp.prepare(fs, 512);
    double level = -200.0;
    for (size_t p = 0; p < signal.size(); p += 512)
    {
        comp.process(signal.data() + p, (int) std::min<size_t>(512, signal.size() - p));
        level = std::max(level, (double) comp.getBlockMaxLevelDb());
    }
    return level;
}

std::vector<float> scaled(std::vector<float> v, double gainDb)
{
    const auto g = (float) dbToGain(gainDb);
    for (auto& s : v)
        s *= g;
    return v;
}

// A DI's loudest-note snippet: two softer notes, then the loudest note (sustained), on top of the given partials.
std::vector<float> loudestNoteSnippet(const std::vector<Partial>& loudest)
{
    std::vector<float> v;
    auto soft = loudest;
    for (auto& p : soft)
        p.amplitude *= dbToGain(-8.0);
    appendNote(v, soft, 0.05, 0.2, 0.1, 0.1);
    appendNote(v, loudest, 0.05, 1.0, 0.15, 0.2);
    return v;
}

CalibrationAnalyser::Options options()
{
    return {};
}
} // namespace

class CalibrationTests : public juce::UnitTest
{
public:
    CalibrationTests() : juce::UnitTest("Calibration analysis and recorder", "Calibration") {}

    void runTest() override
    {
        loudestNote();
        equalisation();
        lowBand();
        typical();
        statuses();
        recorder();
    }

private:
    void loudestNote()
    {
        beginTest("LN per Style = the analytic detector reading of the loudest note (+-0.5 dB); peak exact");
        const double amp = 0.25, hz = 98.0;
        const auto snippet = loudestNoteSnippet({ { hz, amp } });
        const auto r = CalibrationAnalyser::analyse(snippet, {}, options());
        expect(r.isUsable(), "status: " + r.statusText());
        expectWithinAbsoluteError(r.peakDb, 20.0 * std::log10(amp), 0.02, "sample peak (dBFS)");
        expectWithinAbsoluteError(r.gainDb, -12.0 - 20.0 * std::log10(amp), 0.02, "gain puts the peak at -12 dBFS");
        for (const auto c : calibrationStyles)
        {
            const double expected = compReadingDb(c, amp, hz);
            const double got = r.loudestNoteDb[(size_t) styleIndex(c)];
            logMessage(nameOf(c) + ": LN " + juce::String(got, 3) + " dB, analytic " + juce::String(expected, 3));
            expectWithinAbsoluteError(got, expected, 0.5, nameOf(c) + " LN (dB)");
        }
        logMessage(r.describe());
    }

    void equalisation()
    {
        beginTest("Calibration gain equalises a passive and a 12 dB hotter active bass: GR on LN = Amount +-0.5 dB");
        // Passive: dark (falling harmonics). Active: brighter, scaled so its loudest note peaks 12 dB hotter.
        const auto passive = loudestNoteSnippet({ { 55.0, 0.06 }, { 110.0, 0.025, 0.3 }, { 165.0, 0.008, 1.1 } });
        auto active = loudestNoteSnippet({ { 55.0, 0.06 }, { 110.0, 0.035, 0.3 }, { 165.0, 0.02, 1.1 }, { 220.0, 0.01, 2.0 } });
        const auto rp = CalibrationAnalyser::analyse(passive, {}, options());
        {
            const auto probe = CalibrationAnalyser::analyse(active, {}, options());
            active = scaled(active, rp.peakDb + 12.0 - probe.peakDb);
        }
        const auto ra = CalibrationAnalyser::analyse(active, {}, options());
        expect(rp.isUsable() && ra.isUsable(), "both calibrate: " + rp.statusText() + " / " + ra.statusText());
        expectWithinAbsoluteError(rp.gainDb - ra.gainDb, 12.0, 0.1, "passive needs 12 dB more gain");
        logMessage("passive " + rp.statusText() + "; active " + ra.statusText());

        double worst = 0.0, worstUncalibrated = 0.0;
        for (const auto* r : { &rp, &ra })
        {
            const auto& di = r == &rp ? passive : active;
            const auto gained = scaled(di, r->gainDb);
            float peak = 0.0f;
            for (const float s : gained)
                peak = std::max(peak, std::abs(s));
            expectWithinAbsoluteError(20.0 * std::log10((double) peak), -12.0, 0.05, "calibrated peak = Drive's 0 dB point");

            for (const auto c : calibrationStyles)
                for (const double amount : { 3.0, 8.0, 15.0 })
                {
                    Compressor comp;
                    comp.setStyle(c);
                    comp.setLoudestNoteDb(r->calibratedLoudestNoteDb(c));
                    comp.setAmountDb(amount);
                    comp.prepare(fs, 512);
                    const double gr = maxGrDb(comp, gained);
                    worst = std::max(worst, std::abs(gr - amount));
                    expectWithinAbsoluteError(gr, amount, 0.5, juce::String(r == &rp ? "passive " : "active ")
                                                                   + nameOf(c) + " Amount " + juce::String(amount)
                                                                   + ": GR on LN (dB)");

                    // Precondition: without calibration (LN = -12, raw input) the two basses disagree.
                    Compressor raw;
                    raw.setStyle(c);
                    raw.setAmountDb(amount);
                    raw.prepare(fs, 512);
                    worstUncalibrated = std::max(worstUncalibrated, std::abs(maxGrDb(raw, di) - amount));
                }
        }
        logMessage("worst |GR - Amount| calibrated " + juce::String(worst, 3) + " dB; uncalibrated "
                   + juce::String(worstUncalibrated, 2) + " dB");
        expectGreaterThan(worstUncalibrated, 3.0, "precondition: uncalibrated Amount is off on these basses");
    }

    void lowBand()
    {
        beginTest("LN-low = analytic Low Glue reading after the LR4 low-pass (+-0.5 dB); recompute past 1/3 octave");
        const double lowAmp = 0.3, lowHz = 55.0, highAmp = 0.3, highHz = 700.0;
        std::vector<float> v;
        appendNote(v, { { lowHz, lowAmp }, { highHz, highAmp, 0.7 } }, 0.1, 1.2, 0.1, 0.1);
        const double glueRms = dsp::comp::LowGlue::ballistics().rmsMs;

        auto opts = options();
        auto r = CalibrationAnalyser::analyse(v, {}, opts);
        expect(r.isUsable(), "status: " + r.statusText());
        for (const double split : { 150.0, 50.0, 400.0 })
        {
            CalibrationAnalyser::recomputeLow(r, v, split, fs);
            const double expected = rmsReadingDb(lowAmp * lr4Lp(lowHz, split), lowHz, glueRms);
            logMessage("split " + juce::String(split) + " Hz: LN-low " + juce::String(r.loudestNoteLowDb, 3)
                       + " dB, analytic " + juce::String(expected, 3));
            expectEquals(r.lowPassHz, split, "low-pass corner recorded");
            expectWithinAbsoluteError(r.loudestNoteLowDb, expected, 0.5, "LN-low at " + juce::String(split) + " Hz");
        }
        expectLessThan(r.loudestNoteLowDb, r.loudestNoteDb[0], "precondition: LN-low excludes the 700 Hz partial");

        expect(!CalibrationAnalyser::needsLowRecompute(150.0, 150.0 * std::exp2(0.3)), "0.3 oct up: keep");
        expect(!CalibrationAnalyser::needsLowRecompute(150.0, 150.0 * std::exp2(-0.3)), "0.3 oct down: keep");
        expect(CalibrationAnalyser::needsLowRecompute(150.0, 150.0 * std::exp2(0.34)), "0.34 oct up: recompute");
        expect(CalibrationAnalyser::needsLowRecompute(150.0, 150.0 * std::exp2(-0.34)), "0.34 oct down: recompute");
        expect(CalibrationAnalyser::needsLowRecompute(0.0, 150.0), "never measured: recompute");
    }

    void typical()
    {
        beginTest("Typical level = median note level of the take (+-0.5 dB); skipped take = LN - 6 dB");
        const auto snippet = loudestNoteSnippet({ { 98.0, dbToGain(-12.0) } });
        const double levels[] = { -14, -20, -17, -23, -15, -19, -36, -18, -21, -16, -22, -25, -24 }; // median -20, mean -20.8
        std::vector<float> take;
        for (const double db : levels)
            appendNote(take, { { 98.0, dbToGain(db) } }, 0.05, 0.25, 0.08, 0.12);

        const auto r = CalibrationAnalyser::analyse(snippet, take, options());
        expect(r.isUsable(), "status: " + r.statusText());
        expect(r.takeStatus == TakeStatus::ok, "take status: " + r.takeStatusText());
        expectEquals(r.notesFound, (int) std::size(levels), "notes found");
        for (const auto c : calibrationStyles)
        {
            const double expected = compReadingDb(c, dbToGain(-20.0), 98.0);
            const double got = r.typicalDb[(size_t) styleIndex(c)];
            logMessage(nameOf(c) + ": typical " + juce::String(got, 3) + " dB, analytic " + juce::String(expected, 3));
            expectWithinAbsoluteError(got, expected, 0.5, nameOf(c) + " typical (dB)");
            expectWithinAbsoluteError(r.calibratedTypicalDb(c) - r.calibratedLoudestNoteDb(c), -8.0, 0.5,
                                      nameOf(c) + " typical re LN (dB)");
        }

        const auto skipped = CalibrationAnalyser::analyse(snippet, {}, options());
        expect(skipped.takeStatus == TakeStatus::skipped, "skipped take");
        for (const auto c : calibrationStyles)
            expectWithinAbsoluteError(skipped.typicalDb[(size_t) styleIndex(c)] - skipped.loudestNoteDb[(size_t) styleIndex(c)],
                                      -6.0, 1.0e-9, nameOf(c) + ": skipped typical = LN - 6");

        std::vector<float> two;
        appendNote(two, { { 98.0, 0.1 } }, 0.05, 0.25, 0.08, 0.12);
        appendNote(two, { { 98.0, 0.1 } }, 0.05, 0.25, 0.08, 0.12);
        const auto few = CalibrationAnalyser::analyse(snippet, two, options());
        expect(few.takeStatus == TakeStatus::tooFewNotes, "two notes: " + few.takeStatusText());
        expectWithinAbsoluteError(few.typicalDb[0] - few.loudestNoteDb[0], -6.0, 1.0e-9, "too few notes: LN - 6");

        auto hotTake = scaled(take, 18.0);
        for (auto& s : hotTake)
            s = std::clamp(s, -1.0f, 1.0f);
        const auto hot = CalibrationAnalyser::analyse(snippet, hotTake, options());
        expect(hot.takeStatus == TakeStatus::tooHot, "clipped take: " + hot.takeStatusText());
    }

    void statuses()
    {
        beginTest("Silence, clipping, quiet input and short snippets give the right status; DC doesn't move LN");
        const auto note = loudestNoteSnippet({ { 55.0, 0.2 }, { 110.0, 0.08, 0.4 } });
        const auto ok = CalibrationAnalyser::analyse(note, {}, options());
        expect(ok.status == CalibrationStatus::ok, "precondition: the clean note calibrates");

        const auto silent = CalibrationAnalyser::analyse(std::vector<float>((size_t) (2 * fs), 0.0f), {}, options());
        expect(silent.status == CalibrationStatus::noSignal, "silence: " + silent.statusText());
        expect(!silent.isUsable(), "silence isn't usable");

        const auto hiss = CalibrationAnalyser::analyse(scaled(note, -70.0 - ok.peakDb), {}, options());
        expect(hiss.status == CalibrationStatus::noSignal, "-70 dBFS: " + hiss.statusText());

        const auto quiet = CalibrationAnalyser::analyse(scaled(note, -46.0 - ok.peakDb), {}, options());
        expect(quiet.status == CalibrationStatus::tooQuiet, "-46 dBFS: " + quiet.statusText());
        expect(quiet.statusText().startsWith("Too quiet"), "quiet text: " + quiet.statusText());

        auto clipped = scaled(note, 6.0 - ok.peakDb);
        for (auto& s : clipped)
            s = std::clamp(s, -1.0f, 1.0f);
        const auto hot = CalibrationAnalyser::analyse(clipped, {}, options());
        expect(hot.status == CalibrationStatus::tooHot, "clipped: " + hot.statusText());
        expect(hot.statusText().startsWith("Too hot"), "hot text: " + hot.statusText());

        const auto loudButClean = CalibrationAnalyser::analyse(scaled(note, -0.5 - ok.peakDb), {}, options());
        expect(loudButClean.status == CalibrationStatus::ok, "-0.5 dBFS peak is not clipping");

        const auto shortOne = CalibrationAnalyser::analyse(std::vector<float>(note.begin(), note.begin() + (long) (0.2 * fs)),
                                                           {}, options());
        expect(shortOne.status == CalibrationStatus::tooShort, "0.2 s: " + shortOne.statusText());

        // DC: removed before analysis, so LN is the same as without it, with or without the Low Guard.
        for (const bool guard : { true, false })
        {
            auto opts = options();
            opts.lowGuardOn = guard;
            const auto clean = CalibrationAnalyser::analyse(note, {}, opts);
            auto withDc = note;
            for (auto& s : withDc)
                s += 0.1f;
            const auto dc = CalibrationAnalyser::analyse(withDc, {}, opts);
            expect(dc.status == CalibrationStatus::ok && dc.hasDcOffset(), "DC: ok and flagged");
            expectWithinAbsoluteError(dc.peakDb, clean.peakDb, 0.05, "DC: peak");
            for (const auto c : calibrationStyles)
                expectWithinAbsoluteError(dc.loudestNoteDb[(size_t) styleIndex(c)],
                                          clean.loudestNoteDb[(size_t) styleIndex(c)], 0.05,
                                          nameOf(c) + (guard ? "" : " (no Low Guard)") + ": LN with DC");
            expectWithinAbsoluteError(dc.loudestNoteLowDb, clean.loudestNoteLowDb, 0.05, "DC: LN-low");
            float rawPeak = 0.0f;
            for (const float s : withDc)
                rawPeak = std::max(rawPeak, std::abs(s));
            expectGreaterThan(20.0 * std::log10((double) rawPeak) - clean.peakDb, 0.5,
                              "precondition: the DC moves the raw peak");
        }

        // A strummed chord beats under the detector; Amount still holds on it, as on a single note. LN stays within
        // the refinement range below the real Compressor's meter reading.
        std::vector<float> chord;
        appendNote(chord, { { 41.2, 0.1 }, { 55.0, 0.1, 0.9 }, { 73.4, 0.1, 2.1 }, { 98.0, 0.06, 0.5 } }, 0.02, 1.0, 0.2, 0.1);
        const auto rc = CalibrationAnalyser::analyse(chord, {}, options());
        expect(rc.isUsable(), "chord: " + rc.statusText());
        for (const auto c : calibrationStyles)
        {
            const double ln = rc.loudestNoteDb[(size_t) styleIndex(c)], meter = meterLevelDb(c, chord);
            logMessage(nameOf(c) + ": chord LN " + juce::String(ln, 2) + " dB, detector max " + juce::String(meter, 2));
            expect(ln <= meter + 1.0e-6 && ln >= meter - CalibrationAnalyser::maxRefineDb,
                   nameOf(c) + ": chord LN within the refinement range of the detector maximum");
            for (const double amount : { 3.0, 8.0, 15.0 })
            {
                Compressor comp;
                comp.setStyle(c);
                comp.setLoudestNoteDb(rc.calibratedLoudestNoteDb(c));
                comp.setAmountDb(amount);
                comp.prepare(fs, 512);
                expectWithinAbsoluteError(maxGrDb(comp, scaled(chord, rc.gainDb)), amount, 0.5,
                                          nameOf(c) + ": chord GR on LN at Amount " + juce::String(amount));
            }
        }
    }

    void recorder()
    {
        beginTest("Recorder: push is allocation-free, the take arrives intact, overflow drops and counts");
        CalibrationRecorder rec;
        rec.prepare(fs, 12.0);
        std::vector<float> signal((size_t) (0.25 * fs));
        for (size_t i = 0; i < signal.size(); ++i)
            signal[i] = (float) std::sin(0.01 * (double) i);

        // Not armed: ignored.
        rec.push(signal.data(), 64);
        expect(!rec.drain(), "nothing recorded before start");
        expectEquals((int) rec.getTake().size(), 0, "empty take before start");

        rec.start(0.2);
        expect(rec.isRecording(), "armed");
        alloc_tracker::begin();
        for (size_t p = 0; p + 64 <= signal.size(); p += 64)
            rec.push(signal.data() + p, 64);
        const bool complete = rec.drain();
        const int allocations = alloc_tracker::end();
        expectEquals(allocations, 0, "allocations in push + drain");
        expect(complete && rec.isComplete() && !rec.isRecording(), "take complete and disarmed");
        const auto take = rec.getTake();
        expectEquals((int) take.size(), (int) (0.2 * fs), "take length");
        expect(std::equal(take.begin(), take.end(), signal.begin()), "take = the pushed samples");
        expectEquals((int) rec.getDroppedSamples(), 0, "nothing dropped");

        // Overflow: the consumer doesn't drain while more than the FIFO holds arrives.
        rec.start(10.0);
        const int capacity = rec.getFifoCapacity();
        expectGreaterThan(capacity, (int) (0.3 * fs), "FIFO covers a slow poll");
        std::vector<float> block(1000, 0.1f);
        int pushed = 0;
        while (pushed < capacity + 5000)
        {
            rec.push(block.data(), (int) block.size());
            pushed += (int) block.size();
        }
        expectEquals((int) rec.getDroppedSamples(), pushed - capacity, "dropped = pushed - capacity");
        rec.drain();
        rec.push(block.data(), (int) block.size());
        expectEquals((int) rec.getDroppedSamples(), pushed - capacity, "nothing more dropped after a drain");
        rec.drain();
        expectEquals((int) rec.getTake().size(), capacity + 1000, "the take kept what fitted");

        // A restart discards what was queued from before.
        rec.push(block.data(), (int) block.size());
        rec.start(0.1);
        rec.drain();
        expectEquals((int) rec.getTake().size(), 0, "restart discards the queue");
    }
};

static CalibrationTests calibrationTests;
