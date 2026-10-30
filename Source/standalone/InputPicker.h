// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <optional>

#include <juce_audio_devices/juce_audio_devices.h>

// The standalone's input picker and its "no signal on this input" hint, as plain classes the window uses and the
// tests drive headlessly.
//
// The plugin has one (mono) input. JUCE opens the device's first input channel by default, so a bass plugged into
// input 2 of an interface was silent. The picker lists the current device's input channels ("Input 1", "Input 2",
// ...) and selects exactly one; the choice goes into the device setup (AudioDeviceSetup::inputChannels with
// useDefaultInputChannels off), which JUCE saves with the rest of the device setup ("audioDeviceInChans") and restores
// at launch.
namespace umbriel::standalone
{
class InputPicker
{
public:
    // One entry per input channel of the open device: "Input 1", or "Input 1 (Hi-Z)" when the driver names it.
    static juce::StringArray itemsFor(const juce::StringArray& channelNames);
    // The channel the plugin hears: the lowest active input channel, or -1 when none is active. A setup that uses the
    // default channels plays the first channel.
    static int selectedChannel(const juce::AudioDeviceManager::AudioDeviceSetup& setup, int numChannels);
    // Selects exactly `channel` (0-based) as the setup's input. Returns false (setup unchanged) when out of range.
    static bool select(juce::AudioDeviceManager::AudioDeviceSetup& setup, int channel, int numChannels);
    // The selected channel recorded in a saved DEVICESETUP ("audioDeviceInChans", a binary mask written lowest
    // channel last), or -1 when it records none (JUCE's default channels).
    static int savedChannel(const juce::XmlElement& deviceSetup);
};

// Decides when to show "no signal on this input": after `quietForMs` of input below `thresholdDb` while a device is
// running. Any signal above the threshold hides it at once; stopping the device or changing the input restarts the
// wait.
class SilenceWatcher
{
public:
    static constexpr double defaultThresholdDb = -60.0;
    static constexpr juce::int64 defaultQuietForMs = 4000;

    explicit SilenceWatcher(double thresholdDb = defaultThresholdDb, juce::int64 quietForMs = defaultQuietForMs)
        : thresholdDb(thresholdDb), quietForMs(quietForMs)
    {
    }

    // level: the input's current level (linear, 0..1); returns whether the hint should show.
    bool update(double level, bool deviceRunning, juce::int64 nowMs);
    // The input changed: start waiting again.
    void reset() noexcept { quietSinceMs.reset(); }
    bool isHintShown() const noexcept { return shown; }

    static juce::String hintFor(int channel) { return "No signal on Input " + juce::String(channel + 1) + ": is your bass on another input?"; }

private:
    double thresholdDb;
    juce::int64 quietForMs;
    std::optional<juce::int64> quietSinceMs;
    bool shown = false;
};
} // namespace umbriel::standalone
