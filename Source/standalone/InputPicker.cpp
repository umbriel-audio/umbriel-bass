// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "InputPicker.h"

namespace umbriel::standalone
{
juce::StringArray InputPicker::itemsFor(const juce::StringArray& channelNames)
{
    juce::StringArray items;
    for (int i = 0; i < channelNames.size(); ++i)
    {
        auto item = "Input " + juce::String(i + 1);
        const auto name = channelNames[i].trim();
        // Drivers often name channels "Input 1" or "1" already; only add a name that says something more.
        if (name.isNotEmpty() && !name.equalsIgnoreCase(item) && name != juce::String(i + 1))
            item << " (" << name << ")";
        items.add(item);
    }
    return items;
}

int InputPicker::selectedChannel(const juce::AudioDeviceManager::AudioDeviceSetup& setup, int numChannels)
{
    if (numChannels <= 0)
        return -1;
    if (setup.useDefaultInputChannels)
        return 0;
    const int lowest = setup.inputChannels.findNextSetBit(0);
    return lowest >= 0 && lowest < numChannels ? lowest : -1;
}

bool InputPicker::select(juce::AudioDeviceManager::AudioDeviceSetup& setup, int channel, int numChannels)
{
    if (!juce::isPositiveAndBelow(channel, numChannels))
        return false;
    setup.useDefaultInputChannels = false;
    setup.inputChannels.clear();
    setup.inputChannels.setBit(channel);
    return true;
}

int InputPicker::savedChannel(const juce::XmlElement& deviceSetup)
{
    if (!deviceSetup.hasAttribute("audioDeviceInChans"))
        return -1;
    juce::BigInteger mask;
    mask.parseString(deviceSetup.getStringAttribute("audioDeviceInChans"), 2);
    return mask.findNextSetBit(0);
}

bool SilenceWatcher::update(double level, bool deviceRunning, juce::int64 nowMs)
{
    if (!deviceRunning)
    {
        quietSinceMs.reset();
        shown = false;
        return shown;
    }
    if (juce::Decibels::gainToDecibels(level, -200.0) > thresholdDb)
    {
        quietSinceMs.reset();
        shown = false;
        return shown;
    }
    if (!quietSinceMs.has_value())
        quietSinceMs = nowMs;
    shown = nowMs - *quietSinceMs >= quietForMs;
    return shown;
}
} // namespace umbriel::standalone
