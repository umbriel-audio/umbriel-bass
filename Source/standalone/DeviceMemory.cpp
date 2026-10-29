// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "DeviceMemory.h"

#include <cmath>

namespace umbriel::standalone
{
namespace
{
juce::String describe(const DeviceChoice& choice)
{
    const auto name = choice.output.isNotEmpty() ? choice.output : choice.input;
    if (name.isEmpty())
        return choice.type.isNotEmpty() ? choice.type : juce::String("the saved device");
    return "\"" + name + "\"" + (choice.type.isNotEmpty() ? " (" + choice.type + ")" : juce::String());
}

const juce::String settingsHint = "Pick a device in Options > Audio/MIDI Settings.";
} // namespace

DeviceChoice DeviceChoice::fromXml(const juce::XmlElement& xml)
{
    DeviceChoice choice;
    if (!xml.hasTagName("DEVICESETUP"))
        return choice;

    choice.type = xml.getStringAttribute("deviceType");
    if (const auto both = xml.getStringAttribute("audioDeviceName"); both.isNotEmpty())
        choice.input = choice.output = both;
    else
    {
        choice.input = xml.getStringAttribute("audioInputDeviceName");
        choice.output = xml.getStringAttribute("audioOutputDeviceName");
    }
    choice.sampleRate = xml.getDoubleAttribute("audioDeviceRate", 0.0);
    choice.bufferSize = xml.getIntAttribute("audioDeviceBufferSize", 0);
    return choice;
}

std::unique_ptr<juce::XmlElement> DeviceChoice::toXml() const
{
    auto xml = std::make_unique<juce::XmlElement>("DEVICESETUP");
    xml->setAttribute("deviceType", type);
    xml->setAttribute("audioOutputDeviceName", output);
    xml->setAttribute("audioInputDeviceName", input);
    if (sampleRate > 0.0)
        xml->setAttribute("audioDeviceRate", sampleRate);
    if (bufferSize > 0)
        xml->setAttribute("audioDeviceBufferSize", bufferSize);
    return xml;
}

bool DeviceChoice::sameDevice(const DeviceChoice& other) const noexcept
{
    // An empty saved type means "any type that has these devices", as AudioDeviceManager treats it.
    return (type.isEmpty() || other.type.isEmpty() || type == other.type) && input == other.input
        && output == other.output;
}

DeviceAssessment assessDeviceRestore(const juce::XmlElement* saved, const DeviceChoice& actual, bool actualOpen)
{
    DeviceAssessment result;
    const auto wanted = saved != nullptr ? DeviceChoice::fromXml(*saved) : DeviceChoice {};

    if (!actualOpen)
    {
        result.outcome = DeviceAssessment::Outcome::noDevice;
        result.notice = (wanted.isEmpty() ? juce::String("No audio device could be opened, so there's no sound. ")
                                          : "Couldn't open " + describe(wanted)
                                                + " or any other audio device, so there's no sound. ")
                      + settingsHint;
        return result;
    }

    if (wanted.isEmpty())
        return result; // first launch: JUCE's default device

    if (!wanted.sameDevice(actual))
    {
        result.outcome = DeviceAssessment::Outcome::fellBack;
        result.notice = describe(wanted) + " wasn't found, so Umbriel Bass is using " + describe(actual)
                      + ". Reconnect it and restart, or " + settingsHint.substring(0, 1).toLowerCase()
                      + settingsHint.substring(1);
        return result;
    }

    result.outcome = DeviceAssessment::Outcome::restored;
    juce::StringArray changes;
    if (wanted.sampleRate > 0.0 && actual.sampleRate > 0.0 && std::abs(wanted.sampleRate - actual.sampleRate) > 0.5)
        changes.add(juce::String(juce::roundToInt(actual.sampleRate)) + " Hz instead of "
                    + juce::String(juce::roundToInt(wanted.sampleRate)) + " Hz");
    if (wanted.bufferSize > 0 && actual.bufferSize > 0 && wanted.bufferSize != actual.bufferSize)
        changes.add(juce::String(actual.bufferSize) + " samples instead of " + juce::String(wanted.bufferSize));
    if (!changes.isEmpty())
        result.notice = describe(actual) + " is running at " + changes.joinIntoString(" and ")
                      + ": it doesn't support the saved setting.";
    return result;
}
} // namespace umbriel::standalone
