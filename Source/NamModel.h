// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <array>
#include <memory>
#include <string>
#include <vector>

#include <juce_core/juce_core.h>

#include "NAM/dsp.h"
#include "NAM/slimmable.h"
#include "RealtimeResampler.h"

// Wraps a NAM DSP object (a .nam model or a .wav IR loaded through nam::get_dsp) for mono use,
// resampling to the model's training rate when the model can't run at the rate it's prepared for (the engine rate,
// 48 kHz, inside the plugin; see engine::Engine).
//
// Threading: load(), fromDsp() and prepare() allocate and must run off the audio thread.
// process() is real-time safe once prepare() has been called.
class NamModel
{
public:
    // Throws std::exception on failure.
    static std::unique_ptr<NamModel> load(const juce::File& file);
    // Wraps an already-built DSP (e.g. a synthetic one in tests); description names it in describe().
    static std::unique_ptr<NamModel> fromDsp(std::unique_ptr<nam::DSP> dsp, const juce::String& description);

    // Throws std::exception if the model can't run at these settings.
    void prepare(double hostSampleRate, int maxBlockSize);
    void process(const float* input, float* output, int numFrames);

    const juce::File& getFile() const { return file; }
    double getModelSampleRate() const { return dsp->GetExpectedSampleRate(); }
    bool isResampling() const { return resampling; }
    // The measured delay of the resampler pair (the model itself is assumed to add none).
    int getLatencySamples() const { return resampling ? resampler.getLatencySamples() : 0; }
    // Non-null while resampling; exposes the measured delay and underrun count for diagnostics and tests.
    const RealtimeResampler* getResampler() const { return resampling ? &resampler : nullptr; }

    bool hasLoudness() const { return dsp->HasLoudness(); }
    double getLoudness() const { return dsp->GetLoudness(); }

    // Non-null for A2 models (SlimmableContainer), which pack Full and Lite sizes in one file.
    // Other slimmable models (SlimmableWavenet) are deliberately excluded: their size switch frees the
    // previous network inside process(), i.e. on the audio thread, and races with SetSlimmableSize().
    nam::SlimmableModel* getSlimmable();
    const nam::SlimmableModel* getSlimmable() const;

    juce::String describe() const;

private:
    NamModel(std::unique_ptr<nam::DSP> dspToUse, const juce::File& sourceFile, std::string architectureName);
    void processNative(float* input, float* output, int numFrames);

    std::unique_ptr<nam::DSP> dsp;
    juce::File file;
    std::string architecture;

    RealtimeResampler resampler;
    bool resampling = false;

    // Scratch for outputs beyond the first (e.g. the right channel of a stereo IR), which we discard.
    std::vector<float> extraOutput;
    std::array<float*, 2> outputPointers {};
};
