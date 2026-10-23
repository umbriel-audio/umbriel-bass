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

    // Message-thread API. loadFile() returns an error message, or an empty string on success.
    juce::String loadFile(Slot slot, const juce::File& file);
    // Prepares and installs an already-built model; loadFile() uses it, tests pass synthetic ones.
    juce::String loadModel(Slot slot, std::unique_ptr<NamModel> loaded);
    void clear(Slot slot);
    juce::String getDescription(Slot slot);
    bool isModelSlimmable();
    // The file a slot refers to and whether it's playing. A session whose model file is missing keeps the
    // reference (status missing) and saves it again unchanged; the chain plays without it.
    umbriel::state::SlotReference getSlotReference(Slot slot);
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

    // Session references per slot (state/SessionState.h); only get/setStateInformation and getSlotReference use it.
    umbriel::state::SlotReferences slotReferences;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(UmbrielProcessor)
};
