// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

// The editor's only door to the processor. Controls find parameters here by ID; an ID that isn't in the registry
// (yet) is "absent", and its control renders as a disabled placeholder that lights up on its own once a later
// build adds the parameter. Readings (meters, gain reduction, limiter, gate, tuner, NaN flag) come from the
// processor's existing atomics. Message thread only.

#include <functional>

#include <juce_audio_processors/juce_audio_processors.h>

#include "../PluginProcessor.h"

namespace umbriel::ui
{
class UiModel
{
public:
    using Slot = UmbrielProcessor::Slot;
    // Maps a parameter ID to the host parameter, or null when absent. Tests inject one to hide or add IDs.
    using Lookup = std::function<juce::RangedAudioParameter*(const juce::String& id)>;

    explicit UiModel(UmbrielProcessor& processor, Lookup lookup = {});

    // ---- Parameters --------------------------------------------------------------------------------------------
    juce::RangedAudioParameter* findParameter(const juce::String& id) const;
    bool hasParameter(const juce::String& id) const { return findParameter(id) != nullptr; }
    // Physical value (dB, Hz, choice index, 0/1); the default when absent.
    float getValue(const juce::String& id) const;
    bool isAtDefault(const juce::String& id) const;
    // A whole user gesture: begin, set, end.
    void setValue(const juce::String& id, float physical);
    // Writes the Comp Style's ratio, knee, attack, release and auto release into the advanced Comp parameters.
    void applyCompStyleDefaults();

    // ---- Readings ----------------------------------------------------------------------------------------------
    struct Readings
    {
        float inputDb = engine::Engine::meterFloorDb;
        float outputDb = engine::Engine::meterFloorDb;
        float compGainReductionDb = 0.0f;
        float limiterReductionDb = 0.0f;
        bool gateOpen = true;
        bool nanFlag = false; // the NaN guard tripped in the last few seconds
        umbriel::analysis::TunerReading tuner;
    };
    // Takes the peak-hold meters (one consumer: call once per UI tick) and returns the new readings.
    const Readings& poll();
    const Readings& getReadings() const noexcept { return readings; }

    // ---- Slots -------------------------------------------------------------------------------------------------
    enum class SlotState
    {
        empty,
        loaded,
        missing, // a session refers to a file that isn't there (or didn't load): offer "Locate..."
    };
    struct SlotInfo
    {
        SlotState state = SlotState::empty;
        juce::String name;   // file name, or the saved file name when missing
        juce::String detail; // model description, or the saved path when missing
    };
    SlotInfo getSlotInfo(Slot slot) const;
    // Loads (or locates) a file into a slot; returns an error message, empty on success.
    juce::String loadFile(Slot slot, const juce::File& file);
    void clear(Slot slot);

    // ---- Quality (A2 Full/Lite) --------------------------------------------------------------------------------
    bool isQualityAvailable() const; // only A2 (slimmable) models have a Lite size
    juce::String getQualityError() const;

    static juce::String formatDb(float db);

private:
    UmbrielProcessor& processor;
    Lookup lookup;
    Readings readings;
    int lastNanTrips = 0;
    double nanFlagUntil = 0.0;
};
} // namespace umbriel::ui
