// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

// The editor's only door to the processor. Controls find parameters here by ID; an ID that isn't in the registry
// (yet) is "absent", and its control renders as a disabled placeholder that lights up on its own once a later
// build adds the parameter. Readings (meters, gain reduction, limiter, gate, tuner, NaN flag) come from the
// processor's existing atomics. Message thread only.

#include <array>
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
    // The slot card's states (the processor's SlotStatus, as the N16 API describes them).
    enum class SlotState
    {
        empty,
        loaded,
        missing, // a session refers to a file that isn't there: offer "Locate..." and "Reconnect"
        failed,  // the session's file is there but didn't load: the reason, "Locate..." and "Reconnect"
        changed, // the file at the saved path plays, but it isn't the one the session saved: "Use this file"
    };
    struct SlotInfo
    {
        SlotState state = SlotState::empty;
        juce::String name;   // file name, or the saved file name when missing
        juce::String detail; // model description, the saved path when missing, or why it failed
        juce::String note;   // after Locate...: says when the chosen file isn't the one the session saved
    };
    SlotInfo getSlotInfo(Slot slot) const;
    // Loads a file into a slot; returns an error message, empty on success.
    juce::String loadFile(Slot slot, const juce::File& file);
    // Locate...: loads a player-chosen file in place of the session's (UmbrielProcessor::relink) and keeps a note
    // when it isn't the file the session was saved with. A session saved before hashes can't tell, so it gets no
    // note. Returns the error, empty on success.
    juce::String relink(Slot slot, const juce::File& file);
    // "Use this file": accepts the changed file at the saved path as the session's file.
    juce::String useChangedFile(Slot slot);
    // Reconnect: resolves the session's reference again (after plugging a drive back in).
    void reconnect(Slot slot);
    void clear(Slot slot);
    // Whether a slot card offers Locate... rather than Load...
    static bool needsLocate(SlotState state) noexcept
    {
        return state == SlotState::missing || state == SlotState::failed || state == SlotState::changed;
    }

    // ---- Settings saved with the session (not host parameters) ----------------------------------------------
    bool getEmbedModelsInSession() const;
    void setEmbedModelsInSession(bool embed);

    // ---- Quality (A2 Full/Lite) --------------------------------------------------------------------------------
    bool isQualityAvailable() const; // only A2 (slimmable) models have a Lite size
    juce::String getQualityError() const;

    // ---- Phase alignment (N13) ---------------------------------------------------------------------------------
    // The Phase chip: Measuring / Locked / OK / Check / Manual, with its tooltip text.
    UmbrielProcessor::AlignChipInfo getPhaseChip() const { return processor.getAlignChip(); }
    // Re-align: every Phase control back to Auto and the capture measured again (the chip's click).
    void realign() { processor.realign(); }
    // A Phase control grabbed while Auto takes the auto value and turns Manual (no jump).
    void touchAlignControl(UmbrielProcessor::AlignControl control) { processor.touchAlignControl(control); }
    // The auto values (shown on the Rotate and Fine delay knobs while they are Auto).
    UmbrielProcessor::AlignAutoValues getAutoAlignValues() const { return processor.getAutoAlignValues(); }
    // N19: the fitted table (the hero display's sum-health prediction: splitNotchDb per grid Split and slope).
    engine::autoalign::Table getAlignTable() const { return processor.getAlignTable(); }

    // ==== Listen modes and the sonar tap (the hero display's door to the processor) ============================
    using ListenMode = UmbrielProcessor::ListenMode;
    // Listen is momentary: never saved, and the display turns it off when it closes. Message thread.
    void setListenMode(ListenMode mode);
    ListenMode getListenMode() const;
    // The pre-comp analysis tap, mono at the engine rate (single consumer: the hero display). Returns the samples read.
    int readSonar(float* dest, int maxSamples);
    static constexpr double sonarSampleRate = UmbrielProcessor::sonarSampleRate;
    // Tests feed the sonar from here; when set it replaces the processor's tap.
    using SonarSource = std::function<int(float* dest, int maxSamples)>;
    void setSonarSourceForTesting(SonarSource source) { sonarSource = std::move(source); }
    // ==== end listen modes and sonar ============================================================================

    static juce::String formatDb(float db);

    // ---- Phone preview (N33W): a runtime toggle, never saved; it affects the output while on --------------------
    void setPhonePreview(bool on) { processor.setPhonePreview(on); }
    bool getPhonePreview() const { return processor.getPhonePreview(); }
    float getPhoneAudibility() const { return processor.getPhoneAudibility(); } // 0..1

    // ---- Bass profiles and calibration (N14b) ------------------------------------------------------------------
    // Profiles are per machine (never in sessions or rigs). Errors come back as text, empty on success.
    struct ProfileEntry
    {
        juce::String id, name;
        bool calibrated = false;
    };
    std::vector<ProfileEntry> listProfiles() const;
    juce::String getActiveProfileId() const;
    juce::String getActiveProfileName() const; // "No bass profile" when none is selected
    bool isCalibrated() const;                 // false: show the gentle "Calibrate" hint
    juce::String selectProfile(const juce::String& id); // empty id: no profile (uncalibrated)
    juce::String renameProfile(const juce::String& id, const juce::String& newName);
    juce::String deleteProfile(const juce::String& id);
    // The Input module's Calibrate button and the header's "Calibrate new bass..." call this; the header opens the
    // Calibrate dialog.
    std::function<void()> onCalibrateRequested;
    void requestCalibration()
    {
        if (onCalibrateRequested)
            onCalibrateRequested();
    }
    // The Calibrate dialog's door to the recorder, the analysis settings and the store.
    void startCalibrationRecording(double seconds) { processor.startCalibrationRecording(seconds); }
    UmbrielProcessor::CalibrationRecording drainCalibrationRecording() { return processor.drainCalibrationRecording(); }
    std::vector<float> getCalibrationTake() { return processor.getCalibrationTake(); }
    void stopCalibrationRecording() { processor.stopCalibrationRecording(); }
    umbriel::analysis::CalibrationAnalyser::Options calibrationAnalysisOptions() const
    {
        return processor.calibrationAnalysisOptions();
    }
    juce::String saveCalibratedProfile(const juce::String& name, umbriel::state::Pickups pickups,
                                       const umbriel::analysis::CalibrationResult& result,
                                       const std::vector<float>& loudestNote, juce::String* newId = nullptr);

private:
    UmbrielProcessor& processor;
    Lookup lookup;
    Readings readings;
    // Per slot: the note and the slot reference it was written for. It shows only while the slot still holds that
    // reference, so a restore, Reconnect or rig load (anything that changes the reference or status) drops it.
    struct RelinkNote
    {
        juce::String text;
        umbriel::state::SlotReference forReference;
    };
    mutable std::array<RelinkNote, 2> relinkNotes;
    int lastNanTrips = 0;
    double nanFlagUntil = 0.0;
    // The sonar test source (replaces the processor tap while set).
    SonarSource sonarSource;
};
} // namespace umbriel::ui
