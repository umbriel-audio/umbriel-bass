// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

// The Standalone offers ASIO on Windows. JUCE only compiles its ASIO backend (with the Steinberg SDK headers it
// bundles) when JUCE_ASIO=1, so these tests fail if that flag goes missing from the tests or the shipped Standalone.

#include <algorithm>

#include <juce_audio_devices/juce_audio_devices.h>

namespace
{
class AsioTests : public juce::UnitTest
{
public:
    AsioTests() : juce::UnitTest("ASIO", "Shipped") {}

    void runTest() override
    {
       #if JUCE_WINDOWS
        beginTest("Audio device types include ASIO");
        {
            // Creating the types doesn't open a device, and ASIO's type exists even with no ASIO driver installed.
            juce::AudioDeviceManager manager;
            juce::StringArray names;
            for (auto* type : manager.getAvailableDeviceTypes())
                names.add(type->getTypeName());
            expect(names.contains("ASIO"), "device types: " + names.joinIntoString(", "));
        }

        beginTest("Shipped Standalone contains JUCE's ASIO backend");
        {
            // The tests compile their own copy of JUCE, so check the shipped binary itself for a string literal
            // that only JUCE's ASIO backend (juce_ASIO_windows.cpp, its driver blacklist) contains.
            const juce::File standalone { UMBRIEL_STANDALONE_PATH };
            juce::MemoryBlock binary;
            expect(standalone.loadFileAsData(binary) && binary.getSize() > 0,
                   "Standalone not found at " + standalone.getFullPathName());

            const char marker[] = "ASIO DirectX Full Duplex";
            const auto* begin = static_cast<const char*>(binary.getData());
            const auto* end = begin + binary.getSize();
            expect(std::search(begin, end, marker, marker + sizeof(marker) - 1) != end,
                   "no ASIO backend in " + standalone.getFullPathName());
        }
       #endif
    }
};

AsioTests asioTests;
} // namespace
