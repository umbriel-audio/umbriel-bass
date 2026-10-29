// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

// Standalone practice rig (Source/standalone/): autosave cadence and atomic writes, crash recovery's choice of
// autosave (newest valid, previous copy, defaults, crash-loop guard), clean exits, device-setup XML and the
// missing-device decision, and the Safe DI / Tuner Mute switches. All headless, in a scratch folder per test.

#include <optional>

#include <juce_audio_processors/juce_audio_processors.h>

#include "PluginProcessor.h"
#include "standalone/DeviceMemory.h"
#include "standalone/ParameterToggle.h"
#include "standalone/SessionAutosave.h"
#include "state/ParamIds.h"

namespace
{
using namespace umbriel::standalone;
using Action = RecoveryPlan::Action;
using Tick = SessionAutosave::TickResult;

// A scratch state folder, deleted afterwards (never the player's real app data).
struct ScratchDir
{
    juce::File dir = juce::File::getSpecialLocation(juce::File::tempDirectory)
                         .getChildFile("umbriel-standalone-test-" + juce::Uuid().toString());
    ScratchDir() { dir.createDirectory(); }
    ~ScratchDir() { dir.deleteRecursively(); }
};

juce::MemoryBlock blob(const juce::String& text)
{
    return juce::MemoryBlock(text.toRawUTF8(), text.getNumBytesAsUTF8());
}

juce::String textOf(const std::optional<Autosave>& autosave)
{
    return autosave.has_value() ? autosave->state.toString() : juce::String("<none>");
}

// Flips one byte near the end (inside the payload), as disk damage would.
void damage(const juce::File& file)
{
    juce::MemoryBlock data;
    file.loadFileAsData(data);
    if (data.getSize() > 0)
        data[data.getSize() - 1] = (char) (data[data.getSize() - 1] ^ 0x5a);
    file.replaceWithData(data.getData(), data.getSize());
}

// Autosaves "first" then "second" and then "crashes" (no clean exit), leaving both copies and the marker.
void crashAfterTwoAutosaves(const juce::File& dir, SessionAutosave::Validator validator = {})
{
    SessionAutosave session(dir, std::move(validator));
    session.beginSession();
    session.tick(blob("first"), 0);
    session.tick(blob("second"), SessionAutosave::defaultMinIntervalMs);
}
} // namespace

class StandaloneTests : public juce::UnitTest
{
public:
    StandaloneTests() : juce::UnitTest("Standalone practice rig", "Standalone") {}

    void runTest() override
    {
        autosaveCadence();
        atomicWrites();
        recovery();
        cleanExit();
        crashLoopGuard();
        deviceMemory();
        switches();
    }

private:
    void autosaveCadence()
    {
        beginTest("Autosave writes only when the state changed, at most once per interval");
        ScratchDir scratch;
        SessionAutosave autosave(scratch.dir, {}, 3000);
        expect(autosave.beginSession().action == Action::none, "an empty folder has nothing to recover");

        expect(autosave.tick(blob("A"), 0) == Tick::written, "the first state is written");
        expect(autosave.tick(blob("A"), 5000) == Tick::unchanged, "the same state isn't written again");
        expect(autosave.tick(blob("B"), 5500) == Tick::written, "a change after the interval is written");
        expect(autosave.tick(blob("C"), 6000) == Tick::deferred, "a change inside the interval waits");
        expect(autosave.tick(blob("C"), 8499) == Tick::deferred, "still inside the interval");
        expectEquals(textOf(autosave.newestValid()), juce::String("B"), "deferred changes aren't on disk yet");
        expect(autosave.tick(blob("C"), 8500) == Tick::written, "the pending change is written once it's due");
        expectEquals(textOf(autosave.newestValid()), juce::String("C"));
        expectEquals(textOf(autosave.read(autosave.previousFile())), juce::String("B"),
                     "the previous copy is the autosave before it");
        expect(autosave.tick(blob("C"), 60000) == Tick::unchanged, "an idle session writes nothing");
    }

    void atomicWrites()
    {
        beginTest("A failed autosave write keeps the existing file intact");
        ScratchDir scratch;
        SessionAutosave autosave(scratch.dir, {}, 1000);
        autosave.beginSession();
        expect(autosave.tick(blob("good"), 0) == Tick::written);
        juce::MemoryBlock before;
        autosave.newestFile().loadFileAsData(before);

        autosave.simulateFailureForTesting(SessionAutosave::FailAt::tempWrite);
        expect(autosave.tick(blob("lost"), 1000) == Tick::failed, "the temp write fails");
        juce::MemoryBlock after;
        autosave.newestFile().loadFileAsData(after);
        expect(after == before, "the newest autosave is byte-for-byte unchanged after a failed temp write");
        expectEquals(textOf(autosave.newestValid()), juce::String("good"));
        expect(autosave.tick(blob("lost"), 1500) == Tick::deferred, "a failed write retries after the interval");

        autosave.simulateFailureForTesting(SessionAutosave::FailAt::replace);
        expect(autosave.tick(blob("lost"), 2000) == Tick::failed, "the final move fails");
        juce::MemoryBlock afterMove; // loadFileAsData appends, so a fresh block
        autosave.newestFile().loadFileAsData(afterMove);
        expect(afterMove == before, "the newest autosave is unchanged after a failed move");
        expectEquals(textOf(autosave.newestValid()), juce::String("good"));

        autosave.simulateFailureForTesting(SessionAutosave::FailAt::nothing);
        expect(autosave.tick(blob("saved"), 3000) == Tick::written, "the retry succeeds");
        expectEquals(textOf(autosave.newestValid()), juce::String("saved"));
    }

    void recovery()
    {
        beginTest("Unclean exit: recovery restores the newest valid autosave");
        {
            ScratchDir scratch;
            crashAfterTwoAutosaves(scratch.dir);
            SessionAutosave next(scratch.dir);
            const auto plan = next.beginSession();
            expect(plan.action == Action::restore, "the running marker means the last run didn't exit cleanly");
            expectEquals(textOf(plan.autosave), juce::String("second"));
            expect(!plan.usedPreviousCopy);
            expect(plan.notice().startsWith("Recovered your session from "), plan.notice());
        }

        beginTest("Recovery orders autosaves by sequence, not by file name");
        {
            ScratchDir scratch;
            crashAfterTwoAutosaves(scratch.dir);
            SessionAutosave next(scratch.dir);
            // Swap the two files: the newer autosave is now in the "previous" slot.
            const auto swap = scratch.dir.getChildFile("swap");
            expect(next.newestFile().moveFileTo(swap) && next.previousFile().moveFileTo(next.newestFile())
                   && swap.moveFileTo(next.previousFile()));
            expectEquals(textOf(next.beginSession().autosave), juce::String("second"));
        }

        beginTest("A damaged newest autosave falls back to the previous copy");
        {
            ScratchDir scratch;
            crashAfterTwoAutosaves(scratch.dir);
            SessionAutosave next(scratch.dir);
            damage(next.newestFile());
            const auto plan = next.beginSession();
            expect(plan.action == Action::restore);
            expectEquals(textOf(plan.autosave), juce::String("first"));
            expect(plan.usedPreviousCopy);
            expect(plan.notice().contains("damaged"), plan.notice());
        }

        beginTest("A truncated newest autosave falls back to the previous copy");
        {
            ScratchDir scratch;
            crashAfterTwoAutosaves(scratch.dir);
            SessionAutosave next(scratch.dir);
            juce::MemoryBlock data;
            next.newestFile().loadFileAsData(data);
            next.newestFile().replaceWithData(data.getData(), data.getSize() - 3);
            expectEquals(textOf(next.beginSession().autosave), juce::String("first"));
        }

        beginTest("A newest autosave the processor rejects falls back to the previous copy");
        {
            // Intact on disk (the checksum matches) but not a state the processor accepts.
            ScratchDir scratch;
            const auto rejectSecond = [](const juce::MemoryBlock& b) { return b.toString() != "second"; };
            crashAfterTwoAutosaves(scratch.dir);
            SessionAutosave next(scratch.dir, rejectSecond);
            expectEquals(textOf(next.beginSession().autosave), juce::String("first"));
        }

        beginTest("Both autosaves damaged: start from defaults, no crash");
        {
            ScratchDir scratch;
            crashAfterTwoAutosaves(scratch.dir);
            SessionAutosave next(scratch.dir);
            damage(next.newestFile());
            next.previousFile().replaceWithText("not an autosave");
            const auto plan = next.beginSession();
            expect(plan.action == Action::defaults);
            expect(!plan.autosave.has_value());
            expect(plan.notice().contains("default settings"), plan.notice());
            expect(next.markerFile().existsAsFile(), "the new session is marked as running");
        }

        beginTest("Unclean exit with no autosave at all: defaults");
        {
            ScratchDir scratch;
            SessionAutosave first(scratch.dir);
            first.beginSession(); // crashes before anything was saved
            SessionAutosave next(scratch.dir);
            expect(next.beginSession().action == Action::defaults);
        }
    }

    void cleanExit()
    {
        beginTest("Clean exit: no recovery prompt next launch");
        ScratchDir scratch;
        {
            SessionAutosave session(scratch.dir);
            expect(session.beginSession().action == Action::none);
            expect(session.markerFile().existsAsFile(), "the running marker exists while the app runs");
            session.tick(blob("A"), 0);
            // Changed inside the interval: still flushed at exit.
            shutDownCleanly(session, blob("B"), 100, [] { return true; });
            expect(!session.markerFile().existsAsFile(), "a clean exit removes the running marker");
            expectEquals(textOf(session.newestValid()), juce::String("B"), "the final state is flushed at exit");
        }
        SessionAutosave next(scratch.dir);
        const auto plan = next.beginSession();
        expect(plan.action == Action::none);
        expect(plan.notice().isEmpty(), "no notice after a clean exit");
        expect(next.tick(blob("B"), 0) == Tick::unchanged, "change detection is seeded from the newest autosave");

        beginTest("Clean exit: the marker outlives the teardown, which sees the final state already on disk");
        {
            ScratchDir dir;
            SessionAutosave session(dir.dir);
            session.beginSession();
            session.tick(blob("A"), 0);
            bool tornDown = false, markerDuringTeardown = false;
            juce::String onDiskDuringTeardown;
            shutDownCleanly(session, blob("B"), 100, [&]
            {
                tornDown = true;
                markerDuringTeardown = session.markerFile().existsAsFile();
                onDiskDuringTeardown = textOf(session.newestValid());
                return true;
            });
            expect(tornDown, "the teardown ran");
            expect(markerDuringTeardown, "the running marker is still there while the audio device closes");
            expectEquals(onDiskDuringTeardown, juce::String("B"), "the final state is flushed before the teardown");
            expect(!session.markerFile().existsAsFile(), "the marker is removed after the teardown");
        }

        beginTest("A crash while closing the audio device recovers the final state, not the last clean save");
        {
            ScratchDir dir;
            {
                SessionAutosave session(dir.dir);
                session.beginSession();
                session.tick(blob("A"), 0);
                session.flushFinalState(blob("B"), 100);
                // ...the driver crashes or hangs in close() and the process dies: markCleanExit never runs.
            }
            SessionAutosave next(dir.dir);
            const auto plan = next.beginSession();
            expect(plan.action == Action::restore, "an interrupted teardown counts as an unclean exit");
            expectEquals(textOf(plan.autosave), juce::String("B"));
        }

        beginTest("A failed settings save at exit keeps the marker, so the autosave is recovered");
        {
            ScratchDir dir;
            {
                SessionAutosave session(dir.dir);
                session.beginSession();
                shutDownCleanly(session, blob("final"), 0, [] { return false; });
                expect(session.markerFile().existsAsFile(), "the marker stays when the session couldn't be saved");
            }
            SessionAutosave next(dir.dir);
            const auto plan = next.beginSession();
            expect(plan.action == Action::restore);
            expectEquals(textOf(plan.autosave), juce::String("final"));
        }

        beginTest("A recovered session that reached its clean exit isn't treated as a crash loop");
        {
            ScratchDir dir;
            crashAfterTwoAutosaves(dir.dir);
            {
                SessionAutosave recovered(dir.dir);
                expect(recovered.beginSession().action == Action::restore);
                recovered.flushFinalState(blob("third"), 0); // within stableAfterMs, then the driver crashes
            }
            SessionAutosave next(dir.dir);
            const auto plan = next.beginSession();
            expect(plan.action == Action::restore, "the crash was in the teardown, not on the recovered state");
            expectEquals(textOf(plan.autosave), juce::String("third"));
        }
    }

    void crashLoopGuard()
    {
        beginTest("A recovered session that crashes straight away starts from defaults next time");
        {
            ScratchDir scratch;
            crashAfterTwoAutosaves(scratch.dir);
            SessionAutosave recovered(scratch.dir);
            expect(recovered.beginSession().action == Action::restore);
            // ...and crashes before running stableAfterMs.
            SessionAutosave next(scratch.dir);
            const auto plan = next.beginSession();
            expect(plan.action == Action::crashLoopGuard);
            expect(!plan.autosave.has_value());
            expect(plan.notice().contains("default settings"), plan.notice());
        }

        beginTest("A recovered session that ran stably is recovered again after a later crash");
        {
            ScratchDir scratch;
            crashAfterTwoAutosaves(scratch.dir);
            SessionAutosave recovered(scratch.dir);
            recovered.beginSession();
            recovered.markSessionStable();
            SessionAutosave next(scratch.dir);
            expect(next.beginSession().action == Action::restore);
        }
    }

    void deviceMemory()
    {
        beginTest("Device setup XML round-trips in AudioDeviceManager's format");
        {
            const DeviceChoice asio { "ASIO", "Focusrite USB ASIO", "Focusrite USB ASIO", 48000.0, 64 };
            const auto xml = juce::parseXML(asio.toXml()->toString());
            expect(xml != nullptr && xml->hasTagName("DEVICESETUP"));
            if (xml != nullptr)
            {
                const auto back = DeviceChoice::fromXml(*xml);
                expectEquals(back.type, asio.type);
                expectEquals(back.input, asio.input);
                expectEquals(back.output, asio.output);
                expectWithinAbsoluteError(back.sampleRate, 48000.0, 1e-6);
                expectEquals(back.bufferSize, 64);
            }

            // As JUCE's AudioDeviceManager::updateXml writes it.
            const auto juceXml = juce::parseXML(
                "<DEVICESETUP deviceType=\"Windows Audio\" audioOutputDeviceName=\"Speakers (Realtek)\" "
                "audioInputDeviceName=\"Line In (Realtek)\" audioDeviceRate=\"44100.0\" "
                "audioDeviceBufferSize=\"256\"/>");
            const auto wasapi = DeviceChoice::fromXml(*juceXml);
            expectEquals(wasapi.type, juce::String("Windows Audio"));
            expectEquals(wasapi.output, juce::String("Speakers (Realtek)"));
            expectEquals(wasapi.input, juce::String("Line In (Realtek)"));
            expectWithinAbsoluteError(wasapi.sampleRate, 44100.0, 1e-6);
            expectEquals(wasapi.bufferSize, 256);

            const auto both = DeviceChoice::fromXml(*juce::parseXML("<DEVICESETUP audioDeviceName=\"Duet\"/>"));
            expect(both.input == "Duet" && both.output == "Duet", "audioDeviceName names both directions");
            expect(DeviceChoice::fromXml(*juce::parseXML("<OTHER deviceType=\"ASIO\"/>")).isEmpty());
        }

        beginTest("Missing saved device: fall back with a readable notice");
        {
            const auto saved = DeviceChoice { "ASIO", "Focusrite USB ASIO", "Focusrite USB ASIO", 48000.0, 64 }.toXml();
            const DeviceChoice speakers { "Windows Audio", "Microphone (Realtek)", "Speakers (Realtek)", 48000.0, 480 };

            const auto fellBack = assessDeviceRestore(saved.get(), speakers, true);
            expect(fellBack.outcome == DeviceAssessment::Outcome::fellBack);
            expect(fellBack.notice.contains("Focusrite USB ASIO") && fellBack.notice.contains("Speakers (Realtek)"),
                   fellBack.notice);

            const DeviceChoice same { "ASIO", "Focusrite USB ASIO", "Focusrite USB ASIO", 48000.0, 64 };
            const auto restored = assessDeviceRestore(saved.get(), same, true);
            expect(restored.outcome == DeviceAssessment::Outcome::restored);
            expect(restored.notice.isEmpty(), "no notice when the saved device opened as saved");

            auto bigger = same;
            bigger.bufferSize = 128;
            const auto adjusted = assessDeviceRestore(saved.get(), bigger, true);
            expect(adjusted.outcome == DeviceAssessment::Outcome::restored);
            expect(adjusted.notice.contains("128 samples instead of 64"), adjusted.notice);

            const auto none = assessDeviceRestore(saved.get(), {}, false);
            expect(none.outcome == DeviceAssessment::Outcome::noDevice);
            expect(none.notice.contains("Focusrite USB ASIO") && none.notice.contains("Audio/MIDI Settings"),
                   none.notice);

            const auto first = assessDeviceRestore(nullptr, speakers, true);
            expect(first.outcome == DeviceAssessment::Outcome::firstLaunch && first.notice.isEmpty());
        }
    }

    void switches()
    {
        beginTest("Safe DI and Tuner Mute switches flip their parameters through the APVTS");
        UmbrielProcessor processor;
        for (const auto* id : { umbriel::params::safeDi, umbriel::params::tunerMute })
        {
            const auto* raw = processor.parameters.getRawParameterValue(id);
            expect(raw != nullptr && findParameter(processor, id) != nullptr, juce::String("no parameter ") + id);
            if (raw == nullptr)
                continue;
            expect(raw->load() < 0.5f && !isSwitchOn(processor, id), juce::String(id) + " starts off");
            expect(toggleSwitch(processor, id));
            expect(raw->load() > 0.5f && isSwitchOn(processor, id), juce::String(id) + " is on after one toggle");
            expect(toggleSwitch(processor, id));
            expect(raw->load() < 0.5f && !isSwitchOn(processor, id), juce::String(id) + " is off after two");
        }
        expect(!toggleSwitch(processor, "noSuchParameter"), "an unknown ID does nothing");
    }
};

static StandaloneTests standaloneTests;
