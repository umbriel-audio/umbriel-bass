// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <memory>

#include "../RealtimeResampler.h"
#include "Block.h"
#include "GainBlock.h"
#include "ModelSlot.h"

namespace engine
{
// The signal chain, run at a fixed internal rate behind one boundary resampler pair (host -> engine -> host),
// which is bypassed when the host already runs at the engine rate. The reported latency therefore depends only on
// (host rate, engine rate) and is known in prepare(); loading a model or IR doesn't change it, unless the model
// was trained at another rate and so resamples itself (NamModel's inner resampler). IRs run at the engine rate.
//
//   host in -> [boundary down/up] -> input gain -> amp slot -> cab slot -> output gain -> [boundary back] -> out
//
// Threading: prepare(), post() and reapRetired() run on the message thread (prepare() only while audio is
// stopped; reapRetired() from one thread at a time). process() is the audio thread and is real-time safe.
class Engine
{
public:
    static constexpr double engineRate = 48000.0;

    enum class SlotId { amp, cab };

    struct Parameters
    {
        float inputGain = 1.0f;  // linear
        float outputGain = 1.0f; // linear
        bool normalize = true;   // apply the amp instance's loudness gain
        bool cabEnabled = true;
    };

    Engine() = default;
    ~Engine();
    Engine(const Engine&) = delete;
    Engine& operator=(const Engine&) = delete;

    // Returns false if the host rate can't be resampled to the engine rate; process() then outputs silence.
    bool prepare(double hostSampleRate, int maxHostBlockSize, const Parameters& initial);

    // What slot instances must be prepared for (engine rate, largest engine-rate block).
    const EngineSpec& getSpec() const { return spec; }
    bool isReady() const { return ready; }
    bool isResampling() const { return resampling; }
    const RealtimeResampler* getBoundaryResampler() const { return resampling ? &boundary : nullptr; }
    // The boundary pair's measured delay in host samples (0 when bypassed).
    double getBoundaryDelay() const { return resampling ? boundary.getMeasuredDelay() : 0.0; }
    // Whole-chain latency in host samples with these models in the slots: the boundary delay, plus the inner
    // resampler delay of any model not trained at the engine rate.
    int getLatencySamples(const NamModel* amp, const NamModel* cab) const;

    void post(SlotId slot, std::unique_ptr<SlotInstance> instance) { getSlot(slot).post(std::move(instance)); }
    // Deletes the instances the audio thread has retired; returns how many.
    int reapRetired();
    size_t getRetiredCount() const { return retireQueue.size(); }

    ModelSlot& getSlot(SlotId slot) { return slot == SlotId::amp ? amp : cab; }
    const ModelSlot& getSlot(SlotId slot) const { return slot == SlotId::amp ? amp : cab; }

    // Audio thread. Mono, in place, numHostSamples <= the prepared maxHostBlockSize.
    void process(float* io, int numHostSamples, const Parameters& parameters);

private:
    void processAtEngineRate(float* io, int numSamples);

    RetireQueueType retireQueue; // declared first: the slots refer to it
    GainBlock inputGain, outputGain;
    ModelSlot amp { retireQueue }, cab { retireQueue };

    RealtimeResampler boundary;
    EngineSpec spec;
    double hostRate = engineRate;
    bool resampling = false;
    bool ready = false;
};
} // namespace engine
