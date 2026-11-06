// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <atomic>
#include <memory>
#include <vector>

#include <juce_audio_basics/juce_audio_basics.h>

#include "../NamModel.h"
#include "../dsp/MatchedDelay.h"
#include "Block.h"
#include "RetireQueue.h"

namespace engine
{
// One fully prepared occupant of a slot. Immutable once posted, apart from the model's own DSP state.
struct SlotInstance
{
    std::unique_ptr<NamModel> model; // null: the slot is empty and passes audio through
    float gain = 1.0f;               // linear; applied in proportion to the slot's gain amount (normalisation)
};

inline constexpr size_t retireCapacity = 8;
using RetireQueueType = RetireQueue<SlotInstance, retireCapacity>;

// A model or IR slot (a Block). The message thread posts prepared instances into a one-deep atomic mailbox; the
// audio thread takes the newest at the start of a block (when no fade is running), crossfades from the current
// instance to it with both running, then hands the old one to the retire queue for the message thread to delete.
// If the queue is full, the slot holds on to the old instance, retries every block and takes no new swap until
// it's gone, so nothing is ever freed on the audio thread and audio never stops.
class ModelSlot
{
public:
    static constexpr double fadeSeconds = 0.03;

    explicit ModelSlot(RetireQueueType& queue) : retireQueue(queue) {}
    ~ModelSlot(); // audio must be stopped
    ModelSlot(const ModelSlot&) = delete;
    ModelSlot& operator=(const ModelSlot&) = delete;

    // Block contract. prepare() runs with audio stopped: it settles any pending swap or fade at once, then
    // re-prepares the active model; a model that can't run at the new spec is dropped (see getActiveModel()).
    void prepare(const EngineSpec& spec);
    void process(float* io, int numSamples);
    void reset(); // finishes any crossfade at once
    // Audio thread, optional: does the start-of-block work of process() (retiring, taking a posted instance, starting a
    // requested bypass fade) early,
    // so the engine can see this block's occupant (hasActiveModel()) before process() runs. process() then skips it.
    void beginBlock();
    int latencySamples() const;

    // Message thread. Replaces a pending instance the audio thread hasn't picked up yet (deleting it here).
    void post(std::unique_ptr<SlotInstance> next);
    // Message thread, only while audio is stopped (e.g. right after prepare()).
    const NamModel* getActiveModel() const { return active != nullptr ? active->model.get() : nullptr; }

    // Audio thread: the NaN guard tripped. Stops running the active model without freeing anything: it goes to a
    // one-deep "poisoned" mailbox for the message thread to reset and re-post (takePoisoned()), and the slot passes
    // audio through meanwhile. If that mailbox is still full, the model stays installed but silent (passthrough)
    // and moves there once it is free (a swap before then retires it rather than fading from it). A running fade
    // finishes at once. Returns whether a playing model was quarantined (false: nothing was playing).
    bool quarantine() noexcept;
    // Message thread: the instance quarantine() handed over, or null. The caller owns it.
    SlotInstance* takePoisoned() noexcept { return poisoned.exchange(nullptr, std::memory_order_acq_rel); }
    int getQuarantineCount() const { return quarantines.load(std::memory_order_relaxed); }

    // Audio thread, before process(). Bypassing and un-bypassing crossfade over fadeSeconds, one transition (swap or
    // bypass fade) at a time; a requested bypass goes before a newer swap (prepare() and reset() jump to the
    // requested state).
    void setEnabled(bool shouldBeEnabled) { enabled = shouldBeEnabled; }
    bool isEnabled() const { return enabled; }
    void setGainAmount(float target) { gainAmount.setTargetValue(target); }
    void snapGainAmount(float value) { gainAmount.setCurrentAndTargetValue(value); }

    // Audio thread, after process(): what this block did, so a parallel path (the split's clean band) can follow
    // it. The delays are the instances' own delays in engine-rate samples (a model trained at another rate runs an
    // inner resampler; fractional), 0 for passthrough; the fade uses the slot's raised-cosine law
    // (dsp::MatchedDelay::weight). With the slot bypassed the delay is 0.
    const umbriel::dsp::MatchedDelay::Fade& getBlockFade() const { return blockFade; }
    // Audio thread: a model is installed and playing (not passthrough, not quarantined). Valid after process().
    bool hasActiveModel() const { return active != nullptr && active->model != nullptr && !activeSilenced; }
    // Audio thread: the delay (engine-rate samples) of the instance installed last, whether it plays, is bypassed
    // or is quarantined; it changes only when the slot takes a new instance. What the reported latency counts.
    double getInstalledDelay() const { return installedDelay; }
    // F2, audio thread, after beginBlock() and before process(): the weight of a model in each of this block's output
    // samples (0: passthrough or bypassed, 1: a model fully heard), with the bypass and swap fades' raised-cosine law, so
    // a parallel decision (Fizz Auto) can follow what is heard rather than what is requested. isModelHeard(): the state
    // played or being faded to (a bypass waiting for a swap's fade to end isn't heard yet).
    void getWetWeights(float* dest, int numSamples) const noexcept;
    bool isModelHeard() const noexcept;
    static double delayOf(const SlotInstance* instance);

    // Diagnostics for tests (any thread; approximate while audio runs).
    bool hasPending() const { return mailbox.load(std::memory_order_acquire) != nullptr; }
    bool isFading() const { return fadingFlag.load(std::memory_order_relaxed); }
    bool isHoldingRetiree() const { return holdingFlag.load(std::memory_order_relaxed); }
    int getSwapCount() const { return swaps.load(std::memory_order_relaxed); }
    int getFadeLength() const { return fadeLength; }

private:
    void pickUp();
    void endFade();
    void processBlock(float* io, int numSamples);
    void render(const SlotInstance* instance, const float* input, float* output, int numSamples);

    RetireQueueType& retireQueue;
    std::atomic<SlotInstance*> mailbox { nullptr };
    std::atomic<SlotInstance*> poisoned { nullptr };

    // Audio-thread state.
    SlotInstance* active = nullptr;   // null: passthrough
    SlotInstance* outgoing = nullptr; // being faded out (null while fading from passthrough)
    SlotInstance* held = nullptr;     // finished, waiting for room in the retire queue
    bool fading = false;
    int fadePosition = 0;
    int fadeLength = 1;
    bool enabled = true;      // the requested bypass state (setEnabled())
    bool heardEnabled = true; // the state played, or being faded to
    bool enableFading = false;
    int enablePosition = 0;
    bool activeSilenced = false; // quarantined while the poisoned mailbox was full
    bool blockBegun = false;     // beginBlock() ran for the coming process()
    juce::SmoothedValue<float> gainAmount { 1.0f };
    umbriel::dsp::MatchedDelay::Fade blockFade;
    double installedDelay = 0.0;

    std::vector<float> dry, faded, modelOut, amounts;

    std::atomic<bool> fadingFlag { false }, holdingFlag { false };
    std::atomic<int> swaps { 0 }, quarantines { 0 };
};

static_assert(Block<ModelSlot>);
} // namespace engine
