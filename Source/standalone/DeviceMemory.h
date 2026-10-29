// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <memory>

#include <juce_core/juce_core.h>

// Standalone device memory (market G1: "remembers device and buffer; ASIO + WASAPI").
//
// JUCE's AudioDeviceManager already stores the chosen device as DEVICESETUP XML (device type, input/output device,
// sample rate, buffer size) and, given that XML, reopens it or falls back to the default device when it's missing. It
// keeps the player's choice through a fallback until they pick another device, so plugging the interface back in
// restores it next launch. What it doesn't do is tell anyone: this compares what was asked for with what opened, so
// the app can say so instead of leaving the player to guess why the sound came out of the laptop speakers.
namespace umbriel::standalone
{
// One audio device choice, as JUCE's DEVICESETUP XML records it.
struct DeviceChoice
{
    juce::String type;   // "ASIO", "Windows Audio", "Windows Audio (Exclusive Mode)", ...
    juce::String input;  // input device name; empty for none
    juce::String output; // output device name
    double sampleRate = 0.0; // 0: device default
    int bufferSize = 0;      // 0: device default

    // Reads the attributes JUCE's AudioDeviceManager writes (and accepts "audioDeviceName" for both directions, as
    // JUCE does). Empty if the element isn't a DEVICESETUP.
    static DeviceChoice fromXml(const juce::XmlElement& xml);
    // The same attribute names, so AudioDeviceManager::initialise accepts the result.
    std::unique_ptr<juce::XmlElement> toXml() const;

    bool isEmpty() const noexcept { return type.isEmpty() && input.isEmpty() && output.isEmpty(); }
    bool sameDevice(const DeviceChoice& other) const noexcept;
};

struct DeviceAssessment
{
    enum class Outcome
    {
        firstLaunch, // nothing saved: JUCE picked the default device
        restored,    // the saved device opened (rate or buffer may have been adjusted; see notice)
        fellBack,    // the saved device is missing or failed: another device is playing
        noDevice,    // nothing could be opened
    };

    Outcome outcome = Outcome::firstLaunch;
    juce::String notice; // a readable notice for the player, or empty for none
};

// saved: the DEVICESETUP the app had stored (null on first launch). actual: what is open now; actualOpen: whether a
// device is running at all.
DeviceAssessment assessDeviceRestore(const juce::XmlElement* saved, const DeviceChoice& actual, bool actualOpen);
} // namespace umbriel::standalone
