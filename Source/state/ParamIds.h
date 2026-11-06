// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <array>
#include <cmath>
#include <string_view>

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
    // NormalisableRange skew (floating only). Hosts store automation normalised, so it is frozen like the range.
    float skew = 1.0f;
};

inline constexpr const char* input = "input";
inline constexpr const char* output = "output";
inline constexpr const char* normalize = "normalize";
inline constexpr const char* quality = "quality";
inline constexpr const char* irEnabled = "irEnabled";

// Default signal path (N10, version hint 2).
inline constexpr const char* subHpf = "subHpf";
inline constexpr const char* compOn = "compOn";
inline constexpr const char* compAmount = "compAmount";
inline constexpr const char* compStyle = "compStyle";
inline constexpr const char* compMix = "compMix";
inline constexpr const char* compLowGuard = "compLowGuard";
inline constexpr const char* compLowGuardHz = "compLowGuardHz";
inline constexpr const char* compRatio = "compRatio";
inline constexpr const char* compKnee = "compKnee";
inline constexpr const char* compAttack = "compAttack";
inline constexpr const char* compRelease = "compRelease";
inline constexpr const char* compAutoRelease = "compAutoRelease";
inline constexpr const char* compScListen = "compScListen";
inline constexpr const char* compAutoGain = "compAutoGain";
inline constexpr const char* compOutput = "compOutput";
inline constexpr const char* eqOn = "eqOn";
inline constexpr const char* eqBass = "eqBass";
inline constexpr const char* eqBassFreq = "eqBassFreq";
inline constexpr const char* eqLowMid = "eqLowMid";
inline constexpr const char* eqLowMidFreq = "eqLowMidFreq";
inline constexpr const char* eqLowMidQ = "eqLowMidQ";
inline constexpr const char* eqHighMid = "eqHighMid";
inline constexpr const char* eqHighMidFreq = "eqHighMidFreq";
inline constexpr const char* eqHighMidQ = "eqHighMidQ";
inline constexpr const char* eqTreble = "eqTreble";
inline constexpr const char* gateOn = "gateOn";
inline constexpr const char* gateThreshold = "gateThreshold";
inline constexpr const char* gateHysteresis = "gateHysteresis";
inline constexpr const char* gateRelease = "gateRelease";
inline constexpr const char* gateRange = "gateRange";
inline constexpr const char* limiterOn = "limiterOn";
inline constexpr const char* outputMute = "outputMute";
inline constexpr const char* tunerMute = "tunerMute";
inline constexpr const char* tunerReference = "tunerReference";
inline constexpr const char* safeDi = "safeDi";

// Split amp and True DI (N11, version hint 3; 15 §4.3, §4.4, §4.10).
inline constexpr const char* splitFreq = "splitFreq";
inline constexpr const char* splitSlope = "splitSlope";
inline constexpr const char* splitOverlap = "splitOverlap";
inline constexpr const char* cleanLevel = "cleanLevel";
inline constexpr const char* ampLevel = "ampLevel";
inline constexpr const char* lowGlue = "lowGlue";
inline constexpr const char* drive = "drive";
inline constexpr const char* grunt = "grunt";
inline constexpr const char* attack = "attack";
inline constexpr const char* cabPlacement = "cabPlacement";
inline constexpr const char* fizzAuto = "fizzAuto";
inline constexpr const char* fizzFreq = "fizzFreq";
inline constexpr const char* trueDi = "trueDi";

// Modes and Level lock (N11b, version hint 4; 15 §3, §4.3, §6).
inline constexpr const char* mode = "mode";
inline constexpr const char* blend = "blend";
inline constexpr const char* levelLock = "levelLock";
inline constexpr const char* cleanLpf = "cleanLpf";
inline constexpr const char* ampHpf = "ampHpf";

// Auto-align's manual Phase controls (N13, version hint 5; 15 §4.3): each Auto or Manual over the fitted correction.
inline constexpr const char* alignPolarity = "alignPolarity";
inline constexpr const char* alignRotateAuto = "alignRotateAuto";
inline constexpr const char* alignRotate = "alignRotate";
inline constexpr const char* alignDelayAuto = "alignDelayAuto";
inline constexpr const char* alignDelay = "alignDelay";

// Envelope filter and Translate (N33W, version hint 6; 15 §4.9, §4.11; 16 §5). The simple layer first, then the
// envelope filter's advanced controls (16 §5.2), then Translate. Phone preview and the Listen row are not parameters.
inline constexpr const char* envOn = "envOn";
inline constexpr const char* envSound = "envSound";
inline constexpr const char* envSweep = "envSweep";
inline constexpr const char* envCutoff = "envCutoff";
inline constexpr const char* envResonance = "envResonance";
inline constexpr const char* envMix = "envMix";
inline constexpr const char* envVoice = "envVoice";
inline constexpr const char* envPoles = "envPoles";
inline constexpr const char* envResponse = "envResponse";
inline constexpr const char* envAttack = "envAttack";
inline constexpr const char* envRelease = "envRelease";
inline constexpr const char* envDirection = "envDirection";
inline constexpr const char* envSensitivity = "envSensitivity";
inline constexpr const char* envCurve = "envCurve";
inline constexpr const char* envDetector = "envDetector";
inline constexpr const char* envDetectorHpf = "envDetectorHpf";
inline constexpr const char* envSaturation = "envSaturation";
inline constexpr const char* envBassKeep = "envBassKeep";
inline constexpr const char* envOutput = "envOutput";
inline constexpr const char* translateAmount = "translateAmount";
inline constexpr const char* translateRange = "translateRange";
inline constexpr const char* translateCharacter = "translateCharacter";

inline constexpr int qualityFull = 0;
// Sub HPF choices, in Hz.
inline constexpr std::array<float, 4> subHpfHz { 20.0f, 24.0f, 30.0f, 35.0f };
// compRatio at or above this is infinity ("Limit"); the range ends at 21.
inline constexpr float compRatioInfinity = 20.95f;
// Clean / Amp level at or below this is -inf (silent); the range ends at -37 dB, so -36..+12 dB plus -inf.
inline constexpr float bandLevelMinusInfinity = -36.95f;
// Manual Fizz at or above this is off (the range ends at 20 kHz); Fizz Auto ignores fizzFreq.
inline constexpr float fizzOffHz = 20000.0f;
// Mode choices, in order (engine::Mode). Init is DI (15 §6).
inline constexpr int modeSplit = 0, modeBlend = 1, modeAmp = 2, modeDi = 3;
// alignPolarity choices, in order (autoalign::Manual::polarity).
inline constexpr int alignPolarityAuto = 0, alignPolarityNormal = 1, alignPolarityInverted = 2;
// Clean LPF above this is Off (the range ends at 1050 Hz, so Off plus 60-1000 Hz); Amp HPF below this is Off (the
// range starts at 25 Hz, so Off plus 30-500 Hz). Both act in Blend mode only.
inline constexpr float cleanLpfOffHz = 1000.5f;
inline constexpr float ampHpfOffHz = 29.5f;
// envSound choices, in order (dsp::envf::Sound). Resonance ends at 8, the 1.0 cap below self-oscillation (16 §5.1:
// 8-10 belong to a later self-oscillate option, which would come with its own parameter or a migration).
inline constexpr int envSoundFunk = 0, envSoundGrowl = 1, envSoundTuba = 2, envSoundSubtle = 3;
// envDetectorHpf below this is Off (the range starts at 19 Hz, so Off plus 20-400 Hz).
inline constexpr float envDetectorHpfOffHz = 19.5f;

inline float bandLevelGain(float db)
{
    return db <= bandLevelMinusInfinity ? 0.0f : std::pow(10.0f, db / 20.0f);
}

// Append only.
inline constexpr std::array<Spec, 85> registry { {
    { input, 1, "Input", Kind::floating, -24.0f, 24.0f, 0.1f, 0.0f, "dB", "" },
    { output, 1, "Output", Kind::floating, -40.0f, 12.0f, 0.1f, 0.0f, "dB", "" },
    { normalize, 1, "Normalize", Kind::boolean, 0.0f, 1.0f, 1.0f, 1.0f, "", "" },
    { quality, 1, "Quality", Kind::choice, 0.0f, 1.0f, 1.0f, (float) qualityFull, "", "Full|Lite" },
    { irEnabled, 1, "Cab IR", Kind::boolean, 0.0f, 1.0f, 1.0f, 1.0f, "", "" },
    // ---- N10: default signal path (15 §2, §4.2, §4.4, §4.6-§4.8, §4.10; defaults §6) ----
    { subHpf, 2, "Sub HPF", Kind::choice, 0.0f, 3.0f, 1.0f, 1.0f, "", "20 Hz|24 Hz|30 Hz|35 Hz" },
    { compOn, 2, "Comp", Kind::boolean, 0.0f, 1.0f, 1.0f, 0.0f, "", "" },
    { compAmount, 2, "Comp Amount", Kind::floating, 0.0f, 20.0f, 0.1f, 6.0f, "dB", "" },
    { compStyle, 2, "Comp Style", Kind::choice, 0.0f, 2.0f, 1.0f, 0.0f, "", "Smooth|Punch|Clean" },
    { compMix, 2, "Comp Mix", Kind::floating, 0.0f, 100.0f, 1.0f, 100.0f, "%", "" },
    { compLowGuard, 2, "Comp Low Guard", Kind::boolean, 0.0f, 1.0f, 1.0f, 1.0f, "", "" },
    { compLowGuardHz, 2, "Comp Low Guard Freq", Kind::floating, 20.0f, 400.0f, 1.0f, 80.0f, "Hz", "", 0.4f },
    { compRatio, 2, "Comp Ratio", Kind::floating, 1.0f, 21.0f, 0.1f, 3.0f, ":1", "", 0.365f },
    { compKnee, 2, "Comp Knee", Kind::floating, 0.0f, 18.0f, 0.1f, 12.0f, "dB", "" },
    { compAttack, 2, "Comp Attack", Kind::floating, 0.1f, 100.0f, 0.01f, 10.0f, "ms", "", 0.3f },
    { compRelease, 2, "Comp Release", Kind::floating, 30.0f, 2000.0f, 1.0f, 100.0f, "ms", "", 0.3f },
    { compAutoRelease, 2, "Comp Auto Release", Kind::boolean, 0.0f, 1.0f, 1.0f, 1.0f, "", "" },
    { compScListen, 2, "Comp SC Listen", Kind::boolean, 0.0f, 1.0f, 1.0f, 0.0f, "", "" },
    { compAutoGain, 2, "Comp Auto Gain", Kind::boolean, 0.0f, 1.0f, 1.0f, 1.0f, "", "" },
    { compOutput, 2, "Comp Output", Kind::floating, -12.0f, 12.0f, 0.1f, 0.0f, "dB", "" },
    { eqOn, 2, "EQ", Kind::boolean, 0.0f, 1.0f, 1.0f, 1.0f, "", "" },
    { eqBass, 2, "EQ Bass", Kind::floating, -15.0f, 15.0f, 0.1f, 0.0f, "dB", "" },
    { eqBassFreq, 2, "EQ Bass Freq", Kind::choice, 0.0f, 2.0f, 1.0f, 1.0f, "", "40 Hz|80 Hz|100 Hz" },
    { eqLowMid, 2, "EQ Low-Mid", Kind::floating, -15.0f, 15.0f, 0.1f, 0.0f, "dB", "" },
    { eqLowMidFreq, 2, "EQ Low-Mid Freq", Kind::floating, 150.0f, 1000.0f, 1.0f, 400.0f, "Hz", "", 0.566f },
    { eqLowMidQ, 2, "EQ Low-Mid Q", Kind::floating, 0.5f, 4.0f, 0.01f, 0.7f, "", "", 0.356f },
    { eqHighMid, 2, "EQ High-Mid", Kind::floating, -15.0f, 15.0f, 0.1f, 0.0f, "dB", "" },
    { eqHighMidFreq, 2, "EQ High-Mid Freq", Kind::floating, 500.0f, 4000.0f, 1.0f, 1500.0f, "Hz", "", 0.553f },
    { eqHighMidQ, 2, "EQ High-Mid Q", Kind::floating, 0.5f, 4.0f, 0.01f, 0.7f, "", "", 0.356f },
    { eqTreble, 2, "EQ Treble", Kind::floating, -15.0f, 15.0f, 0.1f, 0.0f, "dB", "" },
    { gateOn, 2, "Gate", Kind::boolean, 0.0f, 1.0f, 1.0f, 0.0f, "", "" },
    { gateThreshold, 2, "Gate Threshold", Kind::floating, -96.0f, 0.0f, 0.1f, -60.0f, "dB", "" },
    { gateHysteresis, 2, "Gate Hysteresis", Kind::floating, 0.0f, 24.0f, 0.1f, 6.0f, "dB", "" },
    { gateRelease, 2, "Gate Release", Kind::floating, 100.0f, 4000.0f, 1.0f, 250.0f, "ms", "", 0.3f },
    { gateRange, 2, "Gate Range", Kind::floating, -96.0f, 0.0f, 0.1f, -80.0f, "dB", "" },
    { limiterOn, 2, "Limiter", Kind::boolean, 0.0f, 1.0f, 1.0f, 1.0f, "", "" },
    { outputMute, 2, "Mute", Kind::boolean, 0.0f, 1.0f, 1.0f, 0.0f, "", "" },
    { tunerMute, 2, "Tuner Mute", Kind::boolean, 0.0f, 1.0f, 1.0f, 0.0f, "", "" },
    { tunerReference, 2, "Tuner Reference A4", Kind::floating, 400.0f, 480.0f, 0.1f, 440.0f, "Hz", "" },
    { safeDi, 2, "Safe DI", Kind::boolean, 0.0f, 1.0f, 1.0f, 0.0f, "", "" },
    // ---- N11: split amp and True DI (15 §4.3, §4.4, §4.10; defaults §6) ----
    { splitFreq, 3, "Split", Kind::floating, 50.0f, 1000.0f, 1.0f, 150.0f, "Hz", "", 0.408f },
    { splitSlope, 3, "Split Slope", Kind::choice, 0.0f, 1.0f, 1.0f, 1.0f, "", "LR2|LR4" },
    { splitOverlap, 3, "Split Overlap", Kind::floating, -1.0f, 1.0f, 0.01f, 0.0f, "oct", "" },
    { cleanLevel, 3, "Clean Level", Kind::floating, -37.0f, 12.0f, 0.1f, 0.0f, "dB", "" },
    { ampLevel, 3, "Amp Level", Kind::floating, -37.0f, 12.0f, 0.1f, 0.0f, "dB", "" },
    { lowGlue, 3, "Low Glue", Kind::floating, 0.0f, 100.0f, 1.0f, 30.0f, "%", "" },
    { drive, 3, "Drive", Kind::floating, -24.0f, 24.0f, 0.1f, 0.0f, "dB", "" },
    { grunt, 3, "Grunt", Kind::floating, -6.0f, 9.0f, 0.1f, 0.0f, "dB", "" },
    { attack, 3, "Attack", Kind::floating, -6.0f, 9.0f, 0.1f, 0.0f, "dB", "" },
    { cabPlacement, 3, "Cab Placement", Kind::choice, 0.0f, 1.0f, 1.0f, 0.0f, "", "High band|Whole rig" },
    { fizzAuto, 3, "Fizz Auto", Kind::boolean, 0.0f, 1.0f, 1.0f, 1.0f, "", "" },
    { fizzFreq, 3, "Fizz", Kind::floating, 2000.0f, 20000.0f, 1.0f, 5500.0f, "Hz", "", 0.486f },
    { trueDi, 3, "True DI", Kind::boolean, 0.0f, 1.0f, 1.0f, 0.0f, "", "" },
    // ---- N11b: modes and Level lock (15 §3, §4.3; defaults §6) ----
    { mode, 4, "Mode", Kind::choice, 0.0f, 3.0f, 1.0f, (float) modeDi, "", "Split|Blend|Amp|DI" },
    { blend, 4, "Blend", Kind::floating, 0.0f, 100.0f, 0.1f, 50.0f, "%", "" },
    { levelLock, 4, "Level Lock", Kind::boolean, 0.0f, 1.0f, 1.0f, 1.0f, "", "" },
    { cleanLpf, 4, "Clean LPF", Kind::floating, 60.0f, 1050.0f, 1.0f, 1050.0f, "Hz", "", 0.42f },
    { ampHpf, 4, "Amp HPF", Kind::floating, 25.0f, 500.0f, 1.0f, 25.0f, "Hz", "", 0.4f },
    // ---- N13: auto-align's Phase controls (15 §4.3) ----
    { alignPolarity, 5, "Phase Polarity", Kind::choice, 0.0f, 2.0f, 1.0f, (float) alignPolarityAuto, "", "Auto|Normal|Inverted" },
    { alignRotateAuto, 5, "Phase Rotate Auto", Kind::boolean, 0.0f, 1.0f, 1.0f, 1.0f, "", "" },
    { alignRotate, 5, "Phase Rotate", Kind::floating, 0.0f, 360.0f, 0.01f, 0.0f, "deg", "" },
    { alignDelayAuto, 5, "Fine Delay Auto", Kind::boolean, 0.0f, 1.0f, 1.0f, 1.0f, "", "" },
    { alignDelay, 5, "Fine Delay", Kind::floating, 0.0f, 2.0f, 0.001f, 0.0f, "ms", "" },
    // ---- N33W: envelope filter (16 §5; defaults = Funk) and Translate (15 §4.9) ----
    { envOn, 6, "Env Filter", Kind::boolean, 0.0f, 1.0f, 1.0f, 0.0f, "", "" },
    { envSound, 6, "Env Sound", Kind::choice, 0.0f, 3.0f, 1.0f, (float) envSoundFunk, "", "Funk|Growl|Tuba|Subtle" },
    { envSweep, 6, "Env Sweep", Kind::floating, 0.0f, 5.0f, 0.01f, 3.0f, "oct", "" },
    { envCutoff, 6, "Env Cutoff", Kind::floating, 30.0f, 12000.0f, 1.0f, 300.0f, "Hz", "", 0.23f },
    { envResonance, 6, "Env Resonance", Kind::floating, 0.0f, 8.0f, 0.01f, 7.0f, "", "" },
    { envMix, 6, "Env Mix", Kind::floating, 0.0f, 100.0f, 1.0f, 60.0f, "%", "" },
    { envVoice, 6, "Env Voicing", Kind::choice, 0.0f, 1.0f, 1.0f, 1.0f, "", "Low-pass|Band-pass" },
    { envPoles, 6, "Env Slope", Kind::choice, 0.0f, 1.0f, 1.0f, 1.0f, "", "Deep|Bright" },
    { envResponse, 6, "Env Envelope", Kind::choice, 0.0f, 2.0f, 1.0f, 1.0f, "", "Smooth|Fast|Manual" },
    { envAttack, 6, "Env Attack", Kind::floating, 0.3f, 50.0f, 0.01f, 0.7f, "ms", "", 0.3f },
    { envRelease, 6, "Env Release", Kind::floating, 20.0f, 2000.0f, 1.0f, 60.0f, "ms", "", 0.3f },
    { envDirection, 6, "Env Direction", Kind::choice, 0.0f, 1.0f, 1.0f, 0.0f, "", "Up|Down" },
    { envSensitivity, 6, "Env Sensitivity", Kind::floating, -24.0f, 12.0f, 0.1f, 0.0f, "dB", "" },
    { envCurve, 6, "Env Curve", Kind::choice, 0.0f, 1.0f, 1.0f, 0.0f, "", "Classic|Even" },
    { envDetector, 6, "Env Detector", Kind::choice, 0.0f, 1.0f, 1.0f, 0.0f, "", "Your playing|After comp" },
    // Default 60 Hz (was Off, 2026-11-05): the lowest low cut that keeps a pluck on B0..G2 within 16 §7's 0.5 oct
    // sweep spread (Off: Funk 0.50, Growl 0.58). Sessions store every value, so old ones keep theirs.
    { envDetectorHpf, 6, "Env Detector Low Cut", Kind::floating, 19.0f, 400.0f, 1.0f, 60.0f, "Hz", "", 0.4f },
    { envSaturation, 6, "Env Saturation", Kind::floating, 0.0f, 100.0f, 1.0f, 10.0f, "%", "" },
    { envBassKeep, 6, "Env Bass Keep", Kind::floating, 0.0f, 100.0f, 1.0f, 100.0f, "%", "" },
    { envOutput, 6, "Env Output", Kind::floating, -12.0f, 12.0f, 0.1f, 0.0f, "dB", "" },
    { translateAmount, 6, "Translate", Kind::floating, 0.0f, 100.0f, 0.1f, 0.0f, "%", "" },
    { translateRange, 6, "Translate Range", Kind::floating, 600.0f, 4000.0f, 1.0f, 1500.0f, "Hz", "", 0.5f },
    { translateCharacter, 6, "Translate Character", Kind::floating, 0.0f, 100.0f, 1.0f, 50.0f, "%", "" },
} };

// Registry index of an ID, or -1. Constexpr, so lookups by ID compile to constants.
constexpr int indexOf(const char* id)
{
    for (size_t i = 0; i < registry.size(); ++i)
        if (std::string_view(registry[i].id) == std::string_view(id))
            return (int) i;
    return -1;
}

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
        if (spec.skew != 1.0f)
            text << " skew=" << juce::String(spec.skew, 3);
        text << "\n";
    }
    return text;
}
} // namespace umbriel::params
