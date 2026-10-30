// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <array>
#include <atomic>
#include <memory>
#include <mutex>
#include <vector>

#include <juce_audio_processors/juce_audio_processors.h>

#include "NamModel.h"
#include "engine/Engine.h"
#include "engine/LevelLock.h"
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
                              std::unique_ptr<NamModel> levelLockShadow = nullptr);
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
    // Declared last: destroyed first, so a delivery never outlives what it writes to.
    std::unique_ptr<engine::levellock::Worker> levelLockWorker;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(UmbrielProcessor)
};
