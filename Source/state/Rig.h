// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <juce_core/juce_core.h>

#include "SessionState.h"

// Rig files: shareable, human-diffable JSON presets.
//
//   { "format": "umbriel-bass-rig", "version": 1,
//     "params": { "input": 6.0, "normalize": false, "quality": "Lite", ... },   physical units, keyed by registry ID
//     "slots": { "amp": { "source": "file", "sha256": "...", "fileHint": "A2.nam", "title": "..." },
//                "cab": { "source": "none" } },
//     "credits": [ ... ] }
//
// Forward compatibility: keys this build doesn't know are kept and written back unchanged; missing keys take their
// defaults; out-of-range values are clamped. `version` changes only for semantic breaks, so a newer version is
// rejected rather than misread. Rigs reference models by hash and never carry model bytes: long strings anywhere
// in the document are rejected. Message thread only.
namespace umbriel::state
{
struct RigSlot
{
    juce::String source = "none"; // "file" or "none" (more sources later)
    juce::String sha256, fileHint, title;
};

struct Rig
{
    static constexpr const char* formatName = "umbriel-bass-rig";
    static constexpr int formatVersion = 1;
    // Longer strings are taken as embedded data (e.g. base64 model bytes).
    static constexpr int maxStringLength = 4096;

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
