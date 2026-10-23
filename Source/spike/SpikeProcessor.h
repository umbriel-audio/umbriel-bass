// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

// UI spike (N17, never shipped): a minimal processor with the control set the spike measures (3 rotaries, a toggle, a
// choice) and the sonar feed. The DSP is a stand-in (drive + level); only the UI plumbing is under test.

#include <atomic>

#include <juce_audio_processors/juce_audio_processors.h>

#include "SonarFeed.h"

namespace umbriel::spike
{
enum class EditorKind
{
    web,
    native
};

class SpikeProcessor : public juce::AudioProcessor
{
public:
    SpikeProcessor();

    void prepareToPlay(double sampleRate, int samplesPerBlock) override;
    void releaseResources() override {}
    bool isBusesLayoutSupported(const BusesLayout&) const override;
    void processBlock(juce::AudioBuffer<float>&, juce::MidiBuffer&) override;

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }

    const juce::String getName() const override { return "Umbriel UI Spike"; }
    bool acceptsMidi() const override { return false; }
    bool producesMidi() const override { return false; }
    double getTailLengthSeconds() const override { return 0.0; }

    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram(int) override {}
    const juce::String getProgramName(int) override { return {}; }
    void changeProgramName(int, const juce::String&) override {}

    void getStateInformation(juce::MemoryBlock&) override;
    void setStateInformation(const void*, int) override;

    juce::AudioProcessorValueTreeState& getState() noexcept { return state; }
    SonarFeed& getFeed() noexcept { return feed; }

    // Which editor createEditor() builds; the editor's header switches it at runtime. Saved with the session.
    EditorKind getEditorKind() const noexcept { return editorKind.load(); }
    void setEditorKind(EditorKind kind) noexcept { editorKind.store(kind); }

private:
    juce::AudioProcessorValueTreeState state;
    std::atomic<float>* drive = nullptr;
    std::atomic<float>* level = nullptr;
    std::atomic<EditorKind> editorKind { EditorKind::web };
    SonarFeed feed;
};
} // namespace umbriel::spike
