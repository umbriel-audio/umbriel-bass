// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <array>
#include <cmath>

#include <juce_core/juce_core.h>

// The one registry of host-visible parameters. Hosts and saved sessions identify parameters by ID, so:
// IDs are never renamed, removed or reused; new parameters are appended with a new version hint; ranges change
// only with a state migration. Tests/fixtures/state/param-registry-v1.txt is a checked-in snapshot of this table
// and the "Parameter registry matches snapshot" test fails on any difference.
namespace umbriel::params
{
enum class Kind
{
    floating, // value in `unit`
    boolean,  // 0 or 1
    choice    // index into `choices`
};

struct Spec
{
    const char* id;
    int versionHint; // JUCE ParameterID version hint (VST3/AU parameter ordering)
    const char* name;
    Kind kind;
    float minValue, maxValue, step; // physical units; boolean/choice use 0..1 / 0..N-1, step 1
    float defaultValue;
    const char* unit;    // "" when unitless
    const char* choices; // '|'-separated choice names, kind == choice only
};

inline constexpr const char* input = "input";
inline constexpr const char* output = "output";
inline constexpr const char* normalize = "normalize";
inline constexpr const char* quality = "quality";
inline constexpr const char* irEnabled = "irEnabled";

inline constexpr int qualityFull = 0;

// Append only.
inline constexpr std::array<Spec, 5> registry { {
    { input, 1, "Input", Kind::floating, -24.0f, 24.0f, 0.1f, 0.0f, "dB", "" },
    { output, 1, "Output", Kind::floating, -40.0f, 12.0f, 0.1f, 0.0f, "dB", "" },
    { normalize, 1, "Normalize", Kind::boolean, 0.0f, 1.0f, 1.0f, 1.0f, "", "" },
    { quality, 1, "Quality", Kind::choice, 0.0f, 1.0f, 1.0f, (float) qualityFull, "", "Full|Lite" },
    { irEnabled, 1, "Cab IR", Kind::boolean, 0.0f, 1.0f, 1.0f, 1.0f, "", "" },
} };

inline const Spec* find(juce::StringRef id)
{
    for (const auto& spec : registry)
        if (id == juce::StringRef(spec.id))
            return &spec;
    return nullptr;
}

inline juce::StringArray choiceNames(const Spec& spec)
{
    return juce::StringArray::fromTokens(spec.choices, "|", "");
}

// Brings an untrusted physical value into the parameter's range: non-finite values give the default, booleans and
// choices snap to whole steps.
inline float sanitise(const Spec& spec, double value)
{
    if (!std::isfinite(value))
        return spec.defaultValue;
    auto v = (float) juce::jlimit((double) spec.minValue, (double) spec.maxValue, value);
    if (spec.kind != Kind::floating)
        v = (float) juce::roundToInt(v);
    return v;
}

// One line per parameter; the format of the checked-in snapshot.
inline juce::String describeRegistry()
{
    const auto kindName = [](Kind kind)
    { return kind == Kind::floating ? "float" : kind == Kind::boolean ? "bool" : "choice"; };

    juce::String text;
    for (const auto& spec : registry)
    {
        text << spec.id << " v" << spec.versionHint << " " << kindName(spec.kind) << " \"" << spec.name << "\""
             << " range=[" << juce::String(spec.minValue, 3) << ", " << juce::String(spec.maxValue, 3) << "]"
             << " step=" << juce::String(spec.step, 3) << " default=" << juce::String(spec.defaultValue, 3)
             << " unit=\"" << spec.unit << "\"";
        if (spec.kind == Kind::choice)
            text << " choices=\"" << spec.choices << "\"";
        text << "\n";
    }
    return text;
}
} // namespace umbriel::params
