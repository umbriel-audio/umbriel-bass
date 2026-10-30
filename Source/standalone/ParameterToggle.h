// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <juce_audio_processors/juce_audio_processors.h>

// The standalone window's one-click switches (Safe DI, Tuner Mute) act on the processor's own host parameters, found
// by ID, exactly as a host automating them would: the processor stays the single source of truth and the editor's
// controls follow. Message thread.
namespace umbriel::standalone
{
inline juce::RangedAudioParameter* findParameter(juce::AudioProcessor& processor, const juce::String& id)
{
    for (auto* parameter : processor.getParameters())
        if (auto* ranged = dynamic_cast<juce::RangedAudioParameter*>(parameter); ranged != nullptr
                                                                             && ranged->getParameterID() == id)
            return ranged;
    return nullptr;
}

inline bool isSwitchOn(juce::AudioProcessor& processor, const juce::String& id)
{
    const auto* parameter = findParameter(processor, id);
    return parameter != nullptr && parameter->getValue() > 0.5f;
}

// Flips a boolean parameter as one host gesture. Returns false if the processor has no such parameter.
inline bool toggleSwitch(juce::AudioProcessor& processor, const juce::String& id)
{
    auto* parameter = findParameter(processor, id);
    if (parameter == nullptr)
        return false;
    parameter->beginChangeGesture();
    parameter->setValueNotifyingHost(parameter->getValue() > 0.5f ? 0.0f : 1.0f);
    parameter->endChangeGesture();
    return true;
}

// The title bar's one-click switches, in order. trueDi is disabled while the build has no such parameter.
struct TitleBarSwitch
{
    const char* id;
    const char* text;
    const char* tooltip;
    char shortcut; // with Ctrl (Cmd on macOS)
};
inline constexpr TitleBarSwitch titleBarSwitches[] = {
    { "safeDi", "Safe DI", "Safe DI: bypass Comp and the amp capture (Ctrl+D)", 'd' },
    { "trueDi", "True DI", "True DI: your bass through trim, sub filter and limiter only (Ctrl+I)", 'i' },
    { "tunerMute", "Tuner Mute", "Mute the output while tuning (Ctrl+T)", 't' },
};
} // namespace umbriel::standalone
