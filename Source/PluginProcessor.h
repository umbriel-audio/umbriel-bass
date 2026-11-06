// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <array>
#include <atomic>
#include <cstdint>
#include <future>
#include <limits>
#include <memory>
#include <mutex>
#include <optional>
#include <vector>

#include <juce_audio_processors/juce_audio_processors.h>

#include "NamModel.h"
#include "engine/AutoAlign.h"
#include "net/Tone3000Shared.h" // N22
#include "engine/Engine.h"
#include "engine/LevelLock.h"
#include "state/BassProfile.h"
#include "state/RigLibrary.h"
#include "state/SessionState.h"

class UmbrielProcessor : public juce::AudioProcessor, private juce::Timer
{
public:
    enum class Slot { model, ir };

    UmbrielProcessor();
    ~UmbrielProcessor() override;

    void prepareToPlay(double sampleRate, int samplesPerBlock) override;
    void releaseResources() override {}
    bool isBusesLayoutSupported(const BusesLayout& layouts) const override;
    void processBlock(juce::AudioBuffer<float>&, juce::MidiBuffer&) override;
    using AudioProcessor::processBlock;

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }

    const juce::String getName() const override { return "Umbriel Bass"; }
    bool acceptsMidi() const override { return false; }
    bool producesMidi() const override { return false; }
    bool isMidiEffect() const override { return false; }
    double getTailLengthSeconds() const override { return 0.0; }

    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram(int) override {}
    const juce::String getProgramName(int) override { return {}; }
    void changeProgramName(int, const juce::String&) override {}

    void getStateInformation(juce::MemoryBlock& destData) override;
    void setStateInformation(const void* data, int sizeInBytes) override;

    // Message-thread API. loadFile() returns an error message, or an empty string on success. A file that loads is
    // also copied into the model store (see the N16 block below), so the session can find it after it moves.
    juce::String loadFile(Slot slot, const juce::File& file,
                          const juce::String& source = umbriel::state::sources::local);
    // Prepares and installs an already-built model; loadFile() uses it, tests pass synthetic ones.
    juce::String loadModel(Slot slot, std::unique_ptr<NamModel> loaded);
    void clear(Slot slot);
    juce::String getDescription(Slot slot);
    bool isModelSlimmable();
    // The file a slot refers to and whether it's playing. A session whose model file is missing keeps the
    // reference (status missing) and saves it again unchanged; the chain plays without it.
    umbriel::state::SlotReference getSlotReference(Slot slot);

    // ---- N16: local model store, missing-model placeholders, embedding (message thread, never the audio thread) --
    //
    // On restore each slot resolves its saved reference: the file at the saved path if it hashes to the saved
    // SHA-256 (or the session predates hashes), otherwise the store's copy of that hash, otherwise the file at the
    // path is played as "changed", otherwise the slot is "missing". A missing or failed slot plays nothing (the
    // chain keeps running in DI) and its reference is saved again unchanged.
    //
    // How the editor should present a slot (N18):
    //   loaded  - the display name as usual; origin store may add a quiet "playing the saved copy" note.
    //   missing - a placeholder card in the slot with the display name greyed and two actions:
    //             "Locate..." opens a file chooser and calls relink(); "Reconnect" calls reconnect() (retry after a
    //             drive is plugged back in). If relink() reports matchedReference == false, say the chosen file is
    //             not the one the session was saved with (the tone may differ); it still plays.
    //   failed  - the same card with getSlotStatus().error and "Locate...".
    //   changed - the file plays, with a warning badge ("this file changed since the session was saved") and
    //             "Use this file" (relink() to originalPath) or "Locate...".
    struct SlotStatusInfo
    {
        umbriel::state::SlotStatus status = umbriel::state::SlotStatus::empty;
        umbriel::state::ModelOrigin origin = umbriel::state::ModelOrigin::none;
        juce::String displayName; // the original file name (also for store copies, which are named by hash)
        juce::String sha256, originalPath, source;
        juce::String error; // failed: why it didn't load
    };
    SlotStatusInfo getSlotStatus(Slot slot);
    struct RelinkResult
    {
        juce::String error; // empty when the file loaded
        bool matchedReference = false; // its SHA-256 equals the reference the slot had before
    };
    // Loads a player-chosen file into the slot (it becomes the slot's reference either way) and reports whether it
    // is the file the session referenced. On error the slot is left as it was.
    RelinkResult relink(Slot slot, const juce::File& file);
    // Resolves the slot's current reference again (path, then store); returns the resulting status.
    umbriel::state::SlotStatus reconnect(Slot slot);
    // Resolves a reference into a slot as a restore does; also for rigs, whose references carry only a hash.
    umbriel::state::SlotStatus loadReference(Slot slot, const umbriel::state::ModelReference& reference);
    // Embed the player's own model files in saved sessions (off by default; saved with the session, not a host
    // parameter). TONE3000 models are never embedded; files beyond state::maxEmbeddedBytes stay references.
    void setEmbedModelsInSession(bool shouldEmbed) { embedModels.store(shouldEmbed); }
    bool getEmbedModelsInSession() const { return embedModels.load(); }
    umbriel::state::ModelStore& getModelStore() { return modelStore; }
    // ---- end N16 ----

    // Applies the Quality parameter: for an A2 model, prepares an instance at the other size and crossfades to it.
    // Not real-time safe; runs on a timer (and reaps retired instances).
    void syncQualityToModel();
    // The Quality (0 Full, 1 Lite) the loaded model plays at, which can lag the parameter while a switch is
    // pending or has failed; -1 with no model. The error says why the last switch failed (empty if none).
    int getAppliedQuality();
    juce::String getQualityError();
    // For diagnostics and tests; read it on the message thread.
    const engine::Engine& getEngine() const { return engine; }
    // Peak-hold meters (take each with exchange()) and the NaN guard's trip count, for the editor; any thread.
    engine::Engine::Meters& getMeters() { return engine.getMeters(); }
    int getNanTripCount() const { return engine.getNanTripCount(); }
    // U4 readouts (N3 editor; any thread, real-time safe loads). The envelope filter's cutoff (Hz; 0 while off), Low
    // Glue's gain reduction in the last block (dB, same sign as the comp meter; 0 unless heard), the audio callback's
    // smoothed load (0..1 of the block's real time; 0 before any block), the reported latency in ms at the host rate.
    float getEnvCutoffReadoutHz() const noexcept;
    float getLowGlueReductionReadoutDb() const noexcept;
    float getCpuLoadReadout() const noexcept;
    float getLatencyReadoutMs() const noexcept;
    // Message thread (the timer calls it). Runs the tuner on what the audio thread pushed and keeps the result,
    // which getTunerReading() returns.
    umbriel::analysis::TunerReading analyseTuner();
    umbriel::analysis::TunerReading getTunerReading() const { return tunerReading; }
    // Resets the models the NaN guard quarantined and crossfades them back in; a model that fails to re-prepare
    // leaves its slot empty. Returns how many it handled. Not real-time safe; the timer calls it.
    int resetPoisonedModels();
    // Test seam: skips the Sub HPF and DC block (see Engine::Parameters::bypassInputFilters). Any thread.
    void setInputFiltersBypassedForTesting(bool bypass) { inputFiltersBypassed.store(bypass); }
    // N11 test seam: the capture runs on the whole signal, as before the split (Engine::Parameters::captureFullRange),
    // for tests that probe the capture alone (slot mechanics, normalisation, latency truth); the split-path versions
    // in Tests/SplitTests.cpp prove the same invariants on the shipped path. Any thread.
    void setCaptureFullRangeForTesting(bool fullRange) { captureFullRange.store(fullRange); }

    // ---- N11b: modes and Level lock (message thread unless noted) ----
    //
    // Mode starts at DI (15 §6). The first capture loaded into an instance that never had one (a fresh instance, or a
    // session saved with no capture) switches DI -> Split once; afterwards the mode is the user's (another load never
    // changes it, and a session restores it verbatim). With no capture any mode plays as DI.
    //
    // Level lock: when a capture is installed, a shadow instance of it (loaded again from its file, or the one a test
    // passes) renders a built-in synthetic bass phrase on a worker thread, and the resulting per-mode makeup gains are
    // handed to the engine (which ramps to them; the audio thread never waits). The timer recomputes them, debounced
    // (levelLockDebounceMs), when anything they depend on changes (Drive, Grunt, Attack, Split, levels, Normalize...).
    // A capture with neither a file nor a test shadow can't be rendered: its gains stay at unity. A new capture (or a
    // Quality switch) keeps the gains playing until its own arrive, so the level moves once, ramped. The cab, when in
    // the path, is rendered too (a shadow of it, as its impulse response, at its placement); a cab with neither a file
    // nor a test shadow is left out.
    static constexpr int levelLockDebounceMs = 150;
    static constexpr int levelLockRenderBlock = 256;
    // Test seam: installs `loaded` with `levelLockShadow` as the shadow instance Level lock renders (unprepared); for
    // Slot::ir, the cab's shadow.
    juce::String loadModel(Slot slot, std::unique_ptr<NamModel> loaded, std::unique_ptr<NamModel> levelLockShadow);
    // Recomputes the gains if their inputs changed: after the debounce, or at once with `immediate`. The timer calls it.
    void updateLevelLock(bool immediate = false);
    // Blocks until no Level lock render is pending or running (tests); true if idle within the timeout.
    bool waitForLevelLock(int timeoutMs = 20000);
    bool isLevelLockBusy();
    // The gains the engine plays with now (any thread).
    engine::LevelLockGains getLevelLockGains() const { return engine.getLevelLockGains(); }
    // Whether this instance has had a capture (so the next load keeps the mode).
    bool hasHadCapture() const { return captureEverLoaded.load(); }
    // ---- end N11b ----

    // ---- N14b: bass profiles and calibration (message thread unless noted) ----
    //
    // The selected bass profile (state::BassProfileStore: per machine, never in sessions or rigs) sets the calibration
    // gain, Comp's loudest note (LN) and typical level per Style, and Low Glue's LN-low. It is read at construction,
    // after select/rename/delete/save through this API, and when the store's selection or that profile's file
    // changes on disk (another instance; checked about once a second). Uncalibrated (no profile, or one never
    // calibrated): the blocks' own defaults, so the output is bit-identical to a build without calibration.
    // LN-low is re-measured from the profile's stored loudest-note snippet, off the message thread and debounced,
    // when Split sits more than 1/3 octave from where LN-low was measured (kept in memory; the file is not rewritten).
    struct ActiveCalibration
    {
        bool calibrated = false;
        juce::String profileId, profileName; // empty id: no profile selected
        double gainDb = 0.0;                 // the calibration gain
        // The loudest note's sample peak after the calibration gain (dBFS): -12 when calibrated (unless the gain hit its
        // +/-36 dB limit), and the -12 dBFS assumption when not. This is the calibrated playing level.
        double loudestPeakDb = umbriel::analysis::CalibrationResult::referencePeakDb;
        // Detector units after the calibration gain, per Comp Style (Smooth, Punch, Clean).
        std::array<double, 3> loudestNoteDb { -12.0, -12.0, -12.0 };
        std::array<double, 3> typicalDb { -18.0, -18.0, -18.0 };
        double loudestNoteLowDb = -12.0;
        double lowPassHz = umbriel::dsp::LinkwitzRileyCrossover::defaultSplitHz; // where LN-low was measured
    };
    // Message thread or a worker, never the audio thread: it takes calibrationMutex and copies strings.
    ActiveCalibration getActiveCalibration() const;
    // Bumped whenever the active calibration changes (profile switch, recalibration, LN-low re-measure). Any thread.
    int getCalibrationChangeCount() const { return calibrationChanges.load(); }
    umbriel::state::BassProfileStore& getProfileStore() { return profileStore; }
    juce::Array<umbriel::state::BassProfile> listProfiles();
    // An empty id selects no profile (uncalibrated).
    juce::Result selectProfile(const juce::String& id);
    juce::Result renameProfile(const juce::String& id, const juce::String& newName);
    juce::Result deleteProfile(const juce::String& id);
    // Reads the store's selection again and applies it.
    void reloadBassProfile();
    // Saves a usable calibration as a new profile with its loudest-note snippet (engine rate), selects and applies it.
    juce::Result saveCalibratedProfile(const juce::String& name, umbriel::state::Pickups pickups,
                                       const umbriel::analysis::CalibrationResult& result,
                                       const std::vector<float>& loudestNote, juce::String* newId = nullptr);

    // The wizard's recorder: the engine input after Input trim, before the calibration gain, at the engine rate.
    static constexpr double calibrationSampleRate = engine::Engine::engineRate;
    struct CalibrationRecording
    {
        double progress = 0.0; // 0..1 of the requested length
        bool complete = false;
        float peakDb = engine::Engine::meterFloorDb; // sample peak of what arrived since the last drain
        std::uint64_t droppedSamples = 0;            // FIFO overflow (the consumer fell behind)
    };
    void startCalibrationRecording(double seconds);
    CalibrationRecording drainCalibrationRecording();
    std::vector<float> getCalibrationTake();
    void stopCalibrationRecording();
    // What the analysis assumes: the engine rate, the current Split (LN-low) and the Comp's Low Guard.
    umbriel::analysis::CalibrationAnalyser::Options calibrationAnalysisOptions() const;

    // LN-low re-measure: the timer calls it (debounced by lowRecomputeDebounceMs; `immediate` skips the debounce).
    static constexpr int lowRecomputeDebounceMs = 250;
    void updateCalibration(bool immediate = false);
    // Blocks until no LN-low re-measure is running (applying its result); true if idle within the timeout.
    bool waitForCalibrationIdle(int timeoutMs = 10000);
    int getLowRecomputeCount() const { return lowRecomputes.load(); }
    // Test seam: the engine parameters the next block will use.
    engine::Engine::Parameters getEngineParametersForTesting() const { return currentParameters(); }
    // ---- end N14b ----
    // ---- N13: auto-align (message thread unless noted) ----
    //
    // When a capture is installed, a worker probes a shadow instance of it (loaded again from its file on the worker,
    // or the one a test passes) at the calibrated playing level and fits the phase correction for 10 Splits x both
    // slopes plus Blend (engine/AutoAlign.h). The capture plays from the moment it loads, with no correction (or, on a
    // Quality switch, the previous one); the fit crossfades in when it lands, and the chip says Measuring meanwhile.
    // The timer re-fits, debounced (autoAlignDebounceMs), when the cab in the amp path changes (load, clear, on/off,
    // placement), Drive, Grunt or Attack move more than autoAlignRefitDb from the fitted values, or the probe level
    // (calibration) changes. A failed fit plays the polarity + delay fallback (or nothing if the probe failed) and says
    // Check. The session stores the measured table in use with the capture's (and a high-band cab's) SHA-256 and the
    // settings it was fitted at; a restore plays it verbatim, without measuring, only when those loaded as saved and the
    // settings still hold (else it measures). A capture with neither a file nor a test shadow can't be measured: it
    // plays uncorrected, chip Check.
    enum class AlignChip
    {
        off,       // no capture
        measuring, // a fit is running for this capture
        locked,    // predicted deepest notch < 1.5 dB within Split +-1 octave
        ok,        // 1.5-3 dB
        check,     // > 3 dB, unreliable, or the fit failed (fallback)
        manual     // any Phase control is manual
    };
    struct AlignChipInfo
    {
        AlignChip chip = AlignChip::off;
        juce::String text;   // the chip's label
        juce::String detail; // its tooltip: why, and what to try
    };
    AlignChipInfo getAlignChip();
    enum class AlignControl
    {
        polarity,
        rotate,
        delay
    };
    // The auto values the Phase controls would seed from now (the fitted correction at this Split, slope and mode).
    struct AlignAutoValues
    {
        bool inverted = false;
        float rotateDeg = 0.0f, delayMs = 0.0f;
    };
    AlignAutoValues getAutoAlignValues();
    // A Phase control touched while Auto: its parameter takes the auto value (so nothing jumps) and it turns Manual.
    void touchAlignControl(AlignControl control);
    // Writes a seed the engine latched when Rotate or Delay turned Manual some other way (an Auto toggle, automation)
    // into its parameter. The timer calls it.
    void syncAlignSeeds();
    // Re-align: Polarity, Phase rotate and Fine delay back to Auto, and the capture measured again.
    void realign();
    // Re-fits if what the fit depends on changed: after the debounce, or at once with `immediate`. The timer calls it.
    void updateAutoAlign(bool immediate = false);
    // Blocks until no fit is pending or running (tests); true if idle within the timeout.
    bool waitForAutoAlign(int timeoutMs = 120000);
    bool isAutoAlignBusy();
    // Probes started since construction (any thread).
    int getAlignProbeCount() const;
    // The table the engine plays with, and the fitted correction for the current Split, slope and mode (before the
    // manual controls). getAppliedAlignment(): what the split path is set to, manual controls included (any thread).
    engine::autoalign::Table getAlignTable();
    engine::autoalign::Correction getAutoAlignment();
    engine::autoalign::Correction getAppliedAlignment() const { return engine.getAppliedAlignment(); }
    static constexpr int autoAlignDebounceMs = 300;
    static constexpr float autoAlignRefitDb = 3.0f;
    static constexpr double autoAlignTimeoutSeconds = 5.0;
    // Test seams: the probe + fit timeout (Debug builds fit about 10x slower), and a capture or cab installed with a
    // shadow for the fit (unprepared) as well as one for Level lock.
    void setAutoAlignTimeoutForTesting(double seconds);
    // The grid's own budget after the probe (0: the probe measures, then the grid falls back at once).
    void setAutoAlignFitTimeoutForTesting(double seconds);
    juce::String loadModel(Slot slot, std::unique_ptr<NamModel> loaded, std::unique_ptr<NamModel> levelLockShadow,
                           std::unique_ptr<NamModel> alignShadow);
    // ---- end N13 ----

    // ---- N33W: envelope filter, Translate, phone preview, listen modes, sonar tap ----
    //
    // Listen row (15 §4.3): momentary auditions, never saved, Off in a new instance and after a restore. Solo Clean and
    // Solo Amp play one band (with no capture, in DI mode or Safe DI, Solo Clean plays the DI and Solo Amp is silent);
    // X-ray plays the sum band-passed +-1 octave around Split. Each change crossfades over 20 ms. Message thread (any thread is safe).
    enum class ListenMode { off, soloClean, soloAmp, xray };
    void setListenMode(ListenMode mode);
    ListenMode getListenMode() const;
    // The sonar tap (message thread, single consumer): the pre-compression analysis tap, mono, at the engine rate.
    // Returns how many samples were copied (oldest first). The FIFO holds >= 250 ms; overflow drops and counts.
    int readSonar(float* dest, int maxSamples);
    static constexpr double sonarSampleRate = engine::Engine::engineRate;
    std::uint64_t getSonarDroppedCount() const { return engine.getSonarDroppedCount(); }
    // ---- F2: the EQ spectrum tap (message thread, single consumer): the Bass EQ's output, mono, at the engine rate ----
    int readEqSpectrum(float* dest, int maxSamples) { return engine.readEqSpectrum(dest, maxSamples); }
    static constexpr double eqSpectrumSampleRate = engine::Engine::engineRate;
    std::uint64_t getEqSpectrumDroppedCount() const { return engine.getEqSpectrumDroppedCount(); }
    // ---- end F2 ----
    // Phone preview (15 §4.9): a small-speaker simulation of the output, after everything. A plugin can't tell
    // monitoring from a render, so it is an explicit runtime toggle: never saved, Off in a new instance and after a
    // restore, and while on it affects whatever the host records. getPhoneAudibility(): 0..1, the "audible on phone"
    // estimate (published about ten times a second, whether or not the preview is on). Any thread.
    void setPhonePreview(bool on);
    bool getPhonePreview() const;
    float getPhoneAudibility() const;
    // The envelope filter's calibration from the active bass profile: its loudest-note snippet (after the calibration
    // gain) replayed through the filter's detector with each Detector low cut; uncalibrated: -12 dB everywhere. The
    // engine adds Comp's gain per block. Any thread.
    umbriel::dsp::envf::CalibrationTable getEnvelopeCalibration() const;
    // Sound (16 §5.1) is a macro applied by a player's pick, never by automation: a gesture on envSound (the editor's
    // Sound box) writes that Sound's voicing, slope, envelope, Cutoff, Sweep, Resonance, Mix and Saturation into their
    // parameters, each as its own gesture. Host automation and session restores change envSound without a gesture, so
    // they only change the label and every render is deterministic. applyEnvelopeSound() does the same directly
    // (envSound included). Message thread.
    void applyEnvelopeSound(int sound);
    // ---- end N33W ----

    // ---- N22: TONE3000 in the capture slot (message thread) ----
    // Every instance shares one TONE3000 session (net/Tone3000Shared.h): one sign-in, one token cache, one worker
    // pool, built on first use (only with a publishable key) and shut down with the last instance.
    umbriel::net::Tone3000Shared& getTone3000() { return *tone3000; }
    // What the slot card shows for a model from TONE3000. Attribution is shown as TONE3000 sent it, never altered.
    struct Tone3000Info
    {
        juce::int64 toneId = 0, modelId = 0; // 0: the slot's model isn't from TONE3000
        juce::String title, creator, gear, format, license, url, modelName;
        bool hasDetails = false; // title etc. known (after a download, or fetched later for a restored session)
    };
    // Installs a model downloaded from TONE3000 (the store file a DownloadResult names) into a slot. Its reference is
    // { path: the store file, sha256, fileHint: the model's name, source tone3000, toneId, modelId }, so it is never
    // embedded, and a session that can't find it can download it again. Returns the error, empty on success.
    juce::String loadTone3000(Slot slot, const juce::File& storeFile, const umbriel::net::Tone& tone,
                              const umbriel::net::Model& model);
    Tone3000Info getTone3000Info(Slot slot);
    // The details of a restored session's tone (its reference carries only the ids), fetched by the editor.
    void setTone3000Details(Slot slot, const umbriel::net::Tone& tone);
    // ---- end N22 ----
    // ---- N23: rigs (message thread) ----
    //
    // applyRig() plays a rig like a session restore, but gapless: every rig parameter (all but the per-player ones,
    // state::perPlayerParameters, which stay as they are) is written as a value change, so the engine's own smoothing
    // and crossfades carry each move (gains, EQ, Comp and its on/off, gate, mode, split, envelope filter, Translate);
    // a slot whose reference differs goes through the crossfaded load path (loadReference(): path, then the store by
    // sha256, so a TONE3000 model resolves from the store), a slot the rig leaves empty is cleared (crossfaded), and a
    // slot that already plays the rig's file is kept with its current auto-align fit. A capture the rig loads is
    // measured as a fresh load is. A missing capture becomes the usual missing placeholder and the chain keeps
    // playing. Applying sets the rig's Mode as is (a rig's capture never triggers DI -> Split). Rigs never carry or
    // change calibration or the bass profile. The result's error lists slots that didn't load (empty: all loaded).
    struct RigApplyResult
    {
        juce::String error;
        std::array<umbriel::state::SlotStatus, 2> slots {};
    };
    RigApplyResult applyRig(const umbriel::state::Rig& rig);
    // What plays now as a rig named `name`: the rig parameters' values (per-player ones at their defaults) and the
    // slots' references (a missing slot keeps its reference).
    umbriel::state::Rig captureRig(const juce::String& name) const;
    // The rig library (factory + user rigs) and the current rig: the id and name the header shows, and whether any
    // rig parameter or slot now differs from the rig as loaded (the "modified" marker). The current rig is saved with
    // the session as two optional root attributes (rigId, rigName), which older builds ignore.
    umbriel::state::RigLibrary& getRigLibrary() { return rigLibrary; }
    // Finds the rig, applies it and makes it current. Returns applyRig()'s error (or why it couldn't be found).
    juce::String loadRigById(const juce::String& id);
    void setCurrentRig(const juce::String& id, const umbriel::state::Rig& rig);
    void clearCurrentRig();
    juce::String getCurrentRigId() const;
    juce::String getCurrentRigName() const;
    bool isRigModified();
    // The two seam functions that map rig slots to and from session references.
    static umbriel::state::ModelReference toModelReference(const umbriel::state::RigSlot& slot);
    static umbriel::state::RigSlot toRigSlot(const umbriel::state::SlotReference& slot);
    // ---- end N23 ----
    // ---- U2 structure: the station page this instance's editors showed last (editor-only, message thread, never in
    // the session or a rig, so it can't change the sound; 0 = Input). It dies with the instance. ----
    int editorStation = 0;
    // ---- end U2 structure ----

    juce::AudioProcessorValueTreeState parameters;

private:
    static juce::AudioProcessorValueTreeState::ParameterLayout createParameterLayout();

    void timerCallback() override;
    void applyQuality(NamModel& target);
    void publish(Slot slot, std::unique_ptr<NamModel> newModel);
    void updateLatency();
    engine::Engine::Parameters currentParameters() const;
    const NamModel*& slotRef(Slot slot) { return slot == Slot::model ? model : ir; }

    // Held by prepareToPlay; the audio thread only try-locks it. Model swaps never touch it (they go through the
    // engine's lock-free mailboxes), so it can only be contended by a host that processes during prepareToPlay.
    juce::SpinLock prepareLock;
    // Serialises the non-real-time work: loading, prepare, quality swaps and reaping retired instances.
    std::mutex loadMutex;

    engine::Engine engine;
    // The newest instance posted to each slot (owned by the engine), for the message thread's reads of immutable
    // metadata (file, description). Null when the slot is empty.
    const NamModel* model = nullptr;
    const NamModel* ir = nullptr;
    int appliedQuality = -1;
    // The last failed Quality switch and the model file's modification time then (zero: missing), so it is
    // retried when either changes rather than on every timer tick.
    int failedQuality = -1;
    juce::Time failedFileTime;
    juce::String qualityError;

    double currentSampleRate = 48000.0;
    int currentBlockSize = 512;
    // U4 readouts: reset in prepareToPlay; a ScopedTimer (no allocation) times each processBlock.
    juce::AudioProcessLoadMeasurer loadMeasurer;
    std::atomic<double> readoutHostRate { 0.0 };
    std::vector<float> scratch;

    // Every registry parameter's value, in registry order (state/ParamIds.h).
    std::array<std::atomic<float>*, umbriel::params::registry.size()> paramValues {};
    float value(size_t index) const { return paramValues[index]->load(); }
    bool flag(size_t index) const { return value(index) > 0.5f; }

    umbriel::analysis::TunerReading tunerReading;
    std::atomic<bool> inputFiltersBypassed { false };

    // N11
    std::atomic<bool> captureFullRange { false };

    // Session references per slot (state/SessionState.h); only get/setStateInformation and getSlotReference use it.
    umbriel::state::SlotReferences slotReferences;

    // N16: the model store and the session's embedding flag; restore and loading helpers.
    umbriel::state::ModelStore modelStore;
    std::atomic<bool> embedModels { false };
    static int slotIndex(Slot slot) { return slot == Slot::model ? umbriel::state::ampSlot : umbriel::state::cabSlot; }
    // The reference a load records, handed to publish() so it is in place the moment the model is: a session saved
    // on another thread never sees the slot without it (and so never re-derives a TONE3000 model as "local").
    struct PendingReference
    {
        umbriel::state::SlotReference reference;
        juce::String installedSha256; // the hash of the file being installed
    };
    // Loads and installs a file; with `pending`, records it as the slot's reference. Returns the error.
    juce::String installFile(Slot slot, const juce::File& file, const PendingReference* pending = nullptr);
    juce::String installModel(Slot slot, std::unique_ptr<NamModel> loaded, const PendingReference* pending,
                              std::unique_ptr<NamModel> levelLockShadow = nullptr,
                              std::unique_ptr<NamModel> alignShadow = nullptr);
    void publish(Slot slot, std::unique_ptr<NamModel> newModel, const PendingReference* pending);

    // N11b: Level lock state. The shadow, inputs and generation are guarded by levelLockMutex (taken after loadMutex,
    // and alone by the worker's delivery); a delivery whose generation is stale is dropped.
    void startLevelLock(const NamModel& installed, std::unique_ptr<NamModel> shadow); // under loadMutex
    void resizeLevelLockShadow(); // under loadMutex: a Quality switch (the shadow follows; the gains are kept)
    void setLevelLockCab(const NamModel& installed, std::unique_ptr<NamModel> shadow); // under loadMutex
    void resetLevelLock();                                                             // under loadMutex
    engine::levellock::Inputs levelLockInputsNow() const; // under loadMutex and levelLockMutex
    void submitLevelLock(const engine::levellock::Inputs& inputs);                    // under both
    void switchToSplitOnFirstCapture();
    std::mutex levelLockMutex;
    std::shared_ptr<NamModel> levelLockShadow;
    std::shared_ptr<NamModel> levelLockCab; // a shadow of the cab: Level lock renders its impulse response
    float captureNormalisationGain = 1.0f;
    engine::levellock::Inputs levelLockSubmitted, levelLockPending;
    bool levelLockHasSubmitted = false, levelLockDirty = false;
    juce::uint32 levelLockDirtySince = 0;
    int levelLockGeneration = 0;
    std::atomic<bool> captureEverLoaded { false };

    // N14b: the profile store and the active calibration. calibrationMutex guards activeCalibration and the snippet;
    // the audio thread reads only the atomics (currentParameters()).
    void applyBassProfile(const umbriel::state::BassProfile& profile);
    void applyCalibrationLevels(const ActiveCalibration& calibration);
    juce::String profileFilesStamp() const;
    umbriel::state::BassProfileStore profileStore { umbriel::state::BassProfileStore::activeDirectory() };
    mutable std::mutex calibrationMutex;
    ActiveCalibration activeCalibration;
    std::vector<float> activeSnippet; // the loudest-note snippet at calibrationSampleRate; empty if none
    std::atomic<float> calibrationGainLinear { 1.0f }, calibratedLowDb { -12.0f };
    // The calibrated playing level (ActiveCalibration::loudestPeakDb) for the auto-align probe (alignmentProbeLevelDb()).
    std::atomic<double> calibratedPeakDb { umbriel::analysis::CalibrationResult::referencePeakDb };
    std::array<std::atomic<float>, 3> calibratedLoudestDb, calibratedTypicalDb;
    std::atomic<int> calibrationChanges { 0 }, lowRecomputes { 0 };
    juce::String lastProfileStamp;
    int profilePollTicks = 0, profileGeneration = 0, lowJobGeneration = 0;
    float lowLastSplitHz = 0.0f;
    juce::uint32 lowSplitChangedAt = 0;
    double lowJobHz = 0.0;
    std::future<double> lowJob; // LN-low (input units) at lowJobHz; owns copies of what it reads
    // N13: auto-align state, guarded by alignMutex (taken after loadMutex and levelLockMutex, and alone by the worker's
    // delivery). The probe level comes only through alignmentProbeLevelDb() (the calibration seam).
    double alignmentProbeLevelDb() const;
    struct AlignInputs
    {
        float driveDb = 0.0f, gruntDb = 0.0f, attackDb = 0.0f;
        int cabKey = 0; // the installed cab (0: none)
        bool cabInPath = false, cabWholeRig = false;
        double probeLevelDb = -12.0;
        bool cabProbed = false; // the probe included that cab (derived, not compared)
    };
    static bool alignNeedsRefit(const AlignInputs& now, const AlignInputs& fitted);
    static bool sameAlignInputs(const AlignInputs& a, const AlignInputs& b);
    AlignInputs alignInputsNow() const;                           // under loadMutex and alignMutex
    void submitAutoAlign(const AlignInputs& inputs);              // under loadMutex and alignMutex
    void startAutoAlign(const NamModel& installed, std::unique_ptr<NamModel> shadow); // under loadMutex
    void refitAutoAlignForQuality();                              // under loadMutex
    void setAutoAlignCab(const NamModel* installed, std::unique_ptr<NamModel> shadow); // under loadMutex
    void resetAutoAlign();                                        // under loadMutex
    void finishAutoAlignRestore(const juce::String& stored);
    juce::String storedAutoAlign(const std::array<umbriel::state::SlotReference, umbriel::state::numSlots>& slots);
    void setAlignTableLocked(const engine::autoalign::Table& table, const juce::String& reason); // under alignMutex
    void setParameterValue(const char* id, float physical);
    // Sets it only when the value it would hold (snapped to its step) differs from what it holds; true when it did.
    bool setParameterIfChanged(const char* id, float physical);
    void alignAutoChanged(const juce::String& id, float newValue);
    struct AlignAutoListener : juce::AudioProcessorValueTreeState::Listener
    {
        explicit AlignAutoListener(UmbrielProcessor& o) : owner(o) {}
        void parameterChanged(const juce::String& id, float newValue) override { owner.alignAutoChanged(id, newValue); }
        UmbrielProcessor& owner;
    };
    AlignAutoListener alignAutoListener { *this };
    bool alignStateRestoring = false; // setStateInformation() is replacing the parameters (message thread)
    mutable std::mutex alignMutex;
    engine::autoalign::Table alignTable;
    juce::String alignReason;
    engine::autoalign::Worker::Source alignCaptureSource;
    std::optional<engine::autoalign::Worker::Source> alignCabSource;
    bool alignHasCapture = false, alignCanMeasure = false, alignMeasuring = false, alignRestoring = false;
    float alignCaptureGain = 1.0f;
    int alignKeys = 0, alignCabKey = 0, alignGeneration = 0;
    AlignInputs alignSubmitted, alignPending, alignFitted; // alignFitted: what alignTable was fitted at
    bool alignHasSubmitted = false, alignDirty = false, alignHasFitted = false;
    juce::uint32 alignDirtySince = 0;
    double alignTimeoutSeconds = autoAlignTimeoutSeconds;
    double alignFitTimeoutSeconds = std::numeric_limits<double>::infinity();

    // N33W: the envelope filter's calibration table (written off the audio thread by applyBassProfile(), which the
    // constructor calls; read by currentParameters()) and the listener that turns a Sound pick into the macro.
    void setEnvelopeCalibration(const umbriel::dsp::envf::CalibrationTable& table);
    std::array<std::atomic<float>, 3 + 2 * umbriel::dsp::envf::CalibrationTable::numLowCuts> envCalibration {};
    struct EnvSoundGestureListener : juce::AudioProcessorParameter::Listener
    {
        explicit EnvSoundGestureListener(UmbrielProcessor& o) : owner(o) {}
        void parameterValueChanged(int, float) override {} // any thread (automation): the label only
        void parameterGestureChanged(int, bool gestureIsStarting) override;
        UmbrielProcessor& owner;
        bool applying = false;
    };
    EnvSoundGestureListener envSoundGestureListener { *this };

    // N22: the shared TONE3000 session, and each slot's TONE3000 details for display (never saved).
    juce::SharedResourcePointer<umbriel::net::Tone3000Shared> tone3000;
    std::mutex tone3000Mutex;
    std::array<Tone3000Info, 2> tone3000Details;
    // N22: this instance's slot hashes, for "Clear downloaded TONE3000 models" in any instance. The provider only
    // reads what is declared above (getSlotReference()), so it is safe for this registration's whole lifetime.
    juce::StringArray modelHashesInUse();
    umbriel::net::Tone3000Shared::InUseRegistration tone3000InUse { *tone3000, [this] { return modelHashesInUse(); } };
    // N22: loadFile() keeping the TONE3000 ids of a reference a relink matched (0 = none).
    juce::String loadFileWithIds(Slot slot, const juce::File& file, const juce::String& source, juce::int64 toneId,
                                 juce::int64 modelId);
    // N23: rigs.
    void writeCurrentRig(juce::ValueTree& sessionTree) const;
    void restoreCurrentRig(const void* data, int sizeInBytes);
    umbriel::state::RigLibrary rigLibrary;
    // The current rig: the message thread changes it; a host may save (writeCurrentRig()) or restore on its own thread.
    mutable std::mutex rigMutex;
    juce::String currentRigId, currentRigName;
    umbriel::state::Rig currentRigSnapshot; // the rig as loaded (compared for the modified marker)
    bool currentRigHasSnapshot = false;

    // Declared last: destroyed first, so a delivery never outlives what it writes to.
    std::unique_ptr<engine::levellock::Worker> levelLockWorker;
    std::unique_ptr<engine::autoalign::Worker> alignWorker; // N13

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(UmbrielProcessor)
};
