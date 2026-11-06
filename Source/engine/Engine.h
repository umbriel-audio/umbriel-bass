// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <array>
#include <atomic>
#include <cmath>
#include <memory>
#include <vector>

#include "../RealtimeResampler.h"
#include "../analysis/Calibration.h"
#include "../analysis/Tuner.h"
#include "../dsp/BassEq.h"
#include "../dsp/Compressor.h"
#include "../dsp/EnvelopeFilter.h"
#include "../dsp/Filters.h"
#include "../dsp/Gate.h"
#include "../dsp/PhonePreview.h"
#include "../dsp/Safety.h"
#include "../dsp/Translate.h"
#include "Block.h"
#include "GainBlock.h"
#include "Listen.h"
#include "ModelSlot.h"
#include "SplitPath.h"

namespace engine
{
// The signal chain, run at a fixed internal rate behind one boundary resampler pair (host -> engine -> host),
// which is bypassed when the host already runs at the engine rate. The reported latency therefore depends only on
// (host rate, engine rate) and is known in prepare(); loading a model or IR doesn't change it, unless the model
// was trained at another rate and so resamples itself (NamModel's inner resampler). IRs run at the engine rate.
// Every chain block below is zero-latency, so no parameter changes the latency either.
//
// The signal path (15 §2, §3):
//   host in -> [boundary down/up] -> input trim -> calibration gain -> Sub HPF -> DC block
//           -> taps (tuner FIFO, gate detector; both pre-compression)
//           -> Comp (Pre) -> SPLIT PATH (SplitPath.h; every path always runs, the mode sets their weights):
//                 DI:    full range through the crossover's allpass (phase-matched to the band sum)
//                 CLEAN: LR low-pass (Split) or full range (+ Clean LPF in Blend) -> Low Glue -> Align -> Clean level
//                 AMP:   LR high-pass (Split) or full range (+ Amp HPF in Blend) -> Grunt/Attack -> Drive
//                        -> amp slot (capture) -> [cab: High band] -> Fizz LPF -> Align (N13) -> Drive compensation
//                        -> Amp level
//           -> sum -> [cab slot: DI path, or Whole rig] -> gate gain -> Bass EQ -> limiter (-1 dBFS) -> NaN guard
//           -> output gain -> mute -> [boundary back] -> out
// Modes (15 §3): Split (both bands), Blend (both full range, linear mix), Amp (amp path alone), DI (the DI path alone;
// the capture keeps running). A mode change crossfades for 40 ms; Level lock's makeup gains (LevelLockGains, computed
// off the audio thread and handed over lock-free) ride on the same weights. With no capture, or in Safe DI, any mode
// plays as DI at unity gain (the stored mode is kept). Loading or clearing a capture crossfades DI <-> the mode (20 ms;
// the slot crossfades the capture itself over 30 ms). With no capture the output is the DI path: flat magnitude, with
// the crossover allpass's phase (that phase match is what keeps every crossfade from cancelling at Split).
// Safe DI crossfades to the DI path (no capture) and bypasses Comp, keeping everything else.
// N33W (15 §2, §4.3, §4.9, §4.11):
//   - Envelope filter: full range, after Comp and before the split, so its moving phase is common to every band and the
//     stored alignment stays valid. Its detector listens to the pre-comp tap (Advanced: after Comp), and Sweep is
//     relative to the calibrated loudest note (Parameters::env.calibration, from the bass profile: one entry per Detector
//     low cut; with Comp on, Comp's static gain at LN is added where the filter hears the comp output, every block, so
//     it follows automation deterministically). On/off crossfades over 20 ms; while off it keeps running on a
//     copy, so engaging never grabs, and the signal is untouched once its fade is done (bit-identical to no filter).
//   - Translate: taps the clean band after Low Glue (and the clean band's matched delay, before Align) and adds its
//     harmonics after the Bass EQ, before the limiter (the "before Level lock" point: Level lock is the mode weights,
//     which it isn't part of). The harmonics are gated with the summed signal (the gate's gains, lined up with the
//     tap's latency), so they never ring on after the gate closes (15 §4.7). Amount 0 adds nothing (bit-identical). It
//     runs in every mode: the clean band always runs.
//   - Level lock renders and the auto-align probe exclude both. The envelope filter is common to every mode and
//     time-varying (like Comp, 16 §3.3); Translate is added after the sum, equally in every mode. So neither changes a
//     mode's level relative to another, and the fit's linear probe can't represent either.
//   - Listen (momentary, set from any thread, never saved): Solo Clean / Solo Amp mute the other band in the mix. The DI
//     output (heard only in DI: no capture, DI mode, Safe DI) counts as the clean sound, so there Solo Clean plays the
//     DI and Solo Amp is silent (ruled 2026-10-30); X-ray band-passes everything after Translate +-1 octave around
//     Split. Each change crossfades over 20 ms. Translate follows the clean band's solo gain.
//   - Phone preview (runtime toggle, never saved): the small-speaker simulation on the output after the output gain,
//     crossfaded over 20 ms. It always runs on a copy for the "audible on phone" estimate (published ~10 Hz).
//   - Sonar tap: the pre-comp signal pushed into a lock-free FIFO (readSonar(), one consumer).
// F2: a second analysis tap, the Bass EQ's output, for the EQ page's spectrum (readEqSpectrum(), one consumer). Fizz
// Auto follows the cab as heard: its amount is 1 - the cab model's weight in each sample (ModelSlot::getWetWeights()).
// True DI crossfades (20 ms) to the signal right after the DC block, bypassing Comp, split, capture, cab, gate and
// EQ; the limiter, NaN guard, output gain and mute stay. It wins over Safe DI. Its dry path is delayed by the
// delay of the slots' installed instances (what the reported latency counts: a bypassed cab or a quarantined model
// doesn't change it), crossfaded over the slots' 30 ms whenever a load or clear changes it, so it lines up with the
// reported latency and never jumps.
// The NaN guard mutes the block, resets every filter state and quarantines the slots' models: the audio thread
// stops running them (without freeing anything) and hands them to the message thread (ModelSlot::takePoisoned()),
// which resets and re-posts them; meanwhile the slot passes the signal through.
// Fully in True DI the guard can't see the processed path: a non-finite processed path is quarantined and reset there
// the same way, without muting the (dry) output. While the split isn't heard (Safe DI) a broken capture keeps
// running, but the split's filters after it are cleared, so no NaN is waiting when the split is heard again.
//
// Threading: prepare(), post() and reapRetired() run on the message thread (prepare() only while audio is
// stopped; the others from one thread at a time). process() is the audio thread and is real-time safe.
// The meters, the tuner's consumer side and the NaN counter can be read from any thread.
class Engine
{
public:
    static constexpr double engineRate = 48000.0;
    static constexpr double muteRampSeconds = 0.02;   // tuner mute / mute (15 §4.8: 20 ms unmute ramp)
    static constexpr double safeDiFadeSeconds = 0.02; // capture <-> DI crossfade
    static constexpr double gateFadeSeconds = 0.02;   // gate on/off
    static constexpr double trueDiFadeSeconds = 0.02; // True DI on/off (15 §4.10)
    static constexpr double limiterFadeSeconds = 0.02; // Limiter on/off (so a rig switch doesn't step)
    static constexpr int maxGateDelaySamples = 8192;  // detector -> applier delay (a model's inner resampler)
    static constexpr float meterFloorDb = -120.0f;
    // Meters::lowGlueReductionDb holds each block's peak for at least this long (at most twice it), so a reader
    // polling at least this often sees every peak, as the comp's exchange()-reset meter does.
    static constexpr double readoutHoldSeconds = 0.05;

    enum class SlotId { amp, cab };

    struct CompParameters
    {
        bool enabled = false; // 15 §6: Comp is off in a fresh instance
        float amountDb = 6.0f;
        int style = 0;    // 0 Smooth, 1 Punch, 2 Clean
        float mix = 1.0f; // 0..1
        bool lowGuard = true;
        float lowGuardHz = 80.0f;
        float ratio = 3.0f; // >= umbriel::params::compRatioInfinity: infinity
        float kneeDb = 12.0f, attackMs = 10.0f, releaseMs = 100.0f;
        bool autoRelease = true, sidechainListen = false, autoGain = true;
        float outputDb = 0.0f;
    };

    struct GateParameters
    {
        bool enabled = false;
        float thresholdDb = -60.0f, hysteresisDb = 6.0f, releaseMs = 250.0f, rangeDb = -80.0f;
    };

    struct Parameters
    {
        float inputGain = 1.0f;  // linear
        float outputGain = 1.0f; // linear
        bool normalize = true;   // apply the amp instance's loudness gain
        bool cabEnabled = true;
        float calibrationGain = 1.0f; // linear; the active bass profile's gain (N14b), 0 dB when uncalibrated
        // N14b: the active bass profile's levels in detector units after the calibration gain. The defaults are the
        // blocks' own uncalibrated levels (LN -12, typical LN - 6, LN-low -12), so an uncalibrated chain is unchanged.
        std::array<float, 3> loudestNoteDb { -12.0f, -12.0f, -12.0f }; // Comp LN per Style: Smooth, Punch, Clean
        std::array<float, 3> typicalDb { -18.0f, -18.0f, -18.0f };     // Comp auto-gain reference per Style
        float loudestNoteLowDb = -12.0f;                                 // Low Glue's LN-low
        float subHpfHz = 24.0f;
        CompParameters comp;
        umbriel::dsp::BassEq::Settings eq;
        GateParameters gate;
        bool limiterEnabled = true;
        bool mute = false;
        bool tunerMute = false;
        float tunerReferenceHz = 440.0f;
        bool safeDi = false;
        bool trueDi = false; // wins over Safe DI
        SplitParameters split;
        // N33W: the envelope filter (16 §5) and Translate (15 §4.9). Defaults: both silent (Off, Amount 0).
        struct EnvParameters
        {
            bool enabled = false;
            bool detectorAfterComp = false; // Advanced "Detector": your playing (pre-comp, default) or after Comp
            umbriel::dsp::envf::Settings settings;
            // From the bass profile, measured at the comp input (uncalibrated: LN -12 dBFS everywhere); the engine picks
            // the entry for the low cut and adds Comp's gain (envelopeCalibrationFor()).
            umbriel::dsp::envf::CalibrationTable calibration;
        };
        EnvParameters env;
        struct TranslateParameters
        {
            float amount = 0.0f; // 0..1
            float rangeLowHz = (float) umbriel::dsp::translate::Translate::defaultRangeLowHz;
            float rangeHighHz = (float) umbriel::dsp::translate::Translate::defaultRangeHighHz;
            float character = (float) umbriel::dsp::translate::Translate::defaultCharacter;
        };
        TranslateParameters translate;
        // Test seam only (no parameter): skips Sub HPF and DC block, so tests of the slot mechanics can probe with DC.
        bool bypassInputFilters = false;
        // Test seam only (no parameter): the capture runs on the whole signal, as before the split (no clean band),
        // so tests of the slot mechanics, normalisation and latency truth can probe the capture alone. The shipped
        // split path has its own versions of those tests (Tests/SplitTests.cpp), which are the shipped-path proof.
        bool captureFullRange = false;
    };

    // Readings for the editor, written by the audio thread once per engine-rate block.
    struct Meters
    {
        std::atomic<float> inputPeakDb { meterFloorDb };  // after trim, calibration, Sub HPF and DC block
        std::atomic<float> outputPeakDb { meterFloorDb }; // after the output gain, before the mutes
        std::atomic<float> compGainReductionDb { 0.0f };
        std::atomic<float> limiterReductionDb { 0.0f };
        std::atomic<float> lowGlueGainReductionDb { 0.0f }; // only while the split is heard
        std::atomic<bool> gateOpen { true };
        // N3 readouts: this block's values (plain stores, so any number of readers may load them; never exchanged).
        std::atomic<float> envCutoffHz { 0.0f };        // 0 while the envelope filter is off or only True DI is heard
        // Peak-held over the last readoutHoldSeconds..2x (not exchanged); 0 at once while Low Glue isn't applied.
        std::atomic<float> lowGlueReductionDb { 0.0f };
    };

    Engine() { setLevelLockGains({}); }
    ~Engine();
    Engine(const Engine&) = delete;
    Engine& operator=(const Engine&) = delete;

    // Returns false if the host rate can't be resampled to the engine rate; process() then outputs silence.
    bool prepare(double hostSampleRate, int maxHostBlockSize, const Parameters& initial);

    // What slot instances must be prepared for (engine rate, largest engine-rate block).
    const EngineSpec& getSpec() const { return spec; }
    bool isReady() const { return ready; }
    bool isResampling() const { return resampling; }
    const RealtimeResampler* getBoundaryResampler() const { return resampling ? &boundary : nullptr; }
    // The boundary pair's measured delay in host samples (0 when bypassed).
    double getBoundaryDelay() const { return resampling ? boundary.getMeasuredDelay() : 0.0; }
    // Whole-chain latency in host samples with these models in the slots: the boundary delay, plus the inner
    // resampler delay of any model not trained at the engine rate.
    int getLatencySamples(const NamModel* amp, const NamModel* cab) const;

    void post(SlotId slot, std::unique_ptr<SlotInstance> instance) { getSlot(slot).post(std::move(instance)); }
    // Deletes the instances the audio thread has retired; returns how many.
    int reapRetired();
    size_t getRetiredCount() const { return retireQueue.size(); }

    ModelSlot& getSlot(SlotId slot) { return slot == SlotId::amp ? amp : cab; }
    const ModelSlot& getSlot(SlotId slot) const { return slot == SlotId::amp ? amp : cab; }

    // Audio thread. Mono, in place, numHostSamples <= the prepared maxHostBlockSize.
    void process(float* io, int numHostSamples, const Parameters& parameters);

    // Peak-hold meters: the reader takes each value with exchange() (e.g. exchange(meterFloorDb)).
    Meters& getMeters() { return meters; }
    const Meters& getMeters() const { return meters; }
    // analyse() from one consumer thread; reference and mute flags from any thread.
    umbriel::analysis::Tuner& getTuner() { return tuner; }
    const umbriel::analysis::Tuner& getTuner() const { return tuner; }
    // NaN/Inf guard trips since construction, plus the hidden-path resets (True DI fully on) that quarantined a model
    // (any thread). The editor flags any increase.
    int getNanTripCount() const { return nanGuard.getTripCount() + hiddenQuarantines.load(std::memory_order_relaxed); }

    // Level lock's makeup gains (any thread; each value is its own atomic, so a reader mid-update sees a mix of old and
    // new values for one block at worst, which the weight ramps smooth). The audio thread reads them once per block.
    void setLevelLockGains(const LevelLockGains& gains) noexcept;
    LevelLockGains getLevelLockGains() const noexcept;

    // N14b: the calibration recorder, fed at the engine input after Input trim and before the calibration gain.
    // Prepared (allocating) in prepare(); its consumer side belongs to one message-thread caller (the processor).
    umbriel::analysis::CalibrationRecorder& getCalibrationRecorder() noexcept { return calibrationRecorder; }
    static constexpr double maxCalibrationTakeSeconds = 12.0;
    // N14b: the levels Comp and Low Glue run with (diagnostics and tests; written by the audio thread).
    double getCompLoudestNoteDb() const noexcept { return comp.getLoudestNoteDb(); }
    double getLowGlueLoudestNoteDb() const noexcept { return appliedLoudestNoteLowDb; }
    // N13: the fitted phase corrections (autoalign::Table). One writer at a time (any thread; the processor serialises
    // them); the audio thread takes the newest at its next block, picks the correction for the current Split, slope and
    // mode, lays the manual Phase controls over it (Parameters::split.align) and glides or crossfades to it. Lock-free
    // and allocation-free. prepare() starts from the newest table without a fade.
    void setAlignTable(const autoalign::Table& table) noexcept { alignTables.write(table); }
    // The correction the split path is set to (its target; any thread, each field relaxed) and whether it is crossfading
    // between two structures.
    autoalign::Correction getAppliedAlignment() const noexcept;
    bool isAlignmentFading() const noexcept { return appliedAlignFading.load(std::memory_order_relaxed); }
    // Auto -> Manual without a jump (15 §4.3): when Phase rotate or Fine delay turns Manual while playing (its Auto
    // toggle, host automation), the audio thread keeps playing the auto value it had (the seed) until the parameter
    // moves away from the value it held at the switch. The processor writes the seed into the parameter (message
    // thread, getAlignSeed() while pending), so from then on the parameter plays the same value. The seed is snapped to
    // the parameter's step, and a value that changed in the same block as the flag plays as set (no seed).
    // resyncAlignManual() (a session restore) takes the Manual flags as they are, without seeding; a seed latched before
    // it is never written.
    struct AlignSeed
    {
        bool pending = false; // latched: the parameter doesn't hold the seed yet
        float value = 0.0f;   // degrees (rotate) or ms (delay)
        int generation = 0;   // the resync generation it was latched in
    };
    AlignSeed getAlignSeed(bool rotate) const noexcept;
    // The Rotate (degrees) or Delay (ms) parameter as the audio thread last saw it (any thread). The processor's
    // message-thread Auto listener compares it with the parameter: a value that changed with the flag is explicit.
    float getAlignParameterSeen(bool rotate) const noexcept
    {
        return (rotate ? rotateParameterSeen : delayParameterSeen).load();
    }
    void resyncAlignManual() noexcept { alignManualGeneration.fetch_add(1); }
    int getAlignManualGeneration() const noexcept { return alignManualGeneration.load(); }

    // ---- N33W: listen modes, phone preview, sonar tap (any thread unless noted; none of it is a parameter) ----
    static constexpr double listenFadeSeconds = 0.02;
    static constexpr double phoneFadeSeconds = 0.02;
    static constexpr double phoneAudibilityPublishSeconds = 0.1; // ~10 Hz
    void setListen(Listen mode) noexcept { listenRequest.store((int) mode, std::memory_order_relaxed); }
    Listen getListen() const noexcept { return (Listen) listenRequest.load(std::memory_order_relaxed); }
    void setPhonePreview(bool on) noexcept { phoneRequest.store(on, std::memory_order_relaxed); }
    bool getPhonePreview() const noexcept { return phoneRequest.load(std::memory_order_relaxed); }
    // 0..1 (PhonePreview::toMeter of its estimate), published about ten times a second by the audio thread.
    float getPhoneAudibility() const noexcept { return phoneAudibility.load(std::memory_order_relaxed); }
    // The sonar tap: one consumer thread. Samples at engineRate, mono, in order; returns how many were copied.
    int readSonar(float* dest, int maxSamples) noexcept { return sonar.read(dest, maxSamples); }
    std::uint64_t getSonarDroppedCount() const noexcept { return sonar.getDroppedCount(); }
    // F2: the EQ spectrum tap, the Bass EQ's output (after the sum, cab and gate; before Translate, the limiter, the
    // output gain and the mutes): what the EQ page's curve shapes, so the spectrum drawn under it is the curve's result.
    // One consumer thread; samples at engineRate, mono, in order; overflow is dropped and counted.
    int readEqSpectrum(float* dest, int maxSamples) noexcept { return eqSpectrum.read(dest, maxSamples); }
    std::uint64_t getEqSpectrumDroppedCount() const noexcept { return eqSpectrum.getDroppedCount(); }
    // Envelope filter meters (any thread): the cutoff (Hz) and the detector level (follower units).
    double getEnvelopeCutoffHz() const noexcept { return envFilter.getCutoffHz(); }
    double getEnvelopeLevel() const noexcept { return envFilter.getEnvelope(); }
    // The envelope filter's effective calibration for these parameters (16 §4): the profile's entry for the Detector low
    // cut; with Comp on (and not Safe DI), Comp's static gain at LN (compGainAtLoudestNoteDb) added to audioDb (the
    // filter's audio is the comp output) and, with the After-comp detector, to the detector levels. Real-time safe.
    static umbriel::dsp::envf::Calibration envelopeCalibrationFor(const Parameters& p) noexcept;
    // Comp's static gain (dB) on a note at its loudest-note level: -Amount + makeup (auto gain at the typical level),
    // through Mix and Output, with the Comp's own clamps (13 §5.1 static curve; ballistics ignored).
    static double compGainAtLoudestNoteDb(const CompParameters& c, double loudestNoteDb, double typicalDb) noexcept;
    // The calibration the envelope filter runs with (audio-thread state: tests, while nothing is processing).
    const umbriel::dsp::envf::Calibration& getEnvelopeCalibrationInUse() const noexcept
    {
        return envFilter.getCalibration();
    }

private:
    // What the NaN guard resets on a trip (it calls reset() on what it is given).
    struct ChainReset
    {
        Engine& engine;
        void reset() noexcept;
    };

    void applyParameters(const Parameters& p);
    void processAtEngineRate(float* io, int numSamples);
    void processSplit(float* io, int numSamples);
    void resetProcessedPath() noexcept;
    void processTrueDiDelay(int numSamples) noexcept;

    RetireQueueType retireQueue; // declared first: the slots refer to it
    GainBlock inputGain, calibrationGain, outputGain, muteGain;
    umbriel::dsp::SubHpf subHpf;
    umbriel::dsp::DcBlocker dcBlocker;
    umbriel::analysis::Tuner tuner;
    umbriel::dsp::GateDetector gateDetector;
    umbriel::dsp::GateGainApplier gateApplier;
    umbriel::dsp::comp::Compressor comp;
    ModelSlot amp { retireQueue }, cab { retireQueue };
    umbriel::dsp::BassEq eq;
    umbriel::dsp::OutputLimiter limiter;
    umbriel::dsp::NanGuard nanGuard;
    ChainReset chainReset { *this };

    SplitPath split;
    umbriel::dsp::MatchedDelay trueDiDelay; // True DI's dry path follows the slots' installed delay (reported latency)
    umbriel::dsp::MatchedDelay::Fade trueDiFade; // its delay: settled, or fading from one installed delay to the next
    umbriel::dsp::MatchedDelay cleanBypassDelay; // the clean band's cab bypass follows the cab's own delay
    std::atomic<int> hiddenQuarantines { 0 };   // hidden-path resets (True DI fully on) that quarantined a model

    // splitAmount: DI path (0) <-> split (1); wholeRigAmount: cab on the amp band (0) or after the sum (1).
    juce::SmoothedValue<float> splitAmount { 0.0f }, wholeRigAmount { 0.0f }, trueDiAmount { 0.0f }, gateAmount { 0.0f };
    // limiterAmount: the limiter's output (1) or its input (0); limiterDry holds the input while it fades.
    juce::SmoothedValue<float> limiterAmount { 1.0f };
    std::vector<float> limiterDry;
    bool limiterEnabled = true, bypassInputFilters = false, compActive = false, safeDi = false,
         captureFullRange = false;
    std::vector<float> dry, trueDry, cleanBypass, gateGains;
    // Modes (N11b): the split settings of this block and what decided the last mix (a change of capture presence or
    // Safe DI ramps over safeDiFadeSeconds, any other change over SplitPath::modeFadeSeconds).
    SplitParameters splitSettings;
    bool lastCapturePresent = false, lastSafeDi = false;
    std::array<std::atomic<float>, 2 * LevelLockGains::points + 2> levelLockGains;
    // N13: auto-align. The audio thread's copy of the newest table (alignTable) and what it applied, for readers.
    autoalign::TripleBuffer<autoalign::Table> alignTables;
    autoalign::Table alignTable;
    autoalign::Correction alignmentFor(const SplitParameters& p, bool latchSeeds) noexcept;
    struct SeedLatch
    {
        bool wasAuto = true, latched = false;
        float last = 0.0f;                                  // the parameter's value in the previous block
        float atSwitch = 0.0f, rawSeed = 0.0f, seed = 0.0f; // seed: rawSeed snapped to the parameter's step
    };
    // The parameter's range: 0..maxValue in steps of step, snapped the way JUCE's NormalisableRange snaps it.
    struct SeedRange
    {
        float step = 0.0f, maxValue = 0.0f;
        float snap(float v) const noexcept
        {
            v = step * std::floor(v / step + 0.5f);
            return v <= 0.0f ? 0.0f : (v >= maxValue ? maxValue : v);
        }
    };
    // value: the parameter's (on its step); replaced by the seed while latched. A value that changed in the block Auto
    // turned off (automation writing both) is explicit: it plays and nothing is seeded.
    template <typename SeedNow>
    static void latch(SeedLatch& l, bool isAuto, float& value, SeedRange range, SeedNow&& seedNow) noexcept
    {
        const float halfStep = 0.5f * range.step;
        const bool changed = std::abs(value - l.last) > halfStep;
        l.last = value;
        if (isAuto)
        {
            l.wasAuto = true;
            l.latched = false;
            return;
        }
        if (l.wasAuto)
        {
            l.wasAuto = false;
            l.latched = !changed;
            l.atSwitch = value;
            l.rawSeed = seedNow();
            l.seed = range.snap(l.rawSeed);
        }
        // The parameter moved, or it already holds the seed (JUCE's snap of it: within half a step, plus a margin for
        // its rounding at a half step). It plays from now on.
        if (l.latched && (std::abs(value - l.atSwitch) > halfStep || std::abs(value - l.rawSeed) <= 1.1f * halfStep))
            l.latched = false;
        if (l.latched)
            value = l.seed;
    }
    SeedLatch rotateLatch, delayLatch;
    std::atomic<float> rotateParameterSeen { 0.0f }, delayParameterSeen { 0.0f }; // the parameters in the last block
    int seenManualGeneration = 0;
    std::atomic<int> alignManualGeneration { 0 }, seedGeneration { 0 };
    std::atomic<bool> rotateSeedPending { false }, delaySeedPending { false };
    std::atomic<float> rotateSeedValue { 0.0f }, delaySeedValue { 0.0f };
    void publishAppliedAlignment(const autoalign::Correction& c) noexcept;
    std::atomic<bool> appliedAlignInvert { false }, appliedAlignOnAmp { false }, appliedAlignApInvert { false },
        appliedAlignFading { false };
    std::atomic<int> appliedAlignType { 0 };
    std::atomic<double> appliedAlignDelayMs { 0.0 }, appliedAlignHz { 0.0 }, appliedAlignQ { 0.0 };
    ModeMix mixFor(bool capturePresent) const noexcept;
    Meters meters;
    // Low Glue readout peak hold (audio thread only): the max of the current and the previous hold window.
    struct ReadoutHold
    {
        float previousMax = 0.0f, currentMax = 0.0f;
        int samplesInCurrent = 0;
    };
    ReadoutHold lowGlueHold;
    int readoutHoldSamples = 2400;

    // N14b: the calibrated levels last handed to Comp and Low Glue (set only on a change, so an uncalibrated chain
    // never calls the setters) and the recorder.
    float appliedLoudestNoteDb = -12.0f, appliedTypicalDb = -18.0f, appliedLoudestNoteLowDb = -12.0f;
    umbriel::analysis::CalibrationRecorder calibrationRecorder;

    // N33W: envelope filter, Translate, listen modes, phone preview, sonar tap.
    void processEnvelopeFilter(float* io, int numSamples) noexcept;
    void processTranslateAndListen(float* io, int numSamples, int gateCount) noexcept;
    void processPhonePreview(float* io, int numSamples) noexcept;
    void updateListenTargets() noexcept;
    umbriel::dsp::envf::EnvelopeFilter envFilter;
    umbriel::dsp::translate::Translate translate;
    umbriel::dsp::GateGainApplier translateGate; // the gate's gains on Translate's harmonics (tap latency: the amp slot's)
    umbriel::dsp::translate::PhonePreview phonePreview;
    XrayFilter xray;
    SonarFifo sonar;
    SonarFifo eqSpectrum;           // F2: the EQ output tap (same FIFO type: >= 250 ms at the engine rate)
    std::vector<float> cabWeights;  // F2: the cab's heard weight in this block (Fizz Auto)
    Parameters::EnvParameters envSettings;
    Parameters::TranslateParameters translateSettings;
    std::vector<float> envDetector, envScratch, translateTap, translateOut, phoneScratch;
    // Listen gains (1 = heard): the clean band (and the DI output), Translate, the amp band, and X-ray's amount.
    umbriel::dsp::LinearRamp listenClean, listenTranslate, listenAmp, listenXray, phoneAmount;
    std::atomic<int> listenRequest { (int) Listen::off };
    std::atomic<bool> phoneRequest { false };
    std::atomic<float> phoneAudibility { 0.0f };
    int phonePublishCountdown = 0;
    bool listenIsOff() const noexcept;

    RealtimeResampler boundary;
    EngineSpec spec;
    double hostRate = engineRate;
    bool resampling = false;
    bool ready = false;
};
} // namespace engine
