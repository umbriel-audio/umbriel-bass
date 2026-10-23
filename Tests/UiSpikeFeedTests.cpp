// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

// UI spike (N17): the audio-thread -> editor sonar feed (Source/spike/SonarFeed.h). Its push is real-time safe (no
// heap operations, an RTSan real-time context on Linux CI), it delivers samples in order while drained, drops and
// counts instead of blocking when the UI stalls, and survives a concurrent producer and consumer.

#include <atomic>
#include <thread>
#include <vector>

#include <juce_core/juce_core.h>

#include "AllocationTracker.h"
#include "spike/SonarFeed.h"

namespace
{
using umbriel::spike::SonarFeed;

class UiSpikeFeedTests : public juce::UnitTest
{
public:
    UiSpikeFeedTests() : juce::UnitTest("UI spike sonar feed", "UiSpike") {}

    void runTest() override
    {
        beginTest("Push is allocation-free, including when the FIFO is full");
        {
            auto feed = std::make_unique<SonarFeed>();
            std::vector<float> block(256, 0.25f);
            // Warm up outside the tracked section, then push 8x the capacity with nothing draining.
            feed->push(block.data(), (int) block.size());
            alloc_tracker::begin();
            for (int i = 0; i < 8 * SonarFeed::capacity / 256; ++i)
                feed->push(block.data(), (int) block.size());
            const int heapOps = alloc_tracker::end();
            expectEquals(heapOps, 0, "SonarFeed::push touched the heap on the audio thread");
            expect(feed->droppedSamples() > 0, "the FIFO should have overflowed (precondition)");
            expectEquals(feed->numReady(), SonarFeed::capacity - 1);
            expectWithinAbsoluteError(feed->takePeak(), 0.25f, 1.0e-6f);
        }

        beginTest("Samples arrive in order while drained; a stalled UI drops and counts");
        {
            auto feed = std::make_unique<SonarFeed>();
            std::vector<float> block(300), out(SonarFeed::capacity);
            float next = 0.0f, expected = 0.0f;
            bool inOrder = true;
            for (int round = 0; round < 200; ++round)
            {
                for (auto& s : block)
                    s = next++;
                feed->push(block.data(), (int) block.size());
                const int got = feed->pull(out.data(), (int) out.size());
                for (int i = 0; i < got; ++i)
                    inOrder = inOrder && out[(size_t) i] == expected++;
            }
            expect(inOrder, "samples came out of order or were lost while the UI was draining");
            expectEquals((int) feed->droppedSamples(), 0);

            const int pushes = 2 * SonarFeed::capacity / (int) block.size();
            for (int i = 0; i < pushes; ++i)
                feed->push(block.data(), (int) block.size());
            expectEquals((juce::int64) feed->droppedSamples(),
                         (juce::int64) pushes * (juce::int64) block.size() - (SonarFeed::capacity - 1));
        }

        beginTest("Peak holds the loudest sample until read, then resets");
        {
            SonarFeed feed;
            const float a[] = { 0.1f, -0.7f, 0.3f }, b[] = { 0.2f };
            feed.push(a, 3);
            feed.push(b, 1);
            expectWithinAbsoluteError(feed.takePeak(), 0.7f, 1.0e-6f);
            expectEquals(feed.takePeak(), 0.0f);
        }

        beginTest("Concurrent audio-thread producer and UI consumer");
        {
            auto feed = std::make_unique<SonarFeed>();
            constexpr int total = 1 << 20;
            std::atomic<bool> done { false };
            std::thread producer([&]
            {
                std::vector<float> block(128);
                for (int n = 0; n < total; n += (int) block.size())
                {
                    for (int i = 0; i < (int) block.size(); ++i)
                        block[(size_t) i] = (float) ((n + i) % 1000000);
                    feed->push(block.data(), (int) block.size());
                    if ((n / 128) % 64 == 0)
                        std::this_thread::yield();
                }
                done = true;
            });

            std::vector<float> out(4096);
            juce::int64 received = 0;
            int discontinuities = 0;
            float last = -1.0f;
            while (!done.load() || feed->numReady() > 0)
            {
                const int got = feed->pull(out.data(), (int) out.size());
                for (int i = 0; i < got; ++i)
                {
                    const float v = out[(size_t) i];
                    if (last >= 0.0f && v != last + 1.0f && v != 0.0f)
                        ++discontinuities; // a gap is only allowed where the producer dropped
                    last = v;
                }
                received += got;
                if (got == 0)
                    std::this_thread::yield();
            }
            producer.join();
            expectEquals(received + (juce::int64) feed->droppedSamples(), (juce::int64) total,
                         "every pushed sample is either received or counted as dropped");
            if (feed->droppedSamples() == 0)
                expectEquals(discontinuities, 0);
            logMessage("  received " + juce::String(received) + ", dropped " + juce::String((juce::int64) feed->droppedSamples()));
        }
    }
};

UiSpikeFeedTests uiSpikeFeedTests;
} // namespace
