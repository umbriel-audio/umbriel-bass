// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "NamModel.h"

#include <cmath>
#include <filesystem>
#include <stdexcept>

#include "NAM/container.h"
#include "NAM/get_dsp.h"

std::unique_ptr<NamModel> NamModel::load(const juce::File& file)
{
    const std::filesystem::path path(file.getFullPathName().toWideCharPointer());

    // Defer prewarm to prepare(), once we know the processing rate and block size.
    nam::DspLoadOptions options;
    options.prewarm = false;
    auto dsp = nam::get_dsp(path, options);

    if (dsp->NumInputChannels() != 1 || dsp->NumOutputChannels() > 2)
        throw std::runtime_error("Unsupported channel layout (expected mono in, mono or stereo out)");

    // Pull the architecture name out of the .nam JSON for display; .wav IRs don't have one.
    std::string architecture = "IR";
    if (file.hasFileExtension("nam"))
        architecture = juce::JSON::parse(file).getProperty("architecture", "").toString().toStdString();

    return std::unique_ptr<NamModel>(new NamModel(std::move(dsp), file, architecture));
}

std::unique_ptr<NamModel> NamModel::fromDsp(std::unique_ptr<nam::DSP> dsp, const juce::String& description)
{
    if (dsp == nullptr || dsp->NumInputChannels() != 1 || dsp->NumOutputChannels() < 1 || dsp->NumOutputChannels() > 2)
        throw std::runtime_error("Unsupported channel layout (expected mono in, mono or stereo out)");
    return std::unique_ptr<NamModel>(new NamModel(std::move(dsp), {}, description.toStdString()));
}

NamModel::NamModel(std::unique_ptr<nam::DSP> dspToUse, const juce::File& sourceFile, std::string architectureName)
    : dsp(std::move(dspToUse)), file(sourceFile), architecture(std::move(architectureName))
{
}

void NamModel::prepare(double hostSampleRate, int maxBlockSize)
{
    const double modelRate = dsp->GetExpectedSampleRate();
    const bool needsResampling = !dsp->SupportsArbitrarySampleRate() && modelRate > 0.0
                                 && std::abs(modelRate - hostSampleRate) > 0.5;

    // Until everything below succeeds, process() must not use a half-prepared resampler.
    resampling = false;
    int nativeBlockSize = maxBlockSize;
    if (needsResampling)
    {
        resampler.prepare(hostSampleRate, modelRate, maxBlockSize);
        nativeBlockSize = resampler.getMaxModelBlockSize();
        dsp->Reset(modelRate, nativeBlockSize);
    }
    else
    {
        dsp->Reset(hostSampleRate, maxBlockSize);
    }

    extraOutput.assign((size_t) nativeBlockSize, 0.0f);
    resampling = needsResampling;
}

void NamModel::processNative(float* input, float* output, int numFrames)
{
    float* in[] = { input };
    outputPointers[0] = output;
    outputPointers[1] = extraOutput.data();
    dsp->process(in, outputPointers.data(), numFrames);
}

void NamModel::process(const float* input, float* output, int numFrames)
{
    if (resampling)
        resampler.process(input, output, numFrames, [this](float* in, float* out, int n) { processNative(in, out, n); });
    else
        processNative(const_cast<float*>(input), output, numFrames);
}

nam::SlimmableModel* NamModel::getSlimmable()
{
    return dynamic_cast<nam::container::ContainerModel*>(dsp.get());
}

const nam::SlimmableModel* NamModel::getSlimmable() const
{
    return dynamic_cast<const nam::container::ContainerModel*>(dsp.get());
}

juce::String NamModel::describe() const
{
    juce::StringArray parts;
    parts.add(architecture.empty() ? juce::String("unknown arch") : juce::String(architecture));

    const double rate = dsp->GetExpectedSampleRate();
    parts.add(rate > 0.0 ? juce::String(rate / 1000.0, 1) + " kHz" : juce::String("rate unknown"));

    if (resampling)
        parts.add("resampling");
    if (dsp->HasLoudness())
        parts.add("loudness " + juce::String(dsp->GetLoudness(), 1) + " dB");
    if (getSlimmable() != nullptr)
        parts.add("slimmable: Full/Lite");

    return parts.joinIntoString(" | ");
}
