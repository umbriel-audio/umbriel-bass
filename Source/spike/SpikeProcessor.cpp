// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "SpikeProcessor.h"

#include <cmath>

#include "SpikeEditor.h"

namespace umbriel::spike
{
namespace
{
juce::AudioProcessorValueTreeState::ParameterLayout createLayout()
{
    using namespace juce;
    AudioProcessorValueTreeState::ParameterLayout layout;
    layout.add(std::make_unique<AudioParameterFloat>(ParameterID { "drive", 1 }, "Drive",
                                                     NormalisableRange<float>(0.0f, 10.0f, 0.01f), 3.0f));
    layout.add(std::make_unique<AudioParameterFloat>(ParameterID { "tone", 1 }, "Tone",
                                                     NormalisableRange<float>(0.0f, 10.0f, 0.01f), 5.0f));
    layout.add(std::make_unique<AudioParameterFloat>(ParameterID { "level", 1 }, "Level",
                                                     NormalisableRange<float>(-24.0f, 6.0f, 0.1f), 0.0f,
                                                     AudioParameterFloatAttributes().withLabel("dB")));
    layout.add(std::make_unique<AudioParameterBool>(ParameterID { "bright", 1 }, "Bright", false));
    layout.add(std::make_unique<AudioParameterChoice>(ParameterID { "voicing", 1 }, "Voicing",
                                                      StringArray { "Vintage", "Modern", "Growl" }, 0));
    return layout;
}
} // namespace

SpikeProcessor::SpikeProcessor()
    : AudioProcessor(BusesProperties()
                         .withInput("Input", juce::AudioChannelSet::mono(), true)
                         .withOutput("Output", juce::AudioChannelSet::stereo(), true)),
      state(*this, nullptr, "UmbrielUiSpike", createLayout())
{
    drive = state.getRawParameterValue("drive");
    level = state.getRawParameterValue("level");
}

void SpikeProcessor::prepareToPlay(double, int) {}

bool SpikeProcessor::isBusesLayoutSupported(const BusesLayout& layouts) const
{
    const auto in = layouts.getMainInputChannelSet();
    const auto out = layouts.getMainOutputChannelSet();
    return (in == juce::AudioChannelSet::mono() || in == juce::AudioChannelSet::stereo())
           && (out == juce::AudioChannelSet::mono() || out == juce::AudioChannelSet::stereo());
}

void SpikeProcessor::processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer&)
{
    juce::ScopedNoDenormals noDenormals;
    const int numSamples = buffer.getNumSamples();
    const int inputs = getTotalNumInputChannels();
    if (inputs == 0 || numSamples == 0)
    {
        buffer.clear();
        return;
    }

    // Stand-in DSP: soft drive and output level on the first input channel, copied to every output.
    const float driveGain = 1.0f + drive->load(std::memory_order_relaxed);
    const float outGain = juce::Decibels::decibelsToGain(level->load(std::memory_order_relaxed));
    auto* mono = buffer.getWritePointer(0);
    for (int i = 0; i < numSamples; ++i)
        mono[i] = std::tanh(mono[i] * driveGain) / driveGain * outGain;
    for (int ch = 1; ch < buffer.getNumChannels(); ++ch)
        buffer.copyFrom(ch, 0, buffer, 0, 0, numSamples);

    feed.push(mono, numSamples);
}

juce::AudioProcessorEditor* SpikeProcessor::createEditor()
{
    return new SpikeEditor(*this);
}

void SpikeProcessor::getStateInformation(juce::MemoryBlock& destData)
{
    auto tree = state.copyState();
    tree.setProperty("editor", getEditorKind() == EditorKind::web ? "web" : "native", nullptr);
    if (auto xml = tree.createXml())
        copyXmlToBinary(*xml, destData);
}

void SpikeProcessor::setStateInformation(const void* data, int size)
{
    if (auto xml = getXmlFromBinary(data, size))
    {
        auto tree = juce::ValueTree::fromXml(*xml);
        if (tree.hasType(state.state.getType()))
        {
            setEditorKind(tree.getProperty("editor").toString() == "native" ? EditorKind::native : EditorKind::web);
            state.replaceState(tree);
        }
    }
}
} // namespace umbriel::spike

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new umbriel::spike::SpikeProcessor();
}
