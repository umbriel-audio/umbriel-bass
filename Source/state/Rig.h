// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <juce_core/juce_core.h>

#include "SessionState.h"

// Rig files: shareable, human-diffable JSON presets.
//
//   { "format": "umbriel-bass-rig", "version": 1,
//     "name": "Studio DI", "category": "DI", "description": "...",                  (N23; optional)
//     "params": { "input": 6.0, "normalize": false, "quality": "Lite", ... },   physical units, keyed by registry ID
//     "slots": { "amp": { "source": "file", "sha256": "...", "fileHint": "A2.nam", "title": "..." },
//                "cab": { "source": "none" } },
//     "credits": [ ... ] }
//
// N23 additions (additive, so the version stays 1): top-level name/category/description, and per slot the
// TONE3000 ids `toneId` / `modelId` (written only when non-zero) and `creator` (written only when set); a slot's
// source is "file", "tone3000" or "none".
//
// Forward compatibility: keys this build doesn't know are kept and written back unchanged; missing keys take their
// defaults; out-of-range values are clamped. `version` changes only for semantic breaks, so a newer version is
// rejected rather than misread. Rigs reference models by hash and never carry model bytes: long strings anywhere
// in the document are rejected. Message thread only.
namespace umbriel::state
{
namespace rigSources
{
inline constexpr const char* file = "file";
inline constexpr const char* tone3000 = "tone3000";
inline constexpr const char* none = "none";
} // namespace rigSources

struct RigSlot
{
    juce::String source = rigSources::none; // "file", "tone3000" or "none" (unknown values are kept)
    juce::String sha256, fileHint, title;
    juce::int64 toneId = 0, modelId = 0; // TONE3000 ids (0: not from TONE3000)
    juce::String creator;

    // Whether the slot refers to a model at all ("none", or no hash: nothing to load).
    bool refersToModel() const { return source != rigSources::none && sha256.isNotEmpty(); }
};

// N23: parameters that belong to the player and the moment, not the sound: a rig neither applies nor carries them
// (applyRig() leaves them as they are; captureRig() writes their defaults). Input trim is the player's level into
// the plugin, Quality a CPU choice, the tuner settings and the mutes are performance states, Comp SC Listen is an
// audition, and Safe DI and True DI are the two bypasses (15 §4.10): an engaged emergency bypass survives a rig switch.
inline constexpr std::array<const char*, 8> perPlayerParameters { params::input,      params::quality,
                                                                  params::tunerMute,  params::tunerReference,
                                                                  params::outputMute, params::compScListen,
                                                                  params::safeDi,     params::trueDi };
bool isRigParameter(size_t registryIndex);

struct Rig
{
    static constexpr const char* formatName = "umbriel-bass-rig";
    static constexpr int formatVersion = 1;
    // Longer strings are taken as embedded data (e.g. base64 model bytes).
    static constexpr int maxStringLength = 4096;

    juce::String name, category, description; // N23
    ParamValues params = defaultParamValues();
    std::array<RigSlot, numSlots> slots;
    juce::Array<juce::var> credits;

    // Parses a rig, replacing this one on success. On failure this rig is unchanged.
    juce::Result parse(const juce::String& json);
    // Writes the rig, including any unknown keys from the parsed document.
    juce::String toJson() const;

private:
    juce::var document; // the parsed document, for preserving unknown keys
};
} // namespace umbriel::state
