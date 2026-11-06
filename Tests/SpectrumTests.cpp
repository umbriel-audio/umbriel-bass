// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

// F2: the EQ page's live spectrum and Fizz Auto's heard state. The spectrum tap (the Bass EQ's output, a second
// lock-free analysis feed next to the sonar) delivers engine-rate samples in order, counts overflow, never allocates on
// the audio thread, and changes nothing about the audio or the latency; the EQ curve's analyser shows a played sine's
// peak, allocation-free per frame, at most 30 fps and only while showing. Fizz Auto follows the cab as it is heard:
// a bypass that waits for a cab swap's fade plays no fizz until the cab actually fades, and every cab transition is
// click-free. Category "Spectrum". Drives the real processor.

#include <algorithm>
#include <cmath>
#include <vector>

#include <juce_audio_processors/juce_audio_processors.h>

#include "AllocationTracker.h"
#include "PluginProcessor.h"
#include "TestDsp.h"
#include "TestSignals.h"
#include "ui/UiModel.h"
#include "ui/pages/graphs/EqCurve.h"

namespace
{
using Slot = UmbrielProcessor::Slot;
namespace ids = umbriel::params;
using umbriel::ui::UiModel;
using umbriel::ui::graphs::EqCurveEditor;
using umbriel::ui::graphs::EqSpectrumAnalyser;

constexpr double engineRate = 48000.0;

std::unique_ptr<UmbrielProcessor> makeProcessor(double sampleRate, int blockSize)
{
    auto processor = std::make_unique<UmbrielProcessor>();
    processor->selectProfile({});
    processor->setRateAndBufferSizeDetails(sampleRate, blockSize);
    processor->prepareToPlay(sampleRate, blockSize);
    return processor;
}

void setParameter(UmbrielProcessor& processor, const char* id, float plainValue)
{
    auto* parameter = processor.parameters.getParameter(id);
    jassert(parameter != nullptr);
    parameter->setValueNotifyingHost(parameter->convertTo0to1(plainValue));
}

struct Render
{
    std::vector<float> output;
    int allocations = 0;
};

// Mono input on channel 0 of a stereo buffer, host blocks cycling through `pattern`. beforeBlock(k) and afterBlock(k)
// run on this thread around each block (the message thread's view: parameter changes before, tap reads after).
template <typename BeforeBlock, typename AfterBlock>
Render renderWith(UmbrielProcessor& processor, const std::vector<float>& input, const std::vector<int>& pattern,
                  BeforeBlock&& beforeBlock, AfterBlock&& afterBlock)
{
    Render result;
    result.output.resize(input.size());
    juce::AudioBuffer<float> buffer(2, *std::max_element(pattern.begin(), pattern.end()));
    juce::MidiBuffer midi;
    size_t position = 0;
    for (size_t k = 0; position < input.size(); ++k)
    {
        beforeBlock((int) k);
        const int n = (int) std::min<size_t>((size_t) pattern[k % pattern.size()], input.size() - position);
        buffer.setSize(2, n, false, false, true);
        buffer.clear();
        buffer.copyFrom(0, 0, input.data() + position, n);
        alloc_tracker::begin();
        processor.processBlock(buffer, midi);
        result.allocations += alloc_tracker::end();
        std::copy_n(buffer.getReadPointer(0), n, result.output.begin() + (std::ptrdiff_t) position);
        position += (size_t) n;
        afterBlock((int) k);
    }
    return result;
}

Render render(UmbrielProcessor& processor, const std::vector<float>& input, const std::vector<int>& pattern = { 512 })
{
    return renderWith(processor, input, pattern, [](int) {}, [](int) {});
}

// Drains the EQ spectrum tap into `into`; returns how many samples it read.
size_t drain(UmbrielProcessor& processor, std::vector<float>& into)
{
    std::vector<float> chunk(4096);
    size_t total = 0;
    for (;;)
    {
        const int n = processor.readEqSpectrum(chunk.data(), (int) chunk.size());
        if (n <= 0)
            break;
        into.insert(into.end(), chunk.begin(), chunk.begin() + n);
        total += (size_t) n;
    }
    return total;
}

bool bitIdentical(const std::vector<float>& a, const std::vector<float>& b)
{
    return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin());
}

float maxStep(const std::vector<float>& x, size_t from, size_t to)
{
    float m = 0.0f;
    for (size_t i = std::max<size_t>(from, 1); i < std::min(to, x.size()); ++i)
        m = std::max(m, std::abs(x[i] - x[i - 1]));
    return m;
}

// A rig that makes sound through every stage the tap sits after: a capture, a cab, EQ boosts; limiter off, so the
// output after the EQ is the EQ's output.
void colourfulRig(UmbrielProcessor& processor)
{
    processor.loadModel(Slot::model, test_dsp::identity(engineRate));
    processor.loadModel(Slot::ir, test_dsp::gain(engineRate, 0.5f));
    setParameter(processor, ids::eqOn, 1.0f);
    setParameter(processor, ids::eqBass, 6.0f);
    setParameter(processor, ids::eqHighMid, -6.0f);
    setParameter(processor, ids::limiterOn, 0.0f);
}

// A 48 kHz sine that hands out only what the test made "available", like a real-time tap.
struct SineTap
{
    double hz = 1000.0, amplitude = 0.25, phase = 0.0; // -12 dBFS
    int available = 0;
    juce::int64 read = 0;

    int operator()(float* dest, int maxSamples)
    {
        const int n = juce::jmin(available, maxSamples);
        for (int i = 0; i < n; ++i)
        {
            dest[i] = (float) (amplitude * std::sin(phase));
            phase += juce::MathConstants<double>::twoPi * hz / engineRate;
        }
        available -= n;
        read += n;
        return n;
    }
};

// A tap that hands out queued samples in order, like the FIFO: add() queues a tone, as if the engine had pushed it.
struct QueueTap
{
    std::vector<float> samples;
    size_t next = 0;
    double phase = 0.0;

    void add(double hz, double amplitude, int count)
    {
        for (int i = 0; i < count; ++i)
        {
            samples.push_back((float) (amplitude * std::sin(phase)));
            phase += juce::MathConstants<double>::twoPi * hz / engineRate;
        }
    }
    int pending() const { return (int) (samples.size() - next); }

    int operator()(float* dest, int maxSamples)
    {
        const int n = juce::jmin(pending(), maxSamples);
        std::copy_n(samples.begin() + (std::ptrdiff_t) next, n, dest);
        next += (size_t) n;
        return n;
    }
};

// A desktop window holding the curve, so it really shows (and hides with setVisible).
struct ShownCurve
{
    explicit ShownCurve(EqCurveEditor& c) : curve(c)
    {
        window.setSize(900, 320);
        curve.setBounds(0, 0, 900, 320);
        window.addAndMakeVisible(curve);
        window.addToDesktop(0);
        window.setVisible(true);
        curve.refresh();
    }
    ~ShownCurve()
    {
        window.removeChildComponent(&curve);
        window.removeFromDesktop();
    }
    EqCurveEditor& curve;
    juce::Component window;
};
} // namespace

class SpectrumTests : public juce::UnitTest
{
public:
    SpectrumTests() : juce::UnitTest("EQ spectrum and Fizz Auto", "Spectrum") {}

    void runTest() override
    {
        tapTests();
        viewTests();
        fizzTests();
    }

private:
    void tapTests()
    {
        beginTest("EQ spectrum tap: the EQ's output, in order, one sample per engine-rate sample");
        {
            auto processor = makeProcessor(engineRate, 256);
            colourfulRig(*processor);
            const auto input = test_signals::bandLimitedNoise(engineRate, 12000.0, (size_t) (0.25 * engineRate));
            std::vector<float> tap;
            const auto out = renderWith(*processor, input, { 256 }, [](int) {}, [&](int) { drain(*processor, tap); });
            // From 50 ms in: past the limiter's 20 ms fade out (it starts on in a fresh instance).
            float worst = 0.0f;
            for (size_t i = (size_t) (0.05 * engineRate); i < std::min(tap.size(), out.output.size()); ++i)
                worst = std::max(worst, std::abs(tap[i] - out.output[i]));
            logMessage("  48 kHz: " + juce::String((int) tap.size()) + " tap samples for " + juce::String((int) input.size())
                       + " host samples; max |tap - output| " + juce::String(worst, 9));
            expectGreaterThan(test_signals::rms(out.output), 0.01, "precondition: the rig makes sound");
            expect(processor->getEngine().getSlot(engine::Engine::SlotId::cab).getActiveModel() != nullptr, "precondition: cab");
            expectEquals((int) tap.size(), (int) input.size(), "one tap sample per sample at the engine rate");
            expectLessThan(worst, 1.0e-6f, "the tap is the signal after the EQ, sample for sample (limiter off)");
            expectEquals((int) processor->getEqSpectrumDroppedCount(), 0, "nothing dropped while read every block");
        }

        beginTest("EQ spectrum tap at a 44.1 kHz host: samples at the engine rate");
        {
            const double hostRate = 44100.0;
            auto processor = makeProcessor(hostRate, 441);
            colourfulRig(*processor);
            const auto input = test_signals::sine(hostRate, 1000.0, (size_t) hostRate, 0.25f);
            std::vector<float> tap;
            renderWith(*processor, input, { 441 }, [](int) {}, [&](int) { drain(*processor, tap); });
            const double expected = (double) input.size() * engineRate / hostRate;
            logMessage("  44.1 kHz: " + juce::String((int) tap.size()) + " tap samples (expected about "
                       + juce::String(expected, 0) + ")");
            expectWithinAbsoluteError((double) tap.size(), expected, 600.0, "engine-rate samples");
            expectWithinAbsoluteError(UmbrielProcessor::eqSpectrumSampleRate, engineRate, 1.0e-9);
            expectWithinAbsoluteError(UiModel::eqSpectrumSampleRate, engineRate, 1.0e-9);
            // The tone sits at 1 kHz on the engine-rate axis: count zero crossings over the last half second.
            const size_t from = tap.size() / 2;
            int crossings = 0;
            for (size_t i = from + 1; i < tap.size(); ++i)
                crossings += (tap[i - 1] < 0.0f) != (tap[i] < 0.0f) ? 1 : 0;
            const double hz = crossings / 2.0 / ((double) (tap.size() - from) / engineRate);
            expectWithinAbsoluteError(hz, 1000.0, 10.0, "the tone's frequency at the engine rate");
        }

        beginTest("EQ spectrum tap: >= 250 ms, overflow dropped and counted, nothing blocks");
        {
            expectGreaterOrEqual(engine::SonarFifo::capacity - 1, (int) (0.25 * engineRate), "FIFO holds >= 250 ms");
            auto processor = makeProcessor(engineRate, 512);
            colourfulRig(*processor);
            const auto input = test_signals::sine(engineRate, 200.0, (size_t) engineRate, 0.25f);
            const auto r = render(*processor, input); // no consumer
            std::vector<float> tap;
            const size_t ready = drain(*processor, tap);
            const auto dropped = processor->getEqSpectrumDroppedCount();
            logMessage("  1 s with no consumer: " + juce::String((int) ready) + " held, " + juce::String((juce::int64) dropped)
                       + " dropped");
            expectEquals(r.allocations, 0, "no audio-thread allocation");
            expectEquals((int) ready, engine::SonarFifo::capacity - 1, "the FIFO filled");
            expectEquals((juce::int64) (dropped + ready), (juce::int64) input.size(), "every sample held or counted");
            // The held samples are the oldest (a full FIFO drops the newest): they match the start of the output.
            float worst = 0.0f;
            for (size_t i = (size_t) (0.05 * engineRate); i < ready; ++i)
                worst = std::max(worst, std::abs(tap[i] - r.output[i]));
            expectLessThan(worst, 1.0e-6f, "what was held arrived in order");
            // A reader that comes back gets live samples again.
            const auto after = render(*processor, std::vector<float>(512, 0.1f));
            std::vector<float> more;
            expectEquals((int) drain(*processor, more), 512, "reading resumes");
            expectEquals(after.allocations, 0);
        }

        beginTest("EQ spectrum tap: allocation-free, bit-identical audio with and without a consumer, chunk-invariant, latency unchanged");
        {
            const auto input = test_signals::bandLimitedNoise(engineRate, 12000.0, (size_t) (0.5 * engineRate), 7);
            std::vector<float> referenceTap;
            std::vector<float> reference;
            int referenceLatency = -1;
            for (const bool consume : { false, true })
                for (const auto& pattern : std::vector<std::vector<int>> { { 512 }, { 100, 333, 79, 512, 1 }, { 1536 } })
                {
                    auto processor = makeProcessor(engineRate, 512);
                    colourfulRig(*processor);
                    const int latencyBefore = processor->getLatencySamples();
                    std::vector<float> tap;
                    const auto r = renderWith(*processor, input, pattern, [](int) {},
                                              [&](int) {
                                                  if (consume)
                                                      drain(*processor, tap);
                                              });
                    const auto label = juce::String(consume ? "consumer, " : "no consumer, ") + "pattern of "
                                       + juce::String((int) pattern.size());
                    expectEquals(r.allocations, 0, "no audio-thread allocation, " + label);
                    expectEquals(processor->getLatencySamples(), latencyBefore, "latency unchanged, " + label);
                    if (reference.empty())
                    {
                        reference = r.output;
                        referenceLatency = latencyBefore;
                        expectGreaterThan(test_signals::rms(reference), 0.01, "precondition: the rig makes sound");
                    }
                    else
                    {
                        expect(bitIdentical(r.output, reference), "bit-identical audio, " + label);
                        expectEquals(latencyBefore, referenceLatency, "same latency, " + label);
                    }
                    if (consume)
                    {
                        if (referenceTap.empty())
                            referenceTap = tap;
                        else
                            expect(bitIdentical(tap, referenceTap), "the tap's samples don't depend on host chunking, " + label);
                    }
                }
            expectEquals((int) referenceTap.size(), (int) input.size(), "precondition: the consumer read everything");
            // At 44.1 kHz the latency is the boundary pair's, as before the tap.
            auto host441 = makeProcessor(44100.0, 512);
            expectEquals(host441->getLatencySamples(),
                         (int) std::lround(host441->getEngine().getBoundaryDelay()), "44.1 kHz latency: the boundary pair only");
        }
    }

    void viewTests()
    {
        beginTest("EQ spectrum view: a played sine's peak, at its frequency, allocation-free per frame");
        {
            UmbrielProcessor processor;
            UiModel model(processor);
            SineTap tap;
            model.setEqSpectrumSourceForTesting([&tap](float* dest, int maxSamples) { return tap(dest, maxSamples); });
            EqCurveEditor curve(model);
            curve.setBounds(0, 0, 900, 320);
            const int perFrame = (int) (engineRate / EqCurveEditor::maxFps);
            double now = 1000.0;
            const auto frame = [&]
            {
                tap.available += perFrame;
                const bool ran = curve.advanceSpectrum(now);
                now += 1000.0 / EqCurveEditor::maxFps + 0.5;
                return ran;
            };
            for (int i = 0; i < 16; ++i)
                frame();
            const auto& s = curve.getSpectrum();
            logMessage("  1 kHz sine at -12 dBFS: " + juce::String(s.levelDbAt(1000.0), 2) + " dB at 1 kHz, "
                       + juce::String(s.levelDbAt(250.0), 1) + " at 250 Hz, " + juce::String(s.levelDbAt(4000.0), 1) + " at 4 kHz");
            expect(tap.read >= EqSpectrumAnalyser::fftSize, "precondition: the tap was read");
            expectWithinAbsoluteError(s.levelDbAt(1000.0), -12.0f, 2.0f, "the peak reads the sine's level");
            expectLessThan(s.levelDbAt(250.0), -60.0f, "two octaves below: dark");
            expectLessThan(s.levelDbAt(4000.0), -60.0f, "two octaves above: dark");
            expectEquals(juce::String(EqCurveEditor::spectrumLabel), juce::String("spectrum after the EQ"), "labelled honestly");

            const int framesBefore = curve.getSpectrumFrames();
            alloc_tracker::begin(false);
            for (int i = 0; i < 30; ++i)
                frame();
            const int allocations = alloc_tracker::end();
            expectEquals(curve.getSpectrumFrames() - framesBefore, 30, "precondition: 30 frames ran");
            expectEquals(allocations, 0, "a frame (drain + FFT + smoothing) doesn't allocate");

            // The paint draws the spectrum under the curve (and the curve and its points still draw over it).
            juce::Image canvas(juce::Image::ARGB, curve.getWidth(), curve.getHeight(), true, juce::SoftwareImageType());
            juce::Graphics g(canvas);
            curve.paint(g);
            expect(curve.getPointPosition(1).x > 0.0f, "precondition: the points are laid out");

            // Silence: the spectrum falls back to the floor, then the curve stops repainting for it.
            tap.available = 0;
            for (int i = 0; i < 120; ++i)
            {
                curve.advanceSpectrum(now);
                now += 40.0;
            }
            expectLessThan(s.levelDbAt(1000.0), EqSpectrumAnalyser::floorDb + 1.0f, "silence falls to the floor");
            const int idle = curve.getSpectrumFrames();
            for (int i = 0; i < 10; ++i)
            {
                curve.advanceSpectrum(now);
                now += 40.0;
            }
            expectEquals(curve.getSpectrumFrames(), idle, "nothing flowing, nothing shown: no analysis, no repaints");
        }

        beginTest("EQ spectrum view: at most 30 fps however often it is called");
        {
            UmbrielProcessor processor;
            UiModel model(processor);
            SineTap tap;
            model.setEqSpectrumSourceForTesting([&tap](float* dest, int maxSamples) { return tap(dest, maxSamples); });
            EqCurveEditor curve(model);
            curve.setBounds(0, 0, 900, 320);
            int frames = 0;
            for (double t = 0.0; t < 3000.0; t += 1.0)
            {
                tap.available += 48;
                frames += curve.advanceSpectrum(10000.0 + t) ? 1 : 0;
            }
            logMessage("  advanceSpectrum() every 1 ms for 3 s: " + juce::String(frames) + " frames");
            expect(frames <= 3 * EqCurveEditor::maxFps + 1, "<= 30 fps");
            expect(frames >= 3 * EqCurveEditor::maxFps - 3, "precondition: it kept running");
        }

        beginTest("EQ spectrum view: runs only while showing");
        {
            UmbrielProcessor processor;
            UiModel model(processor);
            EqCurveEditor curve(model);
            curve.setBounds(0, 0, 900, 320);
            curve.refresh();
            expect(!curve.isSpectrumRunning(), "not on screen: no frame timer");
            juce::Component window;
            window.setSize(900, 320);
            window.addAndMakeVisible(curve);
            window.addToDesktop(0);
            window.setVisible(true);
            curve.refresh();
            expect(curve.isSpectrumRunning(), "showing: the frame timer runs");
            curve.setVisible(false);
            expect(!curve.isSpectrumRunning(), "hidden (the page switched): stopped");
            curve.setVisible(true);
            curve.refresh();
            expect(curve.isSpectrumRunning(), "shown again: running");
            window.removeChildComponent(&curve);
            expect(!curve.isSpectrumRunning(), "detached: stopped");
            window.removeFromDesktop();
        }

        beginTest("EQ spectrum view: shown again, it draws live audio, not the backlog or the picture from before hiding");
        {
            // A loud 100 Hz note while showing; the page hides and the tap fills with more of it (a full FIFO keeps the
            // oldest); the player moves on to 2 kHz; the page shows again. No frame may show 100 Hz any more.
            UmbrielProcessor processor;
            UiModel model(processor);
            QueueTap tap;
            model.setEqSpectrumSourceForTesting([&tap](float* dest, int maxSamples) { return tap(dest, maxSamples); });
            EqCurveEditor curve(model);
            ShownCurve shown(curve);
            const int perFrame = (int) (engineRate / EqCurveEditor::maxFps);
            double now = 1000.0;
            for (int i = 0; i < 16; ++i)
            {
                tap.add(100.0, 0.25, perFrame);
                curve.advanceSpectrum(now);
                now += 40.0;
            }
            const auto& s = curve.getSpectrum();
            expect(curve.isSpectrumRunning(), "precondition: showing");
            expectGreaterThan(s.levelDbAt(100.0), -20.0f, "precondition: the note is drawn");

            curve.setVisible(false);
            expect(!curve.isSpectrumRunning(), "precondition: hidden");
            tap.add(100.0, 0.25, engine::SonarFifo::capacity - 1); // what the FIFO held when the page came back
            curve.setVisible(true);
            curve.refresh();
            expect(curve.isSpectrumRunning(), "precondition: shown again");

            float worstOld = EqSpectrumAnalyser::floorDb;
            for (int i = 0; i < 12; ++i)
            {
                now += 40.0;
                tap.add(2000.0, 0.25, perFrame);
                curve.advanceSpectrum(now);
                worstOld = juce::jmax(worstOld, s.levelDbAt(100.0));
            }
            logMessage("  after showing again: 100 Hz at most " + juce::String(worstOld, 1) + " dB; 2 kHz "
                       + juce::String(s.levelDbAt(2000.0), 1) + " dB");
            expectEquals(tap.pending(), 0, "precondition: everything queued was consumed");
            expectGreaterThan(s.levelDbAt(2000.0), -20.0f, "the live tone is drawn");
            expectLessThan(worstOld, -50.0f, "no frame after showing again draws the old note");
        }

        beginTest("EQ spectrum view, through the real processor: an editor opened after a note shows only live audio");
        {
            auto processor = makeProcessor(engineRate, 512);
            UiModel model(*processor);
            // No editor: the note fills the tap, then a quiet spell (dropped: the FIFO is full) lets every tail die out.
            render(*processor, test_signals::sine(engineRate, 100.0, (size_t) engineRate, 0.25f));
            render(*processor, std::vector<float>((size_t) engineRate, 0.0f));
            EqCurveEditor curve(model);
            ShownCurve shown(curve);
            expect(curve.isSpectrumRunning(), "precondition: showing");
            const auto live = test_signals::sine(engineRate, 2000.0, (size_t) (0.5 * engineRate), 0.25f);
            const auto& s = curve.getSpectrum();
            float worstOld = EqSpectrumAnalyser::floorDb;
            double now = 1000.0;
            for (size_t from = 0; from + 1600 <= live.size(); from += 1600)
            {
                render(*processor, std::vector<float>(live.begin() + (std::ptrdiff_t) from, live.begin() + (std::ptrdiff_t) (from + 1600)));
                curve.advanceSpectrum(now);
                now += 40.0;
                worstOld = juce::jmax(worstOld, s.levelDbAt(100.0));
            }
            logMessage("  real tap: 100 Hz at most " + juce::String(worstOld, 1) + " dB; 2 kHz " + juce::String(s.levelDbAt(2000.0), 1)
                       + " dB");
            expectGreaterThan((int) processor->getEqSpectrumDroppedCount(), 0, "precondition: the tap overflowed with the old note");
            expectGreaterThan(s.levelDbAt(2000.0), -30.0f, "the live tone is drawn");
            expectLessThan(worstOld, -50.0f, "no frame draws the note played before the editor opened");
        }

        beginTest("EQ spectrum view: a silent engine (zeros every block) idles: no analysis, no repaints");
        {
            UmbrielProcessor processor;
            UiModel model(processor);
            SineTap tap;
            model.setEqSpectrumSourceForTesting([&tap](float* dest, int maxSamples) { return tap(dest, maxSamples); });
            EqCurveEditor curve(model);
            curve.setBounds(0, 0, 900, 320);
            const int perFrame = (int) (engineRate / EqCurveEditor::maxFps);
            double now = 1000.0;
            const auto frames = [&](int count)
            {
                for (int i = 0; i < count; ++i)
                {
                    tap.available += perFrame;
                    curve.advanceSpectrum(now);
                    now += 40.0;
                }
            };
            frames(16);
            expectGreaterThan(curve.getSpectrum().levelDbAt(1000.0), -20.0f, "precondition: the tone is drawn");
            tap.amplitude = 0.0; // the bass stops; the host keeps processing, so zeros keep arriving
            frames(120);
            expectLessThan(curve.getSpectrum().levelDbAt(1000.0), EqSpectrumAnalyser::floorDb + 1.0f, "precondition: fell to the floor");
            const auto readBefore = tap.read;
            int analyses = curve.getSpectrumFrames(), repaints = curve.getSpectrumRepaints();
            frames(30);
            expectEquals((int) (tap.read - readBefore), 30 * perFrame, "precondition: the zeros were read");
            expectEquals(curve.getSpectrumFrames(), analyses, "zeros flowing, nothing shown: no analysis");
            expectEquals(curve.getSpectrumRepaints(), repaints, "zeros flowing, nothing shown: no repaints");

            // A signal above the silence floor but below the display floor is analysed, yet draws nothing: no repaint.
            tap.amplitude = 1.2e-5; // -98 dBFS
            analyses = curve.getSpectrumFrames();
            repaints = curve.getSpectrumRepaints();
            frames(30);
            logMessage("  -98 dBFS sine: " + juce::String(curve.getSpectrumFrames() - analyses) + " analyses, "
                       + juce::String(curve.getSpectrumRepaints() - repaints) + " repaints");
            expectEquals(curve.getSpectrumFrames() - analyses, 30, "precondition: analysed (above the silence floor)");
            expect(curve.getSpectrum().isAtFloor(), "precondition: below the display floor");
            expectEquals(curve.getSpectrumRepaints(), repaints, "at the floor two frames running: no repaint");
            tap.amplitude = 0.25;
            frames(2);
            expectGreaterThan(curve.getSpectrumRepaints(), repaints, "audible again: it repaints");
        }

        beginTest("EQ spectrum view, through the real processor: digital silence in, the curve goes idle");
        {
            auto processor = makeProcessor(engineRate, 512);
            UiModel model(*processor);
            EqCurveEditor curve(model);
            curve.setBounds(0, 0, 900, 320);
            const auto tone = test_signals::sine(engineRate, 700.0, (size_t) (0.5 * engineRate), 0.25f);
            double now = 1000.0;
            const auto play = [&](const std::vector<float>& input)
            {
                for (size_t from = 0; from + 1600 <= input.size(); from += 1600)
                {
                    render(*processor, std::vector<float>(input.begin() + (std::ptrdiff_t) from,
                                                          input.begin() + (std::ptrdiff_t) (from + 1600)));
                    curve.advanceSpectrum(now);
                    now += 40.0;
                }
            };
            play(tone);
            expectGreaterThan(curve.getSpectrum().levelDbAt(700.0), -30.0f, "precondition: the tone is drawn");
            play(std::vector<float>((size_t) (3.0 * engineRate), 0.0f));
            expect(curve.getSpectrum().isAtFloor(), "precondition: fell to the floor");
            const int analyses = curve.getSpectrumFrames(), repaints = curve.getSpectrumRepaints();
            play(std::vector<float>((size_t) (1.0 * engineRate), 0.0f));
            render(*processor, std::vector<float>(512, 0.0f));
            std::vector<float> stillFlowing;
            expectGreaterThan((int) drain(*processor, stillFlowing), 0, "precondition: the engine pushes at silence");
            logMessage("  1 s of silence: " + juce::String(curve.getSpectrumFrames() - analyses) + " analyses, "
                       + juce::String(curve.getSpectrumRepaints() - repaints) + " repaints");
            expectEquals(curve.getSpectrumFrames(), analyses, "silence: no analysis");
            expectEquals(curve.getSpectrumRepaints(), repaints, "silence: no repaints");
        }

        beginTest("EQ spectrum view, through the real processor: the peak sits at the played sine's frequency");
        {
            auto processor = makeProcessor(engineRate, 512);
            UiModel model(*processor);
            EqCurveEditor curve(model);
            curve.setBounds(0, 0, 900, 320);
            const auto input = test_signals::sine(engineRate, 700.0, (size_t) engineRate, 0.25f);
            const auto half = input.begin() + (std::ptrdiff_t) (input.size() / 2);
            double now = 1000.0;
            render(*processor, std::vector<float>(input.begin(), half)); // more than the FIFO holds
            curve.advanceSpectrum(now);
            for (int i = 0; i < 12; ++i) // then frame by frame, the tone continuing
            {
                now += 40.0;
                const auto from = half + (std::ptrdiff_t) (i * 1600);
                render(*processor, std::vector<float>(from, from + 1600));
                curve.advanceSpectrum(now);
            }
            const auto& s = curve.getSpectrum();
            logMessage("  700 Hz through the chain: " + juce::String(s.levelDbAt(700.0), 1) + " dB at 700 Hz, "
                       + juce::String(s.levelDbAt(350.0), 1) + " at 350 Hz, " + juce::String(s.levelDbAt(1400.0), 1)
                       + " at 1.4 kHz");
            expectGreaterThan(s.levelDbAt(700.0), -24.0f, "the peak is there");
            expectGreaterThan(s.levelDbAt(700.0) - s.levelDbAt(350.0), 40.0f, "an octave below: far down");
            expectGreaterThan(s.levelDbAt(700.0) - s.levelDbAt(1400.0), 40.0f, "an octave above: far down");
        }
    }

    // A capture (identity) and a cab (gain 0.5) on the amp band; Fizz Auto; limiter and Low Glue out of the way. A
    // 2 kHz tone sits in the amp band, where the fizz LPF (5.5 kHz) shifts its phase by about 40 degrees: switching the
    // fizz in or out at once is a step of about 0.65 of the tone's amplitude.
    static std::unique_ptr<UmbrielProcessor> fizzRig(int block)
    {
        auto processor = makeProcessor(engineRate, block);
        processor->loadModel(Slot::model, test_dsp::identity(engineRate));
        processor->loadModel(Slot::ir, test_dsp::gain(engineRate, 0.5f));
        setParameter(*processor, ids::lowGlue, 0.0f);
        setParameter(*processor, ids::limiterOn, 0.0f);
        setParameter(*processor, ids::levelLock, 0.0f);
        setParameter(*processor, ids::fizzAuto, 1.0f);
        return processor;
    }

    void fizzTests()
    {
        const int block = 64;
        const auto input = test_signals::sine(engineRate, 2000.0, (size_t) (1.2 * engineRate), 0.25f);

        beginTest("Fizz Auto follows the heard cab: a bypass waiting for a cab swap's fade plays no fizz until the cab fades");
        {
            // A new cab is posted at block k0 (a 30 ms swap fade, a model on both sides); the bypass is requested 3 blocks
            // later. The slot defers the bypass until the swap's fade ends, so until then the cab is fully heard and
            // the output must match a run without the bypass, sample for sample.
            const int k0 = 300, k1 = k0 + 3;
            const auto run = [&](bool bypass)
            {
                auto processor = fizzRig(block);
                return renderWith(*processor, input, { block },
                                  [&](int k) {
                                      if (k == k0)
                                          processor->loadModel(Slot::ir, test_dsp::gain(engineRate, 0.5f));
                                      if (bypass && k == k1)
                                          setParameter(*processor, ids::irEnabled, 0.0f);
                                  },
                                  [](int) {});
            };
            const auto reference = run(false), bypassed = run(true);
            size_t firstDifference = input.size();
            for (size_t i = 0; i < input.size(); ++i)
                if (std::abs(bypassed.output[i] - reference.output[i]) > 1.0e-6f)
                {
                    firstDifference = i;
                    break;
                }
            const size_t swapAt = (size_t) k0 * block, requestAt = (size_t) k1 * block;
            const size_t fadeLength = (size_t) std::lround(engine::ModelSlot::fadeSeconds * engineRate);
            // The bypass fade starts in the first block after the swap's fade has ended.
            const size_t heardSwitch = ((swapAt + fadeLength + block - 1) / block) * block;
            logMessage("  bypass requested at " + juce::String((int) (requestAt - swapAt)) + " samples into the swap; first "
                       "difference at " + juce::String((int) firstDifference - (int) swapAt) + " (the heard switch: "
                       + juce::String((int) (heardSwitch - swapAt)) + ")");
            expectEquals(bypassed.allocations, 0, "no audio-thread allocation");
            expect(firstDifference < input.size(), "precondition: the bypass changed the sound");
            // The raised-cosine fade starts at weight exactly 1, so the first audible difference comes a few samples in.
            expect(firstDifference >= heardSwitch && firstDifference < heardSwitch + (size_t) block,
                   "Fizz Auto switches where the cab is heard to switch, not at the request");
            const float steady = std::max(maxStep(bypassed.output, swapAt - 4800, swapAt),
                                          maxStep(bypassed.output, input.size() - 4800, input.size()));
            const float during = maxStep(bypassed.output, swapAt, heardSwitch + 2 * fadeLength);
            expectLessThan(during, 1.05f * steady, "no click across the deferred bypass");
        }

        beginTest("Fizz Auto is click-free across cab bypass, un-bypass, clear and load (max step vs the steady states)");
        {
            enum class Event { off, on, clear, load };
            const std::vector<Event> events { Event::off, Event::on, Event::clear, Event::load, Event::off, Event::on };
            for (const int offset : { 0, 1, 2 }) // block starts move 16 samples along the tone's 24-sample period
            {
                auto processor = fizzRig(block);
                const int first = 200, spacing = 120;
                const auto out = renderWith(*processor, input, { block },
                                            [&](int k) {
                                                const int e = k - first - offset;
                                                if (e < 0 || e % spacing != 0 || e / spacing >= (int) events.size())
                                                    return;
                                                switch (events[(size_t) (e / spacing)])
                                                {
                                                    case Event::off: setParameter(*processor, ids::irEnabled, 0.0f); break;
                                                    case Event::on: setParameter(*processor, ids::irEnabled, 1.0f); break;
                                                    case Event::clear: processor->clear(Slot::ir); break;
                                                    case Event::load:
                                                        processor->loadModel(Slot::ir, test_dsp::gain(engineRate, 0.5f));
                                                        break;
                                                }
                                            },
                                            [](int) {})
                                     .output;
                const size_t start = (size_t) (first + offset) * block, period = (size_t) spacing * block;
                const float cabIn = maxStep(out, start - 4800, start);
                const float cabOut = maxStep(out, start + period - 4800, start + period);
                const float steady = std::max(cabIn, cabOut);
                float during = 0.0f;
                for (size_t e = 0; e < events.size(); ++e)
                    during = std::max(during, maxStep(out, start + e * period, start + e * period + 4800));
                logMessage("  events at offset " + juce::String(offset) + ": max step " + juce::String(during, 5) + " (steady cab in "
                           + juce::String(cabIn, 5) + ", cab out " + juce::String(cabOut, 5) + ")");
                expectGreaterThan(cabOut, 1.5f * cabIn, "precondition: the cab and the fizz change the sound");
                expectLessThan(during, 1.05f * steady, "click on a cab transition");
            }
        }
    }
};

static SpectrumTests spectrumTests;
