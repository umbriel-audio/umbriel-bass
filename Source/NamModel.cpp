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

    return std::unique_ptr<NamModel>(new NamModel(std::move(dsp), file));
}

NamModel::NamModel(std::unique_ptr<nam::DSP> dspToUse, const juce::File& sourceFile)
    : dsp(std::move(dspToUse)), file(sourceFile)
{
    // Pull the architecture name out of the .nam JSON for display; .wav IRs don't have one.
    if (file.hasFileExtension("nam"))
    {
        const auto json = juce::JSON::parse(file);
        architecture = json.getProperty("architecture", "").toString().toStdString();
    }
    else
    {
        architecture = "IR";
    }

    nativeFunc = [this](float** in, float** out, int n) { processNative(in, out, n); };
}

void NamModel::prepare(double hostSampleRate, int maxBlockSize)
{
    const double modelRate = dsp->GetExpectedSampleRate();
    resampling = !dsp->SupportsArbitrarySampleRate() && modelRate > 0.0
                 && std::abs(modelRate - hostSampleRate) > 0.5;

    int nativeBlockSize = maxBlockSize;
    if (resampling)
    {
        if (resampler == nullptr)
            resampler = std::make_unique<Resampler>(modelRate);
        resampler->Reset(hostSampleRate, maxBlockSize);
        // Matches ResamplingContainer's largest encapsulated block, plus a margin.
        nativeBlockSize = (int) std::ceil(maxBlockSize * modelRate / hostSampleRate) + 1;
        dsp->Reset(modelRate, nativeBlockSize);
    }
    else
    {
        dsp->Reset(hostSampleRate, maxBlockSize);
    }

    extraOutput.assign((size_t) nativeBlockSize, 0.0f);
}

void NamModel::processNative(float** input, float** output, int numFrames)
{
    outputPointers[0] = output[0];
    outputPointers[1] = extraOutput.data();
    dsp->process(input, outputPointers.data(), numFrames);
}

void NamModel::process(const float* input, float* output, int numFrames)
{
    float* in[] = { const_cast<float*>(input) };
    float* out[] = { output };

    if (resampling)
        resampler->ProcessBlock(in, out, numFrames, nativeFunc);
    else
        processNative(in, out, numFrames);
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
