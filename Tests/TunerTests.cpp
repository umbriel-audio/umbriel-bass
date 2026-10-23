// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

// Tuner (Source/analysis/Tuner): pitch accuracy on pure and harmonic-rich decaying bass tones from A0 to G3, reference
// A4, silence and noise, a real-time-safe push and FIFO overflow accounting.

#include <algorithm>
#include <cmath>
#include <limits>
#include <random>
#include <vector>

#include <juce_core/juce_core.h>

#include "AllocationTracker.h"
#include "analysis/Tuner.h"

namespace
{
using umbriel::analysis::Tuner;
using umbriel::analysis::TunerReading;

constexpr double rate = 48000.0;
constexpr double twoPi = 6.283185307179586476925;

struct Note
{
    double hz;
    const char* name;
    int octave;
};

// 12-TET against A4 = 440 Hz (exact values, not the rounded names).
double equalTempered(int midi, double reference = 440.0)
{
    return reference * std::exp2((midi - 69) / 12.0);
}

std::vector<float> sine(double hz, double seconds, double amplitude, double fs = rate)
{
    std::vector<float> out((size_t) (seconds * fs));
    for (size_t i = 0; i < out.size(); ++i)
        out[i] = (float) (amplitude * std::sin(twoPi * hz * (double) i / fs + 0.3));
    return out;
}

// Band-limited sawtooth-ish pluck: harmonics at 1/k up to 20 kHz, each decaying a bit faster than the one below
// (as a real string does), overall decay tau = 1.5 s.
std::vector<float> pluck(double hz, double seconds, double peak, double fs = rate)
{
    std::vector<float> out((size_t) (seconds * fs));
    const int harmonics = (int) (20000.0 / hz);
    for (size_t i = 0; i < out.size(); ++i)
    {
        const double t = (double) i / fs;
        double s = 0.0;
        for (int k = 1; k <= harmonics; ++k)
            s += std::sin(twoPi * hz * k * t + 0.1 * k) / k * std::exp(-t * (0.67 + 0.05 * k));
        out[i] = (float) (0.5 * peak * s);
    }
    return out;
}

// Pushes the signal in 256-sample host blocks, analysing every 8 blocks (~43 ms, like a UI poll); returns the
// last reading.
TunerReading feed(Tuner& tuner, const std::vector<float>& signal)
{
    int blocks = 0;
    for (size_t start = 0; start < signal.size(); start += 256)
    {
        tuner.pushSamples(signal.data() + start, (int) std::min((size_t) 256, signal.size() - start));
        if (++blocks % 8 == 0)
            tuner.analyse();
    }
    return tuner.analyse();
}

double centsBetween(double hz, double reference)
{
    return 1200.0 * std::log2(hz / reference);
}
} // namespace

class TunerTests : public juce::UnitTest
{
public:
    TunerTests() : juce::UnitTest("Tuner (TONE3000 TunerDetector, adapted)", "Tuner") {}

    void expectNote(const TunerReading& r, const Note& note, double trueHz, double reference, const juce::String& label)
    {
        expect(r.hasNote, label + ": reports a note");
        if (!r.hasNote)
            return;
        const double hzError = centsBetween(r.hz, trueHz);
        logMessage(label + ": " + juce::String(r.hz, 4) + " Hz (" + juce::String(hzError, 3) + " cents), "
                   + r.noteName + juce::String(r.octave) + " " + juce::String(r.cents, 2) + " c, conf "
                   + juce::String(r.confidence, 2));
        expectWithinAbsoluteError(hzError, 0.0, 1.0, label + ": Hz error (cents)");
        expectEquals(juce::String(r.noteName), juce::String(note.name), label + ": note name");
        expectEquals(r.octave, note.octave, label + ": octave");
        expectWithinAbsoluteError(r.cents, centsBetween(trueHz, equalTempered(r.midiNote, reference)), 1.0,
                                  label + ": cents");
        expectGreaterThan(r.confidence, 0.5, label + ": confidence");
    }

    void runTest() override
    {
        // A0, B0, E1, A1, G2, G3 (MIDI 21, 23, 28, 33, 43, 55).
        const std::vector<std::pair<int, Note>> notes = {
            { 21, { 27.5, "A", 0 } },  { 23, { 30.87, "B", 0 } }, { 28, { 41.2, "E", 1 } },
            { 33, { 55.0, "A", 1 } },  { 43, { 98.0, "G", 2 } },  { 55, { 196.0, "G", 3 } },
        };

        beginTest("Pure tones A0..G3 within 1 cent once settled");
        for (const auto& [midi, note] : notes)
        {
            Tuner tuner;
            tuner.prepare(rate);
            const double hz = equalTempered(midi);
            expectNote(feed(tuner, sine(hz, 1.0, 0.25)), note, hz, 440.0, "sine " + juce::String(note.hz) + " Hz");
        }

        beginTest("Harmonic-rich decaying bass tones A0..G3 within 1 cent once settled");
        for (const auto& [midi, note] : notes)
        {
            Tuner tuner;
            tuner.prepare(rate);
            const double hz = equalTempered(midi);
            // Settled: read 0.8 s into the note (the attack has passed; the note is still decaying).
            expectNote(feed(tuner, pluck(hz, 0.8, 0.5)), note, hz, 440.0, "pluck " + juce::String(note.hz) + " Hz");
        }

        // The decimated YIN alone is ~0.8 cents off on a bright G3 and worse higher up; the full-rate refinement keeps a
        // margin under the 1-cent spec up to the top of a 24-fret G string, at any host rate.
        beginTest("Bright upper-register plucks (G3, D4, G4) within 0.25 cent at 44.1/48/96 kHz");
        for (const double fs : { 44100.0, 48000.0, 96000.0 })
        {
            for (const int midi : { 55, 62, 67 })
            {
                Tuner tuner;
                tuner.prepare(fs);
                const double hz = equalTempered(midi);
                const auto signal = pluck(hz, 0.8, 0.5, fs);
                const auto r = feed(tuner, signal);
                expectEquals((int) tuner.getDroppedSamples(), 0, "precondition: nothing dropped");
                const juce::String label = "pluck MIDI " + juce::String(midi) + " at " + juce::String(fs, 0);
                expect(r.hasNote, label + ": reports a note");
                const double error = r.hasNote ? centsBetween(r.hz, hz) : 100.0;
                logMessage(label + ": " + juce::String(error, 3) + " cents");
                expectWithinAbsoluteError(error, 0.0, 0.25, label + ": Hz error (cents)");
            }
        }

        beginTest("Weak fundamental (passive-pickup low E) avoids the octave error");
        {
            Tuner tuner;
            tuner.prepare(rate);
            const double hz = equalTempered(28);
            std::vector<float> tone((size_t) rate);
            for (size_t i = 0; i < tone.size(); ++i)
            {
                const double t = (double) i / rate;
                tone[i] = (float) (0.08 * std::sin(twoPi * hz * t) + 0.22 * std::sin(twoPi * 2 * hz * t)
                                   + 0.12 * std::sin(twoPi * 3 * hz * t) + 0.06 * std::sin(twoPi * 4 * hz * t));
            }
            expectNote(feed(tuner, tone), { 41.2, "E", 1 }, hz, 440.0, "weak-fundamental E1");
        }

        beginTest("Reference A4 432/440/446 Hz shifts the cents reading");
        for (const double reference : { 432.0, 440.0, 446.0 })
        {
            Tuner tuner;
            tuner.prepare(rate);
            tuner.setReferenceHz(reference);
            expectEquals(tuner.getReferenceHz(), reference, "reference stored");
            // A1 at 440 tuning, read against each reference: 1200 log2(440 / reference) cents from A1.
            const double hz = equalTempered(33);
            const auto r = feed(tuner, sine(hz, 1.0, 0.25));
            expect(r.hasNote, "reports a note");
            const double wanted = centsBetween(440.0, reference);
            logMessage("A4 = " + juce::String(reference, 1) + ": " + r.noteName + juce::String(r.octave) + " "
                       + juce::String(r.cents, 2) + " c (wanted " + juce::String(wanted, 2) + ")");
            expectEquals(juce::String(r.noteName), juce::String("A"), "note name");
            expectEquals(r.octave, 1, "octave");
            expectWithinAbsoluteError(r.cents, wanted, 1.0, "cents against A4 = " + juce::String(reference, 1));

            // A tone tuned to this reference reads 0 cents.
            Tuner tuned;
            tuned.prepare(rate);
            tuned.setReferenceHz(reference);
            const auto t = feed(tuned, sine(equalTempered(33, reference), 1.0, 0.25));
            expectWithinAbsoluteError(t.cents, 0.0, 1.0, "in tune against A4 = " + juce::String(reference, 1));
        }
        {
            Tuner tuner;
            tuner.setReferenceHz(std::numeric_limits<double>::quiet_NaN());
            tuner.setReferenceHz(std::numeric_limits<double>::infinity());
            expectEquals(tuner.getReferenceHz(), 440.0, "non-finite reference ignored");
            tuner.setReferenceHz(1000.0);
            expectEquals(tuner.getReferenceHz(), Tuner::maxReferenceHz, "reference clamped");
        }

        beginTest("Silence and noise report no note");
        {
            Tuner tuner;
            tuner.prepare(rate);
            const auto silent = feed(tuner, std::vector<float>((size_t) rate, 0.0f));
            expect(!silent.hasNote, "silence");
            expectEquals(silent.hz, 0.0, "silence Hz");

            std::mt19937 rng(7);
            std::uniform_real_distribution<float> dist(-0.2f, 0.2f);
            for (int seed = 0; seed < 3; ++seed)
            {
                std::vector<float> noise((size_t) rate);
                for (auto& s : noise)
                    s = dist(rng);
                const auto noisy = feed(tuner, noise);
                expectGreaterThan(noisy.levelDb, -30.0, "precondition: the noise is loud");
                expect(!noisy.hasNote, "white noise " + juce::String(seed) + " reports no note");
            }

            // The same tuner still finds a note afterwards (it isn't just failing everything).
            expect(feed(tuner, sine(55.0, 1.0, 0.25)).hasNote, "precondition: detects a note after the noise");
        }

        beginTest("Audio-thread push doesn't allocate");
        {
            Tuner tuner;
            tuner.prepare(rate);
            const auto signal = pluck(41.2, 0.5, 0.5);
            alloc_tracker::begin();
            for (size_t start = 0; start + 64 <= signal.size(); start += 64)
                tuner.pushSamples(signal.data() + start, 64);
            const int allocations = alloc_tracker::end();
            expectEquals(allocations, 0, "allocations in pushSamples");
            expect(tuner.analyse().hasNote, "precondition: the pushed samples arrived");
        }

        beginTest("FIFO overflow drops and counts; disabled tuner ignores input");
        {
            Tuner tuner;
            tuner.prepare(rate);
            const int capacity = tuner.getFifoCapacity();
            expectGreaterThan(capacity, (int) (0.3 * rate), "capacity covers a slow poll");
            std::vector<float> block(1000, 0.1f);
            int pushed = 0;
            while (pushed < capacity + 5000)
            {
                tuner.pushSamples(block.data(), (int) block.size());
                pushed += (int) block.size();
            }
            expectEquals((int) tuner.getDroppedSamples(), pushed - capacity, "dropped = pushed - capacity");
            tuner.analyse(); // drains
            tuner.pushSamples(block.data(), (int) block.size());
            expectEquals((int) tuner.getDroppedSamples(), pushed - capacity, "nothing more dropped after a drain");

            tuner.setEnabled(false);
            for (int i = 0; i < 100; ++i)
                tuner.pushSamples(block.data(), (int) block.size());
            expectEquals((int) tuner.getDroppedSamples(), pushed - capacity, "disabled: no input taken");

            tuner.prepare(rate);
            expectEquals((int) tuner.getDroppedSamples(), 0, "prepare() resets the count");
        }

        beginTest("Tuner-mute flag");
        {
            Tuner tuner;
            expect(!tuner.isOutputMuted(), "off by default");
            tuner.setOutputMuted(true);
            expect(tuner.isOutputMuted(), "set");
            tuner.setOutputMuted(false);
            expect(!tuner.isOutputMuted(), "cleared");
        }
    }
};

static TunerTests tunerTests;
