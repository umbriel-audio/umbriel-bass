// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <atomic>
#include <memory>
#include <vector>

#include <juce_audio_basics/juce_audio_basics.h>

#include "../NamModel.h"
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
    int latencySamples() const;

    // Message thread. Replaces a pending instance the audio thread hasn't picked up yet (deleting it here).
    void post(std::unique_ptr<SlotInstance> next);
    // Message thread, only while audio is stopped (e.g. right after prepare()).
    const NamModel* getActiveModel() const { return active != nullptr ? active->model.get() : nullptr; }

    // Audio thread: the NaN guard tripped. Stops running the active model without freeing anything: it goes to a
    // one-deep "poisoned" mailbox for the message thread to reset and re-post (takePoisoned()), and the slot passes
    // audio through meanwhile. If that mailbox is still full, the model stays installed but silent (passthrough)
    // and moves there once it is free (a swap before then retires it rather than fading from it). A running fade
    // finishes at once.
    void quarantine() noexcept;
    // Message thread: the instance quarantine() handed over, or null. The caller owns it.
    SlotInstance* takePoisoned() noexcept { return poisoned.exchange(nullptr, std::memory_order_acq_rel); }
    int getQuarantineCount() const { return quarantines.load(std::memory_order_relaxed); }

    // Audio thread, before process().
    void setEnabled(bool shouldBeEnabled) { enabled = shouldBeEnabled; }
    void setGainAmount(float target) { gainAmount.setTargetValue(target); }
    void snapGainAmount(float value) { gainAmount.setCurrentAndTargetValue(value); }

    // Diagnostics for tests (any thread; approximate while audio runs).
    bool hasPending() const { return mailbox.load(std::memory_order_acquire) != nullptr; }
    bool isFading() const { return fadingFlag.load(std::memory_order_relaxed); }
    bool isHoldingRetiree() const { return holdingFlag.load(std::memory_order_relaxed); }
    int getSwapCount() const { return swaps.load(std::memory_order_relaxed); }
    int getFadeLength() const { return fadeLength; }

private:
    void pickUp();
    void endFade();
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
    bool enabled = true;
    bool activeSilenced = false; // quarantined while the poisoned mailbox was full
    juce::SmoothedValue<float> gainAmount { 1.0f };

    std::vector<float> dry, faded, modelOut, amounts;

    std::atomic<bool> fadingFlag { false }, holdingFlag { false };
    std::atomic<int> swaps { 0 }, quarantines { 0 };
};

static_assert(Block<ModelSlot>);
} // namespace engine
