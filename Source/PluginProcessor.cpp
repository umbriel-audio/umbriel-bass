// SPDX-FileCopyrightText: 2026 The Bass Model contributors
// SPDX-License-Identifier: AGPL-3.0-only

#include "PluginProcessor.h"
#include "PluginEditor.h"

namespace
{
// Same reference loudness the official NAM plugin normalises to.
constexpr float targetLoudnessDb = -18.0f;
constexpr int qualityFull = 0;

const juce::Identifier modelPathId { "modelPath" };
const juce::Identifier irPathId { "irPath" };
} // namespace

BassModelProcessor::BassModelProcessor()
    : AudioProcessor(BusesProperties()
                         .withInput("Input", juce::AudioChannelSet::mono(), true)
                         .withOutput("Output", juce::AudioChannelSet::stereo(), true)),
      parameters(*this, nullptr, "BassModel", createParameterLayout())
{
    inputGainParam = parameters.getRawParameterValue("input");
    outputGainParam = parameters.getRawParameterValue("output");
    normalizeParam = parameters.getRawParameterValue("normalize");
    qualityParam = parameters.getRawParameterValue("quality");
    irEnabledParam = parameters.getRawParameterValue("irEnabled");

    // Slimmable size changes aren't real-time safe, so they're applied from the message thread.
    startTimerHz(10);
}

BassModelProcessor::~BassModelProcessor()
{
    stopTimer();
}

juce::AudioProcessorValueTreeState::ParameterLayout BassModelProcessor::createParameterLayout()
{
    using namespace juce;
    AudioProcessorValueTreeState::ParameterLayout layout;

    const auto db = AudioParameterFloatAttributes().withLabel("dB");
    layout.add(std::make_unique<AudioParameterFloat>(ParameterID { "input", 1 }, "Input",
                                                     NormalisableRange<float>(-24.0f, 24.0f, 0.1f), 0.0f, db));
    layout.add(std::make_unique<AudioParameterFloat>(ParameterID { "output", 1 }, "Output",
                                                     NormalisableRange<float>(-40.0f, 12.0f, 0.1f), 0.0f, db));
    layout.add(std::make_unique<AudioParameterBool>(ParameterID { "normalize", 1 }, "Normalize", true));
    layout.add(std::make_unique<AudioParameterChoice>(ParameterID { "quality", 1 }, "Quality",
                                                      StringArray { "Full", "Lite" }, qualityFull));
    layout.add(std::make_unique<AudioParameterBool>(ParameterID { "irEnabled", 1 }, "Cab IR", true));
    return layout;
}

bool BassModelProcessor::isBusesLayoutSupported(const BusesLayout& layouts) const
{
    const auto in = layouts.getMainInputChannelSet();
    const auto out = layouts.getMainOutputChannelSet();
    const auto monoOrStereo = [](const juce::AudioChannelSet& set)
    { return set == juce::AudioChannelSet::mono() || set == juce::AudioChannelSet::stereo(); };
    return monoOrStereo(in) && monoOrStereo(out);
}

void BassModelProcessor::prepareToPlay(double sampleRate, int samplesPerBlock)
{
    std::lock_guard<std::mutex> guard(loadMutex);
    std::unique_ptr<NamModel> failedModel, failedIr; // destroyed after the lock is released

    {
        // Audio isn't running during prepareToPlay, but everything processBlock reads is updated under
        // the lock anyway in case a host misbehaves.
        const juce::SpinLock::ScopedLockType lock(modelLock);

        currentSampleRate = sampleRate;
        currentBlockSize = juce::jmax(1, samplesPerBlock);
        scratchA.assign((size_t) currentBlockSize, 0.0f);
        scratchB.assign((size_t) currentBlockSize, 0.0f);

        // A model that can't run at the new settings is dropped rather than letting the exception reach the host.
        try
        {
            if (model != nullptr)
                model->prepare(currentSampleRate, currentBlockSize);
        }
        catch (const std::exception&)
        {
            failedModel = std::move(model);
            normalizeGainDb = 0.0f;
        }
        try
        {
            if (ir != nullptr)
                ir->prepare(currentSampleRate, currentBlockSize);
        }
        catch (const std::exception&)
        {
            failedIr = std::move(ir);
        }

        // Start at the current settings rather than ramping up from silence.
        inputGain.reset(sampleRate, 0.02);
        outputGain.reset(sampleRate, 0.02);
        inputGain.setCurrentAndTargetValue(juce::Decibels::decibelsToGain(inputGainParam->load()));
        outputGain.setCurrentAndTargetValue(juce::Decibels::decibelsToGain(targetOutputGainDb()));
    }

    updateLatency();
}

void BassModelProcessor::processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer&)
{
    juce::ScopedNoDenormals noDenormals;

    const int numInputs = getTotalNumInputChannels();
    const int numSamples = buffer.getNumSamples();
    if (numInputs == 0)
    {
        buffer.clear();
        return;
    }

    inputGain.setTargetValue(juce::Decibels::decibelsToGain(inputGainParam->load()));
    outputGain.setTargetValue(juce::Decibels::decibelsToGain(targetOutputGainDb()));

    const juce::SpinLock::ScopedTryLockType lock(modelLock);
    if (!lock.isLocked())
    {
        // A model is being swapped in right now; drop this block rather than wait.
        buffer.clear();
        return;
    }

    const bool useIr = ir != nullptr && irEnabledParam->load() > 0.5f;

    // Hosts may occasionally exceed the block size given to prepareToPlay, so work in chunks.
    for (int start = 0; start < numSamples; start += currentBlockSize)
    {
        const int n = juce::jmin(currentBlockSize, numSamples - start);
        float* current = scratchA.data();
        float* spare = scratchB.data();

        // Bass is mono: sum to mono if the host gives us a stereo input.
        const float* left = buffer.getReadPointer(0, start);
        const float* right = numInputs > 1 ? buffer.getReadPointer(1, start) : nullptr;
        for (int i = 0; i < n; ++i)
        {
            const float x = right != nullptr ? 0.5f * (left[i] + right[i]) : left[i];
            current[i] = x * inputGain.getNextValue();
        }

        if (model != nullptr)
        {
            model->process(current, spare, n);
            std::swap(current, spare);
        }
        if (useIr)
        {
            ir->process(current, spare, n);
            std::swap(current, spare);
        }

        for (int i = 0; i < n; ++i)
            current[i] *= outputGain.getNextValue();

        for (int ch = 0; ch < buffer.getNumChannels(); ++ch)
            buffer.copyFrom(ch, start, current, n);
    }
}

juce::String BassModelProcessor::loadFile(Slot slot, const juce::File& file)
{
    std::unique_ptr<NamModel> loaded;
    try
    {
        loaded = NamModel::load(file);
    }
    catch (const std::exception& e)
    {
        return file.getFileName() + ": " + e.what();
    }
    return loadModel(slot, std::move(loaded));
}

juce::String BassModelProcessor::loadModel(Slot slot, std::unique_ptr<NamModel> loaded)
{
    if (loaded == nullptr)
        return "No model";

    std::lock_guard<std::mutex> guard(loadMutex);
    try
    {
        loaded->prepare(currentSampleRate, currentBlockSize);
        if (slot == Slot::model)
            applyQuality(*loaded);
    }
    catch (const std::exception& e)
    {
        return loaded->getFile().getFileName() + ": " + e.what();
    }

    const float newNormalizeGainDb =
        loaded->hasLoudness() ? targetLoudnessDb - (float) loaded->getLoudness() : 0.0f;
    publish(slot, std::move(loaded));

    // After the swap, so the outgoing model never plays with the incoming model's gain.
    if (slot == Slot::model)
        normalizeGainDb = newNormalizeGainDb;
    updateLatency();
    return {};
}

void BassModelProcessor::clear(Slot slot)
{
    std::lock_guard<std::mutex> guard(loadMutex);
    if (slot == Slot::model)
        normalizeGainDb = 0.0f;
    publish(slot, nullptr);
    updateLatency();
}

void BassModelProcessor::publish(Slot slot, std::unique_ptr<NamModel> newModel)
{
    {
        const juce::SpinLock::ScopedLockType lock(modelLock);
        std::swap(slotRef(slot), newModel);
    }
    // newModel now holds the previous one, which gets destroyed here, off the audio thread.
}

void BassModelProcessor::updateLatency()
{
    int latency = 0;
    if (model != nullptr)
        latency += model->getLatencySamples();
    if (ir != nullptr)
        latency += ir->getLatencySamples();
    setLatencySamples(latency);
}

void BassModelProcessor::applyQuality(NamModel& target)
{
    const int quality = (int) qualityParam->load();
    if (auto* slimmable = target.getSlimmable())
        slimmable->SetSlimmableSize(quality == qualityFull ? 1.0 : 0.0);
    appliedQuality = quality;
}

float BassModelProcessor::targetOutputGainDb() const
{
    return outputGainParam->load() + (normalizeParam->load() > 0.5f ? normalizeGainDb.load() : 0.0f);
}

void BassModelProcessor::timerCallback()
{
    syncQualityToModel();
}

void BassModelProcessor::syncQualityToModel()
{
    std::lock_guard<std::mutex> guard(loadMutex);
    if (model == nullptr || (int) qualityParam->load() == appliedQuality)
        return;

    try
    {
        applyQuality(*model);
    }
    catch (const std::exception&)
    {
        // Keep playing at the current size, and don't retry on every timer tick.
        appliedQuality = (int) qualityParam->load();
    }
}

juce::String BassModelProcessor::getDescription(Slot slot)
{
    std::lock_guard<std::mutex> guard(loadMutex);
    const auto& target = slotRef(slot);
    if (target == nullptr)
        return {};
    return target->getFile().getFileName() + "\n" + target->describe();
}

bool BassModelProcessor::isModelSlimmable()
{
    std::lock_guard<std::mutex> guard(loadMutex);
    return model != nullptr && model->getSlimmable() != nullptr;
}

void BassModelProcessor::getStateInformation(juce::MemoryBlock& destData)
{
    auto state = parameters.copyState();
    {
        std::lock_guard<std::mutex> guard(loadMutex);
        state.setProperty(modelPathId, model != nullptr ? model->getFile().getFullPathName() : juce::String(), nullptr);
        state.setProperty(irPathId, ir != nullptr ? ir->getFile().getFullPathName() : juce::String(), nullptr);
    }
    if (auto xml = state.createXml())
        copyXmlToBinary(*xml, destData);
}

void BassModelProcessor::setStateInformation(const void* data, int sizeInBytes)
{
    const auto xml = getXmlFromBinary(data, sizeInBytes);
    if (xml == nullptr || !xml->hasTagName(parameters.state.getType()))
        return;

    const auto state = juce::ValueTree::fromXml(*xml);
    parameters.replaceState(state);

    for (const auto& [slot, id] : { std::pair { Slot::model, modelPathId }, std::pair { Slot::ir, irPathId } })
    {
        const juce::File file(state.getProperty(id).toString());
        if (file.existsAsFile())
            loadFile(slot, file);
        else
            clear(slot);
    }
}

juce::AudioProcessorEditor* BassModelProcessor::createEditor()
{
    return new BassModelEditor(*this);
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new BassModelProcessor();
}
