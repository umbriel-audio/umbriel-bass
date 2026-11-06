// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

// N33W wiring: the envelope filter (after Comp, before the split, detector at the pre-comp tap, Sweep relative to the
// calibrated loudest note), Translate (clean band after Low Glue, harmonics added after the sum), phone preview
// (runtime toggle, never saved), the Listen row (Solo Clean, Solo Amp, X-ray; momentary) and the sonar tap. Category
// "Wiring". Drives the real processor (the calibration test drives the engine, whose calibration input is the seam).

#include <algorithm>
#include <cmath>
#include <iterator>
#include <random>
#include <tuple>
#include <vector>

#include <juce_audio_processors/juce_audio_processors.h>

#include "AllocationTracker.h"
#include "PluginProcessor.h"
#include "TestDsp.h"
#include "TestSignals.h"
#include "ui/MainPanel.h"
#include "ui/UiModel.h"
#include "ui/pages/Pages.h" // HoldKey (the Phone preview)

namespace
{
using Slot = UmbrielProcessor::Slot;
using Listen = UmbrielProcessor::ListenMode;
namespace ids = umbriel::params;

constexpr double rate = 48000.0;

std::unique_ptr<UmbrielProcessor> makeProcessor(double sampleRate = rate, int blockSize = 512)
{
    auto processor = std::make_unique<UmbrielProcessor>();
    processor->selectProfile({}); // uncalibrated, whatever an earlier test left selected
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

float getParameter(UmbrielProcessor& processor, const char* id)
{
    return processor.parameters.getRawParameterValue(id)->load();
}

struct Render
{
    std::vector<float> output;
    int allocations = 0;
};

template <typename BeforeBlock>
Render renderWith(juce::AudioProcessor& processor, const std::vector<float>& input, const std::vector<int>& pattern,
                  BeforeBlock&& beforeBlock)
{
    Render result;
    result.output.resize(input.size());
    juce::AudioBuffer<float> buffer(2, *std::max_element(pattern.begin(), pattern.end()));
    juce::MidiBuffer midi;
    size_t position = 0;
    for (size_t k = 0; position < input.size(); ++k)
    {
        beforeBlock((int) k, position);
        const int n = (int) std::min<size_t>((size_t) pattern[k % pattern.size()], input.size() - position);
        buffer.setSize(2, n, false, false, true);
        buffer.clear();
        buffer.copyFrom(0, 0, input.data() + position, n);
        alloc_tracker::begin();
        processor.processBlock(buffer, midi);
        result.allocations += alloc_tracker::end();
        std::copy_n(buffer.getReadPointer(0), n, result.output.begin() + (std::ptrdiff_t) position);
        position += (size_t) n;
    }
    return result;
}

Render render(juce::AudioProcessor& processor, const std::vector<float>& input, const std::vector<int>& pattern = { 512 })
{
    return renderWith(processor, input, pattern, [](int, size_t) {});
}

double toDb(double linear)
{
    return 20.0 * std::log10(std::max(linear, 1.0e-12));
}

bool allFinite(const std::vector<float>& samples)
{
    return std::all_of(samples.begin(), samples.end(), [](float x) { return std::isfinite(x); });
}

// Amplitude of the frequency-f component over samples[from, to) (Hann window, single DFT bin).
double toneAmplitude(const std::vector<float>& samples, double sampleRate, double f, size_t from, size_t to)
{
    const size_t n = to - from;
    double re = 0.0, im = 0.0, windowSum = 0.0;
    for (size_t i = 0; i < n; ++i)
    {
        const double w = 0.5 - 0.5 * std::cos(2.0 * test_signals::pi * (double) i / (double) (n - 1));
        const double phase = 2.0 * test_signals::pi * f * (double) i / sampleRate;
        re += w * samples[from + i] * std::cos(phase);
        im -= w * samples[from + i] * std::sin(phase);
        windowSum += w;
    }
    return 2.0 * std::sqrt(re * re + im * im) / windowSum;
}

std::vector<float> mix(const std::vector<float>& a, const std::vector<float>& b)
{
    std::vector<float> out(a.size());
    for (size_t i = 0; i < a.size(); ++i)
        out[i] = a[i] + b[i];
    return out;
}

// A bass-like pluck: a decaying saw-ish tone (fundamental + 3 harmonics) every `period` seconds.
std::vector<float> plucks(double sampleRate, double f0, double seconds, double period, float peak)
{
    std::vector<float> out((size_t) (seconds * sampleRate), 0.0f);
    for (size_t i = 0; i < out.size(); ++i)
    {
        const double t = std::fmod((double) i / sampleRate, period);
        double v = 0.0;
        for (int h = 1; h <= 4; ++h)
            v += std::sin(2.0 * test_signals::pi * f0 * h * t) / h;
        out[i] = (float) (peak / 1.6 * v * std::exp(-t / 0.25) * std::min(1.0, t / 0.002));
    }
    return out;
}

// The envelope filter's cutoff (log2 Hz) at the end of each host block.
std::vector<double> cutoffTrack(UmbrielProcessor& processor, const std::vector<float>& input, int block = 256)
{
    std::vector<double> track;
    renderWith(processor, input, { block },
               [&](int k, size_t) { if (k > 0) track.push_back(std::log2(processor.getEngine().getEnvelopeCutoffHz())); });
    return track;
}

double maxAbsDifference(const std::vector<double>& a, const std::vector<double>& b)
{
    double worst = 0.0;
    for (size_t i = 0; i < std::min(a.size(), b.size()); ++i)
        worst = std::max(worst, std::abs(a[i] - b[i]));
    return worst;
}

// Fixed-cutoff envelope filter: Sweep 0, the given voicing, no resonance, no saturation, fully wet, on.
void fixedFilter(UmbrielProcessor& processor, float cutoffHz, bool bandPass)
{
    setParameter(processor, ids::envOn, 1.0f);
    setParameter(processor, ids::envVoice, bandPass ? 1.0f : 0.0f);
    setParameter(processor, ids::envPoles, 0.0f); // Deep (4-pole) low-pass
    setParameter(processor, ids::envSweep, 0.0f);
    setParameter(processor, ids::envCutoff, cutoffHz);
    setParameter(processor, ids::envResonance, 0.0f);
    setParameter(processor, ids::envSaturation, 0.0f);
    setParameter(processor, ids::envMix, 100.0f);
}

// Gain in dB at f now: a 0.25-amplitude tone for 0.8 s, measured over its last 0.4 s.
double gainAt(UmbrielProcessor& processor, double f, float amplitude = 0.25f)
{
    const auto input = test_signals::sine(rate, f, (size_t) (0.8 * rate), amplitude);
    const auto out = render(processor, input).output;
    return toDb(toneAmplitude(out, rate, f, (size_t) (0.4 * rate), out.size()) / amplitude);
}

double maxStep(const std::vector<float>& x, size_t from, size_t to)
{
    double worst = 0.0;
    for (size_t i = std::max<size_t>(from, 1); i < to; ++i)
        worst = std::max(worst, (double) std::abs(x[i] - x[i - 1]));
    return worst;
}

// Comp's gain (dB) on a steady note at LN, measured on the real Compressor set up from the same parameter values the
// engine hands it (independent of Engine::compGainAtLoudestNoteDb): a 1 kHz tone, first at a low level to read the
// detector, then scaled (the detector is homogeneous) so it reads LN, held 2 s; gain = output / input amplitude over
// the last 0.5 s.
double measuredCompGainDb(const engine::Engine::CompParameters& c, double loudestNoteDb, double typicalDb)
{
    namespace cmp = umbriel::dsp::comp;
    constexpr int block = 512;
    constexpr double f = 1000.0;
    cmp::Compressor comp;
    comp.prepare(rate, block);
    comp.setEnabled(true);
    comp.setCharacter(c.style == 1 ? cmp::Character::punch : c.style == 2 ? cmp::Character::clean : cmp::Character::smooth);
    comp.setRatio(c.ratio >= ids::compRatioInfinity ? cmp::Engine::limitRatio : (double) c.ratio);
    comp.setKneeDb(c.kneeDb);
    comp.setAttackMs(c.attackMs);
    comp.setReleaseMs(c.releaseMs);
    comp.setAutoRelease(c.autoRelease);
    comp.setMix(c.mix);
    comp.setLowGuardEnabled(c.lowGuard);
    comp.setLowGuardHz(c.lowGuardHz);
    comp.setAutoGain(c.autoGain);
    comp.setOutputDb(c.outputDb);
    comp.setAmountDb(c.amountDb);
    comp.setLoudestNoteDb(loudestNoteDb);
    comp.setTypicalLevelDb(typicalDb);
    const auto run = [&](float amplitude, double seconds)
    {
        auto tone = test_signals::sine(rate, f, (size_t) (seconds * rate), amplitude);
        for (size_t i = 0; i < tone.size(); i += block)
            comp.process(tone.data() + i, (int) std::min<size_t>(block, tone.size() - i));
        return tone;
    };
    constexpr float probe = 1.0e-3f; // -60 dBFS: below any threshold, so the note at LN comes in on the attack
    run(probe, 1.0);
    const double probeLevelDb = comp.getBlockMaxLevelDb();
    const auto amplitude = (float) (probe * std::pow(10.0, (loudestNoteDb - probeLevelDb) / 20.0));
    const auto out = run(amplitude, 2.0);
    return toDb(toneAmplitude(out, rate, f, (size_t) (1.5 * rate), out.size()) / amplitude);
}
} // namespace

class WiringTests : public juce::UnitTest
{
public:
    WiringTests() : juce::UnitTest("Envelope filter, Translate, phone preview, listen modes and sonar wiring", "Wiring") {}

    void runTest() override
    {
        offIsUntouched();
        placement();
        detectorIsPreComp();
        sweepRelativeToLoudestNote();
        calibrationPlumbing();
        translate();
        phonePreview();
        listenModes();
        soloCleanPlaysDi();
        sonar();
        soundMacro();
        fuzzAndChunking();
        latencyAndSessions();
    }

private:
    // Env filter Off and Translate 0 never touch the signal: whatever their other settings, the output is bit-identical
    // to an instance at the defaults (on DI and on a capture). Combined with the unchanged pre-N33W suites, Off/0 is
    // the old output.
    void offIsUntouched()
    {
        beginTest("Env filter Off and Translate 0 are bit-identical to the defaults, whatever their settings (DI, capture)");
        for (const bool capture : { false, true })
        {
            auto reference = makeProcessor();
            auto tweaked = makeProcessor();
            if (capture)
                for (auto* p : { reference.get(), tweaked.get() })
                    expectEquals(p->loadModel(Slot::model, test_dsp::gain(rate, 2.0f)), juce::String());
            // Every other envelope-filter and Translate setting far from its default, both still silent.
            setParameter(*tweaked, ids::envSound, (float) ids::envSoundGrowl);
            setParameter(*tweaked, ids::envSweep, 5.0f);
            setParameter(*tweaked, ids::envCutoff, 40.0f);
            setParameter(*tweaked, ids::envResonance, 8.0f);
            setParameter(*tweaked, ids::envMix, 100.0f);
            setParameter(*tweaked, ids::envVoice, 0.0f);
            setParameter(*tweaked, ids::envSaturation, 100.0f);
            setParameter(*tweaked, ids::envOutput, 12.0f);
            setParameter(*tweaked, ids::envDetector, 1.0f);
            setParameter(*tweaked, ids::translateRange, 4000.0f);
            setParameter(*tweaked, ids::translateCharacter, 100.0f);
            expect(!(bool) getParameter(*tweaked, ids::envOn) && getParameter(*tweaked, ids::translateAmount) == 0.0f,
                   "precondition: both at their silent defaults");

            const auto input = mix(plucks(rate, 41.2, 2.0, 0.5, 0.5f), test_signals::bandLimitedNoise(rate, 8000.0, 96000, 3));
            const auto a = render(*reference, input).output;
            const auto b = render(*tweaked, input).output;
            int differing = 0;
            for (size_t i = 0; i < a.size(); ++i)
                differing += a[i] != b[i] ? 1 : 0;
            expectEquals(differing, 0, juce::String(capture ? "capture" : "DI") + ": samples that differ");
            expectGreaterThan(test_signals::rms(a), 0.01, "precondition: signal reached the output");
        }
    }

    // Before the split, full range: a fixed low-pass at 30 Hz takes down a tone in the clean band and one in the amp
    // band alike (Split mode, identity capture).
    void placement()
    {
        beginTest("Envelope filter acts before the split: both bands see it");
        auto processor = makeProcessor();
        expectEquals(processor->loadModel(Slot::model, test_dsp::identity(rate)), juce::String());
        setParameter(*processor, ids::mode, (float) ids::modeSplit);
        setParameter(*processor, ids::splitFreq, 150.0f);
        setParameter(*processor, ids::lowGlue, 0.0f);
        const double cleanOff = gainAt(*processor, 70.0), ampOff = gainAt(*processor, 1000.0);
        expectWithinAbsoluteError(cleanOff, 0.0, 1.5, "precondition: the clean band passes 70 Hz");
        expectWithinAbsoluteError(ampOff, 0.0, 1.5, "precondition: the amp band passes 1 kHz");
        fixedFilter(*processor, 30.0f, false);
        const double cleanOn = gainAt(*processor, 70.0), ampOn = gainAt(*processor, 1000.0);
        logMessage("70 Hz (clean band): " + juce::String(cleanOn, 1) + " dB; 1 kHz (amp band): " + juce::String(ampOn, 1) + " dB");
        expectLessThan(cleanOn, cleanOff - 20.0, "the clean band (70 Hz) is filtered");
        expectLessThan(ampOn, ampOff - 60.0, "the amp band (1 kHz) is filtered");

        // Both bands attenuated would also hold for a filter after the sum (the paths are linear, so the order of linear
        // stages can't be heard). Translate can tell: it is tapped from the clean band after the split and is
        // homogeneous (its harmonics scale exactly with their source note). With the filter ahead of the split, a 55 Hz
        // note's harmonics drop exactly as far as the note; after the sum they wouldn't drop at all (added after it) or
        // would drop far more (165 Hz is further into the 30 Hz low-pass than 55 Hz).
        beginTest("Envelope filter acts before the split: Translate, tapped after the split, hears the filtered note");
        {
            const auto input = test_signals::sine(rate, 55.0, (size_t) (1.0 * rate), 0.25f);
            auto p = makeProcessor();
            setParameter(*p, ids::splitFreq, 1000.0f);
            setParameter(*p, ids::translateAmount, 100.0f);
            const auto measure = [&](double f)
            {
                const auto out = render(*p, input).output;
                return toneAmplitude(out, rate, f, (size_t) (0.5 * rate), out.size());
            };
            const double noteOff = measure(55.0), harmonicOff = measure(165.0);
            fixedFilter(*p, 30.0f, false);
            const double noteOn = measure(55.0), harmonicOn = measure(165.0);
            const double noteDrop = toDb(noteOn / noteOff), harmonicDrop = toDb(harmonicOn / harmonicOff);
            logMessage("55 Hz note: " + juce::String(noteDrop, 1) + " dB; its 3rd harmonic (Translate): "
                       + juce::String(harmonicDrop, 1) + " dB");
            expectGreaterThan(toDb(harmonicOff / 0.25), -30.0, "precondition: Translate adds the 3rd harmonic");
            expectLessThan(noteDrop, -10.0, "precondition: the low-pass takes the note down");
            expectWithinAbsoluteError(harmonicDrop, noteDrop, 2.0, "the harmonics drop as far as their note (dB)");
        }
    }

    // The detector listens to the pre-comp tap: Comp's settings don't move the sweep; with the Advanced detector set to
    // After comp they do (so the comparison can fail).
    void detectorIsPreComp()
    {
        beginTest("Envelope filter detector follows the pre-comp signal: Comp settings don't change the sweep");
        const auto input = plucks(rate, 55.0, 2.0, 0.5, 0.5f);
        const auto track = [&](bool compOn, bool afterComp)
        {
            auto processor = makeProcessor();
            setParameter(*processor, ids::envOn, 1.0f);
            setParameter(*processor, ids::compOn, compOn ? 1.0f : 0.0f);
            setParameter(*processor, ids::compAmount, 20.0f);
            setParameter(*processor, ids::compRatio, 21.0f);
            setParameter(*processor, ids::envDetector, afterComp ? 1.0f : 0.0f);
            return cutoffTrack(*processor, input);
        };
        const auto off = track(false, false), on = track(true, false);
        double swept = 0.0;
        for (const double c : off)
            swept = std::max(swept, c - std::log2(300.0));
        expectGreaterThan(swept, 1.0, "precondition: the plucks sweep the filter");
        expectLessThan(maxAbsDifference(off, on), 1.0e-6, "Comp on vs off: cutoff trajectories (octaves)");
        const auto afterOff = track(false, true), afterOn = track(true, true);
        expectGreaterThan(maxAbsDifference(afterOff, afterOn), 0.1, "control: an after-comp detector does see Comp");
    }

    // Sweep is relative to the calibrated loudest note: two basses 12 dB apart, each calibrated, give the same sweep for
    // the same relative pluck; the same level against the wrong calibration doesn't.
    void sweepRelativeToLoudestNote()
    {
        beginTest("Envelope filter Sweep is relative to LN: two calibrations 12 dB apart, same relative pluck, same sweep");
        const auto track = [](float peak, double lnDb)
        {
            engine::Engine e;
            engine::Engine::Parameters p;
            p.env.enabled = true;
            p.env.settings = umbriel::dsp::envf::soundDefaults(umbriel::dsp::envf::Sound::funk);
            p.env.calibration = umbriel::dsp::envf::CalibrationTable::uniform(lnDb);
            e.prepare(rate, 256, p);
            auto input = plucks(rate, 41.2, 1.5, 0.5, peak);
            std::vector<double> cutoffs;
            for (size_t i = 0; i + 256 <= input.size(); i += 256)
            {
                e.process(input.data() + i, 256, p);
                cutoffs.push_back(std::log2(e.getEnvelopeCutoffHz()));
            }
            return cutoffs;
        };
        const auto loud = track(0.25f, -12.0), quiet = track(0.25f / 3.981f, -24.0), wrong = track(0.25f / 3.981f, -12.0);
        double peakOctaves = 0.0;
        for (const double c : loud)
            peakOctaves = std::max(peakOctaves, c - std::log2(300.0));
        logMessage("loud bass peak sweep: " + juce::String(peakOctaves, 2) + " oct");
        expectGreaterThan(peakOctaves, 1.0, "precondition: the pluck sweeps the filter");
        expectLessThan(maxAbsDifference(loud, quiet), 0.05, "matched calibrations: trajectories within 0.05 oct");
        expectGreaterThan(maxAbsDifference(loud, wrong), 0.5, "control: the quiet bass on the loud calibration sweeps less");
    }

    static double worstTableDifference(const umbriel::dsp::envf::CalibrationTable& a,
                                       const umbriel::dsp::envf::CalibrationTable& b)
    {
        double worst = std::max({ std::abs(a.off.smoothDb - b.off.smoothDb), std::abs(a.off.fastDb - b.off.fastDb),
                                  std::abs(a.off.audioDb - b.off.audioDb) });
        for (size_t k = 0; k < a.smoothDb.size(); ++k)
            worst = std::max({ worst, std::abs(a.smoothDb[k] - b.smoothDb[k]), std::abs(a.fastDb[k] - b.fastDb[k]) });
        return worst;
    }

    // The processor side of the calibration: the selected bass profile's snippet, after its calibration gain, measured
    // per Detector low cut, reaches the engine's parameters; the engine runs the entry for the low cut, with Comp's gain
    // at LN added to the Saturation reference (Comp on) and to the detector levels (After-comp detector). A profile
    // without a snippet falls back to its calibrated peak.
    void calibrationPlumbing()
    {
        namespace envf = umbriel::dsp::envf;
        beginTest("Envelope filter calibration: the bass profile reaches the engine, per low cut, with Comp's gain");
        auto processor = makeProcessor();
        auto& store = processor->getProfileStore();
        constexpr double gainDb = 4.0;
        const auto note = plucks(rate, 55.0, 1.0, 2.0, 0.1f); // one pluck
        auto profile = store.create("Wiring test bass", umbriel::state::Pickups::passive);
        profile.calibrated = true;
        profile.gainDb = gainDb;
        profile.peakDb = -20.0;
        expect(store.saveSnippet(profile, note, rate).wasOk() && store.save(profile).wasOk(), "precondition: saved");
        expect(processor->selectProfile(profile.id).wasOk(), "precondition: selected");

        std::vector<float> heard(note);
        for (auto& s : heard)
            s *= (float) std::pow(10.0, gainDb / 20.0);
        const auto expected = envf::EnvelopeFilter::measureCalibrationTable(heard.data(), (int) heard.size(), rate);
        expectGreaterThan(std::abs(expected.off.smoothDb - envf::Calibration::uncalibratedDb), 2.0,
                          "precondition: the profile's LN isn't the uncalibrated default");
        const auto got = processor->getEngineParametersForTesting().env.calibration;
        expectLessThan(worstTableDifference(got, expected), 1.0e-3, "the engine parameters carry snippet x gain (dB)");

        // The entry for the low cut, in the engine: Off first (the range's bottom; the default is 60 Hz).
        const auto& inUse = processor->getEngine();
        const std::vector<float> settle((size_t) (0.05 * rate), 0.0f);
        render(*processor, settle);
        expectWithinAbsoluteError(inUse.getEnvelopeCalibrationInUse().smoothDb, expected.at(60.0).smoothDb, 1.0e-3,
                                  "the default low cut (60 Hz): the engine runs that entry");
        setParameter(*processor, ids::envDetectorHpf, 19.0f);
        render(*processor, settle);
        expectWithinAbsoluteError(inUse.getEnvelopeCalibrationInUse().smoothDb, expected.off.smoothDb, 1.0e-3,
                                  "low cut Off: the engine runs the Off entry");
        setParameter(*processor, ids::envDetectorHpf, 150.0f);
        render(*processor, settle);
        const auto at150 = expected.at(150.0);
        logMessage("E_LN (smooth): Off " + juce::String(expected.off.smoothDb, 2) + " dB, 150 Hz low cut "
                   + juce::String(at150.smoothDb, 2) + " dB");
        expectLessThan(at150.smoothDb, expected.off.smoothDb - 1.0, "precondition: the low cut lowers E_LN");
        expectWithinAbsoluteError(inUse.getEnvelopeCalibrationInUse().smoothDb, at150.smoothDb, 1.0e-3,
                                  "low cut 150 Hz: the engine runs that entry");

        // Comp on: the filter's audio is the comp output, so the Saturation reference moves by Comp's gain at LN.
        setParameter(*processor, ids::compOn, 1.0f);
        setParameter(*processor, ids::compAmount, 8.0f);
        render(*processor, settle);
        const auto p = processor->getEngineParametersForTesting();
        const size_t style = (size_t) p.comp.style;
        const double compDb = engine::Engine::compGainAtLoudestNoteDb(p.comp, p.loudestNoteDb[style], p.typicalDb[style]);
        logMessage("Comp's gain at LN (Amount 8 dB): " + juce::String(compDb, 2) + " dB");
        expectLessThan(compDb, -1.0, "precondition: Comp lowers LN");
        // The formula is also what the engine uses, so check it against the real Compressor: this profile's settings,
        // and two more covering Punch / Limit / Mix / Output and Clean / hard knee / Auto gain off.
        {
            constexpr double toleranceDb = 0.1;
            const double realDb = measuredCompGainDb(p.comp, p.loudestNoteDb[style], p.typicalDb[style]);
            logMessage("the real Compressor on a steady note at LN: " + juce::String(realDb, 2) + " dB");
            expectWithinAbsoluteError(compDb, realDb, toleranceDb,
                                      "Comp's gain at LN: formula vs the real Compressor (this profile, dB)");
            engine::Engine::CompParameters punch;
            punch.style = 1;
            punch.ratio = ids::compRatioInfinity;
            punch.kneeDb = 6.0f;
            punch.amountDb = 12.0f;
            punch.mix = 0.6f;
            punch.outputDb = 3.0f;
            engine::Engine::CompParameters clean;
            clean.style = 2;
            clean.ratio = 4.0f;
            clean.kneeDb = 0.0f;
            clean.amountDb = 5.0f;
            clean.autoGain = false;
            clean.outputDb = -2.0f;
            for (const auto& [c, ln, typical, name] : { std::tuple { punch, -14.0, -22.0, "Punch, Limit, Mix 60 %, +3 dB" },
                                                        std::tuple { clean, -10.0, -16.0, "Clean, 4:1, hard knee, no Auto gain" } })
            {
                const double formula = engine::Engine::compGainAtLoudestNoteDb(c, ln, typical);
                const double real = measuredCompGainDb(c, ln, typical);
                logMessage(juce::String(name) + ": formula " + juce::String(formula, 2) + " dB, real " + juce::String(real, 2) + " dB");
                expectWithinAbsoluteError(formula, real, toleranceDb, "Comp's gain at LN, formula vs the real Compressor: "
                                                                          + juce::String(name) + " (dB)");
            }
        }
        expectWithinAbsoluteError(inUse.getEnvelopeCalibrationInUse().audioDb, expected.off.audioDb + compDb, 1.0e-3,
                                  "Comp on: the Saturation reference is the comp-output LN");
        expectWithinAbsoluteError(inUse.getEnvelopeCalibrationInUse().smoothDb, at150.smoothDb, 1.0e-3,
                                  "Comp on, pre-comp detector: the detector level is unchanged");
        setParameter(*processor, ids::envDetector, 1.0f);
        render(*processor, settle);
        expectWithinAbsoluteError(inUse.getEnvelopeCalibrationInUse().smoothDb, at150.smoothDb + compDb, 1.0e-3,
                                  "After-comp detector: the detector level is the comp-output LN");

        // A calibrated profile without a snippet: its calibrated peak everywhere.
        auto bare = store.create("Wiring test bass, no snippet", umbriel::state::Pickups::active);
        bare.calibrated = true;
        bare.gainDb = gainDb;
        bare.peakDb = -20.0;
        expect(store.save(bare).wasOk() && processor->selectProfile(bare.id).wasOk(), "precondition: selected");
        expectLessThan(worstTableDifference(processor->getEngineParametersForTesting().env.calibration,
                                            envf::CalibrationTable::uniform(-20.0 + gainDb)),
                       1.0e-3, "no snippet: the calibrated peak stands in for every entry");

        processor->selectProfile({});
        expectLessThan(worstTableDifference(processor->getEngineParametersForTesting().env.calibration,
                                            envf::CalibrationTable {}),
                       1.0e-6, "no profile: uncalibrated");
        store.remove(profile.id);
        store.remove(bare.id);
    }

    void translate()
    {
        beginTest("Translate adds harmonics of the clean band after the sum: fundamental unchanged, harmonics, Amount law");
        {
            // DI (no capture): a steady 55 Hz note.
            const auto input = test_signals::sine(rate, 55.0, (size_t) (1.0 * rate), 0.25f);
            const auto measure = [&](float amountPercent, double f)
            {
                auto processor = makeProcessor();
                setParameter(*processor, ids::translateAmount, amountPercent);
                const auto out = render(*processor, input).output;
                return toneAmplitude(out, rate, f, (size_t) (0.5 * rate), out.size());
            };
            const double fundamental0 = measure(0.0f, 55.0), fundamental100 = measure(100.0f, 55.0);
            expectWithinAbsoluteError(toDb(fundamental100 / fundamental0), 0.0, 0.2, "fundamental unchanged (dB)");
            const double h3at0 = measure(0.0f, 165.0), h3at100 = measure(100.0f, 165.0), h3at50 = measure(50.0f, 165.0);
            logMessage("3rd harmonic re fundamental: Amount 100 % " + juce::String(toDb(h3at100 / fundamental0), 1)
                       + " dB, 50 % " + juce::String(toDb(h3at50 / fundamental0), 1) + " dB, 0 % "
                       + juce::String(toDb(h3at0 / fundamental0), 1) + " dB");
            expectGreaterThan(toDb(h3at100 / fundamental0), -25.0, "harmonics present at 100 %");
            expectLessThan(toDb(h3at0 / fundamental0), -80.0, "no harmonics at 0 %");
            expectWithinAbsoluteError(toDb(h3at50 / h3at100), -12.04, 0.5, "Amount law: 50 % is -12 dB (square law)");
        }
        {
            // The tap is the clean band: lowering Split below the note takes the note out of the clean band, and the
            // harmonics with it, though the full-range signal still carries it.
            const auto input = test_signals::sine(rate, 110.0, (size_t) (1.0 * rate), 0.25f);
            const auto harmonic = [&](float splitHz)
            {
                auto processor = makeProcessor();
                setParameter(*processor, ids::splitFreq, splitHz);
                setParameter(*processor, ids::translateAmount, 100.0f);
                const auto out = render(*processor, input).output;
                return toneAmplitude(out, rate, 330.0, (size_t) (0.5 * rate), out.size());
            };
            const double inBand = harmonic(1000.0f), outOfBand = harmonic(50.0f);
            logMessage("330 Hz harmonic: Split 1 kHz " + juce::String(toDb(inBand), 1) + " dB, Split 50 Hz "
                       + juce::String(toDb(outOfBand), 1) + " dB");
            expectLessThan(toDb(outOfBand), toDb(inBand) - 15.0, "the harmonics follow the clean band");
        }
        {
            // After the sum: in Amp mode with a silent capture nothing of the band sum comes out, but the harmonics do.
            auto processor = makeProcessor();
            expectEquals(processor->loadModel(Slot::model, test_dsp::gain(rate, 0.0f)), juce::String());
            setParameter(*processor, ids::mode, (float) ids::modeAmp);
            setParameter(*processor, ids::translateAmount, 100.0f);
            const auto input = test_signals::sine(rate, 55.0, (size_t) (1.0 * rate), 0.25f);
            const auto out = render(*processor, input).output;
            const double f = toneAmplitude(out, rate, 55.0, (size_t) (0.5 * rate), out.size());
            const double h = toneAmplitude(out, rate, 110.0, (size_t) (0.5 * rate), out.size())
                             + toneAmplitude(out, rate, 165.0, (size_t) (0.5 * rate), out.size());
            expectLessThan(toDb(f / 0.25), -40.0, "precondition: the band sum is silent");
            expectGreaterThan(toDb(h / 0.25), -30.0, "the harmonics are added after the sum");
        }

        // The gate closes Translate too (ruled 2026-10-30; 15 §4.7: the clean low end never rings on after the gate
        // closes). A 55 Hz note at -12 dBFS for 0.6 s, then the same note at -52 dBFS (below a -40 dB threshold): with
        // Range -30 dB, once the gate has closed Translate's harmonics are down by the Range, as the note itself is;
        // while the gate is open they are untouched; with the gate off they are exactly as without a gate.
        beginTest("Gate closes Translate: closed, its harmonics drop by the Range like the note; open or off, untouched");
        {
            constexpr double tailStart = 0.6, seconds = 1.8;
            auto input = test_signals::sine(rate, 55.0, (size_t) (seconds * rate), 0.25f);
            for (size_t i = (size_t) (tailStart * rate); i < input.size(); ++i)
                input[i] *= 0.01f;
            const auto run = [&](bool gateOn, float thresholdDb, float rangeDb)
            {
                auto processor = makeProcessor();
                setParameter(*processor, ids::gateOn, gateOn ? 1.0f : 0.0f);
                setParameter(*processor, ids::gateThreshold, thresholdDb);
                setParameter(*processor, ids::gateRange, rangeDb);
                setParameter(*processor, ids::gateRelease, 100.0f);
                setParameter(*processor, ids::translateAmount, 100.0f);
                return render(*processor, input).output;
            };
            const auto harmonics = [&](const std::vector<float>& out, size_t from, size_t to)
            {
                double sum = 0.0;
                for (const double f : { 110.0, 165.0, 220.0 })
                    sum += toneAmplitude(out, rate, f, from, to);
                return sum;
            };
            const auto off = run(false, -40.0f, -30.0f), on = run(true, -40.0f, -30.0f);
            const size_t closedFrom = (size_t) (1.0 * rate), openFrom = (size_t) (0.1 * rate), openTo = (size_t) (0.5 * rate);
            const double noteDrop = toDb(toneAmplitude(on, rate, 55.0, closedFrom, on.size())
                                         / toneAmplitude(off, rate, 55.0, closedFrom, off.size()));
            const double harmonicsOff = harmonics(off, closedFrom, off.size());
            const double harmonicDrop = toDb(harmonics(on, closedFrom, on.size()) / harmonicsOff);
            const double openChange = toDb(harmonics(on, openFrom, openTo) / harmonics(off, openFrom, openTo));
            logMessage("gate closed (Range -30 dB): note " + juce::String(noteDrop, 2) + " dB, Translate's harmonics "
                       + juce::String(harmonicDrop, 2) + " dB; gate open: harmonics " + juce::String(openChange, 3) + " dB");
            expectGreaterThan(toDb(harmonicsOff), -90.0, "precondition: Translate adds harmonics of the quiet note");
            expectWithinAbsoluteError(noteDrop, -30.0, 1.0, "precondition: the closed gate takes the note down by the Range (dB)");
            expectWithinAbsoluteError(harmonicDrop, noteDrop, 1.0, "closed: Translate's harmonics drop as far as the note (dB)");
            expectWithinAbsoluteError(openChange, 0.0, 0.05, "open: Translate's harmonics are untouched (dB)");

            // Gate off: whatever its settings (a threshold the tail is under vs one nothing is under), bit-identical.
            const auto offAtFloor = run(false, -96.0f, 0.0f);
            int differing = 0;
            for (size_t i = 0; i < off.size(); ++i)
                differing += off[i] != offAtFloor[i] ? 1 : 0;
            expectEquals(differing, 0, "gate off: samples that differ with the gate's settings changed");
        }
    }

    void phonePreview()
    {
        beginTest("Phone preview: changes the output as specified, never saved, Off on a new instance and after a restore");
        auto processor = makeProcessor();
        expect(!processor->getPhonePreview(), "Off in a new instance");
        const double lowOff = gainAt(*processor, 41.2), highOff = gainAt(*processor, 1000.0);
        processor->setPhonePreview(true);
        const double lowOn = gainAt(*processor, 41.2), highOn = gainAt(*processor, 1000.0);
        logMessage("41 Hz: " + juce::String(lowOn - lowOff, 1) + " dB; 1 kHz: " + juce::String(highOn - highOff, 1) + " dB");
        expectLessThan(lowOn - lowOff, -40.0, "a low E fundamental is gone on a phone");
        expectWithinAbsoluteError(highOn - highOff, 3.0, 4.0, "1 kHz passes (near the speaker's resonance)");

        juce::MemoryBlock withPreview, without;
        processor->getStateInformation(withPreview);
        processor->setPhonePreview(false);
        processor->getStateInformation(without);
        expect(withPreview == without, "the phone preview is not in the saved state");

        processor->setPhonePreview(true);
        processor->setStateInformation(without.getData(), (int) without.getSize());
        expect(!processor->getPhonePreview(), "a restore turns it Off");

        // The plugin editor shows no tooltips, so what it does to the output is on the panel itself.
        beginTest("Phone preview: the panel says it affects the output, and says so in the warning colour while held");
        {
            umbriel::ui::UiModel model(*processor);
            umbriel::ui::MainPanel panel(model);
            panel.selectStation(umbriel::ui::Station::translate);
            auto& key = panel.getPhonePreviewToggle();
            const auto& caption = panel.getPhoneWarning();
            expect(key.getButtonText().containsIgnoreCase("preview"), "the key is labelled as a preview");
            expect(caption.isVisible() && caption.getText().containsIgnoreCase("affects the output"),
                   "visible while off: " + caption.getText());
            const auto offColour = caption.findColour(juce::Label::textColourId);
            // N3: hold to listen (Space held here), never a latch: a toggle-state change doesn't turn it on.
            key.setToggleState(true, juce::sendNotificationSync);
            expect(!processor->getPhonePreview(), "no latch path: setting the key's toggle state leaves it off");
            key.setToggleState(false, juce::dontSendNotification);
            auto* hold = dynamic_cast<umbriel::ui::HoldKey*>(&key);
            expect(hold != nullptr, "precondition: the Phone preview is a hold key");
            if (hold != nullptr)
            {
                expect(hold->keyPressed(juce::KeyPress(juce::KeyPress::spaceKey)), "Space holds the key");
                expect(processor->getPhonePreview(), "on while held");
                expect(caption.getText().containsIgnoreCase("output") && caption.getText().containsIgnoreCase("render"),
                       "while on it names the output and renders: " + caption.getText());
                expect(caption.findColour(juce::Label::textColourId) != offColour, "while on: the warning colour");
                hold->keyStateChanged(false);
                expect(!processor->getPhonePreview(), "released: off");
                expect(caption.findColour(juce::Label::textColourId) == offColour, "released: the quiet colour again");
            }
        }

        beginTest("Phone preview: \"audible on phone\" rises with Translate");
        const auto audibility = [](float translatePercent)
        {
            auto p = makeProcessor();
            setParameter(*p, ids::translateAmount, translatePercent);
            render(*p, test_signals::sine(rate, 41.2, (size_t) (1.5 * rate), 0.25f));
            return p->getPhoneAudibility();
        };
        const float bare = audibility(0.0f), translated = audibility(60.0f);
        logMessage("audible on phone: bare " + juce::String(bare, 2) + ", Translate 60 % " + juce::String(translated, 2));
        expectGreaterThan(translated, bare + 0.2f, "Translate makes the bass audible on a phone");
    }

    void listenModes()
    {
        beginTest("Listen: Solo Clean has no amp band above Split, Solo Amp no clean band below, X-ray is band-limited");
        auto processor = makeProcessor();
        expectEquals(processor->loadModel(Slot::model, test_dsp::identity(rate)), juce::String());
        setParameter(*processor, ids::mode, (float) ids::modeSplit);
        setParameter(*processor, ids::splitFreq, 150.0f);
        setParameter(*processor, ids::lowGlue, 0.0f);
        expect(processor->getListenMode() == Listen::off, "Off in a new instance");
        processor->setListenMode(Listen::soloClean);
        const double cleanLow = gainAt(*processor, 50.0), cleanHigh = gainAt(*processor, 1000.0);
        processor->setListenMode(Listen::soloAmp);
        const double ampLow = gainAt(*processor, 50.0), ampHigh = gainAt(*processor, 1000.0);
        processor->setListenMode(Listen::xray);
        const double xrayLow = gainAt(*processor, 25.0), xrayMid = gainAt(*processor, 150.0),
                     xrayHigh = gainAt(*processor, 2400.0);
        logMessage("Solo Clean 50 Hz / 1 kHz: " + juce::String(cleanLow, 1) + " / " + juce::String(cleanHigh, 1)
                   + " dB; Solo Amp: " + juce::String(ampLow, 1) + " / " + juce::String(ampHigh, 1) + " dB; X-ray 25 / 150 / 2400 Hz: "
                   + juce::String(xrayLow, 1) + " / " + juce::String(xrayMid, 1) + " / " + juce::String(xrayHigh, 1) + " dB");
        expectWithinAbsoluteError(cleanLow, 0.0, 1.5, "Solo Clean keeps the clean band");
        expectLessThan(cleanHigh, -60.0, "Solo Clean: no amp band above Split");
        expectLessThan(ampLow, -30.0, "Solo Amp: no clean band below Split");
        expectWithinAbsoluteError(ampHigh, 0.0, 1.5, "Solo Amp keeps the amp band");
        expectWithinAbsoluteError(xrayMid, 0.0, 1.0, "X-ray passes Split");
        expectLessThan(xrayLow, -30.0, "X-ray: 2.6 octaves below Split is out");
        expectLessThan(xrayHigh, -30.0, "X-ray: 4 octaves above Split is out");

        // X-ray follows Split: at 600 Hz, 600 Hz passes and the old centre (150 Hz, at 75 Hz the X-ray low corner of a
        // band fixed at 150 Hz) is out.
        setParameter(*processor, ids::splitFreq, 600.0f);
        const double movedMid = gainAt(*processor, 600.0), movedLow = gainAt(*processor, 75.0),
                     movedHigh = gainAt(*processor, 4800.0);
        logMessage("X-ray at Split 600 Hz: 75 / 600 / 4800 Hz: " + juce::String(movedLow, 1) + " / "
                   + juce::String(movedMid, 1) + " / " + juce::String(movedHigh, 1) + " dB");
        expectWithinAbsoluteError(movedMid, 0.0, 1.0, "X-ray at Split 600 Hz passes 600 Hz");
        expectLessThan(movedLow, -30.0, "X-ray at Split 600 Hz: 75 Hz is out");
        expectLessThan(movedHigh, -30.0, "X-ray at Split 600 Hz: 4.8 kHz is out");
        setParameter(*processor, ids::splitFreq, 150.0f);

        beginTest("Listen: switching modes crossfades without a click, allocation-free, and is never saved");
        processor->setListenMode(Listen::off);
        const auto input = mix(test_signals::sine(rate, 80.0, (size_t) (2.0 * rate), 0.25f),
                               test_signals::sine(rate, 1000.0, (size_t) (2.0 * rate), 0.25f));
        const Listen sequence[] = { Listen::soloClean, Listen::soloAmp, Listen::xray, Listen::off, Listen::soloAmp,
                                    Listen::off };
        const auto out = renderWith(*processor, input, { 64 },
                                    [&](int k, size_t)
                                    {
                                        if (k > 0 && k % 250 == 0 && (size_t) (k / 250 - 1) < std::size(sequence))
                                            processor->setListenMode(sequence[k / 250 - 1]);
                                    });
        const double inputStep = maxStep(input, 0, input.size());
        const double outputStep = maxStep(out.output, (size_t) (0.2 * rate), out.output.size());
        logMessage("largest sample step: input " + juce::String(inputStep, 4) + ", output " + juce::String(outputStep, 4));
        expectLessThan(outputStep, 1.3 * inputStep, "no step larger than the signal's own (no click)");
        expectEquals(out.allocations, 0, "audio-thread allocations");
        expect(allFinite(out.output), "finite output");

        processor->setListenMode(Listen::xray);
        juce::MemoryBlock withListen, without;
        processor->getStateInformation(withListen);
        processor->setListenMode(Listen::off);
        processor->getStateInformation(without);
        expect(withListen == without, "the listen mode is not in the saved state");
        processor->setListenMode(Listen::soloAmp);
        processor->setStateInformation(without.getData(), (int) without.getSize());
        expect(processor->getListenMode() == Listen::off, "a restore turns it Off");
    }

    // Ruled 2026-10-30: where only the DI is heard (no capture, DI mode, Safe DI) the DI is the clean sound, so Solo
    // Clean plays it at unity and Solo Amp is silent. With a capture in Split mode the solos are the bands, as before.
    void soloCleanPlaysDi()
    {
        beginTest("Listen: with no capture, in DI mode or Safe DI, Solo Clean plays the DI at unity and Solo Amp is silent");
        const auto check = [&](UmbrielProcessor& processor, const juce::String& where)
        {
            processor.setListenMode(Listen::off);
            const double off50 = gainAt(processor, 50.0), off1k = gainAt(processor, 1000.0);
            processor.setListenMode(Listen::soloClean);
            const double clean50 = gainAt(processor, 50.0), clean1k = gainAt(processor, 1000.0);
            processor.setListenMode(Listen::soloAmp);
            const double amp50 = gainAt(processor, 50.0), amp1k = gainAt(processor, 1000.0);
            processor.setListenMode(Listen::off);
            logMessage(where + ": Off 50 Hz / 1 kHz " + juce::String(off50, 2) + " / " + juce::String(off1k, 2)
                       + " dB; Solo Clean " + juce::String(clean50, 2) + " / " + juce::String(clean1k, 2) + " dB; Solo Amp "
                       + juce::String(amp50, 1) + " / " + juce::String(amp1k, 1) + " dB");
            expectWithinAbsoluteError(off1k, 0.0, 0.1, where + ": precondition: the DI plays at unity");
            expectWithinAbsoluteError(clean50, off50, 0.1, where + ": Solo Clean plays the DI (50 Hz, dB)");
            expectWithinAbsoluteError(clean1k, off1k, 0.1, where + ": Solo Clean plays the DI (1 kHz, dB)");
            expectLessThan(std::max(amp50, amp1k), -100.0, where + ": Solo Amp is silent (dB)");
        };
        {
            auto processor = makeProcessor();
            expect(!processor->hasHadCapture(), "precondition: no capture");
            check(*processor, "no capture");
        }
        {
            auto processor = makeProcessor();
            expectEquals(processor->loadModel(Slot::model, test_dsp::gain(rate, 2.0f)), juce::String());
            setParameter(*processor, ids::mode, (float) ids::modeDi);
            check(*processor, "DI mode");
            setParameter(*processor, ids::mode, (float) ids::modeSplit);
            setParameter(*processor, ids::safeDi, 1.0f);
            check(*processor, "Safe DI");

            // Control: the same capture in Split mode, the solos are the bands (Solo Clean has no 1 kHz, Solo Amp has
            // it through the capture).
            setParameter(*processor, ids::safeDi, 0.0f);
            setParameter(*processor, ids::lowGlue, 0.0f);
            processor->setListenMode(Listen::soloClean);
            const double clean1k = gainAt(*processor, 1000.0);
            processor->setListenMode(Listen::soloAmp);
            const double amp1k = gainAt(*processor, 1000.0);
            processor->setListenMode(Listen::off);
            logMessage("Split mode, capture: 1 kHz Solo Clean " + juce::String(clean1k, 1) + " dB, Solo Amp "
                       + juce::String(amp1k, 1) + " dB");
            expectLessThan(clean1k, -60.0, "Split mode: Solo Clean has no amp band (no DI in the mix)");
            expectGreaterThan(amp1k, -3.0, "Split mode: Solo Amp plays the amp band");
        }
    }

    void sonar()
    {
        beginTest("Sonar tap: samples arrive in order at the engine rate, allocation-free; overflow is counted");
        {
            auto processor = makeProcessor();
            processor->setInputFiltersBypassedForTesting(true);
            std::vector<float> discard(SonarCapacity);
            while (processor->readSonar(discard.data(), (int) discard.size()) > 0) {}
            const auto dropsBefore = processor->getSonarDroppedCount();
            std::vector<float> input(4800);
            for (size_t i = 0; i < input.size(); ++i)
                input[i] = 0.1f * (float) std::sin(0.01 * (double) i) + 0.2f;
            const auto out = render(*processor, input, { 480 });
            expectEquals(out.allocations, 0, "audio-thread allocations");
            std::vector<float> read(SonarCapacity);
            const int n = processor->readSonar(read.data(), (int) read.size());
            expectEquals(n, (int) input.size(), "one sample per input sample at 48 kHz");
            // The pre-comp tap after the input trim and calibration gain: a constant ratio to the input, in order.
            const double ratio = read[100] / input[100];
            expectGreaterThan(ratio, 0.0, "precondition: signal arrived");
            double worst = 0.0;
            for (int i = 0; i < juce::jmin(n, (int) input.size()); ++i)
                worst = std::max(worst, std::abs(read[(size_t) i] - ratio * input[(size_t) i]));
            expectLessThan(worst, 1.0e-4, "samples arrive in order, unchanged");
            expectEquals((double) processor->getSonarDroppedCount(), (double) dropsBefore, "nothing dropped");

            render(*processor, std::vector<float>((size_t) rate, 0.1f), { 512 });
            expectGreaterThan((double) processor->getSonarDroppedCount(), (double) dropsBefore,
                              "a consumer that falls behind: overflow counted");
            const int kept = processor->readSonar(read.data(), (int) read.size());
            expectGreaterOrEqual(kept, (int) (0.25 * UmbrielProcessor::sonarSampleRate), "the FIFO holds >= 250 ms");
        }
        {
            // A 44.1 kHz host: one second arrives as 48000 engine-rate samples (the consumer drains every block).
            auto processor = makeProcessor(44100.0, 441);
            std::vector<float> discard(SonarCapacity);
            while (processor->readSonar(discard.data(), (int) discard.size()) > 0) {}
            int n = 0;
            renderWith(*processor, test_signals::sine(44100.0, 100.0, 44100, 0.2f), { 441 },
                       [&](int, size_t) { n += processor->readSonar(discard.data(), (int) discard.size()); });
            n += processor->readSonar(discard.data(), (int) discard.size());
            expectWithinAbsoluteError((double) n, 48000.0, 600.0, "44.1 kHz host: samples per second at the engine rate");
        }
    }

    void soundMacro()
    {
        beginTest("Envelope filter Sound: a pick in the editor loads its voicing and knobs");
        auto processor = makeProcessor();
        {
            umbriel::ui::UiModel model(*processor);
            umbriel::ui::MainPanel panel(model);
            auto* sound = panel.findControl(ids::envSound);
            expect(sound != nullptr && sound->isBound(), "precondition: the Sound box is on the panel");
            if (sound != nullptr)
                sound->getCombo().setSelectedItemIndex(ids::envSoundGrowl, juce::sendNotificationSync);
        }
        expectEquals(juce::roundToInt(getParameter(*processor, ids::envSound)), ids::envSoundGrowl, "Sound is Growl");
        expectWithinAbsoluteError(getParameter(*processor, ids::envCutoff), 110.0f, 1.0f, "Growl: Cutoff 110 Hz");
        expectEquals(getParameter(*processor, ids::envVoice), 0.0f, "Growl: low-pass");
        expectEquals(getParameter(*processor, ids::envPoles), 0.0f, "Growl: deep");
        expectWithinAbsoluteError(getParameter(*processor, ids::envMix), 100.0f, 0.5f, "Growl: Mix 100 %");

        // Host automation sets the value without a gesture: the label changes, the knobs (and so the sound) don't, and
        // nothing is left pending for a message-thread timer, so a render never depends on when one fires.
        beginTest("Envelope filter Sound: automation and restores change only the label (renders are deterministic)");
        setParameter(*processor, ids::envCutoff, 500.0f); // the player's edit
        setParameter(*processor, ids::envSound, (float) ids::envSoundTuba);
        expectEquals(juce::roundToInt(getParameter(*processor, ids::envSound)), ids::envSoundTuba, "the label follows");
        expectWithinAbsoluteError(getParameter(*processor, ids::envCutoff), 500.0f, 1.0f, "automation: Cutoff unchanged");
        expectWithinAbsoluteError(getParameter(*processor, ids::envResonance), 7.0f, 0.01f,
                                  "automation: Resonance stays Growl's 7 (Tuba's is 1)");

        juce::MemoryBlock saved;
        processor->getStateInformation(saved);
        auto restored = makeProcessor();
        restored->setStateInformation(saved.getData(), (int) saved.getSize());
        expectWithinAbsoluteError(getParameter(*restored, ids::envCutoff), 500.0f, 1.0f, "the restored edit stays");

        // The direct call (envSound included) does what the editor's pick does.
        restored->applyEnvelopeSound(ids::envSoundSubtle);
        expectEquals(juce::roundToInt(getParameter(*restored, ids::envSound)), ids::envSoundSubtle, "Sound is Subtle");
        expectWithinAbsoluteError(getParameter(*restored, ids::envCutoff),
                                  (float) umbriel::dsp::envf::soundDefaults(umbriel::dsp::envf::Sound::subtle).cutoffHz,
                                  1.0f, "Subtle: its Cutoff");
    }

    void fuzzAndChunking()
    {
        beginTest("Automation fuzz of every new parameter each block (+ listen, phone): no allocation, no NaN");
        {
            auto processor = makeProcessor(rate, 256);
            expectEquals(processor->loadModel(Slot::model, test_dsp::identity(rate)), juce::String());
            std::mt19937 rng(7);
            std::uniform_real_distribution<float> unit(0.0f, 1.0f);
            const char* fuzzed[] = { ids::envOn, ids::envSound, ids::envSweep, ids::envCutoff, ids::envResonance,
                                     ids::envMix, ids::envVoice, ids::envPoles, ids::envResponse, ids::envAttack,
                                     ids::envRelease, ids::envDirection, ids::envSensitivity, ids::envCurve,
                                     ids::envDetector, ids::envDetectorHpf, ids::envSaturation, ids::envBassKeep,
                                     ids::envOutput, ids::translateAmount, ids::translateRange, ids::translateCharacter };
            const auto input = mix(plucks(rate, 41.2, 3.0, 0.3, 0.9f), test_signals::bandLimitedNoise(rate, 12000.0, 144000, 5));
            const auto out = renderWith(*processor, input, { 256 },
                                        [&](int k, size_t)
                                        {
                                            for (const auto* id : fuzzed)
                                                processor->parameters.getParameter(id)->setValueNotifyingHost(unit(rng));
                                            if (k % 7 == 0)
                                                processor->setListenMode(static_cast<Listen>(k / 7 % 4));
                                            if (k % 11 == 0)
                                                processor->setPhonePreview(k / 11 % 2 == 1);
                                        });
            expectEquals(out.allocations, 0, "audio-thread allocations");
            expect(allFinite(out.output), "finite output");
            expectEquals(processor->getNanTripCount(), 0, "the NaN guard never tripped");
        }

        beginTest("Envelope filter, Translate, X-ray and phone preview are bit-identical however the host chunks blocks");
        {
            const auto input = mix(plucks(rate, 41.2, 2.0, 0.4, 0.6f), test_signals::bandLimitedNoise(rate, 6000.0, 96000, 9));
            // Each listening state on its own run: X-ray (with the gate, which Translate follows) and phone preview.
            for (const bool xray : { true, false })
            {
                const auto run = [&](const std::vector<int>& pattern)
                {
                    auto processor = makeProcessor(rate, 512);
                    expectEquals(processor->loadModel(Slot::model, test_dsp::identity(rate)), juce::String());
                    setParameter(*processor, ids::mode, (float) ids::modeSplit);
                    setParameter(*processor, ids::envOn, 1.0f);
                    processor->applyEnvelopeSound(ids::envSoundGrowl);
                    setParameter(*processor, ids::translateAmount, 50.0f);
                    if (xray)
                    {
                        setParameter(*processor, ids::gateOn, 1.0f);
                        setParameter(*processor, ids::gateThreshold, -30.0f);
                        processor->setListenMode(Listen::xray);
                    }
                    else
                    {
                        processor->setPhonePreview(true);
                    }
                    return render(*processor, input, pattern).output;
                };
                const auto a = run({ 512 }), b = run({ 1, 17, 64, 4096, 333 });
                int differing = 0;
                for (size_t i = 0; i < a.size(); ++i)
                    differing += a[i] != b[i] ? 1 : 0;
                expectEquals(differing, 0, juce::String(xray ? "X-ray + gate" : "phone preview")
                                               + ": samples that differ between chunkings");
                expectGreaterThan(test_signals::rms(a), 1.0e-3, "precondition: signal reached the output");
            }
        }
    }

    void latencyAndSessions()
    {
        beginTest("Latency is unchanged by the envelope filter, Translate, listen and phone preview (44.1/48/96 kHz)");
        for (const double hostRate : { 44100.0, 48000.0, 96000.0 })
        {
            auto processor = makeProcessor(hostRate, 512);
            const int before = processor->getLatencySamples();
            setParameter(*processor, ids::envOn, 1.0f);
            setParameter(*processor, ids::translateAmount, 100.0f);
            processor->setListenMode(Listen::xray);
            processor->setPhonePreview(true);
            processor->prepareToPlay(hostRate, 512);
            expectEquals(processor->getLatencySamples(), before, juce::String(hostRate) + " Hz: latency");
            // The real delay with the envelope filter engaged (Mix 0: its dry path) still matches the reported latency.
            processor->setListenMode(Listen::off);
            processor->setPhonePreview(false);
            setParameter(*processor, ids::translateAmount, 0.0f);
            setParameter(*processor, ids::envMix, 0.0f);
            render(*processor, std::vector<float>((size_t) (0.1 * hostRate), 0.0f));
            const auto in = test_signals::impulse((size_t) (0.2 * hostRate), 100, 0.5f);
            const auto out = render(*processor, in).output;
            const auto estimate = test_signals::estimateDelay(in, out, 2000);
            expectWithinAbsoluteError(estimate.delay, (double) before, 1.5, juce::String(hostRate) + " Hz: measured delay");
        }

        beginTest("Old sessions load with the new parameters at their defaults (and so sound unchanged)");
        {
            const auto fixture = juce::File(UMBRIEL_STATE_FIXTURES).getChildFile("session-schema1.bin");
            juce::MemoryBlock blob;
            expect(fixture.loadFileAsData(blob) && blob.getSize() > 0, "precondition: the fixture loads");
            auto processor = makeProcessor();
            // Away from the defaults first, so the restore has to set them.
            setParameter(*processor, ids::envOn, 1.0f);
            setParameter(*processor, ids::translateAmount, 70.0f);
            setParameter(*processor, ids::envCutoff, 900.0f);
            processor->setStateInformation(blob.getData(), (int) blob.getSize());
            int checked = 0;
            for (const auto& spec : ids::registry)
                if (spec.versionHint == 6)
                {
                    expectWithinAbsoluteError(getParameter(*processor, spec.id), spec.defaultValue,
                                              1.0e-4f * std::max(1.0f, std::abs(spec.defaultValue)),
                                              juce::String(spec.id) + " restores at its default");
                    ++checked;
                }
            expectEquals(checked, 22, "precondition: the N33W parameters were checked");
        }
    }

    static constexpr int SonarCapacity = 1 << 15;
};

static WiringTests wiringTests;
