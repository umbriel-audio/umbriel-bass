// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <array>
#include <functional>

#include <juce_core/juce_core.h>

#include "../analysis/Calibration.h"

// Bass profiles (15 §4.2, §5): calibration lives per bass ("Alembic", "Squier P"), never inside rigs or sessions.
// Switching profile re-targets every rig to that bass.
//
// One JSON file per profile in <user app data>/Umbriel Audio/Umbriel Bass/profiles/<id>.json, plus its loudest-note
// snippet as <id>.wav (so LN-low can be re-measured when Split moves). The selected profile's id is in
// selected-profile.txt. Files are written atomically (temp file + rename), so a failed write leaves the old file.
// Unreadable, foreign or newer-schema files are skipped, never deleted. Message thread only.
//
//   { "format": "umbriel-bass-profile", "schemaVersion": 1, "id": "...", "name": "Alembic", "pickups": "active",
//     "calibration": { "calibrated": true, "gainDb": 9.3, "peakDb": -21.3,
//                      "loudestNoteDb": { "smooth": -24.1, "punch": -21.8, "clean": -23.9 },
//                      "loudestNoteLowDb": -26.0, "lowPassHz": 150, "typicalDb": { ... }, "typicalMeasured": true,
//                      "snippet": "<id>.wav", "date": "2026-10-23T..." } }
namespace umbriel::state
{
enum class Pickups
{
    passive,
    active,
};

struct BassProfile
{
    static constexpr const char* formatName = "umbriel-bass-profile";
    static constexpr int schemaVersion = 1;
    static constexpr int maxNameLength = 64;

    juce::String id;   // file name stem; a UUID
    juce::String name; // shown to the player
    Pickups pickups = Pickups::passive;

    // Calibration, in input units (before the calibration gain). Uncalibrated: LN = -12 dBFS, gain 0.
    bool calibrated = false;
    double gainDb = 0.0;
    double peakDb = analysis::CalibrationResult::referencePeakDb;
    std::array<double, 3> loudestNoteDb { -12.0, -12.0, -12.0 }; // per Style: Smooth, Punch, Clean
    double loudestNoteLowDb = -12.0;
    double lowPassHz = dsp::LinkwitzRileyCrossover::defaultSplitHz;
    std::array<double, 3> typicalDb { -18.0, -18.0, -18.0 };
    bool typicalMeasured = false;
    juce::String snippet; // file name of the loudest-note snippet, next to the profile; empty if none
    juce::String date;    // ISO 8601, when calibrated

    // The fallback when no profile is selected (or it can't be read): LN = -12 dBFS and the "Calibrate" hint.
    static BassProfile uncalibrated();
    bool needsCalibrateHint() const noexcept { return !calibrated; }

    // Takes a usable analysis result (returns false and changes nothing otherwise).
    bool applyCalibration(const analysis::CalibrationResult& result);

    // What the Compressor / Low Glue get: LN, LN-low and the typical level after the calibration gain.
    double calibratedLoudestNoteDb(dsp::comp::Character c) const noexcept
    {
        return loudestNoteDb[(size_t) analysis::styleIndex(c)] + gainDb;
    }
    double calibratedLoudestNoteLowDb() const noexcept { return loudestNoteLowDb + gainDb; }
    double calibratedTypicalDb(dsp::comp::Character c) const noexcept
    {
        return typicalDb[(size_t) analysis::styleIndex(c)] + gainDb;
    }

    juce::String toJson() const;
    // Replaces this profile on success; unchanged on failure (malformed, foreign format, newer schema).
    juce::Result parse(const juce::String& json);
};

class BassProfileStore
{
public:
    // <user application data>/Umbriel Audio/Umbriel Bass/profiles
    static juce::File defaultDirectory();
    // N14b: the folder the plugin uses: the environment variable UMBRIEL_BASS_PROFILES when it holds an absolute path
    // (tests point it at a per-run temporary folder), otherwise defaultDirectory().
    static juce::File activeDirectory();

    explicit BassProfileStore(juce::File directory = defaultDirectory());

    const juce::File& getDirectory() const noexcept { return directory; }

    // Every readable profile, sorted by name. Unreadable files are skipped and listed in getSkippedFiles().
    juce::Array<BassProfile> list();
    const juce::StringArray& getSkippedFiles() const noexcept { return skipped; }

    // Creates and saves a new uncalibrated profile; returns it (id empty on failure).
    BassProfile create(const juce::String& name, Pickups pickups);
    juce::Result save(const BassProfile& profile);
    // Empty optional-like: returns false if there is no readable profile with that id.
    bool load(const juce::String& id, BassProfile& out) const;
    juce::Result rename(const juce::String& id, const juce::String& newName);
    // Deletes the profile and its snippet; clears the selection if it was selected.
    juce::Result remove(const juce::String& id);

    juce::Result select(const juce::String& id);
    // N14b: no profile selected (uncalibrated).
    juce::Result clearSelection();
    // N14b: the selection file (for change detection).
    juce::File getSelectionFile() const;
    juce::String getSelectedId() const;
    // The selected profile, or BassProfile::uncalibrated() if none is selected or it can't be read.
    BassProfile getSelected() const;

    // Loudest-note snippet as a 32-bit float WAV next to the profile; sets profile.snippet (caller saves the profile).
    juce::Result saveSnippet(BassProfile& profile, const std::vector<float>& samples, double sampleRate);
    bool loadSnippet(const BassProfile& profile, std::vector<float>& samples, double& sampleRate) const;

    // Test hook: when set, called with the temp file after its contents are written and before the rename; returning
    // false simulates a failure at that point (disk full, crash).
    std::function<bool(const juce::File& temp)> beforeCommitForTesting;

    // Atomic write: temp file in the same folder, then rename over the target.
    juce::Result writeAtomically(const juce::File& target, const juce::MemoryBlock& data);

    static juce::String sanitiseName(const juce::String& name);
    juce::File fileFor(const juce::String& id) const { return directory.getChildFile(id + ".json"); }

private:
    static bool isValidId(const juce::String& id);

    juce::File directory;
    juce::StringArray skipped;
};
} // namespace umbriel::state
