// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <atomic>
#include <memory>
#include <mutex>
#include <vector>

#include <juce_audio_processors/juce_audio_processors.h>

#include "NamModel.h"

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
    // Applies the Quality parameter to the loaded model. Not real-time safe; runs on a timer.
    void syncQualityToModel();

    juce::AudioProcessorValueTreeState parameters;

private:
    static juce::AudioProcessorValueTreeState::ParameterLayout createParameterLayout();

    void timerCallback() override;
    void applyQuality(NamModel& target);
    void publish(Slot slot, std::unique_ptr<NamModel> newModel);
    void updateLatency();
    float targetOutputGainDb() const;
    std::unique_ptr<NamModel>& slotRef(Slot slot) { return slot == Slot::model ? model : ir; }

    // The audio thread only ever try-locks this, and only pointer swaps happen under it.
    juce::SpinLock modelLock;
    // Serialises the non-real-time work: loading, prepare and slimmable size changes.
    std::mutex loadMutex;

    std::unique_ptr<NamModel> model;
    std::unique_ptr<NamModel> ir;
    int appliedQuality = -1;
    std::atomic<float> normalizeGainDb { 0.0f };

    double currentSampleRate = 48000.0;
    int currentBlockSize = 512;
    std::vector<float> scratchA, scratchB;
    juce::SmoothedValue<float> inputGain, outputGain;

    std::atomic<float>* inputGainParam = nullptr;
    std::atomic<float>* outputGainParam = nullptr;
    std::atomic<float>* normalizeParam = nullptr;
    std::atomic<float>* qualityParam = nullptr;
    std::atomic<float>* irEnabledParam = nullptr;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(UmbrielProcessor)
};
