#pragma once

#include <array>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include <juce_core/juce_core.h>

#include "NAM/dsp.h"
#include "NAM/slimmable.h"
#include "IPlugResampler.h"

// Wraps a NAM DSP object (a .nam model or a .wav IR loaded through nam::get_dsp) for mono use,
// resampling to the model's training rate when the model can't run at the host rate.
//
// Threading: load() and prepare() allocate and must run off the audio thread.
// process() is real-time safe once prepare() has been called.
class NamModel
{
public:
    // Throws std::exception on failure.
    static std::unique_ptr<NamModel> load(const juce::File& file);

    void prepare(double hostSampleRate, int maxBlockSize);
    void process(const float* input, float* output, int numFrames);

    const juce::File& getFile() const { return file; }
    double getModelSampleRate() const { return dsp->GetExpectedSampleRate(); }
    bool isResampling() const { return resampling; }
    int getLatencySamples() const { return resampling ? resampler->GetLatency() : 0; }

    bool hasLoudness() const { return dsp->HasLoudness(); }
    double getLoudness() const { return dsp->GetLoudness(); }

    // Non-null for A2 models (SlimmableContainer), which pack Full and Lite sizes in one file.
    // Other slimmable models (SlimmableWavenet) are deliberately excluded: their size switch frees the
    // previous network inside process(), i.e. on the audio thread, and races with SetSlimmableSize().
    nam::SlimmableModel* getSlimmable();
    const nam::SlimmableModel* getSlimmable() const;

    juce::String describe() const;

private:
    using Resampler = dsp::ResamplingContainer<float, 1, 12>;

    NamModel(std::unique_ptr<nam::DSP> dspToUse, const juce::File& sourceFile);
    void processNative(float** input, float** output, int numFrames);

    std::unique_ptr<nam::DSP> dsp;
    juce::File file;
    std::string architecture;

    std::unique_ptr<Resampler> resampler;
    Resampler::BlockProcessFunc nativeFunc;
    bool resampling = false;

    // Scratch for outputs beyond the first (e.g. the right channel of a stereo IR), which we discard.
    std::vector<float> extraOutput;
    std::array<float*, 2> outputPointers {};
};
