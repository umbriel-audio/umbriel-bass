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
#include "Contracts.h"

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
        juce::String summary; // loaded: the description's first two parts ("A2 · 48 kHz"), for the chain row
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

    // ==== F2 spectrum: the EQ page's live spectrum (the Bass EQ's output, mono, at the engine rate) ===============
    // Message thread, single consumer (the EQ curve). Returns the samples read, oldest first.
    int readEqSpectrumTap(float* dest, int maxSamples);
    static constexpr double eqSpectrumSampleRate = UmbrielProcessor::eqSpectrumSampleRate;
    // Tests feed the spectrum from here; when set it replaces the processor's tap.
    using EqSpectrumSource = std::function<int(float* dest, int maxSamples)>;
    void setEqSpectrumSourceForTesting(EqSpectrumSource source) { eqSpectrumSource = std::move(source); }
    // ==== end F2 spectrum =========================================================================================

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

    // ==== N22 TONE3000 =============================================================================================
    // The shared TONE3000 service (nullptr when this build has no publishable key: the entry shows disabled and
    // nothing touches the network), a slot's TONE3000 details, installing a downloaded model, and the recovery a
    // session's missing TONE3000 model offers.
    umbriel::net::Tone3000Service* getTone3000Service() const { return processor.getTone3000().get(); }
    bool isTone3000Configured() const { return processor.getTone3000().isConfigured(); }
    bool isTone3000SignedIn() const { return processor.getTone3000().isSignedIn(); }
    // Deletes the stored tokens and stops every TONE3000 request in flight (every instance's). Never blocks.
    void signOutOfTone3000();
    using Tone3000Info = UmbrielProcessor::Tone3000Info;
    Tone3000Info getTone3000Info(Slot slot) const { return processor.getTone3000Info(slot); }
    void setTone3000Details(Slot slot, const umbriel::net::Tone& tone) { processor.setTone3000Details(slot, tone); }
    // A slot whose session model from TONE3000 is missing: the saved ids and hash ("Download again", "Find a
    // replacement", "Sign in to restore"). The reference itself is never dropped.
    struct Tone3000Recovery
    {
        bool available = false;
        juce::int64 toneId = 0, modelId = 0;
        juce::String sha256, name;
    };
    Tone3000Recovery getTone3000Recovery(Slot slot) const;
    // Installs a downloaded model into a slot. With `savedSha256` (a recovery or replacement), a file that isn't the
    // one the session saved shows the "not the file the session was saved with" note. Returns the error.
    juce::String loadTone3000(Slot slot, const juce::File& storeFile, const umbriel::net::Tone& tone,
                              const umbriel::net::Model& model, const juce::String& savedSha256 = {});
    // Settings: "Clear downloaded TONE3000 models", except the ones any live instance in this process or any saved rig
    // uses.
    int countTone3000Downloads() const;
    int clearTone3000Downloads();
    // ==== end N22 TONE3000 =========================================================================================
    // ==== N23 rigs ==============================================================================================
    // The rig library through the processor (which keeps the current rig, so it survives the editor closing and is
    // saved with the session). Ids: "factory:<slug>" and "user:<file stem>"; the DI starter is "factory:di-starter".
    // Errors come back as text, empty on success.
    struct RigEntry
    {
        juce::String id, name, category, description;
        bool factory = false;
        bool needsCapture = false; // the rig refers to a capture or cab file (DSP-only rigs: false)
    };
    std::vector<RigEntry> listRigs() const;          // factory rigs first (library order), then user rigs by name
    juce::String loadRig(const juce::String& id);    // a missing capture still loads the rest: the text says which
    // Saves what plays as a user rig (overwriting one with the same name: the header asks first).
    juce::String saveCurrentAsRig(const juce::String& name, juce::String* newId = nullptr);
    juce::String deleteRig(const juce::String& id);  // user rigs only
    juce::String stepRig(int delta);                 // header < >, wraps over listRigs()
    juce::String getCurrentRigId() const;
    juce::String getCurrentRigName() const;
    bool isRigModified() const;
    bool userRigExists(const juce::String& name) const; // a save under this name would overwrite it
    // Tests (the first-run setup's, N24): serve these rigs instead of the library; `loader` decides what a load does
    // (an error makes it fail; success only records the rig as current here, nothing plays). A null loader succeeds.
    void setRigSourceForTesting(std::vector<RigEntry> rigs, std::function<juce::String(const juce::String& id)> loader)
    {
        testRigs = std::move(rigs);
        testRigsSet = true;
        testRigLoader = std::move(loader);
        testCurrentRig = {};
    }
    // ==== end N23 rigs ==========================================================================================

    // ==== U2 structure: the footer's host rate and block size (0 before the host prepared the plugin) =========
    double getHostSampleRate() const { return processor.getSampleRate(); }
    int getHostBlockSize() const { return processor.getBlockSize(); }
    // The station page this processor's editors showed last (an index into allStations; editor-only, never saved).
    int getEditorStation() const { return processor.editorStation; }
    void setEditorStation(int index) { processor.editorStation = index; }
    // ==== end U2 structure ======================================================================================

    // ==== Readouts (contract for the N3 editor; published by the audio thread, read here without locking) ========
    // The envelope filter's cutoff right now (Hz, smoothed for display); 0 while the filter is off.
    float getEnvCutoffHz() const { return processor.getEnvCutoffReadoutHz(); }
    // Low Glue's gain reduction (dB, same sign convention as Readings::compGainReductionDb).
    float getLowGlueReductionDb() const { return processor.getLowGlueReductionReadoutDb(); }
    // The audio callback's load, 0..1 of the time a block may take (smoothed for display).
    float getCpuLoad() const { return processor.getCpuLoadReadout(); }
    // The latency the plugin reports to the host, in milliseconds at the host rate.
    float getLatencyMs() const { return processor.getLatencyReadoutMs(); }
    // ==== end readouts ==========================================================================================

    // ==== U3 pages ================================================================================================
    // The Input page's calibration status (over the processor's active calibration).
    struct CalibrationStatus
    {
        bool calibrated = false;
        juce::String profileName; // empty: no profile selected
        double gainDb = 0.0;
        double loudestPeakDb = -12.0; // the calibrated playing level (dBFS), or the -12 dBFS assumption
    };
    CalibrationStatus getCalibrationStatus() const;
    static juce::String describeCalibration(const CalibrationStatus& status);
    // A gesture spread over a drag (the EQ curve's points): begin on press, set while dragging, end on release.
    void beginGesture(const juce::String& id);
    void setValueInGesture(const juce::String& id, float physical);
    void endGesture(const juce::String& id);
    // The parameter's default in physical units (the registry's when absent).
    float getDefaultValue(const juce::String& id) const;
    // ==== end U3 pages ============================================================================================

private:
    UmbrielProcessor& processor;
    Lookup lookup;
    // N24 tests: a rig list served instead of the library (setRigSourceForTesting).
    std::vector<RigEntry> testRigs;
    bool testRigsSet = false;
    std::function<juce::String(const juce::String&)> testRigLoader;
    juce::String testCurrentRig;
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
    EqSpectrumSource eqSpectrumSource; // F2 spectrum: the test source (replaces the processor tap while set)
};
} // namespace umbriel::ui
