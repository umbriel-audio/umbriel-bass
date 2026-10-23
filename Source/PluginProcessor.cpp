// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "PluginProcessor.h"
#include "PluginEditor.h"

namespace
{
// Same reference loudness the official NAM plugin normalises to.
constexpr float targetLoudnessDb = -18.0f;
constexpr int qualityFull = 0;
} // namespace

UmbrielProcessor::UmbrielProcessor()
    : AudioProcessor(BusesProperties()
                         .withInput("Input", juce::AudioChannelSet::mono(), true)
                         .withOutput("Output", juce::AudioChannelSet::stereo(), true)),
      parameters(*this, nullptr, "UmbrielBass", createParameterLayout())
{
    inputGainParam = parameters.getRawParameterValue("input");
    outputGainParam = parameters.getRawParameterValue("output");
    normalizeParam = parameters.getRawParameterValue("normalize");
    qualityParam = parameters.getRawParameterValue("quality");
    irEnabledParam = parameters.getRawParameterValue("irEnabled");

    // Ready for loads before the host calls prepareToPlay; models are prepared at the engine rate.
    scratch.assign((size_t) currentBlockSize, 0.0f);
    engine.prepare(currentSampleRate, currentBlockSize, currentParameters());

    // Slimmable size changes aren't real-time safe, so they're applied from the message thread, which also
    // deletes the instances the audio thread has retired.
    startTimerHz(10);
}

UmbrielProcessor::~UmbrielProcessor()
{
    stopTimer();
}

juce::AudioProcessorValueTreeState::ParameterLayout UmbrielProcessor::createParameterLayout()
{
    using namespace juce;
    using umbriel::params::Kind;
    AudioProcessorValueTreeState::ParameterLayout layout;

    // Built from the registry (state/ParamIds.h), in registry order, which hosts see as parameter order.
    for (const auto& spec : umbriel::params::registry)
    {
        const ParameterID id { spec.id, spec.versionHint };
        switch (spec.kind)
        {
            case Kind::floating:
                layout.add(std::make_unique<AudioParameterFloat>(
                    id, spec.name, NormalisableRange<float>(spec.minValue, spec.maxValue, spec.step), spec.defaultValue,
                    AudioParameterFloatAttributes().withLabel(spec.unit)));
                break;
            case Kind::boolean:
                layout.add(std::make_unique<AudioParameterBool>(id, spec.name, spec.defaultValue > 0.5f));
                break;
            case Kind::choice:
                layout.add(std::make_unique<AudioParameterChoice>(id, spec.name, umbriel::params::choiceNames(spec),
                                                                  juce::roundToInt(spec.defaultValue)));
                break;
        }
    }
    return layout;
}

bool UmbrielProcessor::isBusesLayoutSupported(const BusesLayout& layouts) const
{
    const auto in = layouts.getMainInputChannelSet();
    const auto out = layouts.getMainOutputChannelSet();
    const auto monoOrStereo = [](const juce::AudioChannelSet& set)
    { return set == juce::AudioChannelSet::mono() || set == juce::AudioChannelSet::stereo(); };
    return monoOrStereo(in) && monoOrStereo(out);
}

void UmbrielProcessor::prepareToPlay(double sampleRate, int samplesPerBlock)
{
    std::lock_guard<std::mutex> guard(loadMutex);
    {
        // Audio isn't running during prepareToPlay; the lock only keeps a misbehaving host's processBlock out.
        const juce::SpinLock::ScopedLockType lock(prepareLock);

        currentSampleRate = sampleRate;
        currentBlockSize = juce::jmax(1, samplesPerBlock);
        scratch.assign((size_t) currentBlockSize, 0.0f);

        // Settles pending swaps and re-prepares the slots' models; one that can't run at the new settings is
        // dropped rather than letting the exception reach the host. Gains start at the current settings.
        engine.prepare(currentSampleRate, currentBlockSize, currentParameters());
        model = engine.getSlot(engine::Engine::SlotId::amp).getActiveModel();
        ir = engine.getSlot(engine::Engine::SlotId::cab).getActiveModel();
    }

    updateLatency();
}

engine::Engine::Parameters UmbrielProcessor::currentParameters() const
{
    engine::Engine::Parameters p;
    p.inputGain = juce::Decibels::decibelsToGain(inputGainParam->load());
    p.outputGain = juce::Decibels::decibelsToGain(outputGainParam->load());
    p.normalize = normalizeParam->load() > 0.5f;
    p.cabEnabled = irEnabledParam->load() > 0.5f;
    return p;
}

void UmbrielProcessor::processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer&)
{
    juce::ScopedNoDenormals noDenormals;

    const int numInputs = getTotalNumInputChannels();
    const int numSamples = buffer.getNumSamples();
    const juce::SpinLock::ScopedTryLockType lock(prepareLock);
    if (numInputs == 0 || !lock.isLocked())
    {
        buffer.clear();
        return;
    }

    const auto parameters = currentParameters();

    // Hosts may occasionally exceed the block size given to prepareToPlay, so work in chunks.
    for (int start = 0; start < numSamples; start += currentBlockSize)
    {
        const int n = juce::jmin(currentBlockSize, numSamples - start);
        float* mono = scratch.data();

        // Bass is mono: sum to mono if the host gives us a stereo input.
        const float* left = buffer.getReadPointer(0, start);
        const float* right = numInputs > 1 ? buffer.getReadPointer(1, start) : nullptr;
        for (int i = 0; i < n; ++i)
            mono[i] = right != nullptr ? 0.5f * (left[i] + right[i]) : left[i];

        engine.process(mono, n, parameters);

        for (int ch = 0; ch < buffer.getNumChannels(); ++ch)
            buffer.copyFrom(ch, start, mono, n);
    }
}

juce::String UmbrielProcessor::loadFile(Slot slot, const juce::File& file)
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

juce::String UmbrielProcessor::loadModel(Slot slot, std::unique_ptr<NamModel> loaded)
{
    if (loaded == nullptr)
        return "No model";

    std::lock_guard<std::mutex> guard(loadMutex);
    engine.reapRetired();
    try
    {
        const auto& spec = engine.getSpec();
        loaded->prepare(spec.sampleRate, spec.maxBlockSize);
        if (slot == Slot::model)
            applyQuality(*loaded);
    }
    catch (const std::exception& e)
    {
        return loaded->getFile().getFileName() + ": " + e.what();
    }

    publish(slot, std::move(loaded));
    return {};
}

void UmbrielProcessor::clear(Slot slot)
{
    std::lock_guard<std::mutex> guard(loadMutex);
    engine.reapRetired();
    publish(slot, nullptr);
}

void UmbrielProcessor::publish(Slot slot, std::unique_ptr<NamModel> newModel)
{
    // The audio thread crossfades to it at its next block; the outgoing instance comes back through the retire queue.
    auto instance = std::make_unique<engine::SlotInstance>();
    if (slot == Slot::model && newModel != nullptr && newModel->hasLoudness())
        instance->gain = juce::Decibels::decibelsToGain(targetLoudnessDb - (float) newModel->getLoudness());
    instance->model = std::move(newModel);

    slotRef(slot) = instance->model.get();
    engine.post(slot == Slot::model ? engine::Engine::SlotId::amp : engine::Engine::SlotId::cab, std::move(instance));
    updateLatency();
    // The session reference follows the slot: a restored missing reference is dropped once the user loads or clears.
    slotReferences.forget(slot == Slot::model ? umbriel::state::ampSlot : umbriel::state::cabSlot);
}

void UmbrielProcessor::updateLatency()
{
    // Constant for a given host rate, except while a model trained at another rate is loaded.
    setLatencySamples(engine.getLatencySamples(model, ir));
}

void UmbrielProcessor::applyQuality(NamModel& target)
{
    const int quality = (int) qualityParam->load();
    if (auto* slimmable = target.getSlimmable())
        slimmable->SetSlimmableSize(quality == qualityFull ? 1.0 : 0.0);
    appliedQuality = quality;
    qualityError.clear();
    failedQuality = -1;
}

void UmbrielProcessor::timerCallback()
{
    syncQualityToModel();
}

void UmbrielProcessor::syncQualityToModel()
{
    std::lock_guard<std::mutex> guard(loadMutex);
    engine.reapRetired();

    const int quality = (int) qualityParam->load();
    if (model == nullptr || quality == appliedQuality)
    {
        // Nothing to switch (any earlier failure no longer applies).
        qualityError.clear();
        failedQuality = -1;
        return;
    }
    // Only A2 containers switch size (see NamModel::getSlimmable()); other models play their one size.
    if (model->getSlimmable() == nullptr)
    {
        appliedQuality = quality;
        return;
    }

    // The live instance is never touched: a fresh one is loaded from the file, built at the requested size and
    // crossfaded in. If that fails, appliedQuality keeps naming the size that plays and the error is reported;
    // the attempt is retried when the file changes or comes back, not reparsed on every tick.
    const auto file = model->getFile();
    const auto fileTime = file.existsAsFile() ? file.getLastModificationTime() : juce::Time();
    if (quality == failedQuality && fileTime == failedFileTime)
        return;

    juce::String error = "file not found";
    if (fileTime != juce::Time())
    {
        try
        {
            auto next = NamModel::load(file);
            const auto& spec = engine.getSpec();
            next->prepare(spec.sampleRate, spec.maxBlockSize);
            applyQuality(*next);
            publish(Slot::model, std::move(next));
            return;
        }
        catch (const std::exception& e)
        {
            error = e.what();
        }
    }
    failedQuality = quality;
    failedFileTime = fileTime;
    qualityError = "Still playing " + juce::String(appliedQuality == qualityFull ? "Full" : "Lite") + ": couldn't reload "
                   + file.getFileName() + " (" + error + ")";
}

int UmbrielProcessor::getAppliedQuality()
{
    std::lock_guard<std::mutex> guard(loadMutex);
    return model != nullptr ? appliedQuality : -1;
}

juce::String UmbrielProcessor::getQualityError()
{
    std::lock_guard<std::mutex> guard(loadMutex);
    return qualityError;
}

juce::String UmbrielProcessor::getDescription(Slot slot)
{
    std::lock_guard<std::mutex> guard(loadMutex);
    const auto* target = slotRef(slot);
    if (target == nullptr)
        return {};
    return target->getFile().getFileName() + "\n" + target->describe();
}

bool UmbrielProcessor::isModelSlimmable()
{
    std::lock_guard<std::mutex> guard(loadMutex);
    return model != nullptr && model->getSlimmable() != nullptr;
}

umbriel::state::SlotReference UmbrielProcessor::getSlotReference(Slot slot)
{
    const void* installed = nullptr;
    juce::File installedFile;
    {
        std::lock_guard<std::mutex> guard(loadMutex);
        if (const auto& target = slotRef(slot))
        {
            installed = target;
            installedFile = target->getFile();
        }
    }
    return slotReferences.resolve(slot == Slot::model ? umbriel::state::ampSlot : umbriel::state::cabSlot, installed,
                                  installedFile);
}

void UmbrielProcessor::getStateInformation(juce::MemoryBlock& destData)
{
    using namespace umbriel;
    auto values = state::defaultParamValues();
    for (size_t i = 0; i < params::registry.size(); ++i)
        if (const auto* value = parameters.getRawParameterValue(params::registry[i].id))
            values[i] = value->load();

    const std::array<state::SlotReference, state::numSlots> slots { getSlotReference(Slot::model),
                                                                     getSlotReference(Slot::ir) };
    state::writeBlob(state::writeSession(values, slots), destData);
}

void UmbrielProcessor::setStateInformation(const void* data, int sizeInBytes)
{
    using namespace umbriel;
    state::Session session;
    if (!state::readBlob(data, sizeInBytes, session))
        return; // corrupt, truncated or not ours: keep the current state

    // Rebuilt from the registry rather than taken from the blob, so every parameter gets a sane value.
    juce::ValueTree paramTree(parameters.state.getType());
    for (size_t i = 0; i < params::registry.size(); ++i)
    {
        juce::ValueTree param(state::paramType);
        param.setProperty("id", params::registry[i].id, nullptr);
        param.setProperty("value", session.params[i], nullptr);
        paramTree.appendChild(param, nullptr);
    }
    parameters.replaceState(paramTree);

    for (const auto slot : { Slot::model, Slot::ir })
    {
        const int index = slot == Slot::model ? state::ampSlot : state::cabSlot;
        const auto& reference = session.slots[(size_t) index];
        state::SlotReference restored { reference, state::SlotStatus::empty };

        const bool exists = juce::File::isAbsolutePath(reference.path) && juce::File(reference.path).existsAsFile();
        if (reference.isEmpty())
            clear(slot);
        else if (!exists)
            restored.status = state::SlotStatus::missing;
        else if (loadFile(slot, juce::File(reference.path)).isNotEmpty())
            restored.status = state::SlotStatus::failed;
        else
        {
            restored.status = state::SlotStatus::loaded;
            if (const auto hashed = state::ModelReference::fromFile(juce::File(reference.path)); !hashed.isEmpty())
                restored.reference.sha256 = hashed.sha256;
        }

        // A reference that didn't load leaves the slot empty rather than playing the previous session's model.
        if (restored.status == state::SlotStatus::missing || restored.status == state::SlotStatus::failed)
            clear(slot);

        const void* installed = nullptr;
        {
            std::lock_guard<std::mutex> guard(loadMutex);
            installed = slotRef(slot);
        }
        slotReferences.remember(index, restored, installed);
    }
}

juce::AudioProcessorEditor* UmbrielProcessor::createEditor()
{
    return new UmbrielEditor(*this);
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new UmbrielProcessor();
}
