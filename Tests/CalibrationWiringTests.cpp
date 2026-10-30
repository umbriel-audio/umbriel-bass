// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

// Calibration wiring (N14b): two synthetic basses 12 dB apart, each calibrated through the real recorder push and
// analyser (the processor is driven with the snippet, the Calibrate dialog's flow runs headlessly), then: Comp Amount
// gives the same reduction on each bass's loudest note, Drive's 0 dB point (the level into the capture) matches, Low
// Glue runs at LN-low; an uncalibrated processor is bit-identical to the pre-calibration engine inputs; profile
// switches are click- and allocation-free; LN-low follows Split; the recorder push is allocation-free and counts
// overflow; profiles never reach the session.

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <memory>
#include <vector>

#include <juce_audio_processors/juce_audio_processors.h>

#include "AllocationTracker.h"
#include "PluginProcessor.h"
#include "ui/CalibrationDialog.h"
#include "ui/CalibrationFlow.h"
#include "ui/HeaderBar.h"
#include "ui/MainPanel.h"
#include "ui/UiModel.h"

namespace
{
namespace params = umbriel::params;
using umbriel::state::Pickups;
using umbriel::ui::CalibrationFlow;
using State = CalibrationFlow::State;

constexpr double fs = 48000.0;
constexpr int blockSize = 512;
constexpr double pi = 3.14159265358979323846;

// Every processor this test binary creates (and the shipped binaries it hosts) keeps its bass profiles in a per-run
// temporary folder, never the user's real app data. Set at static-initialisation time, before main() creates anything.
struct TestRunProfiles
{
    juce::File dir = juce::File::getSpecialLocation(juce::File::tempDirectory)
                         .getChildFile("umbriel-profiles-" + juce::Uuid().toDashedString());

    TestRunProfiles()
    {
#if JUCE_WINDOWS
        _wputenv_s(L"UMBRIEL_BASS_PROFILES", dir.getFullPathName().toWideCharPointer());
#else
        setenv("UMBRIEL_BASS_PROFILES", dir.getFullPathName().toRawUTF8(), 1);
#endif
    }
    ~TestRunProfiles() { dir.deleteRecursively(); }

    // Leaves the store empty (no profile, no selection): every other test category expects an uncalibrated processor.
    void wipe() const
    {
        for (const auto& f : dir.findChildFiles(juce::File::findFiles, false))
            f.deleteFile();
    }
};
const TestRunProfiles testRunProfiles;

std::unique_ptr<UmbrielProcessor> makeProcessor()
{
    auto processor = std::make_unique<UmbrielProcessor>();
    processor->setRateAndBufferSizeDetails(fs, blockSize);
    processor->prepareToPlay(fs, blockSize);
    return processor;
}

void setParameter(UmbrielProcessor& processor, const char* id, float plainValue)
{
    auto* parameter = processor.parameters.getParameter(id);
    jassert(parameter != nullptr);
    parameter->setValueNotifyingHost(parameter->convertTo0to1(plainValue));
}

double dbToGain(double db)
{
    return std::pow(10.0, db / 20.0);
}

double peakDbOf(const std::vector<float>& x, size_t from = 0)
{
    float peak = 0.0f;
    for (size_t i = from; i < x.size(); ++i)
        peak = std::max(peak, std::abs(x[i]));
    return peak > 0.0f ? 20.0 * std::log10(peak) : -200.0;
}

// A plucked bass note on A1: four partials, a 10 ms raised-cosine attack and a slow decay, scaled to a sample peak.
std::vector<float> bassNote(double peakDb, double seconds = 2.5)
{
    std::vector<float> v((size_t) (seconds * fs));
    for (size_t i = 0; i < v.size(); ++i)
    {
        const double t = (double) i / fs;
        const double attack = t < 0.01 ? 0.5 - 0.5 * std::cos(pi * t / 0.01) : 1.0;
        const double env = attack * std::exp(-t / 1.5);
        v[i] = (float) (env * (std::sin(2.0 * pi * 55.0 * t) + 0.5 * std::sin(2.0 * pi * 110.0 * t + 0.3)
                               + 0.3 * std::sin(2.0 * pi * 165.0 * t + 0.7) + 0.15 * std::sin(2.0 * pi * 220.0 * t + 1.1)));
    }
    const double scale = dbToGain(peakDb) / dbToGain(peakDbOf(v));
    for (auto& s : v)
        s = (float) (s * scale);
    return v;
}

// The two basses of the test: the same instrument, the active one 12 dB hotter.
constexpr double passivePeakDb = -20.0, activePeakDb = -8.0;

struct Render
{
    std::vector<float> output;
    int allocations = 0;
    float compGrDb = 0.0f, lowGlueGrDb = 0.0f; // block maxima of the meters
};

// Renders mono input in host blocks (input on channel 0), tracking allocations and the GR meters.
template <typename BeforeBlock>
Render renderWith(UmbrielProcessor& processor, const std::vector<float>& input, BeforeBlock&& beforeBlock)
{
    Render r;
    r.output.resize(input.size());
    juce::AudioBuffer<float> buffer(2, blockSize);
    juce::MidiBuffer midi;
    auto& meters = processor.getMeters();
    meters.compGainReductionDb.exchange(0.0f);
    meters.lowGlueGainReductionDb.exchange(0.0f);
    for (size_t pos = 0, k = 0; pos < input.size(); ++k)
    {
        beforeBlock((int) k);
        const int n = (int) std::min<size_t>((size_t) blockSize, input.size() - pos);
        buffer.setSize(2, n, false, false, true);
        buffer.clear();
        buffer.copyFrom(0, 0, input.data() + pos, n);
        alloc_tracker::begin();
        processor.processBlock(buffer, midi);
        r.allocations += alloc_tracker::end();
        std::copy_n(buffer.getReadPointer(0), n, r.output.begin() + (std::ptrdiff_t) pos);
        r.compGrDb = std::max(r.compGrDb, std::abs(meters.compGainReductionDb.exchange(0.0f)));
        r.lowGlueGrDb = std::max(r.lowGlueGrDb, std::abs(meters.lowGlueGainReductionDb.exchange(0.0f)));
        pos += (size_t) n;
    }
    return r;
}

Render render(UmbrielProcessor& processor, const std::vector<float>& input)
{
    return renderWith(processor, input, [](int) {});
}

std::vector<float> silence(double seconds)
{
    return std::vector<float>((size_t) (seconds * fs), 0.0f);
}

// Plays `input` while the flow records, ticking it after every block (the dialog's timer, at block rate here).
void playIntoFlow(UmbrielProcessor& processor, CalibrationFlow& flow, const std::vector<float>& input)
{
    renderWith(processor, input, [&](int) { flow.tick(); });
    flow.tick();
}

// A capture that passes its input through and records the input's sample peak (the level into the capture).
class PeakProbe : public nam::DSP
{
public:
    PeakProbe(double rate, std::atomic<float>& peakToUse) : nam::DSP(1, 1, rate), peak(peakToUse) {}

    void process(NAM_SAMPLE** input, NAM_SAMPLE** output, const int numFrames) override
    {
        float p = peak.load(std::memory_order_relaxed);
        for (int i = 0; i < numFrames; ++i)
        {
            output[0][i] = input[0][i];
            p = std::max(p, std::abs((float) input[0][i]));
        }
        peak.store(p, std::memory_order_relaxed);
    }

private:
    std::atomic<float>& peak;
};
} // namespace

class CalibrationWiringTests : public juce::UnitTest
{
public:
    CalibrationWiringTests() : juce::UnitTest("Calibration wiring and bass profiles", "CalibrationWiring") {}

    void runTest() override
    {
        testRunProfiles.wipe();
        dialogFlow();
        statusStrings();
        compAmountMatches();
        driveZeroPointMatches();
        lowGlueSeesLnLow();
        uncalibratedIsBitIdentical();
        profileSwitchIsClickFree();
        lowRecomputeFollowsSplit();
        recorderPush();
        profilesStayOutOfSessions();
        probeFollowsCalibratedLevel();
        dialogComponent();
        testRunProfiles.wipe();
    }

private:
    // Calibrates through the headless dialog flow (real recorder push at the engine input, real analyser) and saves
    // the profile, which selects it. Returns the new profile's id (empty on failure).
    juce::String calibrate(UmbrielProcessor& processor, const std::vector<float>& note, Pickups pickups,
                           const juce::String& name)
    {
        umbriel::ui::UiModel model(processor);
        CalibrationFlow flow(model, { 0.0, 2.0, 2.0, 3.0 });
        flow.begin(pickups);
        expect(flow.getState() == State::recordingLoudest, "begin() with no count-in records the loudest note");
        playIntoFlow(processor, flow, note);
        expect(flow.waitForAnalysis(60000), name + ": the analysis finishes");
        expect(flow.getState() == State::takePrompt,
               name + ": the loudest note is usable (state " + CalibrationFlow::toString(flow.getState()) + ", "
                   + flow.getStatusText() + ")");
        flow.skipTake();
        expect(flow.getState() == State::result, name + ": skipping the take gives the result");
        expect(flow.save(name), name + ": saved (" + flow.getStatusText() + ")");
        render(processor, silence(0.3)); // the calibration gain ramps (20 ms), the thresholds glide
        return flow.getSavedProfileId();
    }

    void dialogFlow()
    {
        beginTest("Calibrate flow, headless: idle -> recording -> analysing -> take -> result -> saved and selected");
        testRunProfiles.wipe();
        auto processor = makeProcessor();
        umbriel::ui::UiModel model(*processor);
        expect(!model.isCalibrated() && model.getActiveProfileId().isEmpty(), "precondition: starts uncalibrated");

        double fakeNow = 100.0;
        CalibrationFlow flow(model, { 1.0, 2.0, 2.0, 3.0 }, [&fakeNow] { return fakeNow; });
        std::vector<State> seen { flow.getState() };
        flow.onStateChanged = [&] { seen.push_back(flow.getState()); };
        expect(flow.getState() == State::idle, "starts idle");

        flow.begin(Pickups::active);
        expect(flow.getState() == State::countIn, "a count-in first");
        flow.tick();
        expect(flow.getState() == State::countIn && std::abs(flow.getSecondsLeft() - 1.0) < 1.0e-6, "counting down");
        fakeNow += 1.01;
        flow.tick();
        expect(flow.getState() == State::recordingLoudest, "the count-in ends in the loudest-note recording");

        const auto note = bassNote(activePeakDb);
        float meterMax = engine::Engine::meterFloorDb;
        double countdownMin = 10.0;
        renderWith(*processor, note,
                   [&](int)
                   {
                       flow.tick();
                       meterMax = std::max(meterMax, flow.getLevelDb());
                       if (flow.getState() == State::recordingLoudest)
                           countdownMin = std::min(countdownMin, flow.getSecondsLeft());
                   });
        expectWithinAbsoluteError((double) meterMax, activePeakDb, 1.0, "the level meter showed the note's peak");
        expectLessThan(countdownMin, 0.1, "the countdown ran down");
        // The analysis runs on its own thread; it may already be done by the end of the note.
        expect(flow.getState() == State::analysingLoudest || flow.getState() == State::takePrompt,
               "analysing off the message thread");
        expect(flow.waitForAnalysis(60000), "the analysis finishes");
        expect(flow.getState() == State::takePrompt, "a good loudest note asks for the take");

        flow.recordTake();
        expect(flow.getState() == State::recordingTake, "recording the take");
        // "Play normally": a few notes at different levels.
        std::vector<float> take;
        for (const double db : { -20.0, -24.0, -19.0, -26.0, -22.0 })
        {
            const auto n = bassNote(db, 0.45);
            take.insert(take.end(), n.begin(), n.end());
        }
        playIntoFlow(*processor, flow, take);
        expect(flow.getState() == State::analysing || flow.getState() == State::result, "analysing the take");
        expect(flow.waitForAnalysis(60000), "the take's analysis finishes");
        expect(flow.getState() == State::result, "the result");
        expect(flow.getResult().isUsable(), "a usable calibration");
        expect(flow.getStatusText().startsWith("Calibrated: loudest note"), "readable result: " + flow.getStatusText());
        expectWithinAbsoluteError(flow.getResult().peakDb, activePeakDb, 0.5, "the loudest note's peak, as recorded");

        expect(flow.save("  "), "save with an empty name");
        expect(flow.getState() == State::saved, "saved");
        expectEquals(model.getActiveProfileName(), juce::String(CalibrationFlow::defaultName), "empty name: \"My bass\"");
        expect(model.isCalibrated(), "the new profile is selected and calibrated");
        expectEquals(model.getActiveProfileId(), flow.getSavedProfileId(), "the saved profile is the active one");
        umbriel::state::BassProfile stored;
        expect(processor->getProfileStore().load(flow.getSavedProfileId(), stored), "on disk");
        expect(stored.pickups == Pickups::active && stored.snippet.isNotEmpty(), "pickups and snippet stored");

        const std::vector<State> expected { State::idle, State::countIn, State::recordingLoudest, State::analysingLoudest,
                                            State::takePrompt, State::recordingTake, State::analysing, State::result,
                                            State::saved };
        expect(seen == expected, "the states in order (" + juce::String((int) seen.size()) + " transitions)");

        // Cancel from a recording stops the recorder and goes back to idle.
        flow.begin(Pickups::passive);
        fakeNow += 2.0;
        flow.tick();
        expect(flow.getState() == State::recordingLoudest, "precondition: recording again");
        flow.cancel();
        expect(flow.getState() == State::idle, "cancel goes back to idle");
        // A recording that gets no audio ends in a readable error instead of hanging.
        flow.begin(Pickups::passive);
        fakeNow += 1.01;
        flow.tick();
        fakeNow += 6.0;
        flow.tick();
        expect(flow.getState() == State::error && flow.getStatusText().contains("No audio"),
               "no audio: " + flow.getStatusText());
        testRunProfiles.wipe();
    }

    void statusStrings()
    {
        beginTest("Calibrate flow: too quiet, too hot and no signal end in readable errors, and retry records again");
        testRunProfiles.wipe();
        auto processor = makeProcessor();
        umbriel::ui::UiModel model(*processor);
        CalibrationFlow flow(model, { 0.0, 2.0, 2.0, 3.0 });

        struct Case
        {
            const char* name;
            std::vector<float> input;
            const char* expectedStart;
        };
        auto hot = bassNote(-3.0);
        for (auto& s : hot)
            s *= 2.0f; // the interface clipped: well past full scale
        std::vector<Case> cases;
        cases.push_back({ "too quiet", bassNote(-50.0), "Too quiet" });
        cases.push_back({ "too hot", hot, "Too hot" });
        cases.push_back({ "no signal", silence(2.5), "No signal" });

        for (auto& c : cases)
        {
            if (flow.getState() == State::error)
                flow.retry();
            else
                flow.begin(Pickups::passive);
            expect(flow.getState() == State::recordingLoudest, juce::String(c.name) + ": recording (retry works)");
            playIntoFlow(*processor, flow, c.input);
            expect(flow.waitForAnalysis(60000), juce::String(c.name) + ": analysed");
            expect(flow.getState() == State::error, juce::String(c.name) + ": an error");
            expect(flow.getStatusText().startsWith(c.expectedStart),
                   juce::String(c.name) + ": status \"" + flow.getStatusText() + "\"");
            expect(!model.isCalibrated(), juce::String(c.name) + ": nothing was saved");
        }
        expect(processor->listProfiles().isEmpty(), "failed calibrations leave no profile");
    }

    // Comp's gain reduction on the note with the given profile selected (Comp on, Amount 6 dB, a Style).
    float compGrOn(UmbrielProcessor& processor, const std::vector<float>& note, int style)
    {
        setParameter(processor, params::compOn, 1.0f);
        setParameter(processor, params::compAmount, 6.0f);
        setParameter(processor, params::compStyle, (float) style);
        umbriel::ui::UiModel(processor).applyCompStyleDefaults();
        render(processor, silence(0.5));
        return render(processor, note).compGrDb;
    }

    void compAmountMatches()
    {
        beginTest("Calibrated: Comp Amount gives the same reduction on each bass's loudest note (two basses 12 dB apart)");
        testRunProfiles.wipe();
        auto processor = makeProcessor();
        const auto passive = bassNote(passivePeakDb), active = bassNote(activePeakDb);

        // Precondition (the test can fail): uncalibrated, the hotter bass compresses more.
        const float rawPassive = compGrOn(*processor, passive, 0), rawActive = compGrOn(*processor, active, 0);
        expectGreaterThan(rawActive - rawPassive, 1.5f, "uncalibrated: the GRs differ (" + juce::String(rawPassive, 2)
                                                            + " vs " + juce::String(rawActive, 2) + " dB)");

        const auto passiveId = calibrate(*processor, passive, Pickups::passive, "Squier P");
        const auto activeId = calibrate(*processor, active, Pickups::active, "Alembic");
        expect(passiveId.isNotEmpty() && activeId.isNotEmpty(), "precondition: both basses calibrated");
        const auto activeCal = processor->getActiveCalibration();
        expectWithinAbsoluteError(activeCal.loudestPeakDb, -12.0, 0.01, "the loudest note sits at -12 dBFS after the gain");

        static constexpr const char* styleNames[] = { "Smooth", "Punch", "Clean" };
        for (int style = 0; style < 3; ++style)
        {
            expect(processor->selectProfile(passiveId).wasOk(), "select the passive bass");
            render(*processor, silence(0.3));
            const float grPassive = compGrOn(*processor, passive, style);
            expect(processor->selectProfile(activeId).wasOk(), "select the active bass");
            render(*processor, silence(0.3));
            const float grActive = compGrOn(*processor, active, style);
            const juce::String what = juce::String(styleNames[style]) + ": GR " + juce::String(grPassive, 2) + " (passive) vs "
                                      + juce::String(grActive, 2) + " dB (active)";
            expectGreaterThan(grPassive, 3.0f, what + ": precondition: Comp is working");
            logMessage("  " + what + "; uncalibrated " + juce::String(rawPassive, 2) + " vs " + juce::String(rawActive, 2));
            expectWithinAbsoluteError(grPassive, grActive, 0.5f, what);
            // Amount means "dB of reduction on your loudest note" (the analysis refines LN for this at 6 dB).
            expectWithinAbsoluteError(grActive, 6.0f, 1.0f, what + ": Amount 6 dB");
        }
        setParameter(*processor, params::compOn, 0.0f);
        testRunProfiles.wipe();
    }

    void driveZeroPointMatches()
    {
        beginTest("Calibrated: Drive's 0 dB point (the level into the capture) matches across the two basses");
        testRunProfiles.wipe();
        auto processor = makeProcessor();
        std::atomic<float> peak { 0.0f };
        expect(processor->loadModel(UmbrielProcessor::Slot::model,
                                    NamModel::fromDsp(std::make_unique<PeakProbe>(fs, peak), "peak probe"))
                   .isEmpty(),
               "precondition: the probe capture loads");
        processor->setCaptureFullRangeForTesting(true);
        const auto passive = bassNote(passivePeakDb), active = bassNote(activePeakDb);
        const auto levelIntoCapture = [&](const std::vector<float>& note)
        {
            render(*processor, silence(0.3));
            peak.store(0.0f);
            render(*processor, note);
            return 20.0 * std::log10(std::max(1.0e-9f, peak.load()));
        };

        const double rawPassive = levelIntoCapture(passive), rawActive = levelIntoCapture(active);
        expectWithinAbsoluteError(rawActive - rawPassive, 12.0, 0.5, "precondition: uncalibrated, 12 dB apart");

        const auto passiveId = calibrate(*processor, passive, Pickups::passive, "Squier P");
        const auto activeId = calibrate(*processor, active, Pickups::active, "Alembic");
        processor->selectProfile(passiveId);
        const double calPassive = levelIntoCapture(passive);
        processor->selectProfile(activeId);
        const double calActive = levelIntoCapture(active);
        logMessage("  level into the capture: uncalibrated " + juce::String(rawPassive, 2) + " vs " + juce::String(rawActive, 2) + ", calibrated " + juce::String(calPassive, 2) + " vs " + juce::String(calActive, 2) + " dBFS");
        expectWithinAbsoluteError(calPassive, calActive, 0.5,
                                  "level into the capture: " + juce::String(calPassive, 2) + " vs " + juce::String(calActive, 2));
        // The calibration gain puts the raw peak at -12 dBFS; the Sub HPF and DC block before the capture reshape the
        // waveform (phase), which moves its peak a little.
        expectWithinAbsoluteError(calActive, -12.0, 2.0, "the loudest note drives the capture at about -12 dBFS");
        processor->setCaptureFullRangeForTesting(false);
        testRunProfiles.wipe();
    }

    void lowGlueSeesLnLow()
    {
        beginTest("Calibrated: Low Glue runs at the profile's LN-low (same reduction on both basses)");
        testRunProfiles.wipe();
        auto processor = makeProcessor();
        std::atomic<float> peak { 0.0f };
        processor->loadModel(UmbrielProcessor::Slot::model,
                             NamModel::fromDsp(std::make_unique<PeakProbe>(fs, peak), "peak probe"));
        setParameter(*processor, params::mode, (float) params::modeSplit);
        setParameter(*processor, params::lowGlue, 100.0f);
        const auto passive = bassNote(passivePeakDb), active = bassNote(activePeakDb);
        const auto glueGr = [&](const std::vector<float>& note)
        {
            render(*processor, silence(0.5));
            return render(*processor, note).lowGlueGrDb;
        };

        const float rawPassive = glueGr(passive);

        const auto passiveId = calibrate(*processor, passive, Pickups::passive, "Squier P");
        const auto activeId = calibrate(*processor, active, Pickups::active, "Alembic");
        for (const auto& id : { passiveId, activeId })
        {
            processor->selectProfile(id);
            render(*processor, silence(0.05));
            const auto cal = processor->getActiveCalibration();
            expect(cal.loudestNoteLowDb < -12.5 || cal.loudestNoteLowDb > -11.5, "precondition: LN-low isn't the default");
            expectWithinAbsoluteError(processor->getEngine().getLowGlueLoudestNoteDb(), cal.loudestNoteLowDb, 1.0e-3,
                                      cal.profileName + ": Low Glue's LN is the profile's LN-low");
        }
        processor->selectProfile(passiveId);
        const float calPassive = glueGr(passive);
        processor->selectProfile(activeId);
        const float calActive = glueGr(active);
        const juce::String what = "Low Glue GR: " + juce::String(rawPassive, 2) + " (passive, uncalibrated), "
                                  + juce::String(calPassive, 2) + " vs " + juce::String(calActive, 2) + " (calibrated)";
        expectGreaterThan(calPassive, rawPassive + 2.0f, what + ": calibration makes Low Glue work on the quiet bass");
        logMessage("  " + what);
        expectWithinAbsoluteError(calPassive, calActive, 0.5f, what);
        // At 100 % Low Glue promises 10 dB on LN-low; the loudest note gets about that.
        expectWithinAbsoluteError(calActive, 10.0f, 3.0f, what + ": about 10 dB at 100 %");
        testRunProfiles.wipe();
    }

    void uncalibratedIsBitIdentical()
    {
        beginTest("Uncalibrated: bit-identical to the engine with the pre-calibration inputs (unity gain, built-in levels)");
        testRunProfiles.wipe();
        // Each processor is prepared again after its settings, so it starts from them as the reference engine does.
        const auto withComp = [](UmbrielProcessor& proc)
        {
            setParameter(proc, params::compOn, 1.0f);
            setParameter(proc, params::compAmount, 10.0f);
            proc.prepareToPlay(fs, blockSize);
        };
        auto processor = makeProcessor();
        withComp(*processor);
        const auto p = processor->getEngineParametersForTesting();
        const engine::Engine::Parameters defaults;
        expect(p.calibrationGain == 1.0f, "unity calibration gain");
        expect(p.loudestNoteDb == defaults.loudestNoteDb && p.typicalDb == defaults.typicalDb
                   && p.loudestNoteLowDb == defaults.loudestNoteLowDb,
               "the blocks' built-in levels");

        // The reference: an engine run exactly as before N14b (calibration gain 1, nothing calibrated).
        auto before = p;
        before.calibrationGain = 1.0f;
        before.loudestNoteDb = defaults.loudestNoteDb;
        before.typicalDb = defaults.typicalDb;
        before.loudestNoteLowDb = defaults.loudestNoteLowDb;
        auto reference = std::make_unique<engine::Engine>();
        reference->prepare(fs, blockSize, before);

        auto input = bassNote(-10.0, 1.0);
        const auto quiet = bassNote(-30.0, 1.0);
        input.insert(input.end(), quiet.begin(), quiet.end());
        std::vector<float> expected(input);
        for (size_t pos = 0; pos < expected.size(); pos += blockSize)
            reference->process(expected.data() + pos, (int) std::min<size_t>(blockSize, expected.size() - pos), before);

        const auto plain = render(*processor, input).output;
        expect(std::memcmp(plain.data(), expected.data(), expected.size() * sizeof(float)) == 0,
               "uncalibrated processor == pre-calibration engine, bit for bit");

        // Recording (the push at the engine input) doesn't touch the audio either.
        auto again = makeProcessor();
        withComp(*again);
        again->startCalibrationRecording(10.0);
        const auto recording = renderWith(*again, input, [&](int) { again->drainCalibrationRecording(); }).output;
        expect(std::memcmp(recording.data(), expected.data(), expected.size() * sizeof(float)) == 0,
               "while recording: still bit-identical");

        // A profile that exists but was never calibrated plays as uncalibrated.
        auto third = makeProcessor();
        const auto blank = third->getProfileStore().create("Fretless", Pickups::passive);
        expect(third->selectProfile(blank.id).wasOk() && third->getActiveCalibration().profileId == blank.id,
               "precondition: an uncalibrated profile is selected");
        withComp(*third);
        const auto blankOut = render(*third, input).output;
        expect(std::memcmp(blankOut.data(), expected.data(), expected.size() * sizeof(float)) == 0,
               "an uncalibrated profile: still bit-identical");
        testRunProfiles.wipe();
    }

    void profileSwitchIsClickFree()
    {
        beginTest("Switching profiles mid-stream is click-free and allocation-free on the audio thread");
        testRunProfiles.wipe();
        auto processor = makeProcessor();
        const auto passiveId = calibrate(*processor, bassNote(passivePeakDb), Pickups::passive, "Squier P");
        const auto activeId = calibrate(*processor, bassNote(activePeakDb), Pickups::active, "Alembic");
        setParameter(*processor, params::compOn, 1.0f);

        // A steady 110 Hz tone at the passive bass's level; switch every 0.25 s between the two profiles (+12 dB).
        std::vector<float> tone((size_t) (2.0 * fs));
        for (size_t i = 0; i < tone.size(); ++i)
            tone[i] = (float) (dbToGain(passivePeakDb) * std::sin(2.0 * pi * 110.0 * (double) i / fs));
        const int switchEvery = (int) (0.25 * fs / blockSize);
        int switches = 0;
        processor->selectProfile(passiveId);
        render(*processor, silence(0.3));
        const auto r = renderWith(*processor, tone,
                                  [&](int k)
                                  {
                                      if (k > 0 && k % switchEvery == 0)
                                      {
                                          processor->selectProfile(++switches % 2 == 1 ? activeId : passiveId);
                                      }
                                  });
        expectGreaterThan(switches, 4, "precondition: switched several times");
        expectEquals(r.allocations, 0, "no allocation on the audio thread while switching");

        // Click-free: a click is a discontinuity, which shows in the second difference x[n] - 2x[n-1] + x[n-2] (on a
        // 110 Hz tone that is about 2e-4 of the amplitude; a jump puts the jump's whole size there). Reference: the
        // louder steady case (the passive bass's profile, +8 dB on this tone). The 20 ms gain ramp's corners and Comp's
        // attack add a few times the steady value (measured about 5x); a jump of the 12 dB gain change would add about
        // a thousand times it, hence the limit of 10x.
        processor->selectProfile(passiveId);
        render(*processor, silence(0.3));
        const auto steady = render(*processor, tone).output;
        const auto maxCurvature = [](const std::vector<float>& x, size_t from)
        {
            float m = 0.0f;
            for (size_t i = from + 2; i < x.size(); ++i)
                m = std::max(m, std::abs(x[i] - 2.0f * x[i - 1] + x[i - 2]));
            return m;
        };
        const float steadyCurve = maxCurvature(steady, (size_t) (0.2 * fs));
        const float switchingCurve = maxCurvature(r.output, (size_t) (0.2 * fs));
        expectGreaterThan(steadyCurve, 1.0e-6f, "precondition: the tone is audible");
        logMessage("  second difference: switching " + juce::String(switchingCurve, 7) + ", steady " + juce::String(steadyCurve, 7) + ", allocations " + juce::String(r.allocations));
        expectLessOrEqual(switchingCurve, steadyCurve * 10.0f,
                          "largest second difference while switching " + juce::String(switchingCurve, 7) + " vs steady "
                              + juce::String(steadyCurve, 7));
        setParameter(*processor, params::compOn, 0.0f);
        testRunProfiles.wipe();
    }

    void lowRecomputeFollowsSplit()
    {
        beginTest("LN-low is re-measured from the snippet when Split moves more than 1/3 octave (debounced), not on a small move");
        testRunProfiles.wipe();
        auto processor = makeProcessor();
        calibrate(*processor, bassNote(passivePeakDb), Pickups::passive, "Squier P");
        const auto before = processor->getActiveCalibration();
        expectWithinAbsoluteError(before.lowPassHz, 150.0, 0.5, "precondition: measured at the default Split");
        const int count0 = processor->getLowRecomputeCount();
        const int changes0 = processor->getCalibrationChangeCount();

        // A small move (about 0.14 octave): nothing.
        setParameter(*processor, params::splitFreq, 165.0f);
        processor->updateCalibration(true);
        expect(processor->waitForCalibrationIdle(), "idle");
        expectEquals(processor->getLowRecomputeCount(), count0, "a small Split move keeps LN-low");

        // A big move (an octave), not yet settled: the debounce holds it back.
        setParameter(*processor, params::splitFreq, 300.0f);
        processor->updateCalibration();
        expect(processor->waitForCalibrationIdle(), "idle");
        expectEquals(processor->getLowRecomputeCount(), count0, "debounced: no re-measure while Split is moving");
        juce::Thread::sleep(UmbrielProcessor::lowRecomputeDebounceMs + 100);
        processor->updateCalibration();
        expect(processor->waitForCalibrationIdle(), "the re-measure finishes");
        expectEquals(processor->getLowRecomputeCount(), count0 + 1, "settled: LN-low re-measured once");
        const auto after = processor->getActiveCalibration();
        expectWithinAbsoluteError(after.lowPassHz, 300.0, 0.5, "measured at the new Split");
        logMessage("  LN-low " + juce::String(before.loudestNoteLowDb, 2) + " dB at 150 Hz -> " + juce::String(after.loudestNoteLowDb, 2) + " dB at 300 Hz");
        expectGreaterThan(after.loudestNoteLowDb, before.loudestNoteLowDb + 0.3,
                          "more of the note passes a 300 Hz low-pass: LN-low " + juce::String(before.loudestNoteLowDb, 2)
                              + " -> " + juce::String(after.loudestNoteLowDb, 2));
        expectGreaterThan(processor->getCalibrationChangeCount(), changes0, "the change counter moved");
        render(*processor, silence(0.05));
        expectWithinAbsoluteError(processor->getEngine().getLowGlueLoudestNoteDb(), after.loudestNoteLowDb, 1.0e-3,
                                  "Low Glue runs at the re-measured LN-low");

        // The analyser agrees with the re-measure.
        std::vector<float> snippet;
        double rate = 0.0;
        umbriel::state::BassProfile profile;
        expect(processor->getProfileStore().load(after.profileId, profile)
                   && processor->getProfileStore().loadSnippet(profile, snippet, rate),
               "precondition: the snippet is stored");
        umbriel::analysis::CalibrationResult r;
        umbriel::analysis::CalibrationAnalyser::recomputeLow(r, snippet, 300.0, rate);
        expectWithinAbsoluteError(after.loudestNoteLowDb, r.loudestNoteLowDb + after.gainDb, 1.0e-6, "same as the analyser");

        // Settled again near 300 Hz: no further re-measure.
        setParameter(*processor, params::splitFreq, 320.0f);
        processor->updateCalibration(true);
        expect(processor->waitForCalibrationIdle(), "idle");
        expectEquals(processor->getLowRecomputeCount(), count0 + 1, "a small move from the new point keeps it");
        setParameter(*processor, params::splitFreq, 150.0f);
        testRunProfiles.wipe();
    }

    void recorderPush()
    {
        beginTest("Recorder: fed after Input trim and before the calibration gain, allocation-free, overflow counted");
        testRunProfiles.wipe();
        auto processor = makeProcessor();
        calibrate(*processor, bassNote(passivePeakDb), Pickups::passive, "Squier P");
        expect(processor->getActiveCalibration().gainDb > 6.0, "precondition: a large calibration gain is active");

        const auto note = bassNote(-20.0, 1.0);
        processor->startCalibrationRecording(1.0);
        const auto r = renderWith(*processor, note, [&](int) { processor->drainCalibrationRecording(); });
        expectEquals(r.allocations, 0, "no allocation while recording");
        const auto state = processor->drainCalibrationRecording();
        expect(state.complete && state.droppedSamples == 0, "complete, nothing dropped");
        const auto take = processor->getCalibrationTake();
        expectEquals((int) take.size(), (int) note.size(), "the whole second");
        float worst = 0.0f;
        for (size_t i = 0; i < std::min(take.size(), note.size()); ++i)
            worst = std::max(worst, std::abs(take[i] - note[i]));
        expectLessThan(worst, 1.0e-6f, "the take is the input, before the calibration gain");

        // Input trim comes first.
        setParameter(*processor, params::input, 6.0f);
        render(*processor, silence(0.1));
        processor->startCalibrationRecording(1.0);
        renderWith(*processor, note, [&](int) { processor->drainCalibrationRecording(); });
        processor->drainCalibrationRecording();
        expectWithinAbsoluteError(peakDbOf(processor->getCalibrationTake()), peakDbOf(note) + 6.0, 0.05,
                                  "the take includes Input trim");
        setParameter(*processor, params::input, 0.0f);

        // A consumer that never drains: the FIFO fills, the rest is dropped and counted, nothing allocates.
        processor->startCalibrationRecording(10.0);
        const auto r2 = render(*processor, bassNote(-20.0, 2.0)); // 2 s into a FIFO of about 0.68 s
        expectEquals(r2.allocations, 0, "no allocation on overflow");
        const auto overflow = processor->drainCalibrationRecording();
        logMessage("  overflow: " + juce::String((int) overflow.droppedSamples) + " samples dropped and counted");
        expectGreaterThan((int) overflow.droppedSamples, (int) (0.5 * fs), "overflow counted: " + juce::String((int) overflow.droppedSamples));
        processor->stopCalibrationRecording();
        testRunProfiles.wipe();
    }

    void profilesStayOutOfSessions()
    {
        beginTest("Profiles never appear in the session: getStateInformation carries nothing of them");
        testRunProfiles.wipe();
        auto processor = makeProcessor();
        const juce::String name = "Zebrawood Jazz 7731";
        const auto id = calibrate(*processor, bassNote(passivePeakDb), Pickups::passive, name);
        expect(processor->getActiveCalibration().calibrated, "precondition: calibrated");
        juce::MemoryBlock withProfile;
        processor->getStateInformation(withProfile);
        const auto text = juce::String::fromUTF8((const char*) withProfile.getData(), (int) withProfile.getSize());
        for (const auto& needle : { name, id, juce::String("profile"), juce::String("calibrat"), juce::String("Calibrat") })
            expect(!text.contains(needle), "the session doesn't mention \"" + needle + "\"");

        // The session is the same with or without a profile (the profile is per machine).
        processor->selectProfile({});
        juce::MemoryBlock without;
        processor->getStateInformation(without);
        expect(withProfile == without, "the state is identical with and without a profile");

        // Restoring a session doesn't change the machine's profile.
        processor->selectProfile(id);
        auto other = makeProcessor();
        expectEquals(other->getActiveCalibration().profileId, id, "a new instance reads the machine's selection");
        other->setStateInformation(without.getData(), (int) without.getSize());
        expectEquals(other->getActiveCalibration().profileId, id, "a restored session keeps the machine's profile");
        testRunProfiles.wipe();
    }

    void probeFollowsCalibratedLevel()
    {
        beginTest("Auto-align probes at the calibrated playing level: a normal profile keeps the fit, a gain-limited one "
                  "re-fits once");
        testRunProfiles.wipe();
        auto processor = makeProcessor();
        processor->setAutoAlignTimeoutForTesting(600.0); // Debug fits about 10x slower

        // A normally calibrated bass: its loudest note sits at -12 dBFS after the gain, the uncalibrated assumption.
        const auto normalId = calibrate(*processor, bassNote(passivePeakDb), Pickups::passive, "Squier P");
        expect(normalId.isNotEmpty(), "precondition: the normal bass calibrated");
        expectWithinAbsoluteError(processor->getActiveCalibration().loudestPeakDb, -12.0, 0.01,
                                  "precondition: the normal bass's loudest note at -12 dBFS");

        // A bass so quiet (-60 dBFS peak) that it needs +48 dB: the gain stops at its +36 dB limit and the loudest note
        // plays at -24 dBFS. The analyser refuses anything below -40 dBFS as too quiet, so the result is saved directly,
        // as the analyser would have built it.
        umbriel::analysis::CalibrationResult quiet;
        quiet.status = umbriel::analysis::CalibrationStatus::ok;
        quiet.peakDb = -60.0;
        quiet.gainDb = std::clamp(umbriel::analysis::CalibrationResult::referencePeakDb - quiet.peakDb,
                                  -umbriel::analysis::CalibrationAnalyser::maxGainDb,
                                  umbriel::analysis::CalibrationAnalyser::maxGainDb);
        quiet.loudestNoteDb = { -62.0, -62.0, -62.0 };
        quiet.loudestNoteLowDb = -64.0;
        quiet.lowPassHz = 150.0;
        quiet.typicalDb = { -68.0, -68.0, -68.0 };
        juce::String quietId;
        expect(processor->saveCalibratedProfile("Whisper", Pickups::passive, quiet, bassNote(quiet.peakDb), &quietId)
                   .wasOk(),
               "precondition: the gain-limited profile saved");
        const double limitedPeakDb = processor->getActiveCalibration().loudestPeakDb;
        expectWithinAbsoluteError(limitedPeakDb, -24.0, 0.01, "precondition: the gain hit its limit, loudest note at -24 dBFS");

        // A capture (with a shadow for the fit), fitted uncalibrated (the -12 dBFS assumption).
        expect(processor->selectProfile({}).wasOk(), "precondition: no profile while the capture loads");
        std::atomic<float> unused { 0.0f };
        expectEquals(processor->loadModel(UmbrielProcessor::Slot::model,
                                          NamModel::fromDsp(std::make_unique<PeakProbe>(fs, unused), "passthrough"),
                                          nullptr,
                                          NamModel::fromDsp(std::make_unique<PeakProbe>(fs, unused), "passthrough shadow")),
                     juce::String(), "precondition: the capture loads");
        expect(processor->waitForAutoAlign(), "the first fit finishes");
        const auto table = processor->getAlignTable();
        expect(table.valid && table.measured, "precondition: a measured fit is in place");
        const int fitted = processor->getAlignProbeCount();
        expectGreaterThan(fitted, 0, "precondition: the capture was probed");

        // (a) The normal profile: same playing level, no new probe.
        expect(processor->selectProfile(normalId).wasOk(), "select the normal bass");
        processor->updateAutoAlign(true);
        expect(processor->waitForAutoAlign());
        expectEquals(processor->getAlignProbeCount(), fitted,
                     "a normally calibrated profile (loudest note -12 dBFS) doesn't re-probe");

        // (b) The gain-limited profile: the playing level moved 12 dB, one new probe at it.
        expect(processor->selectProfile(quietId).wasOk(), "select the gain-limited bass");
        processor->updateAutoAlign(true);
        expect(processor->waitForAutoAlign());
        expectEquals(processor->getAlignProbeCount(), fitted + 1,
                     "a gain-limited profile (loudest note " + juce::String(limitedPeakDb, 1)
                         + " dBFS) re-probes once at its playing level");
        processor->updateAutoAlign(true);
        expect(processor->waitForAutoAlign());
        expectEquals(processor->getAlignProbeCount(), fitted + 1, "and only once");
        testRunProfiles.wipe();
    }

    void dialogComponent()
    {
        beginTest("Calibrate dialog: the header's picker and the Input button open it; its buttons follow the flow");
        testRunProfiles.wipe();
        auto processor = makeProcessor();
        umbriel::ui::UiModel model(*processor);
        juce::Component content;
        content.setBounds(0, 0, 1210, 648);
        umbriel::ui::HeaderBar header(model);
        content.addAndMakeVisible(header);
        header.setBounds(0, 0, 1210, umbriel::ui::HeaderBar::height);
        header.refresh(true);
        expect(header.getCalibrateHint().isVisible(), "uncalibrated: the Calibrate hint shows");
        expectEquals(header.getProfileButton().getButtonText(), juce::String("No bass profile"), "no profile yet");

        header.buildProfileMenu();
        header.handleProfileChoice(umbriel::ui::HeaderBar::calibrateNew);
        auto* dialog = header.getCalibrationDialog();
        expect(dialog != nullptr && dialog->getParentComponent() == &content, "\"Calibrate new bass...\" opens the dialog over the editor");
        if (dialog == nullptr)
            return;
        expect(dialog->getPrimaryButton().isVisible() && dialog->getPrimaryButton().getButtonText() == "Start", "idle: Start");
        dialog->getPrimaryButton().onClick();
        expect(dialog->getFlow().getState() == State::countIn, "Start begins the count-in");
        dialog->getCloseButton().onClick();
        expect(dialog->getFlow().getState() == State::idle, "Cancel stops");
        header.closeCalibrationDialog();
        expect(header.getCalibrationDialog() == nullptr, "closed");

        // The Input module's Calibrate button goes through the same door.
        umbriel::ui::MainPanel panel(model);
        bool requested = false;
        model.requestCalibration();
        requested = header.getCalibrationDialog() != nullptr;
        expect(requested, "UiModel::requestCalibration opens the dialog (the Calibrate button calls it)");
        header.closeCalibrationDialog();

        // After a calibration the header shows the profile and drops the hint; the picker lists and selects.
        const auto id = calibrate(*processor, bassNote(activePeakDb), Pickups::active, "Alembic");
        header.refresh(true);
        expect(!header.getCalibrateHint().isVisible(), "calibrated: no hint");
        expectEquals(header.getProfileButton().getButtonText(), juce::String("Alembic"), "the profile's name");
        header.buildProfileMenu();
        header.handleProfileChoice(umbriel::ui::HeaderBar::noProfile);
        expect(!model.isCalibrated() && header.getCalibrateHint().isVisible(), "No profile: uncalibrated, hint back");
        header.buildProfileMenu();
        header.handleProfileChoice(umbriel::ui::HeaderBar::firstProfile);
        expectEquals(model.getActiveProfileId(), id, "picking it from the list selects it");
        expect(model.renameProfile(id, "Alembic Series I").isEmpty(), "rename");
        expectEquals(model.getActiveProfileName(), juce::String("Alembic Series I"), "renamed in place");
        expect(model.deleteProfile(id).isEmpty(), "delete");
        expect(!model.isCalibrated() && model.listProfiles().empty(), "deleting the active profile: uncalibrated");
        testRunProfiles.wipe();
    }
};

static CalibrationWiringTests calibrationWiringTests;
