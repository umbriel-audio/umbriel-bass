// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <atomic>
#include <memory>
#include <vector>

#include "../RealtimeResampler.h"
#include "../analysis/Tuner.h"
#include "../dsp/BassEq.h"
#include "../dsp/Compressor.h"
#include "../dsp/Filters.h"
#include "../dsp/Gate.h"
#include "../dsp/Safety.h"
#include "Block.h"
#include "GainBlock.h"
#include "ModelSlot.h"

namespace engine
{
// The signal chain, run at a fixed internal rate behind one boundary resampler pair (host -> engine -> host),
// which is bypassed when the host already runs at the engine rate. The reported latency therefore depends only on
// (host rate, engine rate) and is known in prepare(); loading a model or IR doesn't change it, unless the model
// was trained at another rate and so resamples itself (NamModel's inner resampler). IRs run at the engine rate.
// Every chain block below is zero-latency, so no parameter changes the latency either.
//
// The default signal path (15 §2, without the split, which comes later):
//   host in -> [boundary down/up] -> input trim -> calibration gain -> Sub HPF -> DC block
//           -> taps (tuner FIFO, gate detector; both pre-compression)
//           -> Comp (Pre) -> amp slot (capture; passthrough when empty, so no capture = the clean DI path)
//           -> cab slot -> gate gain -> Bass EQ -> limiter (-1 dBFS) -> NaN guard -> output gain -> mute
//           -> [boundary back] -> out
// Safe DI crossfades the capture out and bypasses Comp, keeping everything else (limiter and NaN guard included).
// The NaN guard mutes the block, resets every filter state and quarantines the slots' models: the audio thread
// stops running them (without freeing anything) and hands them to the message thread (ModelSlot::takePoisoned()),
// which resets and re-posts them; meanwhile the slot passes the signal through.
//
// Threading: prepare(), post() and reapRetired() run on the message thread (prepare() only while audio is
// stopped; the others from one thread at a time). process() is the audio thread and is real-time safe.
// The meters, the tuner's consumer side and the NaN counter can be read from any thread.
class Engine
{
public:
    static constexpr double engineRate = 48000.0;
    static constexpr double muteRampSeconds = 0.02;   // tuner mute / mute (15 §4.8: 20 ms unmute ramp)
    static constexpr double safeDiFadeSeconds = 0.02; // capture <-> DI crossfade
    static constexpr double gateFadeSeconds = 0.02;   // gate on/off
    static constexpr int maxGateDelaySamples = 8192;  // detector -> applier delay (a model's inner resampler)
    static constexpr float meterFloorDb = -120.0f;

    enum class SlotId { amp, cab };

    struct CompParameters
    {
        bool enabled = false; // 15 §6: Comp is off in a fresh instance
        float amountDb = 6.0f;
        int style = 0;    // 0 Smooth, 1 Punch, 2 Clean
        float mix = 1.0f; // 0..1
        bool lowGuard = true;
        float lowGuardHz = 80.0f;
        float ratio = 3.0f; // >= umbriel::params::compRatioInfinity: infinity
        float kneeDb = 12.0f, attackMs = 10.0f, releaseMs = 100.0f;
        bool autoRelease = true, sidechainListen = false, autoGain = true;
        float outputDb = 0.0f;
    };

    struct GateParameters
    {
        bool enabled = false;
        float thresholdDb = -60.0f, hysteresisDb = 6.0f, releaseMs = 250.0f, rangeDb = -80.0f;
    };

    struct Parameters
    {
        float inputGain = 1.0f;  // linear
        float outputGain = 1.0f; // linear
        bool normalize = true;   // apply the amp instance's loudness gain
        bool cabEnabled = true;
        float calibrationGain = 1.0f; // linear; 0 dB until per-bass calibration (N14) sets it
        float subHpfHz = 24.0f;
        CompParameters comp;
        umbriel::dsp::BassEq::Settings eq;
        GateParameters gate;
        bool limiterEnabled = true;
        bool mute = false;
        bool tunerMute = false;
        float tunerReferenceHz = 440.0f;
        bool safeDi = false;
        // Test seam only (no parameter): skips Sub HPF and DC block, so tests of the slot mechanics can probe with DC.
        bool bypassInputFilters = false;
    };

    // Readings for the editor, written by the audio thread once per engine-rate block.
    struct Meters
    {
        std::atomic<float> inputPeakDb { meterFloorDb };  // after trim, calibration, Sub HPF and DC block
        std::atomic<float> outputPeakDb { meterFloorDb }; // after the output gain, before the mutes
        std::atomic<float> compGainReductionDb { 0.0f };
        std::atomic<float> limiterReductionDb { 0.0f };
        std::atomic<bool> gateOpen { true };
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

    // Peak-hold meters: the reader takes each value with exchange() (e.g. exchange(meterFloorDb)).
    Meters& getMeters() { return meters; }
    const Meters& getMeters() const { return meters; }
    // analyse() from one consumer thread; reference and mute flags from any thread.
    umbriel::analysis::Tuner& getTuner() { return tuner; }
    const umbriel::analysis::Tuner& getTuner() const { return tuner; }
    // NaN/Inf guard trips since construction (any thread).
    int getNanTripCount() const { return nanGuard.getTripCount(); }

private:
    // What the NaN guard resets on a trip (it calls reset() on what it is given).
    struct ChainReset
    {
        Engine& engine;
        void reset() noexcept;
    };

    void applyParameters(const Parameters& p);
    void processAtEngineRate(float* io, int numSamples);

    RetireQueueType retireQueue; // declared first: the slots refer to it
    GainBlock inputGain, calibrationGain, outputGain, muteGain;
    umbriel::dsp::SubHpf subHpf;
    umbriel::dsp::DcBlocker dcBlocker;
    umbriel::analysis::Tuner tuner;
    umbriel::dsp::GateDetector gateDetector;
    umbriel::dsp::GateGainApplier gateApplier;
    umbriel::dsp::comp::Compressor comp;
    ModelSlot amp { retireQueue }, cab { retireQueue };
    umbriel::dsp::BassEq eq;
    umbriel::dsp::OutputLimiter limiter;
    umbriel::dsp::NanGuard nanGuard;
    ChainReset chainReset { *this };

    juce::SmoothedValue<float> captureAmount { 1.0f }, gateAmount { 0.0f };
    bool limiterEnabled = true, bypassInputFilters = false, compActive = false;
    std::vector<float> dry, gateGains;
    Meters meters;

    RealtimeResampler boundary;
    EngineSpec spec;
    double hostRate = engineRate;
    bool resampling = false;
    bool ready = false;
};
} // namespace engine
